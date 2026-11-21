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

#ifndef AVCODEC_SERVER_MANAGER_H
#define AVCODEC_SERVER_MANAGER_H

#include <memory>
#include <functional>
#include <map>
#include <list>
#include <optional>
#include <shared_mutex>
#include "avcodec_external_comm.h"
#include "iremote_object.h"
#include "ipc_skeleton.h"
#include "nocopyable.h"
#include "instance_info.h"
namespace OHOS {
namespace MediaAVCodec {
using CodecInstance = std::pair<sptr<IRemoteObject>, InstanceInfo>;

struct ReclaimCandidate {
    sptr<IRemoteObject> stub;
    int32_t instanceId = -1;
    uint32_t dmaUsage = 0;
    pid_t pid = -1;
    int32_t priority = 0;
};

struct KillCandidate {
    pid_t pid = -1;
    uint32_t dmaUsage = 0;
    int32_t priority = 0;
    bool isExternal = false;
    std::string bundleName;
    int32_t appIndex = -1;
};

class AVCodecServerManager : public NoCopyable {
public:
    static AVCodecServerManager& GetInstance();
    ~AVCodecServerManager();

    enum StubType { CODECLIST, CODEC };
    int32_t CreateStubObject(StubType type, sptr<IRemoteObject> &object);
    void DestroyStubObject(StubType type, sptr<IRemoteObject> object);
    void DestroyStubObjectForPid(pid_t pid);
    int32_t Dump(int32_t fd, const std::vector<std::u16string>& args);
    void NotifyProcessStatus(const int32_t status);
    void SetCritical(const bool isKeyService);
    uint32_t GetInstanceCount();
    std::vector<CodecInstance> GetAllInstanceInfo();
    std::vector<CodecInstance> GetInstanceInfoListByPid(pid_t pid);
    std::vector<CodecInstance> GetInstanceInfoListByActualPid(pid_t pid);
    std::optional<InstanceInfo> GetInstanceInfoByInstanceId(int32_t instanceId);
    std::optional<CodecInstance> GetCodecInstanceByInstanceId(int32_t instanceId);
    std::string GetCallerNameByPid(pid_t pid);
    std::unordered_map<std::string, uint32_t> GetHDecUsageStatistics();
    std::optional<InstanceInfo> UpdateInstanceMemoryUsage(int32_t instanceId, uint32_t memoryUsage);
    void UpdateInstanceInitInfo(int32_t instanceId, const CallerInfo &caller, const CallerInfo &forwardCaller,
                                AVCodecType codecType, const std::string &codecName, VideoCodecType videoCodecType);
    std::vector<pid_t> GetActiveSecureDecoderPids();

    int32_t SetReclaimSubscribed(int32_t instanceId, bool isSubscribed);
    void UpdateInstanceDmaUsage(int32_t instanceId, uint32_t dmaUsage);
    uint32_t CountTotalHwDec();
    void UpdateExternalHwDecoderInstances(const ExternalHDecInstances &instances);
    void RemoveExternalHwDecoderInstances(const std::string &bundleName, int32_t appIndex);
    std::vector<ReclaimCandidate> SortReclaimCandidates(pid_t triggerPid, bool requireNonZeroDma = false);
    std::vector<KillCandidate> SortKillCandidates(pid_t triggerPid, bool requireNonZeroDma = false);

    using InstanceInfoCallback = std::function<void(const CodecParamInfo &codecParam,
                                                   const std::string &forwardCallerName,
                                                   const std::string &callerName)>;
    std::optional<CodecParamInfo> GetAndUpdateCodecParmInfoByProcessName(
        const std::string &bundleName, const bool isFloatingWindow);
    void UpdateCodecParmInfoByInstanceId(int32_t instanceId, const InstanceInfo &updateInfo);
    void RegisterCallback(InstanceInfoCallback callback);
    void UnRegisterCallback();

private:
    void UpdateSetCriticalState(const bool isKeyService, const bool setSuccess);
    AVCodecServerManager();

#ifdef SUPPORT_CODEC
    int32_t CreateCodecStubObject(sptr<IRemoteObject> &object);
#endif
#ifdef SUPPORT_CODECLIST
    int32_t CreateCodecListStubObject(sptr<IRemoteObject> &object);
#endif

    void EraseObject(std::map<sptr<IRemoteObject>, pid_t> &stubMap, pid_t pid);
    bool EraseCodecObjectByPid(pid_t pid);
    void PrintCodecCallersInfo();
    void Init();
    std::vector<ReclaimCandidate> CollectReclaimCandidates(pid_t triggerPid, bool requireNonZeroDma);
    std::vector<KillCandidate> CollectKillOwners();
    void AppendLocalKillCandidates(const std::vector<KillCandidate> &owners,
                                   const std::unordered_map<pid_t, int32_t> &prioMap, int32_t triggerPrio,
                                   bool requireNonZeroDma, std::vector<KillCandidate> &cands);
    void AppendExternalKillCandidates(pid_t triggerPid, int32_t triggerPrio,
                                      const std::vector<KillCandidate> &owners,
                                      const std::unordered_map<pid_t, int32_t> &prioMap, bool requireNonZeroDma,
                                      std::vector<KillCandidate> &cands);
    bool GetProcessPriorities(const std::vector<pid_t> &pids, std::unordered_map<pid_t, int32_t> &pidToPrioMap);

    class AsyncExecutor {
    public:
        AsyncExecutor() = default;
        virtual ~AsyncExecutor() = default;
        void Commit(sptr<IRemoteObject> obj);
        void Clear();

    private:
        void HandleAsyncExecution();
        std::list<sptr<IRemoteObject>> freeList_;
        std::mutex listMutex_;
    };

    std::unordered_multimap<pid_t, CodecInstance> codecStubMap_;

    struct ExternalHwDecoderInstance {
        std::string bundleName;
        int32_t appIndex = -1;
        uint32_t count = 0;
    };
    std::map<pid_t, ExternalHwDecoderInstance> externalHwDecoderInstances_;
    std::map<sptr<IRemoteObject>, pid_t> codecListStubMap_;
    AsyncExecutor executor_;
    pid_t pid_ = 0;
    std::shared_mutex mutex_;
    using NotifyProcessStatusFunc = int32_t(*)(int32_t pid, int32_t type, int32_t status, int32_t saId);
    using SetCriticalFunc = int32_t(*)(int32_t pid, bool critical, int32_t saId);
    static constexpr char LIB_PATH[] = "libmemmgrclient.z.so";
    static constexpr char NOTIFY_STATUS_FUNC_NAME[] = "notify_process_status";
    static constexpr char SET_CRITICAL_FUNC_NAME[] = "set_critical";
    static constexpr char SECURE_SUFFIX[] = ".secure";
    static constexpr int32_t KILL_PRIORITY_THRESHOLD = 250;
    std::shared_ptr<void> libMemMgrClientHandle_ = nullptr;
    NotifyProcessStatusFunc notifyProcessStatusFunc_ = nullptr;
    SetCriticalFunc setCriticalFunc_ = nullptr;
    std::atomic<bool> memMgrStarted_ = false;
    std::mutex criticalMutex_;
    bool setCriticalFailed_ = false;
    bool lastSetCriticalValue_ = false;
    InstanceInfoCallback callback_ = nullptr;
};
} // namespace MediaAVCodec
} // namespace OHOS
#endif // AVCODEC_SERVER_MANAGER_H
