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
MemMgrClient &MemMgrClient::GetInstance()
{
    alignas(MemMgrClient) static char storage[sizeof(MemMgrClient)] = { 0 };
    return *reinterpret_cast<MemMgrClient *>(storage);
}

MemMgrClient::MemMgrClient() = default;
MemMgrClient::~MemMgrClient() = default;

int32_t MemMgrClient::NotifyProcessStatus(pid_t pid, int32_t status, int32_t start, int32_t saId)
{
    (void)pid;
    (void)status;
    (void)start;
    (void)saId;
    return 0;
}

int32_t MemMgrClient::SetCritical(pid_t pid, bool flag, int32_t saId)
{
    (void)pid;
    (void)flag;
    (void)saId;
    return 0;
}

int32_t MemMgrClient::GetProcessPriority(const std::vector<pid_t> &pids, ProcessPriorityList &result)
{
    constexpr int32_t otherProcessPrio = 500;
    for (size_t i = 0; i < pids.size(); ++i) {
        ProcessPriority processInfo;
        processInfo.pid = pids[i];
        int32_t prio = (i == 0 ? 0 : otherProcessPrio);
        processInfo.prio = prio;
        result.AddProcessInfo(processInfo);
    }
    return 0;
}
} // namespace Memory
} // namespace OHOS
