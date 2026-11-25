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

/*
 * Test double of ability_runtime's ability_manager_client.h. It is only picked up by the
 * video_codec_server_coverage_unit_test target, because ./mock/ability is put in front of the system
 * include paths by BUILD.gn, so that ReclaimManager::KillByPid() can be driven without an ability
 * manager service. Only the interfaces used by KillByPid() are declared, plus the test control API.
 */
#ifndef ABILITY_MANAGER_CLIENT_MOCK_H
#define ABILITY_MANAGER_CLIENT_MOCK_H
#define ABILITY_MANAGER_CLIENT_IS_TEST_DOUBLE 1

#include <cstdint>
#include <string>

namespace AAFwk {
enum class Reason {
    UNKNOWN = 0,
    REASON_RESOURCE_CONTROL = 1,
};

class ExitReason {
public:
    ExitReason() = default;
    ExitReason(Reason exitReason, const std::string &msg) : reason(exitReason), exitMsg(msg) {}
    ~ExitReason() = default;

    Reason reason = Reason::UNKNOWN;
    std::string exitMsg;
    bool shouldKillForeground = true;
};

class AbilityManagerClient {
public:
    AbilityManagerClient() = default;
    ~AbilityManagerClient() = default;

    static AbilityManagerClient *GetInstance();
    int32_t KillProcess(const std::string &bundleName, bool clearPageStack, int32_t appIndex);
    int32_t KillProcessWithReason(const int32_t pid, const ExitReason &reason);
};

namespace AbilityManagerClientTest {
constexpr int32_t KILL_PROCESS_OK = 0;
constexpr int32_t KILL_PROCESS_FAILED = -1;

void ResetMock();
void SetKillProcessResult(int32_t result);
void SetKillProcessWithReasonResult(int32_t result);
int32_t GetKillProcessCallCount();
int32_t GetKillProcessWithReasonCallCount();
std::string GetLastBundleName();
int32_t GetLastAppIndex();
int32_t GetLastKilledPid();
} // namespace AbilityManagerClientTest
} // namespace AAFwk
#endif // ABILITY_MANAGER_CLIENT_MOCK_H
