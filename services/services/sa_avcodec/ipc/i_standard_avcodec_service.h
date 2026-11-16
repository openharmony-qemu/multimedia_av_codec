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
#ifndef I_STANDARD_AVCODEC_SERVICE_H
#define I_STANDARD_AVCODEC_SERVICE_H

#include "av_codec_service_ipc_interface_code.h"
#include "avcodec_external_comm.h"
#include "avcodec_suspend.h"
#include "event_type.h"
#include "ipc_types.h"
#include "iremote_broker.h"
#include "iremote_proxy.h"
#include "iremote_stub.h"
#include "meta/meta.h"

namespace OHOS {
namespace MediaAVCodec {
class IStandardAVCodecService : public IRemoteBroker {
public:
    /**
     * sub system ability ID
     */
    enum AVCodecSystemAbility : int32_t {
        AVCODEC_CODECLIST,
        AVCODEC_CODEC,
    };

    virtual int32_t GetSubSystemAbility(IStandardAVCodecService::AVCodecSystemAbility subSystemId,
        sptr<IRemoteObject> &stubObject) = 0;
    virtual int32_t SuspendFreeze(const std::vector<pid_t> &pidList) = 0;
    virtual int32_t SuspendActive(const std::vector<pid_t> &pidList) = 0;
    virtual int32_t SuspendActiveAll() = 0;
    virtual int32_t GetActiveSecureDecoderPids(std::vector<pid_t> &pidList) = 0;
    virtual void ReportStatisticsEvent(StatisticsEventType type, Media::Meta &meta) {};
    virtual int32_t SetCodecPerformanceWithPid(pid_t pid, CodecPerformanceLevel level) = 0;
    virtual int32_t VideoCallNotifyPiPState(const std::string &bundleName, const bool isFloatingWindow) = 0;
    virtual int32_t NotifyCamRegister(const bool camRegisterFlag) = 0;
    virtual int32_t Init(const sptr<IRemoteObject> &listener) = 0;
    virtual int32_t NotifyExternalHDecInstances(const ExternalHDecInstances &instances) = 0;

    DECLARE_INTERFACE_DESCRIPTOR(u"IStandardAVCodecServiceInterface");
};
} // namespace MediaAVCodec
} // namespace OHOS
#endif // I_STANDARD_AVCODEC_SERVICE_H
