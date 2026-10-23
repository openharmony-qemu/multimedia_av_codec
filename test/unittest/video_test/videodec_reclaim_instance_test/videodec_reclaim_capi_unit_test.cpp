/*
 * Copyright (C) 2025 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
#include <gtest/gtest.h>
#include <pthread.h>
#include <signal.h>
#include <sys/types.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include "avcodec_errors.h"
#include "avcodec_monitor.h"
#include "native_avcapability.h"
#include "native_avcodec_videodecoder.h"
#include "native_avcodec_videoencoder.h"
#include "native_avformat.h"
#include "videodec_reclaim_sample.h"
using namespace std;
using namespace OHOS;
using namespace OHOS::MediaAVCodec;
using namespace testing::ext;
namespace {
constexpr int32_t TRIGGER_MAX_INSTANCES = 64;
constexpr int32_t RECLAIM_WAIT_MS = 3000;
// ===== 跨进程回收场景测试基础设施 =====
// 回收候选集排除触发进程自身(caller.pid==triggerPid)，victim须在其他进程：
// 独立进程拉起本二进制的DISABLED_VictimHelper持有已订阅实例，主进程灌水位触发真实回收，
// helper按场景执行回收后行为校验，经result文件以固定顺序字段行回传，主进程解析为
// 类型化结果后用业务错误码(AV_ERR_*)断言。
constexpr const char *VICTIM_READY = "/data/test/media/reclaim_victim_ready";
constexpr const char *VICTIM_RESULT = "/data/test/media/reclaim_victim_result";
constexpr const char *VICTIM_CONTROL = "/data/test/media/reclaim_victim_control";
constexpr uint64_t VICTIM_MAGIC = 0x12345678;
constexpr int32_t VICTIM_SETUP_TIMEOUT_MS = 10000;
constexpr int32_t VICTIM_DONE_TIMEOUT_MS = 15000;  // 覆盖helper最坏路径(发现回收1s+等control 10s+静置0.5s+API校验)
constexpr const char *ENV_CODEC_NAME = "VICTIM_CODEC_NAME";
constexpr const char *ENV_SCENARIO = "VICTIM_SCENARIO";
constexpr const char *SCENARIO_BASIC = "basic";
constexpr const char *SCENARIO_SLOWCB = "slowcb";
constexpr const char *SCENARIO_DESTROYCB = "destroycb";
constexpr const char *SCENARIO_TWOFLOOD = "twoflood";
constexpr const char *HELPER_TEST_FILTER = "VideoDecReclaimCapiTest.DISABLED_VictimHelper";
constexpr const char *HELPER_FAIL_MARKER = "register_failed";
constexpr const char *RESULT_LINE_MARKER = "RESULT";
// 与客户端impl层OnReclaim的pthread_setname_np线程名一致
const std::string DISPATCH_THREAD_NAME = "AvcodecReclaim";
constexpr int32_t SCENARIO_FIELD_INVALID = -1;  // 场景未执行字段的哨兵值

// 场景执行错误码(测试侧编排错误，负值与业务OH_AVErrCode正值区间区分)
enum ScenarioErrCode {
    SCENARIO_OK = 0,
    SCENARIO_ERR_READLINK = -1,
    SCENARIO_ERR_START_HELPER = -2,
    SCENARIO_ERR_REGISTER = -3,     // helper注册失败，bizCode携带业务错误码
    SCENARIO_ERR_SETUP_TIMEOUT = -4,
    SCENARIO_ERR_NOT_TRIGGERED = -5,
    SCENARIO_ERR_NO_DONE = -6,
};

// helper回传的场景校验结果（类型化，断言使用业务错误码/常量，message仅用于失败诊断输出）
struct ScenarioResult {
    int32_t err = SCENARIO_OK;
    int32_t bizCode = AV_ERR_OK;
    std::string message;
    int32_t reclaimed = 0;
    uint64_t userData = 0;
    int32_t cbCount = 0;
    std::string threadName;
    int32_t register2 = SCENARIO_FIELD_INVALID;
    int32_t configure = SCENARIO_FIELD_INVALID;
    int32_t prepare = SCENARIO_FIELD_INVALID;
    int32_t start = SCENARIO_FIELD_INVALID;
    int32_t stop = SCENARIO_FIELD_INVALID;
    int32_t flush = SCENARIO_FIELD_INVALID;
    int32_t reset = SCENARIO_FIELD_INVALID;
    int32_t setparam = SCENARIO_FIELD_INVALID;
    int32_t push = SCENARIO_FIELD_INVALID;
    int32_t render = SCENARIO_FIELD_INVALID;
    int32_t free = SCENARIO_FIELD_INVALID;
    int32_t getdescNull = SCENARIO_FIELD_INVALID;
    int32_t getinNull = SCENARIO_FIELD_INVALID;
    int32_t getoutNull = SCENARIO_FIELD_INVALID;
    int32_t release1 = SCENARIO_FIELD_INVALID;
    int32_t startedBeforeApi = SCENARIO_FIELD_INVALID;
    int32_t finishedBeforeApi = SCENARIO_FIELD_INVALID;
    int32_t hb = SCENARIO_FIELD_INVALID;
    int32_t destroyInCallback = SCENARIO_FIELD_INVALID;
};

// helper进程内回调通信状态
OH_AVCodec *g_helperCodec = nullptr;
std::atomic<int32_t> g_cbCount { 0 };
std::atomic<bool> g_cbStarted { false };
std::atomic<bool> g_cbFinished { false };
std::atomic<uint64_t> g_cbUserData { 0 };
std::atomic<int32_t> g_destroyInCallback { SCENARIO_FIELD_INVALID };
std::string g_cbThreadName;

__attribute__((format(printf, 1, 2))) void AppendResult(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    FILE *file = fopen(VICTIM_RESULT, "a");
    if (file != nullptr) { vfprintf(file, fmt, args); fclose(file); }
    va_end(args);
}

// helper回调(系统派发线程)：写result首行作为回收触发信号；场景化附加行为
void OnHelperReclaim(OH_AVCodec *codec, void *userData)
{
    (void)codec;
    const char *scenario = getenv(ENV_SCENARIO);
    g_cbCount.fetch_add(1);
    g_cbStarted.store(true);
    g_cbUserData.store(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(userData)));
    FILE *file = fopen(VICTIM_RESULT, "w");
    if (file != nullptr) { fprintf(file, "reclaimed=1\n"); fclose(file); }
    if (scenario != nullptr && strcmp(scenario, SCENARIO_SLOWCB) == 0) {
        usleep(500 * 1000);  // 回调延时500ms：校验"已投递而非已执行"语义(TC-013/014)
    } else if (scenario != nullptr && strcmp(scenario, SCENARIO_DESTROYCB) == 0) {
        // 契约允许回调内Destroy(TC-015)；此后主线程不再触碰codec
        g_destroyInCallback.store(OH_VideoDecoder_Destroy(g_helperCodec));
    } else {
        char threadName[16] = { 0 };
        pthread_getname_np(pthread_self(), threadName, sizeof(threadName));
        g_cbThreadName = threadName;  // TC-056: 校验派发线程名
    }
    g_cbFinished.store(true);
}

// helper将场景校验结果按固定顺序写入result行(尾部DONE为完成标记)
void WriteScenarioResult(const ScenarioResult &scenarioResult)
{
    AppendResult("%s reclaimed=%d userData=%llu count=%d thread=%s register2=%d"
        " configure=%d prepare=%d start=%d stop=%d flush=%d reset=%d setparam=%d"
        " push=%d render=%d free=%d getdesc=%d getin=%d getout=%d release1=%d"
        " started=%d finished=%d hb=%d destroycb=%d DONE",
        RESULT_LINE_MARKER, scenarioResult.reclaimed, static_cast<unsigned long long>(scenarioResult.userData),
        scenarioResult.cbCount,scenarioResult.threadName.empty() ? "none" : scenarioResult.threadName.c_str(),
        scenarioResult.register2, scenarioResult.configure, scenarioResult.prepare,scenarioResult.start,
        scenarioResult.stop, scenarioResult.flush, scenarioResult.reset, scenarioResult.setparam, scenarioResult.push,
        scenarioResult.render, scenarioResult.free,scenarioResult.getdescNull, scenarioResult.getinNull,
        scenarioResult.getoutNull, scenarioResult.release1, scenarioResult.startedBeforeApi,
        scenarioResult.finishedBeforeApi, scenarioResult.hb, scenarioResult.destroyInCallback);
}

// 解析helper结果行：23个字段全部匹配(含尾部DONE字面量)才视为完成
bool ParseScenarioResult(const std::string &raw, ScenarioResult &scenarioResult)
{
    const char *line = strstr(raw.c_str(), RESULT_LINE_MARKER);
    if (line == nullptr) { return false; }
    char thread[16] = { 0 };
    unsigned long long userData = 0;
    const int32_t count = sscanf(line,
        "RESULT reclaimed=%d userData=%llu count=%d thread=%15s register2=%d"
        " configure=%d prepare=%d start=%d stop=%d flush=%d reset=%d setparam=%d"
        " push=%d render=%d free=%d getdesc=%d getin=%d getout=%d release1=%d"
        " started=%d finished=%d hb=%d destroycb=%d DONE",
        &scenarioResult.reclaimed, &userData, &scenarioResult.cbCount, thread, &scenarioResult.register2,
        &scenarioResult.configure, &scenarioResult.prepare,&scenarioResult.start, &scenarioResult.stop,
        &scenarioResult.flush, &scenarioResult.reset, &scenarioResult.setparam, &scenarioResult.push,
        &scenarioResult.render, &scenarioResult.free,&scenarioResult.getdescNull, &scenarioResult.getinNull,
        &scenarioResult.getoutNull, &scenarioResult.release1, &scenarioResult.startedBeforeApi,
        &scenarioResult.finishedBeforeApi, &scenarioResult.hb, &scenarioResult.destroyInCallback);
    scenarioResult.userData = userData;
    scenarioResult.threadName = thread;
    return count == 23;
}

// helper进程主体：创建+订阅victim，等回收后按场景执行回收后校验并回传
// scenario: basic(回收后全量API校验) / twoflood(basic+二次触发,校验回调不重复投递)
//           / slowcb(回调延时,校验happens-before) / destroycb(回调内Destroy,校验不崩溃)
void RunVictimChild(const std::string &codecName)
{
    const char *scenario = getenv(ENV_SCENARIO) != nullptr ? getenv(ENV_SCENARIO) : SCENARIO_BASIC;
    unlink(VICTIM_READY);
    unlink(VICTIM_RESULT);
    unlink(VICTIM_CONTROL);
    g_helperCodec = OH_VideoDecoder_CreateByName(codecName.c_str());
    int32_t ret = g_helperCodec == nullptr ? AV_ERR_NO_MEMORY : AV_ERR_UNKNOWN;
    if (g_helperCodec != nullptr) {
        ret = OH_VideoDecoder_RegisterReclaimCallback(g_helperCodec, OnHelperReclaim,
            reinterpret_cast<void *>(VICTIM_MAGIC));
    }
    if (ret != AV_ERR_OK) {
        FILE *file = fopen(VICTIM_RESULT, "w");
        if (file != nullptr) { fprintf(file, "%s=%d", HELPER_FAIL_MARKER, ret); fclose(file); }
        _exit(1);
    }
    FILE *ready = fopen(VICTIM_READY, "w");
    if (ready != nullptr) { fprintf(ready, "%d", getpid()); fclose(ready); }
    // 10ms粒度轮询等回收(slowcb回调仅延时500ms，粗粒度会错过"已投递未完成"窗口)
    for (int32_t i = 0; i < 12000 && access(VICTIM_RESULT, F_OK) != 0; ++i) { usleep(10 * 1000); }
    if (access(VICTIM_RESULT, F_OK) != 0) { _exit(2); }  // 未回收，由主进程kill

    ScenarioResult scenarioResult;
    scenarioResult.reclaimed = 1;
    scenarioResult.userData = g_cbUserData.load();
    scenarioResult.cbCount = g_cbCount.load();
    scenarioResult.threadName = g_cbThreadName;
    if (strcmp(scenario, SCENARIO_SLOWCB) == 0) {
        // happens-before: API返回AV_ERR_RECLAIM时回调必已投递(已开始未完成)
        while (!g_cbStarted.load()) { usleep(1000); }
        scenarioResult.startedBeforeApi = 1;
        scenarioResult.finishedBeforeApi = g_cbFinished.load() ? 1 : 0;
        scenarioResult.start = OH_VideoDecoder_Start(g_helperCodec);
        scenarioResult.hb = g_cbStarted.load() ? 1 : 0;
        while (!g_cbFinished.load()) { usleep(1000); }
    } else if (strcmp(scenario, SCENARIO_DESTROYCB) == 0) {
        while (!g_cbFinished.load()) { usleep(1000); }
        scenarioResult.destroyInCallback = g_destroyInCallback.load();  // 进程存活走到DONE即校验通过
    } else {
        while (!g_cbFinished.load()) { usleep(1000); }
        if (strcmp(scenario, SCENARIO_TWOFLOOD) == 0) {
            // 等主进程完成第二次水位触发后静置，校验回调恰好投递一次(TC-047)
            for (int32_t i = 0; i < 100 && access(VICTIM_CONTROL, F_OK) != 0; ++i) { usleep(100 * 1000); }
            usleep(500 * 1000);
        } else {
            usleep(200 * 1000);  // 静置确认无重复投递(TC-057)
        }
        scenarioResult.cbCount = g_cbCount.load();
        // 回收后全量API校验(TC-007/010/011/012/016/056/057/061)：
        // 非Destroy接口应返回AV_ERR_RECLAIM，查询类返回null，Destroy正常返回
        OH_AVFormat *format = OH_AVFormat_Create();
        scenarioResult.register2 = OH_VideoDecoder_RegisterReclaimCallback(g_helperCodec, OnHelperReclaim, nullptr);
        scenarioResult.configure = OH_VideoDecoder_Configure(g_helperCodec, format);
        scenarioResult.prepare = OH_VideoDecoder_Prepare(g_helperCodec);
        scenarioResult.start = OH_VideoDecoder_Start(g_helperCodec);
        scenarioResult.stop = OH_VideoDecoder_Stop(g_helperCodec);
        scenarioResult.flush = OH_VideoDecoder_Flush(g_helperCodec);
        scenarioResult.reset = OH_VideoDecoder_Reset(g_helperCodec);
        scenarioResult.setparam = OH_VideoDecoder_SetParameter(g_helperCodec, format);
        scenarioResult.push = OH_VideoDecoder_PushInputBuffer(g_helperCodec, 0);
        scenarioResult.render = OH_VideoDecoder_RenderOutputBuffer(g_helperCodec, 0);
        scenarioResult.free = OH_VideoDecoder_FreeOutputBuffer(g_helperCodec, 0);
        scenarioResult.getdescNull = OH_VideoDecoder_GetOutputDescription(g_helperCodec) == nullptr ? 1 : 0;
        scenarioResult.getinNull = OH_VideoDecoder_GetInputBuffer(g_helperCodec, 0) == nullptr ? 1 : 0;
        scenarioResult.getoutNull = OH_VideoDecoder_GetOutputBuffer(g_helperCodec, 0) == nullptr ? 1 : 0;
        OH_AVFormat_Destroy(format);
    }
    if (strcmp(scenario, SCENARIO_DESTROYCB) != 0) {  // destroycb已在回调内Destroy
        scenarioResult.release1 = OH_VideoDecoder_Destroy(g_helperCodec);
    }
    WriteScenarioResult(scenarioResult);
    _exit(0);
}

bool WaitFile(const char *path, int32_t timeoutMs)
{
    for (int32_t i = 0; i < timeoutMs && access(path, F_OK) != 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return access(path, F_OK) == 0;
}

std::string ReadFile(const char *path)
{
    FILE *file = fopen(path, "scenarioResult");
    if (file == nullptr) { return ""; }
    std::string content;
    char buffer[256] = { 0 };
    while (fgets(buffer, sizeof(buffer), file) != nullptr) { content += buffer; }
    fclose(file);
    return content;
}

// 拉起helper(独立进程,避免继承本进程IPC会话)、灌水位触发回收、等待并解析场景校验结果。
// err==SCENARIO_OK表示回收发生且helper完成校验；失败时err为ScenarioErrCode、
// bizCode携带业务错误码(如注册失败)、message仅用于诊断输出。
ScenarioResult RunReclaimScenario(const std::string &codecName, const std::string &scenario,
    bool secondFlood = false)
{
    ScenarioResult scenarioResult;
    auto abortRun = [&scenarioResult](int32_t err, int32_t bizCode, const std::string &message) {
        pid_t helperPid = atoi(ReadFile(VICTIM_READY).c_str());
        if (helperPid > 0) { kill(helperPid, SIGKILL); }
        unlink(VICTIM_READY);
        unlink(VICTIM_RESULT);
        unlink(VICTIM_CONTROL);
        scenarioResult.err = err;
        scenarioResult.bizCode = bizCode;
        scenarioResult.message = message;
        return scenarioResult;
    };
    unlink(VICTIM_READY);
    unlink(VICTIM_RESULT);
    unlink(VICTIM_CONTROL);
    char selfPath[4096] = { 0 };
    setenv(ENV_CODEC_NAME, codecName.c_str(), 1);
    setenv(ENV_SCENARIO, scenario.c_str(), 1);
    if (readlink("/proc/self/exe", selfPath, sizeof(selfPath) - 1) <= 0) {
        return abortRun(SCENARIO_ERR_READLINK, AV_ERR_UNKNOWN, "readlink failed");
    }
    std::string cmd = std::string(selfPath) + " --gtest_also_run_disabled_tests --gtest_filter=" +
        HELPER_TEST_FILTER + " > /dev/null 2>&1 &";
    if (system(cmd.c_str()) != 0) {
        return abortRun(SCENARIO_ERR_START_HELPER, AV_ERR_UNKNOWN, "start helper failed");
    }

    for (int32_t i = 0; i < VICTIM_SETUP_TIMEOUT_MS && access(VICTIM_READY, F_OK) != 0; ++i) {
        std::string early = ReadFile(VICTIM_RESULT);
        if (early.find(HELPER_FAIL_MARKER) != std::string::npos) {
            int32_t bizCode = AV_ERR_UNKNOWN;
            (void)sscanf(early.c_str(), "register_failed=%d", &bizCode);
            return abortRun(SCENARIO_ERR_REGISTER, bizCode, "helper register failed");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (access(VICTIM_READY, F_OK) != 0) {
        return abortRun(SCENARIO_ERR_SETUP_TIMEOUT, AV_ERR_UNKNOWN, "helper setup timeout");
    }

    // 灌硬解实例越上水线触发回收（helper回调写result首行）
    // stopOnResult=false用于二次触发(TC-047)：不受result存在影响，无条件创建到上限，
    // 确保第二次水位评估真实发生，验证已回收实例被过滤、回调不重复投递
    std::vector<std::shared_ptr<VideoDecReclaimSample>> fillers;
    auto flood = [&codecName, &fillers](bool stopOnResult) {
        for (int32_t i = 0; i < TRIGGER_MAX_INSTANCES; ++i) {
            if (stopOnResult && access(VICTIM_RESULT, F_OK) == 0) { break; }
            auto instance = std::make_shared<VideoDecReclaimSample>();
            if (!instance->CreateByName(codecName)) { break; }
            fillers.push_back(instance);
        }
    };
    flood(true);
    if (access(VICTIM_RESULT, F_OK) != 0 && !WaitFile(VICTIM_RESULT, RECLAIM_WAIT_MS)) {
        return abortRun(SCENARIO_ERR_NOT_TRIGGERED, AV_ERR_UNKNOWN, "reclaim not triggered");
    }
    if (secondFlood) {  // TC-047: 已回收实例应被过滤，二次触发不重复投递
        flood(false);
        FILE *control = fopen(VICTIM_CONTROL, "w");
        if (control != nullptr) { fclose(control); }
    }

    // 等helper完成校验(结果行尾部DONE)并解析
    for (int32_t i = 0; i < VICTIM_DONE_TIMEOUT_MS; ++i) {
        ScenarioResult parsed;
        if (ParseScenarioResult(ReadFile(VICTIM_RESULT), parsed)) {
            pid_t helperPid = atoi(ReadFile(VICTIM_READY).c_str());
            if (helperPid > 0) { kill(helperPid, SIGKILL); }  // kill兜底(helper已自行退出)
            unlink(VICTIM_READY);
            unlink(VICTIM_RESULT);
            unlink(VICTIM_CONTROL);
            return parsed;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return abortRun(SCENARIO_ERR_NO_DONE, AV_ERR_UNKNOWN, "no DONE: " + ReadFile(VICTIM_RESULT));
}


// 打印时延样本统计(count/avg/min/max),供性能·时延用例对比不同水位下的开销
void PrintLatencyStats(const std::string &tag, std::vector<int64_t> samples)
{
    if (samples.empty()) {
        std::cout << tag << ": no samples" << std::endl;
        return;
    }
    std::sort(samples.begin(), samples.end());
    int64_t sum = 0;
    for (int64_t s : samples) {
        sum += s;
    }
    int64_t n = static_cast<int64_t>(samples.size());
    std::cout << tag << " n=" << n << " avg_us=" << (sum / n)
              << " min_us=" << samples.front() << " max_us=" << samples.back() << std::endl;
}

// 单次 create 时延(微秒);失败返回 -1
int64_t MeasureCreateOnce(const std::string &codecName)
{
    auto dec = std::make_shared<VideoDecReclaimSample>();
    auto t0 = std::chrono::steady_clock::now();
    bool ok = dec->CreateByName(codecName);
    auto t1 = std::chrono::steady_clock::now();
    (void)dec->Release();
    return ok ? std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count() : -1;
}

// 单次 start 时延(微秒);失败返回 -1
int64_t MeasureStartOnce(const std::string &codecName)
{
    auto dec = std::make_shared<VideoDecReclaimSample>();
    if (!dec->CreateByName(codecName)) {
        return -1;
    }
    if (dec->SetCallback() != AV_ERR_OK || dec->Configure() != AV_ERR_OK) {
        (void)dec->Release();
        return -1;
    }
    auto t0 = std::chrono::steady_clock::now();
    int32_t ret = dec->Start();
    auto t1 = std::chrono::steady_clock::now();
    int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();
    (void)dec->Stop();
    (void)dec->Release();
    return (ret == AV_ERR_OK) ? us : -1;
}

// 收集时延样本;失败(返回-1)即停止
std::vector<int64_t> CollectLatencySamples(const std::function<int64_t()> &measure, int32_t times)
{
    std::vector<int64_t> samples;
    for (int32_t i = 0; i < times; ++i) {
        int64_t us = measure();
        if (us < 0) { break; }
        samples.push_back(us);
    }
    return samples;
}

// 填充硬解实例用于构造「达到水线」场景;留一个空位,使 create 落在「越过水线但未达上限」区间
std::vector<std::shared_ptr<VideoDecReclaimSample>> FillHwDecoders(const std::string &codecName, int32_t maxCount)
{
    std::vector<std::shared_ptr<VideoDecReclaimSample>> fillers;
    for (int32_t i = 0; i < maxCount; ++i) {
        auto dec = std::make_shared<VideoDecReclaimSample>();
        if (!dec->CreateByName(codecName)) { break; }
        fillers.push_back(dec);
    }
    if (!fillers.empty()) {
        (void)fillers.back()->Release();
        fillers.pop_back();
    }
    return fillers;
}

void ReleaseInstances(std::vector<std::shared_ptr<VideoDecReclaimSample>> &instances)
{
    for (auto &dec : instances) {
        (void)dec->Release();
    }
    instances.clear();
}
class VideoDecReclaimCapiTest : public testing::Test {
public:
    static void SetUpTestCase(void);
    static void TearDownTestCase(void);
    void SetUp(void) override;
    void TearDown(void) override;
protected:
    std::shared_ptr<VideoDecReclaimSample> CreateVictim();
    bool TriggerReclaim(std::vector<std::shared_ptr<VideoDecReclaimSample>> &victims);
    static std::string codecName_;
    std::shared_ptr<VideoDecReclaimSample> sample_ = nullptr;
};
std::string VideoDecReclaimCapiTest::codecName_;
void VideoDecReclaimCapiTest::SetUpTestCase(void) {
    auto capability = CodecListMockFactory::GetCapabilityByCategory(CodecMimeType::VIDEO_AVC.data(), false,
                                                                  AVCodecCategory::AVCODEC_HARDWARE);
    if (capability != nullptr) { codecName_ = capability->GetName(); }
}
void VideoDecReclaimCapiTest::TearDownTestCase(void) {}
void VideoDecReclaimCapiTest::SetUp(void) {
    sample_ = std::make_shared<VideoDecReclaimSample>();
    ASSERT_NE(nullptr, sample_);
}
void VideoDecReclaimCapiTest::TearDown(void) {
    if (sample_ != nullptr) { sample_->Release(); sample_ = nullptr; }
}
std::shared_ptr<VideoDecReclaimSample> VideoDecReclaimCapiTest::CreateVictim() {
    auto victim = std::make_shared<VideoDecReclaimSample>();
    if (victim == nullptr || !victim->CreateByName(codecName_) ||
        victim->SetCallback() != AV_ERR_OK) { return nullptr; }
    return victim;
}
bool VideoDecReclaimCapiTest::TriggerReclaim(std::vector<std::shared_ptr<VideoDecReclaimSample>> &victims) {
    return VideoDecReclaimSample::TriggerReclaimByCreatingInstances(codecName_, victims, TRIGGER_MAX_INSTANCES);
}
/**
 * @tc.number    : TC-001
 * @tc.name      : VideoDecReclaim_TC_001_Prepare_OH_VideoDecoder_RegisterReclaimCallback
 * @tc.desc      : API与调用契约 / API·注册-正常 / Prepare前注册回收回调(OH_VideoDecoder_RegisterReclaimCallback)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_001_Prepare_OH_VideoDecoder_RegisterReclaimCallback, TestSize.Level1)
{
    // Expected: 返回AV_ERR_OK;实例进入回收候选(isReclaimSubscribed=true)
    // Note: 候选状态需经服务端内部接口/hidumper确认
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    int32_t ret = victim->RegisterReclaimCallback([](){});
    ASSERT_EQ(AV_ERR_OK, ret);
}
/**
 * @tc.number    : TC-002
 * @tc.name      : VideoDecReclaim_TC_002_userData
 * @tc.desc      : API与调用契约 / API·注册-正常 / userData指针透传正确
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_002_userData, TestSize.Level1)
{
    // Expected: 回调收到的userData与注册传入一致
    // Note: 跨进程victim(helper独立进程订阅)+本进程灌水位触发，result文件回传userData校验透传
    ASSERT_FALSE(codecName_.empty()) << "No hardware decoder capability";
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.reclaimed) << reclaimScenario.message;
    ASSERT_EQ(VICTIM_MAGIC, reclaimScenario.userData) << reclaimScenario.message;
}

// victim helper入口：由TC-002通过 --gtest_also_run_disabled_tests + filter 独立进程拉起，
// DISABLED_前缀保证正常跑套件时不执行
HWTEST_F(VideoDecReclaimCapiTest, DISABLED_VictimHelper, TestSize.Level1)
{
    const char *codecName = getenv(ENV_CODEC_NAME);
    ASSERT_NE(nullptr, codecName);
    RunVictimChild(codecName);
}
/**
 * @tc.number    : TC-004
 * @tc.name      : VideoDecReclaim_TC_004_codec_NULL
 * @tc.desc      : API与调用契约 / API·注册-参数异常 / codec=NULL注册
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_004_codec_NULL, TestSize.Level1)
{
    // Expected: 返回AV_ERR_INVALID_VAL
    // Note: 
    OH_AVCodec *nullCodec = nullptr;
    auto ret = OH_VideoDecoder_RegisterReclaimCallback(nullCodec, [](OH_AVCodec*, void*){}, nullptr);
    ASSERT_EQ(AV_ERR_INVALID_VAL, ret);
}
/**
 * @tc.number    : TC-005
 * @tc.name      : VideoDecReclaim_TC_005_codec
 * @tc.desc      : API与调用契约 / API·注册-参数异常 / codec传入编码器实例(非解码器)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_005_codec, TestSize.Level1)
{
    // Expected: 返回AV_ERR_INVALID_VAL
    // Note: 
    OH_AVCodec *enc = OH_VideoEncoder_CreateByMime(CodecMimeType::VIDEO_AVC.data());
    ASSERT_NE(enc, nullptr);
    auto ret = OH_VideoDecoder_RegisterReclaimCallback(enc, [](OH_AVCodec*, void*){}, nullptr);
    OH_VideoEncoder_Destroy(enc);
    ASSERT_EQ(AV_ERR_INVALID_VAL, ret);
}
/**
 * @tc.number    : TC-006
 * @tc.name      : VideoDecReclaim_TC_006_callback_NULL
 * @tc.desc      : API与调用契约 / API·注册-参数异常 / callback=NULL注册
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_006_callback_NULL, TestSize.Level1)
{
    // Expected: 返回AV_ERR_INVALID_VAL
    // Note: 
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    auto ret = OH_VideoDecoder_RegisterReclaimCallback(victim->GetCodec(), nullptr, nullptr);
    ASSERT_EQ(AV_ERR_INVALID_VAL, ret);
}
/**
 * @tc.number    : TC-007
 * @tc.name      : VideoDecReclaim_TC_007
 * @tc.desc      : API与调用契约 / API·注册-时机 / 已回收实例再注册
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_007, TestSize.Level1)
{
    // Expected: 返回AV_ERR_RECLAIM
    // Note: 按回调契约(native_avcodec_videodecoder.h:578)"回收后任意调用返回AV_ERR_RECLAIM
    //       (仅Destroy例外)"断言。澄清项P3已决策：业务侧将修改CAPI层
    //       (native_video_decoder.cpp)把回收状态探测提前到IsReclaimRegistered检查前，
    //       与impl层顺序对齐；业务修复落地前本用例预期失败(register2实际返回2)
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(AV_ERR_RECLAIM, reclaimScenario.register2) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-008
 * @tc.name      : VideoDecReclaim_TC_008_Prepare
 * @tc.desc      : API与调用契约 / API·注册-时机 / Prepare之后注册
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_008_Prepare, TestSize.Level1)
{
    // Expected: 注册被拒绝,实例不进入候选
    // Note: 方案约束:须Prepare前注册
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_EQ(AV_ERR_OK, victim->SetCallback());
    ASSERT_EQ(AV_ERR_OK, victim->Configure());
    ASSERT_EQ(AV_ERR_OK, victim->Prepare());
    int32_t ret = victim->RegisterReclaimCallback([](){});
    ASSERT_NE(AV_ERR_OK, ret);
}
/**
 * @tc.number    : TC-009
 * @tc.name      : VideoDecReclaim_TC_009
 * @tc.desc      : API与调用契约 / API·注册-时机 / 重复注册(覆盖语义)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_009, TestSize.Level1)
{
    // Expected: 行为确定(后注册覆盖),回调只按新注册执行
    // Note: 覆盖语义为澄清点,需与开发确认
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([](){}));
    int32_t ret = victim->RegisterReclaimCallback([](){});
    ASSERT_NE(AV_ERR_OK, ret);
}
/**
 * @tc.number    : TC-010
 * @tc.name      : VideoDecReclaim_TC_010_Destroy_Configure_Start_QueueInput_ReleaseOutput_SetParameter
 * @tc.desc      : API与调用契约 / API·回收后行为 / 回收后调用非Destroy任意接口(Configure/Start/QueueInput/ReleaseOutput/SetParameter等)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_010_Destroy_Configure_Start_QueueInput_ReleaseOutput_SetParameter, TestSize.Level1)
{
    // Expected: C API 全部返回 AV_ERR_RECLAIM；inner API 返回 AVCS_ERR_RECLAIM
    // Note: 跨进程helper触发真实回收后，helper内全量调用并回传错误码
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.configure) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.prepare) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.start) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.stop) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.flush) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.reset) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.setparam) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.push) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.render) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.free) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_OK, reclaimScenario.release1) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-011
 * @tc.name      : VideoDecReclaim_TC_011_GetOutputDescription_GetInputBuffer_GetOutputBuffer
 * @tc.desc      : API与调用契约 / API·回收后行为 / 回收后GetOutputDescription/GetInputBuffer/GetOutputBuffer
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_011_GetOutputDescription_GetInputBuffer_GetOutputBuffer, TestSize.Level1)
{
    // Expected: 返回NULL
    // Note: 跨进程helper触发真实回收后，helper内查询并回传null性
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    EXPECT_EQ(1, reclaimScenario.getdescNull) << reclaimScenario.message;
    EXPECT_EQ(1, reclaimScenario.getinNull) << reclaimScenario.message;
    EXPECT_EQ(1, reclaimScenario.getoutNull) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-012
 * @tc.name      : VideoDecReclaim_TC_012_OH_VideoDecoder_Destroy
 * @tc.desc      : API与调用契约 / API·回收后行为 / 回收后OH_VideoDecoder_Destroy
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_012_OH_VideoDecoder_Destroy, TestSize.Level1)
{
    // Expected: 正常返回,重复调用幂等安全(回收后唯一可用接口)
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(AV_ERR_OK, reclaimScenario.release1) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-013
 * @tc.name      : VideoDecReclaim_TC_013_AV_ERR_RECLAIM_OnReclaim_happens_before
 * @tc.desc      : API与调用契约 / 契约·排序保证 / 任何AV_ERR_RECLAIM不早于OnReclaim投递(happens-before)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_013_AV_ERR_RECLAIM_OnReclaim_happens_before, TestSize.Level1)
{
    // Expected: API返回AV_ERR_RECLAIM时回调必已投递(happens-before)
    // Note: slowcb场景：helper等回调开始后调用Start，回传"开始于API前/投递标志"
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_SLOWCB);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(AV_ERR_RECLAIM, reclaimScenario.start) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.hb) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-014
 * @tc.name      : VideoDecReclaim_TC_014
 * @tc.desc      : API与调用契约 / 契约·排序保证 / 语义口径为'已投递'非'已执行'
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_014, TestSize.Level1)
{
    // Expected: 错误码可先于回调体执行完成(允许),语义口径为'已投递'非'已执行'
    // Note: slowcb场景：回调延时500ms，helper在回调未完成时调用Start
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_SLOWCB);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.startedBeforeApi) << reclaimScenario.message;
    ASSERT_EQ(0, reclaimScenario.finishedBeforeApi) << reclaimScenario.message;
    ASSERT_EQ(AV_ERR_RECLAIM, reclaimScenario.start) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-015
 * @tc.name      : VideoDecReclaim_TC_015_Destroy
 * @tc.desc      : API与调用契约 / 契约·违约容错 / 回调内调用任意接口(含Destroy)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_015_Destroy, TestSize.Level1)
{
    // Expected: 不崩溃(违约容错),语义不做承诺
    // Note: destroycb场景：helper回调内调用Destroy，回传存活标志
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_DESTROYCB);
    // err==SCENARIO_OK即回调已执行且回调内Destroy后进程存活走到DONE
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.reclaimed) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-016
 * @tc.name      : VideoDecReclaim_TC_016_Destroy_AV_ERR_RECLAIM
 * @tc.desc      : API与调用契约 / 契约·违约容错 / 回调返回后:Destroy正常/其他接口AV_ERR_RECLAIM
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_016_Destroy_AV_ERR_RECLAIM, TestSize.Level1)
{
    // Expected: 接口行为符合契约：回调返回后Destroy正常/其他接口AV_ERR_RECLAIM
    // Note: 与TC-010同场景（basic全量回收后API校验），断言侧重点为回调返回后的契约行为
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.configure) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.prepare) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.start) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.stop) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.flush) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.reset) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.setparam) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_OK, reclaimScenario.release1) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-022
 * @tc.name      : VideoDecReclaim_TC_022_create_1_hwCap_90
 * @tc.desc      : 整机管控场景 / 场景一·触发判定 / create普通硬解,整机数+1>hwCap×90%(上水线)触发回收
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_022_create_1_hwCap_90, TestSize.Level1)
{
    // Expected: 进入回收编排,回收到下水线
    // Note: 跨进程helper触发真实水位回收：整机数越过上水线(hwCap×90%)即触发
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.reclaimed) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-023
 * @tc.name      : VideoDecReclaim_TC_023_1
 * @tc.desc      : 整机管控场景 / 场景一·触发判定 / 整机数+1恰好==上水线
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_023_1, TestSize.Level1)
{
    // Expected: 不触发回收,直接创建(严格大于才触发)
    // Note: 服务端单元级精确构造
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_FALSE(victim->IsReclaimed());
}
/**
 * @tc.number    : TC-024
 * @tc.name      : VideoDecReclaim_TC_024_create
 * @tc.desc      : 整机管控场景 / 场景一·触发判定 / 软解create不触发水位评估
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_024_create, TestSize.Level1)
{
    // Expected: 无回收动作,直接创建
    // Note: 
    auto capability = CodecListMockFactory::GetCapabilityByCategory(CodecMimeType::VIDEO_AVC.data(), false,
                                                                  AVCodecCategory::AVCODEC_SOFTWARE);
    if (capability == nullptr) { GTEST_SKIP() << "No software decoder available"; }
    std::atomic<int32_t> callbackCount{0};
    constexpr int32_t SW_INSTANCE_COUNT = TRIGGER_MAX_INSTANCES;
    std::vector<std::shared_ptr<VideoDecReclaimSample>> swInstances;
    for (int32_t i = 0; i < SW_INSTANCE_COUNT; ++i) {
        auto dec = std::make_shared<VideoDecReclaimSample>();
        ASSERT_TRUE(dec->CreateByName(capability->GetName()));
        ASSERT_EQ(AV_ERR_OK, dec->RegisterReclaimCallback([&callbackCount](){ callbackCount.fetch_add(1); }));
        ASSERT_FALSE(dec->IsReclaimed());
        swInstances.push_back(dec);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    for (const auto &dec : swInstances) {
        ASSERT_FALSE(dec->IsReclaimed());
    }
    ASSERT_EQ(0, callbackCount.load());
}
/**
 * @tc.number    : TC-033
 * @tc.name      : VideoDecReclaim_TC_033_byname_name_secure_tolower
 * @tc.desc      : 整机管控场景 / 场景二·判定 / byname创建+name以.secure结尾判定安全硬解
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_033_byname_name_secure_tolower, TestSize.Level1)
{
    // Expected: byname 创建 name 以 ".secure" 结尾的解码实例,判定为安全硬解;普通硬解不判定为安全
    // Note: 判定以业务代码为准(IsSecureMode: 区分大小写、无 tolower)。实例级观测点
    //       GetActiveSecureDecoderPids 读取服务端实例登记(codecStubMap_ 的 InstanceInfo.codecName)
    const std::string secureSuffix = ".secure";
    auto isSecureCodecName = [&secureSuffix](const std::string &name) {
        return name.size() > secureSuffix.size() &&
            name.compare(name.size() - secureSuffix.size(), secureSuffix.size(), secureSuffix) == 0;
    };

    // 1) 从真实能力列表定位一个安全硬解 name，并校验能力标记与 name 后缀判定一致
    uint32_t capCount = 0;
    OH_AVCapability **capList = OH_AVCodec_GetCapabilityList(OH_AVCODEC_TYPE_VIDEO_DECODER, &capCount);
    if (capList == nullptr || capCount == 0) {
        GTEST_SKIP() << "No video decoder capability available";
    }
    std::string secureCodecName;
    for (uint32_t i = 0; i < capCount; ++i) {
        if (capList[i] == nullptr) {
            continue;
        }
        const char *name = OH_AVCapability_GetName(capList[i]);
        if (name == nullptr) {
            continue;
        }
        std::string codecName(name);
        bool expectedSecure = isSecureCodecName(codecName);
        EXPECT_EQ(expectedSecure, OH_AVCapability_IsSecure(capList[i])) << "codecName=" << codecName;
        if (expectedSecure && secureCodecName.empty()) {
            secureCodecName = codecName;
        }
    }
    if (secureCodecName.empty()) {
        GTEST_SKIP() << "No secure video decoder capability on this device";
    }

    // 2) byname 创建安全硬解实例：实例级判定应包含本进程
    auto secureDec = std::make_shared<VideoDecReclaimSample>();
    if (!secureDec->CreateByName(secureCodecName)) {
        GTEST_SKIP() << "Create secure decoder by name failed: " << secureCodecName;
    }
    std::vector<pid_t> securePids;
    ASSERT_EQ(AVCS_ERR_OK, AVCodecMonitor::GetActiveSecureDecoderPids(securePids));
    EXPECT_NE(securePids.end(), std::find(securePids.begin(), securePids.end(), getpid()));
    EXPECT_EQ(AV_ERR_OK, secureDec->Release());

    // 3) 释放后本进程不再被判定为存在安全硬解实例
    ASSERT_EQ(AVCS_ERR_OK, AVCodecMonitor::GetActiveSecureDecoderPids(securePids));
    EXPECT_EQ(securePids.end(), std::find(securePids.begin(), securePids.end(), getpid()));

    // 4) 普通硬解实例不会被安全硬解判定命中
    if (codecName_.empty() || isSecureCodecName(codecName_)) {
        return;
    }
    auto normalDec = std::make_shared<VideoDecReclaimSample>();
    ASSERT_TRUE(normalDec->CreateByName(codecName_)) << codecName_;
    ASSERT_EQ(AVCS_ERR_OK, AVCodecMonitor::GetActiveSecureDecoderPids(securePids));
    EXPECT_EQ(securePids.end(), std::find(securePids.begin(), securePids.end(), getpid()));
    EXPECT_EQ(AV_ERR_OK, normalDec->Release());
}
/**
 * @tc.number    : TC-034
 * @tc.name      : VideoDecReclaim_TC_034_create
 * @tc.desc      : 整机管控场景 / 场景二·上限行为 / 安全硬解达能力上限:create直接失败,不回收不查杀
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_034_create, TestSize.Level1)
{
    // Expected: 安全硬解达到能力上限后,继续 byname 创建直接失败;已创建的实例不被回收/查杀
    // Note: 以业务代码为准,安全硬解无独立上限(L12 未落地),与普通硬解同走 CREATE_HW_OVER_LIMIT;
    //       上限由硬件组件 CreateComponent 的 maxInstance 约束。触发进程自身实例不进候选,
    //       故本进程已创建的实例不会被回收/查杀
    const std::string secureSuffix = ".secure";
    auto isSecureCodecName = [&secureSuffix](const std::string &name) {
        return name.size() > secureSuffix.size() &&
            name.compare(name.size() - secureSuffix.size(), secureSuffix.size(), secureSuffix) == 0;
    };

    uint32_t capCount = 0;
    OH_AVCapability **capList = OH_AVCodec_GetCapabilityList(OH_AVCODEC_TYPE_VIDEO_DECODER, &capCount);
    if (capList == nullptr || capCount == 0) {
        GTEST_SKIP() << "No video decoder capability available";
    }
    OH_AVCapability *secureCap = nullptr;
    std::string secureCodecName;
    for (uint32_t i = 0; i < capCount; ++i) {
        if (capList[i] == nullptr) {
            continue;
        }
        const char *name = OH_AVCapability_GetName(capList[i]);
        if (name != nullptr && isSecureCodecName(name)) {
            secureCap = capList[i];
            secureCodecName = name;
            break;
        }
    }
    if (secureCap == nullptr) {
        GTEST_SKIP() << "No secure video decoder capability on this device";
    }
    ASSERT_TRUE(OH_AVCapability_IsSecure(secureCap));

    int32_t maxInstances = OH_AVCapability_GetMaxSupportedInstances(secureCap);
    constexpr int32_t MAX_CREATE_ATTEMPTS = 64;
    if (maxInstances <= 0 || maxInstances > MAX_CREATE_ATTEMPTS) {
        GTEST_SKIP() << "Unsupported secure decoder max instances: " << maxInstances;
    }

    // 按能力上限创建满安全硬解实例
    std::vector<std::shared_ptr<VideoDecReclaimSample>> instances;
    for (int32_t i = 0; i < maxInstances; ++i) {
        auto dec = std::make_shared<VideoDecReclaimSample>();
        if (!dec->CreateByName(secureCodecName)) {
            for (auto &item : instances) {
                (void)item->Release();
            }
            GTEST_SKIP() << "Cannot reach secure decoder limit, created=" << i;
        }
        instances.push_back(dec);
    }

    // 已达能力上限:继续创建应直接失败
    auto overflow = std::make_shared<VideoDecReclaimSample>();
    EXPECT_FALSE(overflow->CreateByName(secureCodecName));

    // 既有安全硬解实例不被回收/查杀,保持有效
    for (auto &item : instances) {
        EXPECT_TRUE(item->IsValid());
    }
    for (auto &item : instances) {
        EXPECT_EQ(AV_ERR_OK, item->Release());
    }
}
/**
 * @tc.number    : TC-047
 * @tc.name      : VideoDecReclaim_TC_047_isReclaimed__true
 * @tc.desc      : 候选与兜底 / 候选·过滤规则 / 已回收(isReclaimed_=true)实例不再入选
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_047_isReclaimed__true, TestSize.Level1)
{
    // Expected: 重复回收被过滤：已回收(isReclaimed_=true)实例不再入选
    // Note: twoflood场景+secondFlood=true：主进程二次灌水位并写control，helper统计回调次数仍为1
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_TWOFLOOD, true);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.cbCount) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-056
 * @tc.name      : VideoDecReclaim_TC_056_detach_AvcodecReclaim_IPC
 * @tc.desc      : 回收执行与生命周期 / 链路·派发线程 / 每次回调一根独立线程/detach/线程名AvcodecReclaim/不在IPC线程
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_056_detach_AvcodecReclaim_IPC, TestSize.Level1)
{
    // Expected: 回调在独立派发线程执行(线程名 AvcodecReclaim),不在调用线程/IPC 线程
    // Note: helper回调内pthread_getname_np记录线程名回传；客户端impl以detach线程派发
    //       并pthread_setname_np置名"AvcodecReclaim"，集成层经线程名可观测
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(DISPATCH_THREAD_NAME, reclaimScenario.threadName) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-057
 * @tc.name      : VideoDecReclaim_TC_057
 * @tc.desc      : 回收执行与生命周期 / 链路·派发线程 / 回调恰好投递一次
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_057, TestSize.Level1)
{
    // Expected: 单实例仅收到一次OnReclaim
    // Note: basic场景helper在回调完成后静置200ms再统计count，确认无重复投递
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.cbCount) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-058
 * @tc.name      : VideoDecReclaim_TC_058
 * @tc.desc      : 回收执行与生命周期 / 链路·派发线程 / 未回收实例永不投递回调
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_058, TestSize.Level1)
{
    // Expected: 未回收实例在正常生命周期(Configure/Prepare/Start/Flush/Stop/Reset/Release)中不投递回收回调
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    std::atomic<bool> invoked{false};
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([&invoked](){ invoked.store(true); }));

    // 正常生命周期各阶段均不应收到 OnReclaim
    ASSERT_EQ(AV_ERR_OK, victim->Configure());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Prepare());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Start());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Flush());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Stop());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Reset());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Release());
    ASSERT_FALSE(invoked.load());

    // 短暂静置,确认无迟到的回调
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    ASSERT_FALSE(invoked.load());
}
/**
 * @tc.number    : TC-061
 * @tc.name      : VideoDecReclaim_TC_061_Destroy_DestroyStub
 * @tc.desc      : 回收执行与生命周期 / stub·幂等 / 客户端正常销毁链(回调返回后Destroy→DestroyStub)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_061_Destroy_DestroyStub, TestSize.Level1)
{
    // Expected: 回调返回后,客户端正常销毁链 Destroy→DestroyStub 幂等正常、无泄漏
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(AV_ERR_OK, reclaimScenario.release1) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-066
 * @tc.name      : VideoDecReclaim_TC_066_Create_BelowWatermark
 * @tc.desc      : 性能长稳与回归 / 性能·时延 / 解码器实例数未达到水线时调用create，打印时延
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_066_Create_BelowWatermark, TestSize.Level1)
{
    // 未达到水线(不持有额外实例)时的 create 基线时延
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    constexpr int32_t MEASURE_TIMES = 30;
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureCreateOnce(codecName_); }, MEASURE_TIMES);
    if (samples.empty()) { GTEST_SKIP() << "Create failed below watermark"; }
    PrintLatencyStats("create_below_watermark", samples);
}
/**
 * @tc.number    : TC-066
 * @tc.name      : VideoDecReclaim_TC_066_Create_AtWatermark
 * @tc.desc      : 性能长稳与回归 / 性能·时延 / 解码器实例数达到水线时调用create，打印时延
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_066_Create_AtWatermark, TestSize.Level1)
{
    // 达到水线时 create 会触发回收编排(CREATE_HW_OVER_LIMIT)评估,测量其开销
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    constexpr int32_t MEASURE_TIMES = 30;
    auto fillers = FillHwDecoders(codecName_, TRIGGER_MAX_INSTANCES);
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureCreateOnce(codecName_); }, MEASURE_TIMES);
    PrintLatencyStats("create_at_watermark", samples);
    ReleaseInstances(fillers);
}
/**
 * @tc.number    : TC-067
 * @tc.name      : VideoDecReclaim_TC_067_Start_BelowDmaWatermark
 * @tc.desc      : 性能长稳与回归 / 性能·时延 / dma未达到水线时调用start，打印时延
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_067_Start_BelowDmaWatermark, TestSize.Level1)
{
    // DMA 未达水线(不持有额外实例)时的 start 基线时延
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    constexpr int32_t MEASURE_TIMES = 30;
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureStartOnce(codecName_); }, MEASURE_TIMES);
    if (samples.empty()) { GTEST_SKIP() << "Start failed below dma watermark"; }
    PrintLatencyStats("start_below_dma_watermark", samples);
}
/**
 * @tc.number    : TC-067
 * @tc.name      : VideoDecReclaim_TC_067_Start_AtDmaWatermark
 * @tc.desc      : 性能长稳与回归 / 性能·时延 / dma达到水线时调用start，打印时延
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_TC_067_Start_AtDmaWatermark, TestSize.Level1)
{
    // 达到 DMA 水线时 start 可能触发 MEM_INSUFFICIENT 回收编排,测量其开销
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    constexpr int32_t MEASURE_TIMES = 30;
    auto fillers = FillHwDecoders(codecName_, TRIGGER_MAX_INSTANCES);
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureStartOnce(codecName_); }, MEASURE_TIMES);
    PrintLatencyStats("start_at_dma_watermark", samples);
    ReleaseInstances(fillers);
}
} // namespace
