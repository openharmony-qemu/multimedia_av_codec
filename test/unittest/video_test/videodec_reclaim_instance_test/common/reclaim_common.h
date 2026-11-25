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
#include <atomic>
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
#include <thread>
#include "avcodec_monitor.h"
#include "videodec_reclaim_sample.h"
#endif

namespace OHOS {
namespace MediaAVCodec {
class VideoDecReclaimSample;
constexpr int32_t TRIGGER_MAX_INSTANCES = 64;
constexpr int32_t SW_INSTANCE_COUNT = TRIGGER_MAX_INSTANCES;
constexpr int32_t MAX_CREATE_ATTEMPTS = 64;
constexpr int32_t MEASURE_TIMES = 30;
constexpr int32_t SHORT_SETTLE_MS = 100;

void PrintLatencyStats(const std::string &tag, std::vector<int64_t> samples);
int64_t MeasureCreateOnce(const std::string &codecName);
int64_t MeasureStartOnce(const std::string &codecName);
std::vector<int64_t> CollectLatencySamples(const std::function<int64_t()> &measure, int32_t times);
std::vector<std::shared_ptr<VideoDecReclaimSample>> FillHwDecoders(const std::string &codecName,
                                                                   int32_t maxCount);
void ReleaseInstances(std::vector<std::shared_ptr<VideoDecReclaimSample>> &instances);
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
