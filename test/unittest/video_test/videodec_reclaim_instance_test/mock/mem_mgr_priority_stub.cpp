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
__attribute__((weak)) MemMgrClient &MemMgrClient::GetInstance()
{
    static MemMgrClient instance;
    return instance;
}

__attribute__((weak)) MemMgrClient::MemMgrClient() = default;
__attribute__((weak)) MemMgrClient::~MemMgrClient() = default;

__attribute__((weak)) int32_t MemMgrClient::GetProcessPriority(const std::vector<pid_t> &pids,
                                                               ProcessPriorityList &result)
{
    for (size_t i = 0; i < pids.size(); ++i) {
        result.Add(pids[i], i == 0 ? 0 : 500);
    }
    return 0;
}

} // namespace Memory
} // namespace OHOS
