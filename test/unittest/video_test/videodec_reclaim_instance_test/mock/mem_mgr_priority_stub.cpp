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

#include <sys/types.h>
#include <vector>
#include "mem_mgr_client.h"

namespace OHOS {
namespace Memory {
// Never construct a real MemMgrClient here: it is an IPC stub
// (IRemoteStub<IStandardMemMgrClient>) whose construction requires binder IPC
// infrastructure and aborts in the unit test sandbox (see crash in
// ReclaimManager_TruncateWatermarkTrigger_027). The weak stub functions below
// never dereference `this`, so returning a reference to raw static storage is
// enough and keeps the unit test free of IPC dependencies.
__attribute__((weak)) MemMgrClient &MemMgrClient::GetInstance()
{
    alignas(MemMgrClient) static char storage[sizeof(MemMgrClient)] = { 0 };
    return *reinterpret_cast<MemMgrClient *>(storage);
}

__attribute__((weak)) MemMgrClient::MemMgrClient() = default;
__attribute__((weak)) MemMgrClient::~MemMgrClient() = default;

__attribute__((weak)) int32_t MemMgrClient::NotifyProcessStatus(pid_t pid, int32_t status, int32_t start, int32_t saId)
{
    (void)pid;
    (void)status;
    (void)start;
    (void)saId;
    return 0;
}

__attribute__((weak)) int32_t MemMgrClient::SetCritical(pid_t pid, bool flag, int32_t saId)
{
    (void)pid;
    (void)flag;
    (void)saId;
    return 0;
}

__attribute__((weak)) int32_t MemMgrClient::GetProcessPriority(const std::vector<pid_t> &pids,
                                                               ProcessPrioritiesList &result)
{
    for (size_t i = 0; i < pids.size(); ++i) {
        result.AddProcessInfo(pids[i], i == 0 ? 0 : 500);
    }
    return 0;
}

} // namespace Memory
} // namespace OHOS
