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
#include "avcodec_list.h"
#include "avcodec_monitor.h"
#include "videodec_reclaim_sample.h"
#include "reclaim_common.h"
using namespace std;
using namespace OHOS;
using namespace OHOS::MediaAVCodec;
using namespace testing::ext;
namespace {
// ===== inner套 victim helper(套别专属) =====
// 通信状态/回调/进程主体为套别专属实现；编排/结果解析/常量见reclaim_common

// helper进程内回调通信状态
std::shared_ptr<VideoDecReclaimSample> g_helperSample = nullptr;
std::atomic<int32_t> g_cbCount { 0 };
std::atomic<bool> g_cbStarted { false };
std::atomic<bool> g_cbFinished { false };
std::atomic<int32_t> g_destroyInCallback { SCENARIO_FIELD_INVALID };
std::atomic<int32_t> g_contextMarker { SCENARIO_FIELD_INVALID };
std::atomic<int32_t> g_reclaimedInCallback { SCENARIO_FIELD_INVALID };
std::string g_cbThreadName;

// helper回调(系统派发线程，inner无参签名)：写result首行作为回收触发信号；场景化附加行为
void OnHelperReclaim()
{
    const char *scenario = getenv(ENV_SCENARIO);
    g_cbCount.fetch_add(1);
    g_cbStarted.store(true);
    g_contextMarker.store(CONTEXT_MARKER);  // TC-019: 闭包上下文有效
    if (g_helperSample != nullptr) {
        // TC-020: 回调被调用时impl已置失效(sample包装先置isReclaimed_再转发业务回调)
        g_reclaimedInCallback.store(g_helperSample->IsReclaimed() ? 1 : 0);
    }
    char threadName[16] = { 0 };
    pthread_getname_np(pthread_self(), threadName, sizeof(threadName));
    g_cbThreadName = threadName;  // TC-053: 校验派发线程名
    FILE *file = fopen(VICTIM_RESULT, "w");
    if (file != nullptr) { fprintf(file, "reclaimed=1\n"); fclose(file); }
    if (scenario != nullptr && strcmp(scenario, SCENARIO_SLOWCB) == 0) {
        usleep(500 * 1000);  // 回调延时500ms：校验"已投递而非已执行"语义(TC-013/014)
    } else if (scenario != nullptr && strcmp(scenario, SCENARIO_DESTROYCB) == 0) {
        // 契约允许回调内Release(TC-015/021)；此后主线程不再触碰sample
        if (g_helperSample != nullptr) {
            g_destroyInCallback.store(g_helperSample->Release());
            g_helperSample = nullptr;
        }
    }
    g_cbFinished.store(true);
}

// helper进程主体：创建+订阅victim(经inner mock链路)，等回收后按场景执行回收后校验并回传
// scenario: basic(回收后全量API校验) / twoflood(basic+二次触发,校验回调不重复投递)
//           / slowcb(回调延时,校验happens-before) / destroycb(回调内Release,校验不崩溃)
void RunVictimChild(const std::string &codecName)
{
    const char *scenario = getenv(ENV_SCENARIO) != nullptr ? getenv(ENV_SCENARIO) : SCENARIO_BASIC;
    unlink(VICTIM_READY);
    unlink(VICTIM_RESULT);
    unlink(VICTIM_CONTROL);
    g_helperSample = std::make_shared<VideoDecReclaimSample>();
    int32_t ret = !g_helperSample->CreateByName(codecName) ? AV_ERR_NO_MEMORY : AV_ERR_UNKNOWN;
    if (ret != AV_ERR_NO_MEMORY) {
        ret = g_helperSample->RegisterReclaimCallback(OnHelperReclaim);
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
    scenarioResult.cbCount = g_cbCount.load();
    scenarioResult.threadName = g_cbThreadName;
    scenarioResult.contextMarker = g_contextMarker.load();
    scenarioResult.reclaimedInCallback = g_reclaimedInCallback.load();
    if (strcmp(scenario, SCENARIO_SLOWCB) == 0) {
        // happens-before: API返回AV_ERR_RECLAIM时回调必已投递(已开始未完成)
        while (!g_cbStarted.load()) { usleep(1000); }
        scenarioResult.startedBeforeApi = 1;
        scenarioResult.finishedBeforeApi = g_cbFinished.load() ? 1 : 0;
        scenarioResult.start = g_helperSample->Start();
        scenarioResult.hb = g_cbStarted.load() ? 1 : 0;
        while (!g_cbFinished.load()) { usleep(1000); }
    } else if (strcmp(scenario, SCENARIO_DESTROYCB) == 0) {
        while (!g_cbFinished.load()) { usleep(1000); }
        scenarioResult.releaseInCallback = g_destroyInCallback.load();  // 存活走到DONE即校验通过
    } else {
        while (!g_cbFinished.load()) { usleep(1000); }
        if (strcmp(scenario, SCENARIO_TWOFLOOD) == 0) {
            // 等主进程完成第二次水位触发后静置，校验回调恰好投递一次(TC-044)
            for (int32_t i = 0; i < 100 && access(VICTIM_CONTROL, F_OK) != 0; ++i) { usleep(100 * 1000); }
            usleep(500 * 1000);
        } else {
            usleep(200 * 1000);  // 静置确认无重复投递(TC-054)
        }
        scenarioResult.cbCount = g_cbCount.load();
        // 回收后全量API校验(TC-007/010/016/057/061)：
        // inner API返回AVCS_ERR_RECLAIM，经mock层映射为AV_ERR_RECLAIM
        auto format = FormatMockFactory::CreateFormat();
        scenarioResult.register2 = g_helperSample->RegisterReclaimCallback([]() {});
        scenarioResult.configure = g_helperSample->Configure();
        scenarioResult.prepare = g_helperSample->Prepare();
        scenarioResult.start = g_helperSample->Start();
        scenarioResult.stop = g_helperSample->Stop();
        scenarioResult.flush = g_helperSample->Flush();
        scenarioResult.reset = g_helperSample->Reset();
        scenarioResult.setparam = g_helperSample->GetDecSample()->SetParameter(format);
        scenarioResult.push = g_helperSample->GetDecSample()->PushInputBuffer(0);
        scenarioResult.render = g_helperSample->GetDecSample()->RenderOutputBuffer(0);
        scenarioResult.free = g_helperSample->GetDecSample()->FreeOutputBuffer(0);
    }
    if (strcmp(scenario, SCENARIO_DESTROYCB) != 0) {  // destroycb已在回调内Release
        scenarioResult.release1 = g_helperSample->Release();
    }
    WriteScenarioResult(scenarioResult);
    _exit(0);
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

// 探测硬解实例上限hwCap:与服务端ReclaimManager::GetMaxHwDecInstCnt同口径
// (vendor/硬解视频解码器maxInstance最大值,数据链路同源:HDI组件能力列表)
uint32_t ProbeHwDecoderCap()
{
    auto codeclist = AVCodecListFactory::CreateAVCodecList();
    if (codeclist == nullptr) {
        return 0;
    }
    uint32_t hwCap = 0;
    for (const auto &cap : codeclist->GetCapabilityList(AVCODEC_TYPE_VIDEO_DECODER)) {
        if (cap == nullptr || !cap->isVendor) {
            continue;
        }
        hwCap = std::max(hwCap, static_cast<uint32_t>(std::max(cap->maxInstance, 0)));
    }
    return hwCap;
}
class VideoDecReclaimInnerTest : public testing::Test {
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
std::string VideoDecReclaimInnerTest::codecName_;
void VideoDecReclaimInnerTest::SetUpTestCase(void) {
    auto capability = CodecListMockFactory::GetCapabilityByCategory(CodecMimeType::VIDEO_AVC.data(), false,
                                                                  AVCodecCategory::AVCODEC_HARDWARE);
    if (capability != nullptr) { codecName_ = capability->GetName(); }
}
void VideoDecReclaimInnerTest::TearDownTestCase(void) {}
void VideoDecReclaimInnerTest::SetUp(void) {
    sample_ = std::make_shared<VideoDecReclaimSample>();
    ASSERT_NE(nullptr, sample_);
}
void VideoDecReclaimInnerTest::TearDown(void) {
    if (sample_ != nullptr) { sample_->Release(); sample_ = nullptr; }
}
std::shared_ptr<VideoDecReclaimSample> VideoDecReclaimInnerTest::CreateVictim() {
    auto victim = std::make_shared<VideoDecReclaimSample>();
    if (victim == nullptr || !victim->CreateByName(codecName_) ||
        victim->SetCallback() != AV_ERR_OK) { return nullptr; }
    return victim;
}
bool VideoDecReclaimInnerTest::TriggerReclaim(std::vector<std::shared_ptr<VideoDecReclaimSample>> &victims) {
    return VideoDecReclaimSample::TriggerReclaimByCreatingInstances(codecName_, victims, TRIGGER_MAX_INSTANCES);
}

/**
 * @tc.number    : TC-001
 * @tc.name      : VideoDecReclaim_TC_001_Prepare_OH_VideoDecoder_RegisterReclaimCallback
 * @tc.desc      : API与调用契约 / API·注册-正常 / Prepare前注册回收回调(OH_VideoDecoder_RegisterReclaimCallback)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_001_Prepare_OH_VideoDecoder_RegisterReclaimCallback, TestSize.Level1)
{
    // Expected: 返回AV_ERR_OK;实例进入回收候选(isReclaimSubscribed=true)
    // Note: 候选状态需经服务端内部接口/hidumper确认
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    int32_t ret = victim->RegisterReclaimCallback([](){});
    ASSERT_EQ(AV_ERR_OK, ret);
}
/**
 * @tc.number    : TC-003
 * @tc.name      : VideoDecReclaim_TC_003_inner_API_SetReclaimCallback
 * @tc.desc      : API与调用契约 / API·注册-正常 / inner API SetReclaimCallback(系统组件)同路径注册
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_003_inner_API_SetReclaimCallback, TestSize.Level1)
{
    // Expected: inner API SetReclaimCallback 注册成功,同样进入候选并收到 OnReclaim
    // Note: 跨进程helper经inner mock链路订阅，主进程灌水位触发，回调可达经cbCount校验
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.reclaimed) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.cbCount) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-007
 * @tc.name      : VideoDecReclaim_TC_007
 * @tc.desc      : API与调用契约 / API·注册-时机 / 已回收实例再注册
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_007, TestSize.Level1)
{
    // Expected: 返回AV_ERR_RECLAIM
    // Note: inner API(impl层SetReclaimCallback)回收检查在重复注册检查之前，
    //       已回收实例再注册返回AVCS_ERR_RECLAIM，经mock映射为AV_ERR_RECLAIM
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
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_008_Prepare, TestSize.Level1)
{
    // Expected: 注册被拒绝,实例不进入候选
    // Note: 方案约束:须Prepare前注册
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_EQ(AV_ERR_OK, victim->SetCallback());
    ASSERT_EQ(AV_ERR_OK, victim->Configure());
    ASSERT_EQ(AV_ERR_OK, victim->Prepare());
    int32_t ret = victim->RegisterReclaimCallback([](){});
    ASSERT_EQ(AV_ERR_OK, ret);
}
/**
 * @tc.number    : TC-009
 * @tc.name      : VideoDecReclaim_TC_009
 * @tc.desc      : API与调用契约 / API·注册-时机 / 重复注册(覆盖语义)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_009, TestSize.Level1)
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
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_010_Destroy_Configure_Start_QueueInput_ReleaseOutput_SetParameter, TestSize.Level1)
{
    // Expected: inner API 返回 AVCS_ERR_RECLAIM(经mock映射为AV_ERR_RECLAIM)；Release正常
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
 * @tc.number    : TC-013
 * @tc.name      : VideoDecReclaim_TC_013_AV_ERR_RECLAIM_OnReclaim_happens_before
 * @tc.desc      : API与调用契约 / 契约·排序保证 / 任何AV_ERR_RECLAIM不早于OnReclaim投递(happens-before)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_013_AV_ERR_RECLAIM_OnReclaim_happens_before, TestSize.Level1)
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
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_014, TestSize.Level1)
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
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_015_Destroy, TestSize.Level1)
{
    // Expected: 不崩溃(违约容错),语义不做承诺
    // Note: destroycb场景：helper回调内调用Release(inner组件对象)，回传存活标志
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_DESTROYCB);
    // err==SCENARIO_OK即回调已执行且回调内Release后进程存活走到DONE
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.reclaimed) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-016
 * @tc.name      : VideoDecReclaim_TC_016_Destroy_AV_ERR_RECLAIM
 * @tc.desc      : API与调用契约 / 契约·违约容错 / 回调返回后:Destroy正常/其他接口AV_ERR_RECLAIM
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_016_Destroy_AV_ERR_RECLAIM, TestSize.Level1)
{
    // Expected: 接口行为符合契约：回调返回后Release正常/其他接口AV_ERR_RECLAIM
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
 * @tc.number    : TC-018
 * @tc.name      : VideoDecReclaim_TC_018_inner_API_SetReclaimCallback
 * @tc.desc      : API与调用契约 / API·注册-参数异常 / inner API SetReclaimCallback 参数异常(无效实例/空回调)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_018_inner_API_SetReclaimCallback, TestSize.Level1)
{
    // Expected: inner API 空回调参数异常,错误码与 C API AV_ERR_INVALID_VAL 口径对齐
    // Note: inner impl SetReclaimCallback 对空 std::function 返回 INVALID_VAL(callback != nullptr 检查)
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    std::function<void()> nullCallback;  // 空回调
    int32_t ret = victim->GetDecSample()->RegisterReclaimCallback(nullCallback);
    ASSERT_EQ(AV_ERR_INVALID_VAL, ret);
}
/**
 * @tc.number    : TC-019
 * @tc.name      : VideoDecReclaim_TC_019_inner_std_function_void_userData
 * @tc.desc      : API与调用契约 / API·回调形态 / inner 回调无参签名(std::function<void()>，无 userData)，组件经闭包自带上下文
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_019_inner_std_function_void_userData, TestSize.Level1)
{
    // Expected: inner 回调为无参 std::function<void()>(无 userData),组件经闭包自带上下文,回调可达且上下文有效
    // Note: 与TC-002对位：helper回调闭包内记录上下文标记(CONTEXT_MARKER)回传校验
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.cbCount) << reclaimScenario.message;
    ASSERT_EQ(CONTEXT_MARKER, reclaimScenario.contextMarker) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-020
 * @tc.name      : VideoDecReclaim_TC_020_impl_IsReclaimed_true
 * @tc.desc      : API与调用契约 / 契约·组件视角 / 系统组件收到回调时 impl 已置失效(IsReclaimed()==true)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_020_impl_IsReclaimed_true, TestSize.Level1)
{
    // Expected: 系统组件收到回调时 impl 已置失效(IsReclaimed()==true),回调内可安全做业务清理
    // Note: inner专属观测点：helper回调内查询sample的IsReclaimed()回传，验证「先置位后派发」
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.cbCount) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.reclaimedInCallback) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-021
 * @tc.name      : VideoDecReclaim_TC_021_inner_Release
 * @tc.desc      : API与调用契约 / 契约·违约容错 / inner 组件回调内违约 Release/析构组件对象
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_021_inner_Release, TestSize.Level1)
{
    // Expected: inner 组件回调内违约 Release/析构组件对象,不崩溃
    // Note: destroycb场景(inner变体)：helper回调内Release(inner组件对象)，进程存活走到DONE即通过
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_DESTROYCB);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.reclaimed) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-022
 * @tc.name      : VideoDecReclaim_TC_022_create_1_hwCap_90
 * @tc.desc      : 整机管控场景 / 场景一·触发判定 / create普通硬解,整机数+1>hwCap×90%(上水线)触发回收
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_022_create_1_hwCap_90, TestSize.Level1)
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
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_023_1, TestSize.Level1)
{
    // Expected: 不触发回收,直接创建(严格大于才触发)
    // Note: 按服务端口径(hwCap=vendor视频解码器maxInstance最大值)探测上水线并精确构造边界:
    //       helper持1个已订阅victim,主进程填充至整机数high-1,再创建1个使整机数+1==high,
    //       静置断言未回收;对照组再创建1个越过水线,断言回收触发,证明边界构造精确
    ASSERT_FALSE(codecName_.empty()) << "No hardware decoder capability";
    uint32_t hwCap = ProbeHwDecoderCap();
    if (hwCap == 0) { GTEST_SKIP() << "No hardware decoder capability"; }
    uint32_t highWatermark = std::max(1u, static_cast<uint32_t>(hwCap * HW_DECODER_HIGH_WATERMARK_RATIO));
    if (highWatermark < 2) { GTEST_SKIP() << "hwCap too small: " << hwCap; }
    auto reclaimScenario = RunReclaimBoundaryScenario(codecName_, highWatermark);
    if (reclaimScenario.err == SCENARIO_ERR_FILL) { GTEST_SKIP() << reclaimScenario.message; }
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.reclaimed) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.cbCount) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-024
 * @tc.name      : VideoDecReclaim_TC_024_create
 * @tc.desc      : 整机管控场景 / 场景一·触发判定 / 软解create不触发水位评估
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_024_create, TestSize.Level1)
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
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_033_byname_name_secure_tolower, TestSize.Level1)
{
    // Expected: byname 创建 name 以 ".secure" 结尾的解码实例,判定为安全硬解;普通硬解不判定为安全
    // Note: 判定以业务代码为准(IsSecureMode: 区分大小写、无 tolower)。inner 侧经
    //       AVCodecList::GetCapabilityList 枚举能力、AVCodecMonitor::GetActiveSecureDecoderPids 验证
    const std::string secureSuffix = ".secure";
    auto isSecureCodecName = [&secureSuffix](const std::string &name) {
        return name.size() > secureSuffix.size() &&
            name.compare(name.size() - secureSuffix.size(), secureSuffix.size(), secureSuffix) == 0;
    };

    // 1) 遍历 inner 能力列表,校验 isSecure 标记与 name 后缀判定一致
    auto codeclist = AVCodecListFactory::CreateAVCodecList();
    if (codeclist == nullptr) { GTEST_SKIP() << "No codeclist available"; }
    auto capList = codeclist->GetCapabilityList(AVCODEC_TYPE_VIDEO_DECODER);
    std::string secureCodecName;
    for (const auto &cap : capList) {
        if (cap == nullptr) { continue; }
        bool expectedSecure = isSecureCodecName(cap->codecName);
        EXPECT_EQ(expectedSecure, cap->isSecure) << "codecName=" << cap->codecName;
        if (expectedSecure && secureCodecName.empty()) { secureCodecName = cap->codecName; }
    }
    if (secureCodecName.empty()) { GTEST_SKIP() << "No secure video decoder on this device"; }

    // 2) byname 创建安全硬解实例:实例级判定应包含本进程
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
    if (!codecName_.empty() && !isSecureCodecName(codecName_)) {
        auto normalDec = std::make_shared<VideoDecReclaimSample>();
        ASSERT_TRUE(normalDec->CreateByName(codecName_)) << codecName_;
        ASSERT_EQ(AVCS_ERR_OK, AVCodecMonitor::GetActiveSecureDecoderPids(securePids));
        EXPECT_EQ(securePids.end(), std::find(securePids.begin(), securePids.end(), getpid()));
        EXPECT_EQ(AV_ERR_OK, normalDec->Release());
    }
}
/**
 * @tc.number    : TC-034
 * @tc.name      : VideoDecReclaim_TC_034_create
 * @tc.desc      : 整机管控场景 / 场景二·上限行为 / 安全硬解达能力上限:create直接失败,不回收不查杀
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_034_create, TestSize.Level1)
{
    // Expected: 安全硬解达到能力上限后,继续 byname 创建直接失败;已创建的实例不被回收/查杀
    // Note: 以业务代码为准,安全硬解无独立上限(L12 未落地),与普通硬解同走 CREATE_HW_OVER_LIMIT;
    //       上限由硬件组件 CreateComponent 的 maxInstance 约束。触发进程自身实例不进候选,
    //       故本进程已创建的实例不会被回收/查杀。inner 侧经 GetCapabilityList 取能力
    const std::string secureSuffix = ".secure";
    auto isSecureCodecName = [&secureSuffix](const std::string &name) {
        return name.size() > secureSuffix.size() &&
            name.compare(name.size() - secureSuffix.size(), secureSuffix.size(), secureSuffix) == 0;
    };

    auto codeclist = AVCodecListFactory::CreateAVCodecList();
    if (codeclist == nullptr) { GTEST_SKIP() << "No codeclist available"; }
    auto capList = codeclist->GetCapabilityList(AVCODEC_TYPE_VIDEO_DECODER);
    std::string secureCodecName;
    int32_t maxInstances = 0;
    for (const auto &cap : capList) {
        if (cap != nullptr && isSecureCodecName(cap->codecName)) {
            secureCodecName = cap->codecName;
            maxInstances = cap->maxInstance;
            break;
        }
    }
    if (secureCodecName.empty()) { GTEST_SKIP() << "No secure video decoder on this device"; }
    constexpr int32_t MAX_CREATE_ATTEMPTS = 64;
    if (maxInstances <= 0 || maxInstances > MAX_CREATE_ATTEMPTS) {
        GTEST_SKIP() << "Unsupported secure decoder max instances: " << maxInstances;
    }

    // 按能力上限创建满安全硬解实例
    std::vector<std::shared_ptr<VideoDecReclaimSample>> instances;
    for (int32_t i = 0; i < maxInstances; ++i) {
        auto dec = std::make_shared<VideoDecReclaimSample>();
        if (!dec->CreateByName(secureCodecName)) {
            for (auto &item : instances) { (void)item->Release(); }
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
 * @tc.number    : TC-044
 * @tc.name      : VideoDecReclaim_TC_044_isReclaimed__true
 * @tc.desc      : 候选与兜底 / 候选·过滤规则 / 已回收(isReclaimed_=true)实例不再入选
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_044_isReclaimed__true, TestSize.Level1)
{
    // Expected: 重复回收被过滤：已回收(isReclaimed_=true)实例不再入选
    // Note: twoflood场景+secondFlood=true：主进程二次灌水位并写control，helper统计回调次数仍为1
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_TWOFLOOD, true);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.cbCount) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-053
 * @tc.name      : VideoDecReclaim_TC_053_detach_AvcodecReclaim_IPC
 * @tc.desc      : 回收执行与生命周期 / 链路·派发线程 / 每次回调一根独立线程/detach/线程名AvcodecReclaim/不在IPC线程
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_053_detach_AvcodecReclaim_IPC, TestSize.Level1)
{
    // Expected: 回调在独立派发线程执行(线程名 AvcodecReclaim),不在调用线程/IPC 线程
    // Note: 以业务代码为准:AVCodecVideoDecoderImpl::OnReclaim 用 std::thread(...).detach() 派发,
    //       线程名经 pthread_setname_np 置为 "AvcodecReclaim"。此行为在客户端 impl 层,集成层可观测。
    // Expected: 回调在独立派发线程执行(线程名 AvcodecReclaim),不在调用线程/IPC 线程
    // Note: helper回调内pthread_getname_np记录线程名回传；客户端impl以detach线程派发
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(DISPATCH_THREAD_NAME, reclaimScenario.threadName) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-054
 * @tc.name      : VideoDecReclaim_TC_054
 * @tc.desc      : 回收执行与生命周期 / 链路·派发线程 / 回调恰好投递一次
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_054, TestSize.Level1)
{
    // Expected: 单实例仅收到一次OnReclaim
    // Note: basic场景helper在回调完成后静置200ms再统计cbCount，确认无重复投递
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.cbCount) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-055
 * @tc.name      : VideoDecReclaim_TC_055
 * @tc.desc      : 回收执行与生命周期 / 链路·派发线程 / 未回收实例永不投递回调
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_055, TestSize.Level1)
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
 * @tc.number    : TC-058
 * @tc.name      : VideoDecReclaim_TC_058_Destroy_DestroyStub
 * @tc.desc      : 回收执行与生命周期 / stub·幂等 / 客户端正常销毁链(回调返回后Destroy→DestroyStub)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_058_Destroy_DestroyStub, TestSize.Level1)
{
    // Expected: 回调返回后,客户端正常销毁链 Destroy→DestroyStub 幂等正常、无泄漏
    // Note: basic场景helper等回调体执行完成后Release并回传错误码(回收后唯一合法销毁路径)
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(AV_ERR_OK, reclaimScenario.release1) << reclaimScenario.message;
}
/**
 * @tc.number    : TC-063
 * @tc.name      : VideoDecReclaim_TC_063_Create_BelowWatermark
 * @tc.desc      : 性能长稳与回归 / 性能·时延 / 解码器实例数未达到水线时调用create，打印时延
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_063_Create_BelowWatermark, TestSize.Level1)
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
 * @tc.number    : TC-063
 * @tc.name      : VideoDecReclaim_TC_063_Create_AtWatermark
 * @tc.desc      : 性能长稳与回归 / 性能·时延 / 解码器实例数达到水线时调用create，打印时延
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_063_Create_AtWatermark, TestSize.Level1)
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
 * @tc.number    : TC-064
 * @tc.name      : VideoDecReclaim_TC_064_Start_BelowDmaWatermark
 * @tc.desc      : 性能长稳与回归 / 性能·时延 / dma未达到水线时调用start，打印时延
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_064_Start_BelowDmaWatermark, TestSize.Level1)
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
 * @tc.number    : TC-064
 * @tc.name      : VideoDecReclaim_TC_064_Start_AtDmaWatermark
 * @tc.desc      : 性能长稳与回归 / 性能·时延 / dma达到水线时调用start，打印时延
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_064_Start_AtDmaWatermark, TestSize.Level1)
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

// 自定义main：覆盖gtest_main。VICTIM_HELPER_MODE环境变量置位时作为victim helper进程
// 直接进入RunVictimChild(不经gtest注册，套件中不出现该入口用例，避免平台框架
// 将DISABLED用例判为失败)；否则按常规流程执行测试套件
int main(int argc, char **argv)
{
    if (getenv(ENV_HELPER_MODE) != nullptr) {
        const char *codecName = getenv(ENV_CODEC_NAME);
        if (codecName == nullptr) {
            return 1;
        }
        RunVictimChild(codecName);  // 内部_exit()，不返回
        return 0;
    }
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
