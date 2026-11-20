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

#include "iframe_only_strategy.h"
#include "avcodec_log.h"

namespace {
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = {LOG_CORE, LOG_DOMAIN_SFD, "IframeOnlyStrategy"};
}

namespace OHOS {
namespace MediaAVCodec {
namespace SFD {

IframeOnlyStrategy::IframeOnlyStrategy()
{
    AVCODEC_LOGD("IframeOnlyStrategy created");
}

bool IframeOnlyStrategy::MakeRetentionDecision(const FrameRetentionContext& ctx)
{
    (void)ctx;
    // The post-decode path is bypassed in I-frame-only mode; retain defensively.
    return true;
}

RetentionStrategyType IframeOnlyStrategy::GetMode() const
{
    return RetentionStrategyType::IFRAME_ONLY;
}

double IframeOnlyStrategy::GetRatio() const
{
    return 1.0;
}

SfdDecisionReason IframeOnlyStrategy::GetLastDecisionReason() const
{
    return SfdDecisionReason::UNSPECIFIED;
}

bool IframeOnlyStrategy::IsPassthrough() const
{
    return false;
}

bool IframeOnlyStrategy::RequiresNaluAnalysis() const
{
    return true;
}

bool IframeOnlyStrategy::RequiresMvAnalysis() const
{
    return false;
}

bool IframeOnlyStrategy::ShouldReportDfx() const
{
    // DFX event naming for the I-frame-only sub-feature is decided separately.
    return false;
}

} // namespace SFD
} // namespace MediaAVCodec
} // namespace OHOS
