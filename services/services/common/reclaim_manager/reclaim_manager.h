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

#ifndef AVCODEC_RECLAIM_MANAGER_H
#define AVCODEC_RECLAIM_MANAGER_H

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <sys/types.h>
#include <unordered_set>

namespace OHOS {
namespace MediaAVCodec {
class CodecServiceStub;
struct KillCandidate;

struct EvalTicket {
    std::mutex mtx;
    std::condition_variable cv;
    bool done = false;
};

class ReclaimManager {
public:
    static ReclaimManager &GetInstance();

    enum class Trigger {
        NONE,
        CREATE_HW_OVER_LIMIT,
        MEM_INSUFFICIENT,
    };

    enum class Operation {
        RECLAIM_REGISTER,
        INSTANCE_RECLAIM,
        PROCESS_KILL,
    };

    struct EvaluateContext {
        pid_t callerPid = -1;
        uint32_t lackMemorySize = 0;  // DMA 缺口（字节），插件经 Start 的 lackSize 出参给出
    };

    std::shared_ptr<EvalTicket> TryEvaluateAsync(Trigger trigger, const EvaluateContext &ctx,
                                                 int32_t triggerInstanceId = -1);
    void WaitForAsyncEvaluate(const std::shared_ptr<EvalTicket> &ticket, uint32_t timeoutMs);
    uint32_t GetMaxHwDecInstCnt();
    bool KillByPid(const KillCandidate &victim, Trigger trigger, uint32_t &freedMem);
    void ReportReclaimEvent(Trigger trigger, Operation operation, bool result, pid_t pid,
                            int32_t appIndex = -1);

    void ReserveVictim(int32_t instanceId);
    void ClearVictimReservation(int32_t instanceId);
    bool IsVictimReserved(int32_t instanceId);

private:
    ReclaimManager() = default;
    std::mutex evalGateMutex_;
    std::condition_variable evalGateCv_;
    bool evalBusy_ = false;
    std::atomic<int32_t> pendingEvalCnt_{0};
    std::unordered_set<int32_t> victimReservations_;

    bool Evaluate(Trigger trigger, const EvaluateContext &ctx, int32_t triggerInstanceId = -1);
    bool AcquireEvalSlot(int32_t instanceId);
    void ReleaseEvalSlot();
    bool ShouldSkipCreateEvaluate();
    bool ReclaimLoop(pid_t triggerPid, Trigger trigger, const std::function<bool(uint64_t freed)> &shouldStop,
                     bool requireNonZeroDma = false);
};
} // namespace MediaAVCodec
} // namespace OHOS
#endif // AVCODEC_RECLAIM_MANAGER_H
