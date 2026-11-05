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
#ifndef VIDEODEC_RECLAIM_COMMON_H
#define VIDEODEC_RECLAIM_COMMON_H

#include <algorithm>
#include <cstdint>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <sys/types.h>
#include <unistd.h>
#include <vector>
#include "avcodec_errors.h"

#if defined(VIDEODEC_CAPI_UNIT_TEST) || defined(VIDEODEC_INNER_UNIT_TEST)
#include <pthread.h>
#include <signal.h>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <thread>
#include "avcodec_monitor.h"
#include "videodec_reclaim_sample.h"
#endif

namespace OHOS {
namespace MediaAVCodec {
class VideoDecReclaimSample;
constexpr int32_t TRIGGER_MAX_INSTANCES = 64;
constexpr double HW_DECODER_HIGH_WATERMARK_RATIO = 0.9;
constexpr int32_t SW_INSTANCE_COUNT = TRIGGER_MAX_INSTANCES;
constexpr int32_t MAX_CREATE_ATTEMPTS = 64;
constexpr int32_t MEASURE_TIMES = 30;
constexpr int32_t VICTIM_RECLAIM_POLL_TIMES = 12000;
constexpr int32_t VICTIM_RECLAIM_POLL_MS = 10;
constexpr int32_t CALLBACK_WAIT_INTERVAL_US = 1000;
constexpr int32_t SECOND_FLOOD_WAIT_TIMES = 100;
constexpr int32_t SECOND_FLOOD_WAIT_MS = 100;
constexpr int32_t SECOND_FLOOD_SETTLE_MS = 500;
constexpr int32_t RECLAIM_SETTLE_MS = 200;
constexpr int32_t SLOWCB_DELAY_MS = 500;
constexpr int32_t THREAD_NAME_LEN = 16;
constexpr int32_t SHORT_SETTLE_MS = 100;
constexpr const char *SCENARIO_BASIC = "basic";
constexpr const char *SCENARIO_SLOWCB = "slowcb";
constexpr const char *SCENARIO_DESTROYCB = "destroycb";
constexpr const char *SCENARIO_TWOFLOOD = "twoflood";
constexpr const char *ENV_HELPER_MODE = "VICTIM_HELPER_MODE";
constexpr const char *HELPER_FAIL_MARKER = "register_failed";
const std::string DISPATCH_THREAD_NAME = "AvcodecReclaim";
constexpr int32_t SCENARIO_FIELD_INVALID = -1;

#ifdef VIDEODEC_CAPI_UNIT_TEST
constexpr const char *VICTIM_READY = "/data/test/media/reclaim_victim_ready";
constexpr const char *VICTIM_RESULT = "/data/test/media/reclaim_victim_result";
constexpr const char *VICTIM_CONTROL = "/data/test/media/reclaim_victim_control";
constexpr const char *ENV_CODEC_NAME = "VICTIM_CODEC_NAME";
constexpr const char *ENV_SCENARIO = "VICTIM_SCENARIO";
#else
constexpr const char *VICTIM_READY = "/data/test/media/reclaim_victim_ready_inner";
constexpr const char *VICTIM_RESULT = "/data/test/media/reclaim_victim_result_inner";
constexpr const char *VICTIM_CONTROL = "/data/test/media/reclaim_victim_control_inner";
constexpr const char *ENV_CODEC_NAME = "VICTIM_CODEC_NAME_INNER";
constexpr const char *ENV_SCENARIO = "VICTIM_SCENARIO_INNER";
#endif

enum ScenarioErrCode {
    SCENARIO_OK = 0,
    SCENARIO_ERR_READLINK = -1,
    SCENARIO_ERR_START_HELPER = -2,
    SCENARIO_ERR_REGISTER = -3,
    SCENARIO_ERR_SETUP_TIMEOUT = -4,
    SCENARIO_ERR_NOT_TRIGGERED = -5,
    SCENARIO_ERR_NO_DONE = -6,
    SCENARIO_ERR_PREMATURE_RECLAIM = -7,
    SCENARIO_ERR_FILL = -8,
    SCENARIO_ERR_PRIORITY = -9,
};

#define ASSERT_SCENARIO_OK(scenario)                                           \
    do {                                                                       \
        if ((scenario).err == SCENARIO_ERR_PRIORITY) {                         \
            GTEST_SKIP() << (scenario).message;                                \
        }                                                                      \
        ASSERT_EQ(SCENARIO_OK, (scenario).err) << (scenario).message;          \
    } while (0)

struct ScenarioResult {
    int32_t err = SCENARIO_OK;
    int32_t bizCode = AV_ERR_OK;
    std::string message;
    int32_t reclaimed = 0;
    uint64_t userData = 0;
    int32_t cbCount = 0;
    std::string threadName;
    int32_t contextMarker = SCENARIO_FIELD_INVALID;
    int32_t reclaimedInCallback = SCENARIO_FIELD_INVALID;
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
    int32_t releaseInCallback = SCENARIO_FIELD_INVALID;
};

__attribute__((format(printf, 1, 2))) void AppendResult(const char *fmt, ...);
void WriteScenarioResult(const ScenarioResult &scenarioResult);
bool ParseScenarioResult(const std::string &raw, ScenarioResult &scenarioResult);
bool WaitFile(const char *path, int32_t timeoutMs);
std::string ReadFile(const char *path);
ScenarioResult RunReclaimScenario(const std::string &codecName, const std::string &scenario,
    bool secondFlood = false);
ScenarioResult RunReclaimBoundaryScenario(const std::string &codecName, uint32_t highWatermark);
ScenarioErrCode StartVictimHelper(const std::string &codecName, const std::string &scenario);
ScenarioErrCode WaitHelperReady(int32_t &bizCode);
ScenarioResult AbortScenarioRun(int32_t err, int32_t bizCode, const std::string &message);
ScenarioResult WaitVictimDone();
void PrintLatencyStats(const std::string &tag, std::vector<int64_t> samples);
int64_t MeasureCreateOnce(const std::string &codecName);
int64_t MeasureStartOnce(const std::string &codecName);
std::vector<int64_t> CollectLatencySamples(const std::function<int64_t()> &measure, int32_t times);
std::vector<std::shared_ptr<VideoDecReclaimSample>> FillHwDecoders(const std::string &codecName,
                                                                   int32_t maxCount);
void ReleaseInstances(std::vector<std::shared_ptr<VideoDecReclaimSample>> &instances);
uint32_t ProbeHwDecoderCap();
bool IsSecureCodecName(const std::string &name);

class VideoDecReclaimTestBase : public testing::Test {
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
} // namespace MediaAVCodec
} // namespace OHOS
#endif // VIDEODEC_RECLAIM_COMMON_H
