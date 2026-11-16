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

#ifndef AVCODEC_SERVER_H
#define AVCODEC_SERVER_H

#include "avcodec_server_manager.h"
#include "avcodec_service_stub.h"
#include "nocopyable.h"
#include "system_ability.h"

namespace OHOS {
namespace MediaAVCodec {
class AVCodecServer : public SystemAbility, public AVCodecServiceStub {
    DECLARE_SYSTEM_ABILITY(AVCodecServer);
public:
    explicit AVCodecServer(int32_t systemAbilityId, bool runOnCreate = true);
    ~AVCodecServer();

    // IStandardAVCodecService override
    int32_t GetSubSystemAbility(IStandardAVCodecService::AVCodecSystemAbility subSystemId,
                                sptr<IRemoteObject> &stubObject) override;
    int32_t SuspendFreeze(const std::vector<pid_t> &pidList) override;
    int32_t SuspendActive(const std::vector<pid_t> &pidList) override;
    int32_t SuspendActiveAll() override;
    int32_t GetActiveSecureDecoderPids(std::vector<pid_t> &pidList) override;
    int32_t VideoCallNotifyPiPState(const std::string &bundleName, const bool isFloatingWindow) override;
    int32_t NotifyCamRegister(const bool camRegisterFlag) override;
    void ReportStatisticsEvent(StatisticsEventType type, Media::Meta &meta) override;
    int32_t SetCodecPerformanceWithPid(pid_t pid, CodecPerformanceLevel level) override;
    int32_t NotifyExternalHDecInstances(const ExternalHDecInstances &instances) override;

protected:
    // SystemAbility override
    void OnDump() override;
    void OnStart() override;
    int32_t OnIdle(const SystemAbilityOnDemandReason& idleReason) override;
    void OnStop() override;
    std::optional<AVCodecServerManager::StubType> SwitchSystemId(
        IStandardAVCodecService::AVCodecSystemAbility subSystemId);
    int32_t Dump(int32_t fd, const std::vector<std::u16string> &args) override;

private:
    void OnAddSystemAbility(int32_t systemAbilityId, const std::string &deviceId) override;
    int32_t DecidePowerMode(const CodecParamInfo &codecParam);
    void OnOutputParamInfo(const CodecParamInfo &codecParam, const std::string &forwardCallerName,
                           const std::string &callerName);

    std::mutex stateMutex_;
    bool camRegisterFlag_ = false;
};
} // namespace MediaAVCodec
} // namespace OHOS
#endif // AVCODEC_SERVER_H
