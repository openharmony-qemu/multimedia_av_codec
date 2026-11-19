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

#include "mem_mgr_priority_stub.h"
#include <sys/types.h>
#include <atomic>
#include <map>
#include <mutex>
#include <vector>
#include "mem_mgr_client.h"

namespace {
struct ProcessPriorityMockState {
    std::atomic<int32_t> queryResult{0};
    std::atomic<bool> useExplicitPriorities{false};
    std::mutex mutex;
    std::map<pid_t, int32_t> explicitPriorities;
};

ProcessPriorityMockState &GetMockState()
{
    static ProcessPriorityMockState state;
    return state;
}
} // namespace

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
    auto &state = GetMockState();
    int32_t queryResult = state.queryResult.load();
    if (queryResult != 0) {
        // query failure: no priority entry is reported at all
        return queryResult;
    }

    if (state.useExplicitPriorities.load()) {
        std::lock_guard<std::mutex> lock(state.mutex);
        for (pid_t pid : pids) {
            auto iter = state.explicitPriorities.find(pid);
            if (iter == state.explicitPriorities.end()) {
                continue;
            }
            ProcessPriority processInfo;
            processInfo.pid = iter->first;
            processInfo.prio = iter->second;
            result.AddProcessInfo(processInfo);
        }
        return 0;
    }

    constexpr int32_t otherProcessPrio = 500;
    for (size_t i = 0; i < pids.size(); ++i) {
        ProcessPriority processInfo;
        processInfo.pid = pids[i];
        processInfo.prio = (i == 0 ? 0 : otherProcessPrio);
        result.AddProcessInfo(processInfo);
    }
    return 0;
}

namespace MemMgrClientTest {
void ResetMock()
{
    auto &state = GetMockState();
    state.queryResult.store(0);
    state.useExplicitPriorities.store(false);
    std::lock_guard<std::mutex> lock(state.mutex);
    state.explicitPriorities.clear();
}

void SetGetProcessPriorityResult(int32_t result)
{
    GetMockState().queryResult.store(result);
}

void SetProcessPriorities(const std::map<pid_t, int32_t> &priorities)
{
    auto &state = GetMockState();
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        state.explicitPriorities = priorities;
    }
    state.queryResult.store(0);
    state.useExplicitPriorities.store(true);
}
} // namespace MemMgrClientTest
} // namespace Memory
} // namespace OHOS
