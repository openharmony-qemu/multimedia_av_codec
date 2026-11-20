/*
 * Copyright (C) 2023 Huawei Device Co., Ltd.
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

#include "avcodec_server_manager.h"
#include <algorithm>
#include <codecvt>
#include <dlfcn.h>
#include <locale>
#include <map>
#include <set>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include "avcodec_dump_utils.h"
#include "avcodec_errors.h"
#include "avcodec_log.h"
#include "avcodec_trace.h"
#include "event_manager.h"
#include "system_ability_definition.h"
#ifdef SUPPORT_PRIORITY
#include "mem_mgr_client.h"
#endif
#ifdef SUPPORT_CODEC
#include "codec_service_stub.h"
#endif
#ifdef SUPPORT_CODECLIST
#include "codeclist_service_stub.h"
#endif

namespace {
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = {LOG_CORE, LOG_DOMAIN_FRAMEWORK, "AVCodecServerManager"};
} // namespace

namespace OHOS {
namespace MediaAVCodec {
AVCodecServerManager& AVCodecServerManager::GetInstance()
{
    static AVCodecServerManager instance;
    return instance;
}

AVCodecServerManager::AVCodecServerManager()
{
    pid_ = getpid();
    Init();
    AVCODEC_LOGD("Instances create");
}

AVCodecServerManager::~AVCodecServerManager()
{
    AVCODEC_LOGD("Instances destroy");
}

void AVCodecServerManager::Init()
{
    void *handle = dlopen(LIB_PATH, RTLD_NOW);
    CHECK_AND_RETURN_LOG(handle != nullptr, "Load so failed:%{public}s", LIB_PATH);
    libMemMgrClientHandle_ = std::shared_ptr<void>(handle, dlclose);
    notifyProcessStatusFunc_ = reinterpret_cast<NotifyProcessStatusFunc>(dlsym(handle, NOTIFY_STATUS_FUNC_NAME));
    CHECK_AND_RETURN_LOG(notifyProcessStatusFunc_ != nullptr, "Load notifyProcessStatusFunc failed:%{public}s",
                         NOTIFY_STATUS_FUNC_NAME);
    setCriticalFunc_ = reinterpret_cast<SetCriticalFunc>(dlsym(handle, SET_CRITICAL_FUNC_NAME));
    CHECK_AND_RETURN_LOG(setCriticalFunc_ != nullptr, "Load setCriticalFunc failed:%{public}s",
                         SET_CRITICAL_FUNC_NAME);
    return;
}

int32_t AVCodecServerManager::CreateStubObject(StubType type, sptr<IRemoteObject> &object)
{
    int32_t ret = AVCS_ERR_UNSUPPORT;
    std::unique_lock<std::shared_mutex> lock(mutex_);
    switch (type) {
#ifdef SUPPORT_CODECLIST
        case CODECLIST: {
            ret = CreateCodecListStubObject(object);
            break;
        }
#endif
#ifdef SUPPORT_CODEC
        case CODEC: {
            ret = CreateCodecStubObject(object);
            break;
        }
#endif
        default: {
            AVCODEC_LOGE("default case, av_codec server manager failed");
            break;
        }
    }
    lock.unlock();
    if (type == CODEC && ret == AVCS_ERR_OK) {
        SetCritical(true);
    }
    return ret;
}

#ifdef SUPPORT_CODECLIST
int32_t AVCodecServerManager::CreateCodecListStubObject(sptr<IRemoteObject> &object)
{
    sptr<CodecListServiceStub> stub = CodecListServiceStub::Create();
    CHECK_AND_RETURN_RET_LOG(stub != nullptr, AVCS_ERR_CREATE_CODECLIST_STUB_FAILED,
        "Failed to create AVCodecListServiceStub");
    object = stub->AsObject();
    CHECK_AND_RETURN_RET_LOG(object != nullptr, AVCS_ERR_CREATE_CODECLIST_STUB_FAILED,
        "Failed to create AVCodecListServiceStub");

    pid_t pid = IPCSkeleton::GetCallingPid();
    codecListStubMap_[object] = pid;
    AVCODEC_LOGD("The number of codeclist services(%{public}zu)", codecListStubMap_.size());
    return AVCS_ERR_OK;
}
#endif
#ifdef SUPPORT_CODEC
int32_t AVCodecServerManager::CreateCodecStubObject(sptr<IRemoteObject> &object)
{
    static std::atomic<int32_t> instanceId = 0;
    sptr<CodecServiceStub> stub = CodecServiceStub::Create(instanceId);
    CHECK_AND_RETURN_RET_LOG(stub != nullptr, AVCS_ERR_CREATE_AVCODEC_STUB_FAILED, "Failed to create CodecServiceStub");

    object = stub->AsObject();
    CHECK_AND_RETURN_RET_LOG(object != nullptr, AVCS_ERR_CREATE_AVCODEC_STUB_FAILED,
        "Failed to create CodecServiceStub");

    pid_t pid = IPCSkeleton::GetCallingPid();
    InstanceInfo instanceInfo = {
        .instanceId = instanceId,
        .caller = { .pid = pid },
        .codecCreateTime = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()),
    };
    instanceId++;
    if (instanceId == INT32_MAX) {
        instanceId = 0;
    }
    codecStubMap_.emplace(pid, std::make_pair(object, instanceInfo));

    AVCODEC_LOGD("The number of codec services(%{public}zu)", codecStubMap_.size());
    return AVCS_ERR_OK;
}
#endif

void AVCodecServerManager::DestroyStubObject(StubType type, sptr<IRemoteObject> object)
{
    std::unique_lock<std::shared_mutex> lock(mutex_);
    pid_t pid = IPCSkeleton::GetCallingPid();
    bool needReportHDecRelease = false;
    switch (type) {
        case CODEC: {
            auto it = find_if(codecStubMap_.begin(), codecStubMap_.end(),
                [object](std::pair<pid_t, std::pair<sptr<IRemoteObject>, InstanceInfo>> objectPair) -> bool {
                    return objectPair.second.first == object;
                });
            CHECK_AND_BREAK_LOG(
                it != codecStubMap_.end(), "find codec object failed, pid(%{public}d)", pid);

            if (it->second.second.videoCodecType == VideoCodecType::DECODER_HARDWARE) {
                needReportHDecRelease = true;
            }

            auto preSize = codecStubMap_.size();
            AVCODEC_LOGI("Erase from pid:%{public}d, left:%{public}zu",
                         it->second.second.caller.pid, preSize - 1);
            codecStubMap_.erase(it);
            break;
        }
        case CODECLIST: {
            auto it = find_if(codecListStubMap_.begin(), codecListStubMap_.end(),
                [object](std::pair<sptr<IRemoteObject>, pid_t> objectPair) -> bool {
                    return objectPair.first == object;
                });
            CHECK_AND_BREAK_LOG(
                it != codecListStubMap_.end(), "find codeclist object failed, pid(%{public}d)", pid);

            auto preSize = codecListStubMap_.size();
            AVCODEC_LOGI("codeclist stub services(%{public}zu->%{public}zu) pid(%{public}d)", preSize,
                         preSize - 1, pid);
            codecListStubMap_.erase(it);
            break;
        }
        default: {
            AVCODEC_LOGE("default case, av_codec server manager failed, pid(%{public}d)", pid);
            break;
        }
    }
    bool needSetCritical = codecStubMap_.size() == 0;
    lock.unlock();
    if (needSetCritical) {
        SetCritical(false);
    }
    if (needReportHDecRelease) {
        EventManager::GetInstance().OnInstanceEvent(
            StatisticsEventType::APP_BEHAVIORS_RELEASE_HDEC_INFO);
    }
}

void AVCodecServerManager::EraseObject(std::map<sptr<IRemoteObject>, pid_t> &stubMap, pid_t pid)
{
    for (auto it = stubMap.begin(); it != stubMap.end();) {
        if (it->second == pid) {
            executor_.Commit(it->first);
            it = stubMap.erase(it);
        } else {
            it++;
        }
    }
}

bool AVCodecServerManager::EraseCodecObjectByPid(pid_t pid)
{
    bool needReportHDecRelease = false;
    for (auto it = codecStubMap_.begin(); it != codecStubMap_.end();) {
        if (it->first == pid) {
            if (it->second.second.videoCodecType == VideoCodecType::DECODER_HARDWARE) {
                needReportHDecRelease = true;
            }
            executor_.Commit(it->second.first);
            it = codecStubMap_.erase(it);
        } else {
            it++;
        }
    }
    return needReportHDecRelease;
}

void AVCodecServerManager::DestroyStubObjectForPid(pid_t pid)
{
    std::unique_lock<std::shared_mutex> lock(mutex_);
    auto preSize = codecStubMap_.size();
    bool needReportHDecRelease = EraseCodecObjectByPid(pid);
    AVCODEC_LOGI("codec stub services(%{public}zu->%{public}zu),pid(%{public}d)", preSize,
                 codecStubMap_.size(), pid);

    preSize = codecListStubMap_.size();
    EraseObject(codecListStubMap_, pid);
    AVCODEC_LOGI("codeclist stub services(%{public}zu->%{public}zu),pid(%{public}d)", preSize,
                 codecListStubMap_.size(), pid);
    executor_.Clear();
    bool needSetCritical = false;
    if (codecStubMap_.size() == 0) {
        needSetCritical = true;
    } else {
        PrintCodecCallersInfo();
    }
    lock.unlock();
    if (needSetCritical) {
        SetCritical(false);
    }
    if (needReportHDecRelease) {
        EventManager::GetInstance().OnInstanceEvent(
            StatisticsEventType::APP_BEHAVIORS_RELEASE_HDEC_INFO);
    }
}

int32_t AVCodecServerManager::SetReclaimSubscribed(int32_t instanceId, bool isSubscribed)
{
    std::lock_guard<std::shared_mutex> lock(mutex_);
    for (auto &item : codecStubMap_) {
        if (item.second.second.instanceId != instanceId) {
            continue;
        }
        item.second.second.isReclaimSubscribed = isSubscribed;
        AVCODEC_LOGI("Reclaim subscribed:%{public}d, instance %{public}d, caller pid %{public}d",
                     static_cast<int32_t>(isSubscribed), instanceId, item.second.second.caller.pid);
        return AVCS_ERR_OK;
    }
    AVCODEC_LOGW("Reclaim subscribe instance not found, id %{public}d", instanceId);
    return AVCS_ERR_INVALID_OPERATION;
}

void AVCodecServerManager::UpdateInstanceDmaUsage(int32_t instanceId, uint32_t dmaUsage)
{
    std::lock_guard<std::shared_mutex> lock(mutex_);
    for (auto &item : codecStubMap_) {
        if (item.second.second.instanceId != instanceId) {
            continue;
        }
        if (item.second.second.dmaUsage == dmaUsage) {
            return;
        }
        item.second.second.dmaUsage = dmaUsage;
        AVCODEC_LOGD("Dma usage of instance %{public}d updated to %{public}u", instanceId, dmaUsage);
        return;
    }
}

uint32_t AVCodecServerManager::CountTotalHwDec()
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    uint32_t cnt = 0;
    for (auto &item : codecStubMap_) {
        if (item.second.second.videoCodecType == VideoCodecType::DECODER_HARDWARE) {
            ++cnt;
        }
    }
    for (auto &item : externalHwDecoderInstances_) {
        cnt += item.second.count;
    }
    return cnt;
}

void AVCodecServerManager::UpdateExternalHwDecoderInstances(const ExternalHDecInstances &instances)
{
    std::lock_guard<std::shared_mutex> lock(mutex_);
    externalHwDecoderInstances_.clear();
    for (size_t i = 0; i < instances.pids.size(); ++i) {
        externalHwDecoderInstances_[instances.pids[i]] = {
            instances.bundleNames[i], instances.appIndexes[i], instances.instanceCounts[i] };
    }
    AVCODEC_LOGI("External hw decoder instances updated, pidCount:%{public}zu, bundleNames:%{public}zu",
        instances.pids.size(), instances.bundleNames.size());
}

void AVCodecServerManager::RemoveExternalHwDecoderInstances(const std::string &bundleName, int32_t appIndex)
{
    std::lock_guard<std::shared_mutex> lock(mutex_);
    for (auto iter = externalHwDecoderInstances_.begin(); iter != externalHwDecoderInstances_.end();) {
        if (iter->second.bundleName == bundleName && iter->second.appIndex == appIndex) {
            iter = externalHwDecoderInstances_.erase(iter);
        } else {
            ++iter;
        }
    }
}

bool AVCodecServerManager::GetProcessPriorities(const std::vector<pid_t> &pids,
    std::unordered_map<pid_t, int32_t> &pidToPrioMap)
{
#ifdef SUPPORT_PRIORITY
    Memory::ProcessPriorityList result;
    int32_t ret = Memory::MemMgrClient::GetInstance().GetProcessPriority(pids, result);
    if (ret == 0) {
        const auto &list = result.GetList();
        for (const auto& item : list) {
            pidToPrioMap[item.pid] = item.prio;
        }
        return true;
    }
#endif
    return false;
}

std::vector<ReclaimCandidate> AVCodecServerManager::CollectReclaimCandidates(pid_t triggerPid,
                                                                             bool requireNonZeroDma)
{
    std::vector<ReclaimCandidate> cand;
    std::shared_lock<std::shared_mutex> lock(mutex_);
    for (auto &item : codecStubMap_) {
        auto &info = item.second.second;
        if (!info.isReclaimSubscribed) {
            continue;
        }
        if (info.caller.pid == triggerPid) {
            continue;
        }
        if (info.videoCodecType != VideoCodecType::DECODER_HARDWARE) {
            continue;
        }
        if (requireNonZeroDma && info.dmaUsage == 0) {
            continue;
        }
        cand.push_back({item.second.first, info.instanceId, info.dmaUsage, info.caller.pid});
    }
    return cand;
}

std::vector<ReclaimCandidate> AVCodecServerManager::SortReclaimCandidates(pid_t triggerPid,
                                                                          bool requireNonZeroDma)
{
    auto cand = CollectReclaimCandidates(triggerPid, requireNonZeroDma);
    if (cand.empty()) {
        return {};
    }
    std::vector<pid_t> pids;
    std::unordered_set<pid_t> seenPids;
    pids.push_back(triggerPid);
    seenPids.insert(triggerPid);
    for (const auto &c : cand) {
        if (seenPids.insert(c.pid).second) {
            pids.push_back(c.pid);
        }
    }
    std::unordered_map<pid_t, int32_t> prioMap;
    if (!GetProcessPriorities(pids, prioMap)) {
        AVCODEC_LOGW("Get process priority failed, reclaim suspended, candSize:%{public}zu", cand.size());
        return {};
    }
    auto triggerIter = prioMap.find(triggerPid);
    if (triggerIter == prioMap.end()) {
        return {};
    }
    int32_t triggerPrio = triggerIter->second;
    cand.erase(std::remove_if(cand.begin(), cand.end(),
        [&prioMap, triggerPrio](const ReclaimCandidate &c) {
            auto iter = prioMap.find(c.pid);
            return iter == prioMap.end() || iter->second <= triggerPrio;
        }),
        cand.end());
    for (auto &c : cand) {
        c.priority = prioMap.at(c.pid);
    }
    std::stable_sort(cand.begin(), cand.end(), [](const ReclaimCandidate &a, const ReclaimCandidate &b) {
        if (a.priority != b.priority) {
            return a.priority > b.priority;
        }
        return a.dmaUsage > b.dmaUsage;
    });
    AVCODEC_LOGI("Reclaim candidates sorted, triggerPid:%{public}d, triggerPrio:%{public}d, candSize:%{public}zu",
        triggerPid, triggerPrio, cand.size());
    return cand;
}

std::vector<KillCandidate> AVCodecServerManager::CollectKillOwners()
{
    std::map<pid_t, KillCandidate> owners; // pid--> dmaUsage为pid下所有实例累积
    std::shared_lock<std::shared_mutex> lock(mutex_);
    for (auto &item : codecStubMap_) {
        auto &info = item.second.second;
        if (info.videoCodecType != VideoCodecType::DECODER_HARDWARE) {
            continue;
        }
        pid_t pid = info.caller.pid;
        auto iter = owners.find(pid);
        if (iter == owners.end()) {
            owners[pid] = KillCandidate{ pid, info.dmaUsage, 0, false, {} };
        } else {
            iter->second.dmaUsage += info.dmaUsage;
        }
    }
    for (auto &item : externalHwDecoderInstances_) { // dmaUsage为0
        pid_t pid = item.first;
        if (owners.find(pid) != owners.end()) {
            continue;
        }
        owners[pid] = KillCandidate{ pid, 0, 0, true, item.second.bundleName, item.second.appIndex };
    }
    std::vector<KillCandidate> result;
    result.reserve(owners.size());
    for (auto &item : owners) {
        result.push_back(item.second);
    }
    return result;
}

std::vector<KillCandidate> AVCodecServerManager::SortKillCandidates(pid_t triggerPid, bool requireNonZeroDma)
{
    auto owners = CollectKillOwners();
    if (owners.empty()) {
        return {};
    }
    std::vector<pid_t> pids;
    pids.reserve(owners.size() + 1);
    for (const auto &owner : owners) {
        pids.push_back(owner.pid);
    }
    if (std::find(pids.begin(), pids.end(), triggerPid) == pids.end()) {
        pids.push_back(triggerPid);
    }
    std::unordered_map<pid_t, int32_t> prioMap;
    if (!GetProcessPriorities(pids, prioMap)) {
        AVCODEC_LOGW("Get process priority failed, kill suspended (below-threshold unknown), candSize:%{public}zu",
                     owners.size());
        return {};
    }
    auto triggerIter = prioMap.find(triggerPid);
    if (triggerIter == prioMap.end()) {
        return {};
    }
    int32_t triggerPrio = triggerIter->second;
    std::vector<KillCandidate> cands;
    cands.reserve(owners.size());
    AppendLocalKillCandidates(owners, prioMap, triggerPrio, requireNonZeroDma, cands);
    AppendExternalKillCandidates(triggerPid, triggerPrio, owners, prioMap, requireNonZeroDma, cands);
    std::stable_sort(cands.begin(), cands.end(), [](const KillCandidate &a, const KillCandidate &b) {
        if (a.priority != b.priority) {
            return a.priority > b.priority;
        }
        return a.dmaUsage > b.dmaUsage;
    });
    AVCODEC_LOGI("Kill candidates sorted, triggerPid:%{public}d, triggerPrio:%{public}d, candSize:%{public}zu",
        triggerPid, triggerPrio, cands.size());
    return cands;
}

void AVCodecServerManager::AppendLocalKillCandidates(const std::vector<KillCandidate> &owners,
                                                     const std::unordered_map<pid_t, int32_t> &prioMap,
                                                     int32_t triggerPrio, bool requireNonZeroDma,
                                                     std::vector<KillCandidate> &cands)
{
    for (const auto &owner : owners) {
        if (owner.isExternal) {
            continue;
        }
        auto iter = prioMap.find(owner.pid);
        if (iter == prioMap.end() || iter->second <= triggerPrio || iter->second < KILL_PRIORITY_THRESHOLD) {
            continue;
        }
        if (requireNonZeroDma && owner.dmaUsage == 0) {
            continue;
        }
        KillCandidate cand = owner;
        cand.priority = iter->second;
        cands.push_back(std::move(cand));
    }
}

void AVCodecServerManager::AppendExternalKillCandidates(pid_t triggerPid, int32_t triggerPrio,
                                                        const std::vector<KillCandidate> &owners,
                                                        const std::unordered_map<pid_t, int32_t> &prioMap,
                                                        bool requireNonZeroDma,
                                                        std::vector<KillCandidate> &cands)
{
    using CloneKey = std::pair<std::string, int32_t>;
    std::map<CloneKey, KillCandidate> byClone; // clone --> of highest-adj pid
    std::set<CloneKey> triggerClones;
    for (const auto &owner : owners) {
        if (!owner.isExternal) {
            continue;
        }
        CloneKey key(owner.bundleName, owner.appIndex);
        if (owner.pid == triggerPid) {
            triggerClones.insert(key);
            continue;
        }
        auto prioIter = prioMap.find(owner.pid);
        if (prioIter == prioMap.end()) {
            continue;
        }
        auto iter = byClone.find(key);
        if (iter == byClone.end()) {
            byClone.emplace(key, KillCandidate{ owner.pid, 0, prioIter->second, true, owner.bundleName,
                                                owner.appIndex });
        } else if (prioIter->second < iter->second.priority) {
            iter->second.pid = owner.pid;
            iter->second.priority = prioIter->second;
        }
    }
    for (const auto &item : byClone) {
        if (triggerClones.count(item.first) > 0) {
            continue;
        }
        if (item.second.priority <= triggerPrio || item.second.priority < KILL_PRIORITY_THRESHOLD) {
            continue;
        }
        if (requireNonZeroDma) {
            continue;
        }
        cands.push_back(item.second);
    }
}

void AVCodecServerManager::PrintCodecCallersInfo()
{
    typedef struct CodecCallerInfo {
        InstanceInfo info;
        int32_t count = 0;
    } CodecCallerInfo;
    auto processCodecType = [](auto &infoMap, const char *typeStr) {
        for (auto &[pid, data] : infoMap) {
            const InstanceInfo &info = data.info;
            const bool isForwardCaller = (info.forwardCaller.pid != INVALID_PID);
            const CallerInfo &caller = isForwardCaller ? info.forwardCaller : info.caller;
            if (isForwardCaller) {
                AVCODEC_LOGI("[%{public}s->%{public}s][pid %{public}d] holding %{public}d %{public}s",
                             caller.processName.c_str(), info.caller.processName.c_str(), caller.pid, data.count,
                             typeStr);
            } else {
                AVCODEC_LOGI("[%{public}s][pid %{public}d] holding %{public}d %{public}s", caller.processName.c_str(),
                             caller.pid, data.count, typeStr);
            }
        }
    };
    std::map<pid_t, CodecCallerInfo> vencCallerInfo;
    std::map<pid_t, CodecCallerInfo> vdecCallerInfo;
    for (auto &[_, instance] : codecStubMap_) {
        const InstanceInfo &info = instance.second;
        const pid_t actualPid = (info.forwardCaller.pid != INVALID_PID) ? info.forwardCaller.pid : info.caller.pid;
        auto *targetMap = (info.codecType == AVCODEC_TYPE_VIDEO_ENCODER)   ? &vencCallerInfo
                          : (info.codecType == AVCODEC_TYPE_VIDEO_DECODER) ? &vdecCallerInfo
                                                                           : nullptr;
        if (targetMap == nullptr) {
            continue;
        }
        CodecCallerInfo &data = (*targetMap)[actualPid];
        if (data.count == 0) {
            data.info = info;
        }
        data.count++;
    }
    processCodecType(vencCallerInfo, "video encoder");
    processCodecType(vdecCallerInfo, "video decoder");
}

void AVCodecServerManager::NotifyProcessStatus(const int32_t status)
{
    NotifyProcessStatusFunc notifyFunc = notifyProcessStatusFunc_;
    CHECK_AND_RETURN_LOG(notifyFunc != nullptr, "notify memory manager is nullptr, %{public}d", status);
    int32_t ret = notifyFunc(pid_, 1, status, AV_CODEC_SERVICE_ID);
    bool notifySuccess = ret == 0;
    if (notifySuccess) {
        AVCODEC_LOGI("notify memory manager to %{public}d success", status);
    } else {
        AVCODEC_LOGW("notify memory manager to %{public}d fail", status);
    }
    bool retrySetCritical = false;
    if (notifySuccess) {
        std::lock_guard<std::shared_mutex> lock(mutex_);
        memMgrStarted_ = status == 1;
        retrySetCritical = (status == 1) && (lastSetCriticalValue_ == true) && setCriticalFailed_;
    }
    if (retrySetCritical) {
        AVCODEC_LOGI("retry set critical to 1 after notify status 1");
        SetCritical(true);
    }
}

void AVCodecServerManager::SetCritical(const bool isKeyService)
{
    std::lock_guard<std::mutex> criticalLock(criticalMutex_);
    {
        std::lock_guard<std::shared_mutex> lock(mutex_);
        if (!isKeyService && !codecStubMap_.empty()) {
            return;
        }
        if (!setCriticalFailed_ && lastSetCriticalValue_ == isKeyService) {
            return;
        }
    }
    bool setSuccess = false;
    if (!memMgrStarted_.load()) {
        AVCODEC_LOGW("Memory manager service is not started, %{public}d", isKeyService);
    } else if (setCriticalFunc_ == nullptr) {
        AVCODEC_LOGW("set critical is nullptr, %{public}d", isKeyService);
    } else {
        int32_t ret = setCriticalFunc_(pid_, isKeyService, AV_CODEC_SERVICE_ID);
        if (ret == 0) {
            setSuccess = true;
            AVCODEC_LOGD("set to %{public}d", isKeyService);
        } else {
            AVCODEC_LOGW("set to %{public}d fail", isKeyService);
        }
    }
    UpdateSetCriticalState(isKeyService, setSuccess);
}

void AVCodecServerManager::UpdateSetCriticalState(const bool isKeyService, const bool setSuccess)
{
    std::lock_guard<std::shared_mutex> lock(mutex_);
    lastSetCriticalValue_ = isKeyService;
    setCriticalFailed_ = !setSuccess;
}

uint32_t AVCodecServerManager::GetInstanceCount()
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return codecStubMap_.size() + codecListStubMap_.size();
}

std::vector<CodecInstance> AVCodecServerManager::GetAllInstanceInfo()
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::vector<CodecInstance> instanceInfoList;
    instanceInfoList.reserve(codecStubMap_.size());
    for (const auto &instance : codecStubMap_) {
        instanceInfoList.emplace_back(instance.second);
    }
    return instanceInfoList;
}

std::vector<CodecInstance> AVCodecServerManager::GetInstanceInfoListByPid(pid_t pid)
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::vector<CodecInstance> instanceInfoList;
    auto range = codecStubMap_.equal_range(pid);
    for (auto iter = range.first; iter != range.second; iter++) {
        instanceInfoList.emplace_back(iter->second);
    }
    return instanceInfoList;
}

std::vector<CodecInstance> AVCodecServerManager::GetInstanceInfoListByActualPid(pid_t pid)
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::vector<CodecInstance> instanceInfoList;
    for (auto iter = codecStubMap_.begin(); iter != codecStubMap_.end(); iter++) {
        auto forwardCallerPid = iter->second.second.forwardCaller.pid;
        auto callerPid = iter->second.second.caller.pid;
        auto actualPid = forwardCallerPid == INVALID_PID ? callerPid : forwardCallerPid;
        if (pid == actualPid) {
            instanceInfoList.emplace_back(iter->second);
        }
    }
    return instanceInfoList;
}

std::optional<InstanceInfo> AVCodecServerManager::GetInstanceInfoByInstanceId(int32_t instanceId)
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    for (auto iter = codecStubMap_.begin(); iter != codecStubMap_.end(); iter++) {
        if (iter->second.second.instanceId == instanceId) {
            return iter->second.second;
        }
    }
    return std::nullopt;
}

std::optional<CodecInstance> AVCodecServerManager::GetCodecInstanceByInstanceId(int32_t instanceId)
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    for (auto iter = codecStubMap_.begin(); iter != codecStubMap_.end(); iter++) {
        if (iter->second.second.instanceId == instanceId) {
            return iter->second;
        }
    }
    return std::nullopt;
}

std::string AVCodecServerManager::GetCallerNameByPid(pid_t pid)
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    auto iter = std::find_if(codecStubMap_.begin(), codecStubMap_.end(),
        [pid] (const auto &objectPair) -> bool { return objectPair.first == pid; });
    if (iter == codecStubMap_.end()) {
        return "";
    }
    return iter->second.second.caller.processName;
}

std::unordered_map<std::string, uint32_t> AVCodecServerManager::GetHDecUsageStatistics()
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::unordered_map<std::string, uint32_t> usageStatistics;
    for (const auto& iter : codecStubMap_) {
        const InstanceInfo& info = iter.second.second;
        if (info.videoCodecType != VideoCodecType::DECODER_HARDWARE) {
            continue;
        }
        std::string callerName = info.GetActualCallerProcessName();
        if (callerName.empty()) {
            continue;
        }
        usageStatistics[callerName] += 1;
    }
    return usageStatistics;
}

std::optional<InstanceInfo> AVCodecServerManager::UpdateInstanceMemoryUsage(int32_t instanceId,
                                                                            uint32_t memoryUsage)
{
    std::lock_guard<std::shared_mutex> lock(mutex_);
    for (auto &item : codecStubMap_) {
        if (item.second.second.instanceId != instanceId) {
            continue;
        }
        if (item.second.second.memoryUsage == memoryUsage) {
            return std::nullopt;
        }
        item.second.second.memoryUsage = memoryUsage;
        AVCODEC_LOGD("The memory usage of instance[%{public}d] has been updated to %{public}u",
                     instanceId, memoryUsage);
        return item.second.second;
    }
    return std::nullopt;
}

void AVCodecServerManager::UpdateInstanceInitInfo(int32_t instanceId, const CallerInfo &caller,
                                                  const CallerInfo &forwardCaller, AVCodecType codecType,
                                                  const std::string &codecName, VideoCodecType videoCodecType)
{
    std::lock_guard<std::shared_mutex> lock(mutex_);
    for (auto &item : codecStubMap_) {
        if (item.second.second.instanceId != instanceId) {
            continue;
        }
        item.second.second.caller = caller;
        item.second.second.forwardCaller = forwardCaller;
        item.second.second.codecType = codecType;
        item.second.second.codecName = codecName;
        item.second.second.videoCodecType = videoCodecType;
        return;
    }
}

std::optional<InstanceInfo> AVCodecServerManager::UpdateInstanceMemoryByInstanceId(int32_t instanceId, uint32_t memory)
{
    std::lock_guard<std::shared_mutex> lock(mutex_);
    for (auto iter = codecStubMap_.begin(); iter != codecStubMap_.end(); iter++) {
        auto &info = iter->second.second;
        if (info.instanceId == instanceId && info.memoryUsage != memory) {
            info.memoryUsage = memory;
            return info;
        }
    }
    return std::nullopt;
}

std::vector<pid_t> AVCodecServerManager::GetActiveSecureDecoderPids()
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::unordered_set<pid_t> securePidsSet;
    for (auto iter = codecStubMap_.begin(); iter != codecStubMap_.end(); iter++) {
        auto codecName = iter->second.second.codecName;
        if (codecName.find(SECURE_SUFFIX) != std::string::npos) {
            securePidsSet.insert(iter->second.second.GetActualCallerPid());
        }
    }
    return std::vector<pid_t>(securePidsSet.begin(), securePidsSet.end());
}

void AVCodecServerManager::AsyncExecutor::Commit(sptr<IRemoteObject> obj)
{
    std::lock_guard<std::mutex> lock(listMutex_);
    freeList_.push_back(obj);
}

void AVCodecServerManager::AsyncExecutor::Clear()
{
    std::thread(&AVCodecServerManager::AsyncExecutor::HandleAsyncExecution, this).detach();
}

void AVCodecServerManager::AsyncExecutor::HandleAsyncExecution()
{
    std::list<sptr<IRemoteObject>> tempList;
    {
        std::lock_guard<std::mutex> lock(listMutex_);
        freeList_.swap(tempList);
    }
    tempList.clear();
}

std::optional<CodecParamInfo> AVCodecServerManager::GetAndUpdateCodecParmInfoByProcessName(
    const std::string &bundleName, const bool isFloatingWindow)
{
    std::unique_lock<std::shared_mutex> lock(mutex_);
    std::optional<CodecParamInfo> codecParamInfo;
    int32_t countEnc = 0;
    int32_t countDec = 0;
    for (auto iter = codecStubMap_.begin(); iter != codecStubMap_.end(); iter++) {
        if (iter->second.second.caller.processName == bundleName &&
            iter->second.second.codecType == AVCODEC_TYPE_VIDEO_ENCODER) {
            iter->second.second.codecParam.encPowermode = isFloatingWindow ? 1 : 0;
            codecParamInfo = iter->second.second.codecParam;
            countEnc++;
        } else if (iter->second.second.caller.processName == bundleName &&
                   iter->second.second.codecType == AVCODEC_TYPE_VIDEO_DECODER) {
            countDec++;
        }
    }
    AVCODEC_LOGD("inner trigger encodec counters is %{public}d, decodec counters is %{public}d",
                 countEnc, countDec);
    if (codecParamInfo.has_value() && ((countEnc == 1 && countDec == 1) || !isFloatingWindow))
        return codecParamInfo;
    return std::nullopt;
}

void AVCodecServerManager::UpdateCodecParmInfoByInstanceId(int32_t instanceId, const InstanceInfo &updateInfo)
{
    std::unique_lock<std::shared_mutex> lock(mutex_);
    int32_t countEnc = 0;
    int32_t countDec = 0;
    InstanceInfo matchedInstance;
    bool found = false;
    for (auto iter = codecStubMap_.begin(); iter != codecStubMap_.end(); iter++) {
        if (iter->second.second.instanceId == instanceId) {
            found = true;
            iter->second.second.codecParam.encWidth = updateInfo.codecParam.encWidth;
            iter->second.second.codecParam.encHeight = updateInfo.codecParam.encHeight;
            iter->second.second.codecParam.encBitrate = updateInfo.codecParam.encBitrate;
            if (updateInfo.codecParam.encPowermode != -1)
                iter->second.second.codecParam.encPowermode = updateInfo.codecParam.encPowermode;
            matchedInstance = iter->second.second;
        }
        if (iter->second.second.caller.processName == updateInfo.caller.processName &&
            iter->second.second.codecType == AVCODEC_TYPE_VIDEO_ENCODER)
            countEnc++;
        if (iter->second.second.caller.processName == updateInfo.caller.processName &&
            iter->second.second.codecType == AVCODEC_TYPE_VIDEO_DECODER)
            countDec++;
    }
    bool valid = (updateInfo.codecParam.encPowermode == 0 ||
                 (updateInfo.codecParam.encPowermode == 1 && countEnc == 1) ||
                 (updateInfo.codecParam.encPowermode == -1 && countEnc == 1 && countDec == 1));
    if (found && callback_ && valid && matchedInstance.codecParam.encPowermode != -1) {
        InstanceInfoCallback cb = callback_;
        lock.unlock();
        cb(matchedInstance.codecParam,
            matchedInstance.forwardCaller.processName,
            matchedInstance.caller.processName);
    }
}

void AVCodecServerManager::RegisterCallback(InstanceInfoCallback callback)
{
    std::lock_guard<std::shared_mutex> lock(mutex_);
    callback_ = callback;
}

void AVCodecServerManager::UnRegisterCallback()
{
    std::lock_guard<std::shared_mutex> lock(mutex_);
    callback_ = nullptr;
}
} // namespace MediaAVCodec
} // namespace OHOS
