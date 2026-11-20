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

#include "reclaim_manager.h"
#include <algorithm>
#include <chrono>
#include <map>
#include "ability_manager_client.h"
#include "avcodec_log.h"
#include "avcodec_server_manager.h"
#include "codec_ability_singleton.h"
#include "codec_service_stub.h"
#include "event_manager.h"
#include "thread_utils.h"

namespace {
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = {LOG_CORE, LOG_DOMAIN_FRAMEWORK, "ReclaimManager"};
constexpr uint32_t EVAL_GATE_WAIT_TIMEOUT_MS = 1000; // 1000ms
constexpr double HW_DEC_HIGH_WATERMARK = 0.9; // 0.9 上水线90%
constexpr double HW_DEC_RECLAIM_TARGET = 0.8; // 0.8 下水线80%
constexpr int32_t MAX_PENDING_EVALS = 4; // 最多同时4个异步评估请求在排队或执行
} // namespace

namespace OHOS {
namespace MediaAVCodec {
namespace {
std::string ReclaimTriggerToString(ReclaimManager::Trigger trigger)
{
    switch (trigger) {
        case ReclaimManager::Trigger::MEM_INSUFFICIENT:
            return "MemInsufficient";
        case ReclaimManager::Trigger::CREATE_HW_OVER_LIMIT:
            return "CreateOverLimit";
        default:
            return "None";
    }
}

std::string ReclaimOperationToString(ReclaimManager::Operation operation)
{
    static const std::map<ReclaimManager::Operation, std::string> operationMap = {
        {ReclaimManager::Operation::RECLAIM_REGISTER, "ReclaimRegister"},
        {ReclaimManager::Operation::INSTANCE_RECLAIM, "InstanceReclaim"},
        {ReclaimManager::Operation::PROCESS_KILL, "ProcessKill"},
    };
    auto it = operationMap.find(operation);
    return it == operationMap.end() ? "Unknown" : it->second;
}
} // namespace

void ReclaimManager::ReportReclaimEvent(Trigger trigger, Operation operation, bool result, pid_t pid,
                                        int32_t appIndex)
{
    Media::Meta meta;
    meta.SetData(EventInfoExtentedKey::RECLAIM_TRIGGER.data(), ReclaimTriggerToString(trigger));
    meta.SetData(EventInfoExtentedKey::RECLAIM_OPERATION.data(), ReclaimOperationToString(operation));
    meta.SetData(EventInfoExtentedKey::RECLAIM_RESULT.data(), result);
    meta.SetData(Media::Tag::AV_CODEC_CALLER_PID, pid);
    if (appIndex >= 0) {
        meta.SetData(EventInfoExtentedKey::APP_INDEX.data(), appIndex);
    }
    EventManager::GetInstance().OnInstanceEvent(StatisticsEventType::RECLAIM_INFO, meta);
}

ReclaimManager &ReclaimManager::GetInstance()
{
    static ReclaimManager instance;
    return instance;
}

uint32_t ReclaimManager::GetMaxHwDecInstCnt()
{
    uint32_t maxInst = 0;
    for (const auto &cap : CodecAbilitySingleton::GetInstance().GetCapabilityArray()) {
        if (cap.codecType != AVCodecType::AVCODEC_TYPE_VIDEO_DECODER || !cap.isVendor) {
            continue;
        }
        maxInst = std::max(maxInst, static_cast<uint32_t>(cap.maxInstance));
    }
    return maxInst;
}

bool ReclaimManager::Evaluate(Trigger trigger, const EvaluateContext &ctx, int32_t triggerInstanceId)
{
    AVCODEC_LOGI("Async evaluate start, trigger:%{public}d", static_cast<int32_t>(trigger));
    if (!AcquireEvalSlot(triggerInstanceId)) {
        return false;
    }
    auto &mgr = AVCodecServerManager::GetInstance();
    bool result = false;
    switch (trigger) {
        case Trigger::CREATE_HW_OVER_LIMIT: {
            if (ShouldSkipCreateEvaluate()) {
                AVCODEC_LOGI("Skip sync evaluate, below create watermark");
                result = false;
                break;
            }
            uint32_t hwCap = GetMaxHwDecInstCnt();
            uint32_t target = static_cast<uint32_t>(hwCap * HW_DEC_RECLAIM_TARGET);
            target = std::max(1u, target);
            result = ReclaimLoop(ctx.callerPid, trigger,
                [&mgr, target](uint64_t) { return mgr.CountTotalHwDec() <= target; });
            break;
        }
        case Trigger::MEM_INSUFFICIENT:
            result = ReclaimLoop(ctx.callerPid, trigger,
                [&ctx](uint64_t freed) { return freed >= ctx.lackMemorySize; }, true);
            break;
        default:
            result = false;
            break;
    }
    ReleaseEvalSlot();
    AVCODEC_LOGI("Async evaluate done");
    return result;
}

bool ReclaimManager::ShouldSkipCreateEvaluate()
{
    uint32_t hwCap = GetMaxHwDecInstCnt();
    if (hwCap == 0) {
        return true;
    }
    uint32_t highWatermark = std::max(1u, static_cast<uint32_t>(hwCap * HW_DEC_HIGH_WATERMARK));
    return AVCodecServerManager::GetInstance().CountTotalHwDec() <= highWatermark;
}

std::shared_ptr<EvalTicket> ReclaimManager::TryEvaluateAsync(Trigger trigger, const EvaluateContext &ctx,
                                                             int32_t triggerInstanceId)
{
    if (trigger == Trigger::CREATE_HW_OVER_LIMIT && ShouldSkipCreateEvaluate()) {
        AVCODEC_LOGI("Skip async evaluate, below create watermark");
        return nullptr;
    }
    if (pendingEvalCnt_.fetch_add(1) >= MAX_PENDING_EVALS) {
        pendingEvalCnt_.fetch_sub(1);
        AVCODEC_LOGW("Reject async evaluate, pending cnt reaches limit:%{public}d", MAX_PENDING_EVALS);
        return nullptr;
    }
    auto ticket = std::make_shared<EvalTicket>();
    auto onFinish = [ticket] {
        {
            std::lock_guard<std::mutex> lock(ticket->mtx);
            ticket->done = true;
        }
        ticket->cv.notify_all();
    };
    int ret = ThreadUtils::StartDetachedTask([this, trigger, ctx, triggerInstanceId, onFinish] {
        (void)Evaluate(trigger, ctx, triggerInstanceId);
        pendingEvalCnt_.fetch_sub(1);
        onFinish();
    });
    if (ret != 0) {
        AVCODEC_LOGE("Create async evaluate thread failed, error: %{public}d", ret);
        pendingEvalCnt_.fetch_sub(1);
        onFinish();
        return nullptr;
    }
    return ticket;
}

void ReclaimManager::WaitForAsyncEvaluate(const std::shared_ptr<EvalTicket> &ticket, uint32_t timeoutMs)
{
    CHECK_AND_RETURN_LOG(ticket != nullptr, "Eval ticket is nullptr");
    std::unique_lock<std::mutex> lock(ticket->mtx);
    ticket->cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&ticket] { return ticket->done; });
}

void ReclaimManager::ReserveVictim(int32_t instanceId)
{
    if (instanceId == -1) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(evalGateMutex_);
        victimReservations_.insert(instanceId);
    }
    evalGateCv_.notify_all();
}

void ReclaimManager::ClearVictimReservation(int32_t instanceId)
{
    if (instanceId == -1) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(evalGateMutex_);
        victimReservations_.erase(instanceId);
    }
    evalGateCv_.notify_all();
}

bool ReclaimManager::IsVictimReserved(int32_t instanceId)
{
    if (instanceId == -1) {
        return false;
    }
    std::lock_guard<std::mutex> lock(evalGateMutex_);
    return victimReservations_.find(instanceId) != victimReservations_.end();
}

bool ReclaimManager::AcquireEvalSlot(int32_t instanceId)
{
    std::unique_lock<std::mutex> lock(evalGateMutex_);
    bool acquired = evalGateCv_.wait_for(lock, std::chrono::milliseconds(EVAL_GATE_WAIT_TIMEOUT_MS),
        [this, instanceId] {
            return !evalBusy_ || victimReservations_.find(instanceId) != victimReservations_.end();
        });
    if (!acquired) {
        return false;
    }
    if (instanceId != -1 && victimReservations_.find(instanceId) != victimReservations_.end()) {
        return false;
    }
    evalBusy_ = true;
    return true;
}

void ReclaimManager::ReleaseEvalSlot()
{
    {
        std::lock_guard<std::mutex> lock(evalGateMutex_);
        evalBusy_ = false;
    }
    evalGateCv_.notify_all();
}

bool ReclaimManager::ReclaimLoop(pid_t triggerPid, Trigger trigger,
                                 const std::function<bool(uint64_t freed)> &shouldStop, bool requireNonZeroDma)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    uint64_t freed = 0;
    bool reclaimed = false;
    for (const auto &cand : mgr.SortReclaimCandidates(triggerPid, requireNonZeroDma)) {
        if (shouldStop(freed)) {
            break;
        }
        ReserveVictim(cand.instanceId);
        auto *stub = static_cast<CodecServiceStub *>(cand.stub.GetRefPtr());
        bool reclaimedThis = stub->ReclaimInstance();
        ClearVictimReservation(cand.instanceId);
        ReportReclaimEvent(trigger, Operation::INSTANCE_RECLAIM, reclaimedThis, cand.pid);
        AVCODEC_LOGI("Reclaim candidate done, instanceId:%{public}d, pid:%{public}d, prio:%{public}d, "
            "dmaUsage:%{public}u", cand.instanceId, cand.pid, cand.priority, cand.dmaUsage);
        if (reclaimedThis) {
            freed += cand.dmaUsage;
            reclaimed = true;
        }
    }
    if (shouldStop(freed)) {
        return reclaimed;
    }
    for (const auto &victim : mgr.SortKillCandidates(triggerPid, requireNonZeroDma)) {
        if (shouldStop(freed)) {
            break;
        }
        uint32_t dmaUsage = 0;
        if (!KillByPid(victim, trigger, dmaUsage)) {
            continue;
        }
        freed += dmaUsage;
        reclaimed = true;
    }
    return reclaimed;
}

bool ReclaimManager::KillByPid(const KillCandidate &victim, Trigger trigger, uint32_t &freedMem)
{
    if (victim.isExternal) {
        int32_t ret = AAFwk::AbilityManagerClient::GetInstance()->KillProcess(victim.bundleName, false,
                                                                              victim.appIndex);
        if (ret != 0) {
            ReportReclaimEvent(trigger, Operation::PROCESS_KILL, false, victim.pid, victim.appIndex);
            AVCODEC_LOGW("external kill failed, bundleName:%{public}s, appIndex:%{public}d, pid:%{public}d, "
                "prio:%{public}d, ret:%{public}d", victim.bundleName.c_str(), victim.appIndex, victim.pid,
                victim.priority, ret);
            return false;
        }
        ReportReclaimEvent(trigger, Operation::PROCESS_KILL, true, victim.pid, victim.appIndex);
        AVCODEC_LOGI("external kill success, bundleName:%{public}s, appIndex:%{public}d, pid:%{public}d, "
            "prio:%{public}d, dmaUsage:%{public}u", victim.bundleName.c_str(), victim.appIndex, victim.pid,
            victim.priority, victim.dmaUsage);
        AVCodecServerManager::GetInstance().RemoveExternalHwDecoderInstances(victim.bundleName, victim.appIndex);
        freedMem = victim.dmaUsage;
        return true;
    }
    AAFwk::ExitReason reason(AAFwk::Reason::REASON_RESOURCE_CONTROL, "HARDWARE_DECODING_RESOURCES_LIMIT");
    reason.shouldKillForeground = false;
    int32_t ret = AAFwk::AbilityManagerClient::GetInstance()->KillProcessWithReason(victim.pid, reason);
    if (ret != 0) {
        ReportReclaimEvent(trigger, Operation::PROCESS_KILL, false, victim.pid);
        AVCODEC_LOGW("pid kill failed, pid:%{public}d, prio:%{public}d, ret:%{public}d, try next victim",
            victim.pid, victim.priority, ret);
        return false;
    }
    ReportReclaimEvent(trigger, Operation::PROCESS_KILL, true, victim.pid);
    AVCODEC_LOGI("pid kill success, pid:%{public}d, prio:%{public}d, freed dmaUsage:%{public}u",
        victim.pid, victim.priority, victim.dmaUsage);
    AVCodecServerManager::GetInstance().DestroyStubObjectForPid(victim.pid);
    freedMem = victim.dmaUsage;
    return true;
}
} // namespace MediaAVCodec
} // namespace OHOS
