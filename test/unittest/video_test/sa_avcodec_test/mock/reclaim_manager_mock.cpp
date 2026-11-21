/*
 * Copyright (c) 2025 Huawei Device Co., Ltd.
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

#include "reclaim_manager.h"

namespace OHOS {
namespace MediaAVCodec {
ReclaimManager &ReclaimManager::GetInstance()
{
    static ReclaimManager instance;
    return instance;
}

std::shared_ptr<EvalTicket> ReclaimManager::TryEvaluateAsync(Trigger trigger, const EvaluateContext &ctx,
                                                             int32_t triggerInstanceId)
{
    (void)trigger;
    (void)ctx;
    (void)triggerInstanceId;
    return nullptr;
}
} // namespace MediaAVCodec
} // namespace OHOS
