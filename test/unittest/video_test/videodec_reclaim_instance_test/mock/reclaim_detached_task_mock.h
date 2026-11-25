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

#ifndef VIDEODEC_RECLAIM_DETACHED_TASK_MOCK_H
#define VIDEODEC_RECLAIM_DETACHED_TASK_MOCK_H

#include <cerrno>
#include <cstdint>

namespace OHOS {
namespace MediaAVCodec {
namespace ReclaimTestMock {
constexpr int32_t DETACHED_TASK_CREATE_FAILED = EAGAIN;

void SetDetachedTaskCreateErrCode(int32_t errCode);
void ResetDetachedTaskMock();
int32_t GetDetachedTaskStartCount();
int32_t GetDetachedTaskDroppedCount();
} // namespace ReclaimTestMock
} // namespace MediaAVCodec
} // namespace OHOS
#endif // VIDEODEC_RECLAIM_DETACHED_TASK_MOCK_H
