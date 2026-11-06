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

#ifndef IFRAME_ONLY_STRATEGY_H
#define IFRAME_ONLY_STRATEGY_H

#include "retention_strategy.h"

namespace OHOS {
namespace MediaAVCodec {
namespace SFD {

// Placeholder strategy for the I-frame-only sub-feature.
// All ratio-driven decisions are disabled; the real decision is made in
// SmartFluencyDecoding::MakePreDecodeDecision via INaluAnalyzer::ShouldDropFrame.
class IframeOnlyStrategy : public IRetentionStrategy {
public:
    IframeOnlyStrategy();
    ~IframeOnlyStrategy() override = default;

    bool MakeRetentionDecision(const FrameRetentionContext& ctx) override;
    RetentionStrategyType GetMode() const override;
    double GetRatio() const override;
    SfdDecisionReason GetLastDecisionReason() const override;
    bool IsPassthrough() const override;
    bool RequiresNaluAnalysis() const override;
    bool RequiresMvAnalysis() const override;
    bool ShouldReportDfx() const override;
};

} // namespace SFD
} // namespace MediaAVCodec
} // namespace OHOS
#endif // IFRAME_ONLY_STRATEGY_H
