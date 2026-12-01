/*
 * Copyright (c) 2024-2026 Huawei Device Co., Ltd.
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

#ifndef DEMUXER_LOG_COMPRESSOR_H
#define DEMUXER_LOG_COMPRESSOR_H

#include <chrono>
#include <cstdint>
#include "common/status.h"
#include "meta/format.h"

namespace OHOS {
namespace Media {
namespace Plugins {
class DemuxerLogCompressor {
public:
    static std::string FormatTagSerialize(Format& format);
    static void StringifyMeta(Meta meta, int32_t trackIndex);
};

namespace DemuxerLog {

constexpr int64_t DEFAULT_RATE_LIMIT_WINDOW_MS = 2000;
constexpr uint32_t DEFAULT_RATE_LIMIT_MAX_COUNT = 10;

inline int64_t CurrentTimeMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct RateLimitState {
    bool windowInitialized = false;
    int64_t windowStartMs = 0;
    uint32_t emittedInWindow = 0;
    uint32_t total = 0;
    uint32_t suppressed = 0;
};

struct RateLimitSummary {
    uint32_t total = 0;
    uint32_t suppressed = 0;
};

inline void IncrementSaturated(uint32_t& value)
{
    if (value != UINT32_MAX) {
        ++value;
    }
}

inline void ResetRateLimit(RateLimitState& state)
{
    state = RateLimitState {};
}

inline bool HasRateLimitQuietPeriodElapsed(int64_t lastEventMs, int64_t nowMs,
    int64_t windowMs = DEFAULT_RATE_LIMIT_WINDOW_MS)
{
    if (lastEventMs < 0 || nowMs < lastEventMs) {
        return true;
    }
    return nowMs - lastEventMs >= windowMs;
}

bool ShouldEmitRateLimited(RateLimitState& state, int64_t nowMs,
    int64_t windowMs = DEFAULT_RATE_LIMIT_WINDOW_MS,
    uint32_t maxCount = DEFAULT_RATE_LIMIT_MAX_COUNT);

inline bool TakeRateLimitSummary(RateLimitState& state, RateLimitSummary& summary)
{
    if (state.total <= 1) {
        ResetRateLimit(state);
        return false;
    }
    summary.total = state.total;
    summary.suppressed = state.suppressed;
    ResetRateLimit(state);
    return true;
}

} // namespace DemuxerLog
} // namespace Plugins
} // namespace Media
} // namespace OHOS
#endif //DEMUXER_LOG_COMPRESSOR_H
