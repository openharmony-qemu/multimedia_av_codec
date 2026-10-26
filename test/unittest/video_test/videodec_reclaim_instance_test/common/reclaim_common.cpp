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
#include "reclaim_common.h"

#include <cstdarg>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>
#include <signal.h>
#include <unistd.h>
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

} // namespace MediaAVCodec
} // namespace OHOS
