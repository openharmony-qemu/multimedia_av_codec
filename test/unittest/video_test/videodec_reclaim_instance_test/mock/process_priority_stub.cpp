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
#include <unordered_map>
#include <vector>
#include "avcodec_server_manager.h"

namespace OHOS {
namespace MediaAVCodec {
bool AVCodecServerManager::GetProcessPriorities(const std::vector<pid_t> &pids,
                                                std::unordered_map<pid_t, int32_t> &pidToPrioMap)
{
    for (size_t i = 0; i < pids.size(); ++i) {
        pidToPrioMap[pids[i]] = i == 0 ? 0 : 500;
    }
    return true;
}
} // namespace MediaAVCodec
} // namespace OHOS
