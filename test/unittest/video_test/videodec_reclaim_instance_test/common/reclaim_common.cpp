/*
 * Copyright (C) 2026 Huawei Device Co., Ltd.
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

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <memory>
#include <signal.h>
#include <thread>
#include <vector>
#include <unistd.h>
#include "codeclist_mock.h"
#include "reclaim_common.h"
#include "videodec_reclaim_sample.h"

namespace OHOS {
namespace MediaAVCodec {

__attribute__((format(printf, 1, 2))) void AppendResult(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    FILE *file = fopen(VICTIM_RESULT, "a");
    if (file != nullptr) { vfprintf(file, fmt, args); fclose(file); }
    va_end(args);
}

void WriteScenarioResult(const ScenarioResult &scenarioResult)
{
    AppendResult("%s reclaimed=%d userData=%llu count=%d thread=%s contextMarker=%d reclaimedInCb=%d"
        " register2=%d configure=%d prepare=%d start=%d stop=%d flush=%d reset=%d setparam=%d"
        " push=%d render=%d free=%d getdesc=%d getin=%d getout=%d release1=%d"
        " started=%d finished=%d hb=%d destroyInCb=%d releaseInCb=%d DONE",
        RESULT_LINE_MARKER, scenarioResult.reclaimed,
        static_cast<unsigned long long>(scenarioResult.userData), scenarioResult.cbCount,
        scenarioResult.threadName.empty() ? "none" : scenarioResult.threadName.c_str(),
        scenarioResult.contextMarker, scenarioResult.reclaimedInCallback, scenarioResult.register2,
        scenarioResult.configure, scenarioResult.prepare, scenarioResult.start, scenarioResult.stop,
        scenarioResult.flush, scenarioResult.reset, scenarioResult.setparam, scenarioResult.push,
        scenarioResult.render, scenarioResult.free, scenarioResult.getdescNull, scenarioResult.getinNull,
        scenarioResult.getoutNull, scenarioResult.release1, scenarioResult.startedBeforeApi,
        scenarioResult.finishedBeforeApi, scenarioResult.hb, scenarioResult.destroyInCallback,
        scenarioResult.releaseInCallback);
}

bool ParseScenarioResult(const std::string &raw, ScenarioResult &scenarioResult)
{
    const char *line = strstr(raw.c_str(), RESULT_LINE_MARKER);
    if (line == nullptr) { return false; }
    char thread[16] = { 0 };
    unsigned long long userData = 0;
    const int32_t count = sscanf(line,
        "RESULT reclaimed=%d userData=%llu count=%d thread=%15s contextMarker=%d reclaimedInCb=%d"
        " register2=%d configure=%d prepare=%d start=%d stop=%d flush=%d reset=%d setparam=%d"
        " push=%d render=%d free=%d getdesc=%d getin=%d getout=%d release1=%d"
        " started=%d finished=%d hb=%d destroyInCb=%d releaseInCb=%d DONE",
        &scenarioResult.reclaimed, &userData, &scenarioResult.cbCount, thread,
        &scenarioResult.contextMarker, &scenarioResult.reclaimedInCallback, &scenarioResult.register2,
        &scenarioResult.configure, &scenarioResult.prepare, &scenarioResult.start, &scenarioResult.stop,
        &scenarioResult.flush, &scenarioResult.reset, &scenarioResult.setparam, &scenarioResult.push,
        &scenarioResult.render, &scenarioResult.free, &scenarioResult.getdescNull,
        &scenarioResult.getinNull, &scenarioResult.getoutNull, &scenarioResult.release1,
        &scenarioResult.startedBeforeApi, &scenarioResult.finishedBeforeApi, &scenarioResult.hb,
        &scenarioResult.destroyInCallback, &scenarioResult.releaseInCallback);
    scenarioResult.userData = userData;
    scenarioResult.threadName = thread;
    return count == 26;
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
    FILE *file = fopen(path, "r");
    if (file == nullptr) { return ""; }
    std::string content;
    char buffer[256] = { 0 };
    while (fgets(buffer, sizeof(buffer), file) != nullptr) { content += buffer; }
    fclose(file);
    return content;
}

ScenarioResult RunReclaimScenario(const std::string &codecName, const std::string &scenario,
    bool secondFlood)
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
    setenv(ENV_HELPER_MODE, "1", 1);
    if (readlink("/proc/self/exe", selfPath, sizeof(selfPath) - 1) <= 0) {
        return abortRun(SCENARIO_ERR_READLINK, AV_ERR_UNKNOWN, "readlink failed");
    }
    std::string cmd = std::string(selfPath) + " > /dev/null 2>&1 &";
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
    // stopOnResult=false用于二次触发(TC-044)：不受result存在影响，无条件创建到上限，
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
    if (secondFlood) {  // TC-044: 已回收实例应被过滤，二次触发不重复投递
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

ScenarioResult RunReclaimBoundaryScenario(const std::string &codecName, uint32_t highWatermark)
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
    setenv(ENV_SCENARIO, SCENARIO_BASIC, 1);
    setenv(ENV_HELPER_MODE, "1", 1);
    if (readlink("/proc/self/exe", selfPath, sizeof(selfPath) - 1) <= 0) {
        return abortRun(SCENARIO_ERR_READLINK, AV_ERR_UNKNOWN, "readlink failed");
    }
    std::string cmd = std::string(selfPath) + " > /dev/null 2>&1 &";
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

    // helper已持有1个已订阅victim(整机数=1)。主进程填充high-2个使整机数=high-1,
    // 再创建1个(边界实例)使整机数+1恰好==上水线
    std::vector<std::shared_ptr<VideoDecReclaimSample>> holders;
    auto createOne = [&codecName, &holders]() {
        auto instance = std::make_shared<VideoDecReclaimSample>();
        if (!instance->CreateByName(codecName)) { return false; }
        holders.push_back(instance);
        return true;
    };
    for (uint32_t i = 0; i + 2 < highWatermark; ++i) {
        if (!createOne()) {
            return abortRun(SCENARIO_ERR_FILL, AV_ERR_UNKNOWN,
                "fill failed at " + std::to_string(holders.size()) + "/" + std::to_string(highWatermark - 2));
        }
    }
    if (!createOne()) {  // 边界创建:整机数+1==high
        return abortRun(SCENARIO_ERR_FILL, AV_ERR_UNKNOWN, "boundary create failed");
    }
    // 边界静置:严格大于才触发,此处不允许回收;窗口同时覆盖异步评估(TryEvaluateAsync)执行时间
    if (WaitFile(VICTIM_RESULT, BOUNDARY_NO_RECLAIM_GRACE_MS)) {
        return abortRun(SCENARIO_ERR_PREMATURE_RECLAIM, AV_ERR_UNKNOWN,
            "reclaimed at count == highWatermark");
    }
    // 对照:再创建1个,整机数high+1>high应触发回收。异步评估按CAS去重(窗口内前序评估已结束),
    // 逐次补创建兜底,确保至少一次评估发生在越线之后
    constexpr int32_t OVERFLOW_ATTEMPTS = 3;
    for (int32_t i = 0; i < OVERFLOW_ATTEMPTS && access(VICTIM_RESULT, F_OK) != 0; ++i) {
        if (!createOne()) { break; }
        if (WaitFile(VICTIM_RESULT, RECLAIM_WAIT_MS)) { break; }
    }
    if (access(VICTIM_RESULT, F_OK) != 0 && !WaitFile(VICTIM_RESULT, RECLAIM_WAIT_MS)) {
        return abortRun(SCENARIO_ERR_NOT_TRIGGERED, AV_ERR_UNKNOWN, "reclaim not triggered over watermark");
    }

    // 等helper完成basic场景校验(结果行尾部DONE)并解析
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

int64_t MeasureCreateOnce(const std::string &codecName)
{
    auto dec = std::make_shared<VideoDecReclaimSample>();
    auto t0 = std::chrono::steady_clock::now();
    bool ok = dec->CreateByName(codecName);
    auto t1 = std::chrono::steady_clock::now();
    (void)dec->Release();
    return ok ? std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count() : -1;
}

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

std::vector<std::shared_ptr<VideoDecReclaimSample>> FillHwDecoders(const std::string &codecName,
                                                                   int32_t maxCount)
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

uint32_t ProbeHwDecoderCap()
{
#ifdef VIDEODEC_CAPI_UNIT_TEST
    uint32_t capCount = 0;
    OH_AVCapability **capList = OH_AVCodec_GetCapabilityList(OH_AVCODEC_TYPE_VIDEO_DECODER, &capCount);
    if (capList == nullptr || capCount == 0) {
        return 0;
    }
    uint32_t hwCap = 0;
    for (uint32_t i = 0; i < capCount; ++i) {
        if (capList[i] == nullptr || !OH_AVCapability_IsHardware(capList[i])) {
            continue;
        }
        int32_t maxInst = OH_AVCapability_GetMaxSupportedInstances(capList[i]);
        if (maxInst > 0) {
            hwCap = std::max(hwCap, static_cast<uint32_t>(maxInst));
        }
    }
    return hwCap;
#else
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
#endif
}

bool IsSecureCodecName(const std::string &name)
{
    const std::string secureSuffix = ".secure";
    return name.size() > secureSuffix.size() &&
        name.compare(name.size() - secureSuffix.size(), secureSuffix.size(), secureSuffix) == 0;
}

std::string VideoDecReclaimTestBase::codecName_;

void VideoDecReclaimTestBase::SetUpTestCase(void)
{
    auto capability = CodecListMockFactory::GetCapabilityByCategory(CodecMimeType::VIDEO_AVC.data(), false,
                                                                    AVCodecCategory::AVCODEC_HARDWARE);
    if (capability != nullptr) { codecName_ = capability->GetName(); }
}

void VideoDecReclaimTestBase::TearDownTestCase(void) {}

void VideoDecReclaimTestBase::SetUp(void)
{
    sample_ = std::make_shared<VideoDecReclaimSample>();
    ASSERT_NE(nullptr, sample_);
}

void VideoDecReclaimTestBase::TearDown(void)
{
    if (sample_ != nullptr) { sample_->Release(); sample_ = nullptr; }
}

std::shared_ptr<VideoDecReclaimSample> VideoDecReclaimTestBase::CreateVictim()
{
    auto victim = std::make_shared<VideoDecReclaimSample>();
    if (victim == nullptr || !victim->CreateByName(codecName_) ||
        victim->SetCallback() != AV_ERR_OK) { return nullptr; }
    return victim;
}

bool VideoDecReclaimTestBase::TriggerReclaim(std::vector<std::shared_ptr<VideoDecReclaimSample>> &victims)
{
    return VideoDecReclaimSample::TriggerReclaimByCreatingInstances(codecName_, victims, TRIGGER_MAX_INSTANCES);
}

} // namespace MediaAVCodec
} // namespace OHOS
