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

#ifndef AVCODEC_EXTERNAL_COMM_H
#define AVCODEC_EXTERNAL_COMM_H

#include <cstdint>
#include <string>
#include <sys/types.h>
#include <vector>

namespace OHOS {
namespace MediaAVCodec {
/**
 * @brief Hardware video decoder instance summary reported by the external codec
 * processes. The report is a full snapshot that overwrites the previous one.
 *
 * pids, bundleNames, appIndexes and instanceCounts must have the same length and correspond
 * one by one.
 */
struct ExternalHDecInstances {
    /** Pid of the process that triggers this report. */
    pid_t triggerPid = -1;
    /** Bundle names corresponding to pids. */
    std::vector<std::string> bundleNames;
    /** App indexes corresponding to pids (clone instance the process belongs to). */
    std::vector<int32_t> appIndexes;
    /** Pids of all external processes holding hardware video decoder instances. */
    std::vector<pid_t> pids;
    /** Instance counts corresponding to pids (non-negative). */
    std::vector<uint32_t> instanceCounts;
};

class AVCodecExternalComm {
public:
    /**
     * @brief Reports the hardware video decoder instance summary held by the external
     * codec processes.
     *
     * Called by the external side after an instance is created, destroyed, or fails to be created
     * due to resource issues.
     *
     * Scope: hardware video decoder instances only. Software decoders, encoders and audio are
     * excluded; instance memory information is not transferred.
     *
     * Effect: updates the external instance count on the avcodec side (counted into the system-wide
     * hardware decoder watermark) and triggers one resource reclaim when the instance count exceeds
     * the limit (reclaims down to the lower watermark). Instance reclaim only affects avcodec-side
     * instances, while AMS kill candidates include external pids (same priority threshold and
     * ordering rules as the avcodec side).
     *
     * @param instances Report information; pids, bundleNames, appIndexes and instanceCounts must
     *                  have the same length.
     * @return 0 on success; AVCS_ERR_INVALID_VAL for invalid parameters;
     *         AVCS_ERR_INVALID_OPERATION if the caller uid has no permission;
     *         other codes in avcodec_errors.h.
     * @since 26.1.0
     */
    static int32_t NotifyExternalHDecInstances(const ExternalHDecInstances &instances);

private:
    AVCodecExternalComm() = default;
    ~AVCodecExternalComm() = default;
};
} // namespace MediaAVCodec
} // namespace OHOS
#endif // AVCODEC_EXTERNAL_COMM_H
