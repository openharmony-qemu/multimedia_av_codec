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

#include "ability_manager_client.h"

#ifndef ABILITY_MANAGER_CLIENT_IS_TEST_DOUBLE
#error "ability_manager_client.h test double is not in effect, check ./mock/ability in BUILD.gn include_dirs"
#endif

#include <atomic>
#include <mutex>
#include <string>

namespace {
struct AbilityManagerClientMockState {
    std::atomic<int32_t> killProcessResult{AAFwk::AbilityManagerClientTest::KILL_PROCESS_OK};
    std::atomic<int32_t> killProcessWithReasonResult{AAFwk::AbilityManagerClientTest::KILL_PROCESS_OK};
    std::atomic<int32_t> killProcessCallCount{0};
    std::atomic<int32_t> killProcessWithReasonCallCount{0};
    std::mutex mutex;
    std::string lastBundleName;
    int32_t lastAppIndex = -1;
    int32_t lastKilledPid = -1;
};

AbilityManagerClientMockState &GetMockState()
{
    static AbilityManagerClientMockState state;
    return state;
}
} // namespace

namespace AAFwk {
AbilityManagerClient *AbilityManagerClient::GetInstance()
{
    static AbilityManagerClient instance;
    return &instance;
}

int32_t AbilityManagerClient::KillProcess(const std::string &bundleName, bool clearPageStack, int32_t appIndex)
{
    (void)clearPageStack;
    auto &state = GetMockState();
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        state.lastBundleName = bundleName;
        state.lastAppIndex = appIndex;
    }
    state.killProcessCallCount.fetch_add(1);
    return state.killProcessResult.load();
}

int32_t AbilityManagerClient::KillProcessWithReason(const int32_t pid, const ExitReason &reason)
{
    (void)reason;
    auto &state = GetMockState();
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        state.lastKilledPid = pid;
    }
    state.killProcessWithReasonCallCount.fetch_add(1);
    return state.killProcessWithReasonResult.load();
}

namespace AbilityManagerClientTest {
void ResetMock()
{
    auto &state = GetMockState();
    state.killProcessResult.store(KILL_PROCESS_OK);
    state.killProcessWithReasonResult.store(KILL_PROCESS_OK);
    state.killProcessCallCount.store(0);
    state.killProcessWithReasonCallCount.store(0);
    std::lock_guard<std::mutex> lock(state.mutex);
    state.lastBundleName.clear();
    state.lastAppIndex = -1;
    state.lastKilledPid = -1;
}

void SetKillProcessResult(int32_t result)
{
    GetMockState().killProcessResult.store(result);
}

void SetKillProcessWithReasonResult(int32_t result)
{
    GetMockState().killProcessWithReasonResult.store(result);
}

int32_t GetKillProcessCallCount()
{
    return GetMockState().killProcessCallCount.load();
}

int32_t GetKillProcessWithReasonCallCount()
{
    return GetMockState().killProcessWithReasonCallCount.load();
}

std::string GetLastBundleName()
{
    auto &state = GetMockState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.lastBundleName;
}

int32_t GetLastAppIndex()
{
    auto &state = GetMockState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.lastAppIndex;
}

int32_t GetLastKilledPid()
{
    auto &state = GetMockState();
    std::lock_guard<std::mutex> lock(state.mutex);
    return state.lastKilledPid;
}
} // namespace AbilityManagerClientTest
} // namespace AAFwk
