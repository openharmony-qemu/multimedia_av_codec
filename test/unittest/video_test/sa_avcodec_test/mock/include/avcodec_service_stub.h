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
#ifndef AVCODEC_SERVICE_STUB_H
#define AVCODEC_SERVICE_STUB_H

#include <gmock/gmock.h>
#include <map>
#include "avcodec_errors.h"
#include "avcodec_external_comm.h"
#include "avcodec_suspend.h"
#include <unistd.h>
#include "iremote_broker.h"
#include "iremote_stub.h"
#include "nocopyable.h"
#include "event_type.h"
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

class AVCodecServiceStubMock {
public:
    AVCodecServiceStubMock() = default;
    ~AVCodecServiceStubMock() = default;

    MOCK_METHOD(void, AVCodecServiceStubCtor, ());
    MOCK_METHOD(void, AVCodecServiceStubDtor, ());
    MOCK_METHOD(int32_t, GetSubSystemAbility,
                (IStandardAVCodecService::AVCodecSystemAbility subSystemId, sptr<IRemoteObject> &stubObject));
    MOCK_METHOD(int32_t, SuspendFreeze, (const std::vector<pid_t> &pidList));
    MOCK_METHOD(int32_t, SuspendActive, (const std::vector<pid_t> &pidList));
    MOCK_METHOD(int32_t, SuspendActiveAll, ());
    MOCK_METHOD(int32_t, GetActiveSecureDecoderPids, (std::vector<pid_t> &pidList));
    MOCK_METHOD(int32_t, SetDeathListener, (const sptr<IRemoteObject> &object));
    MOCK_METHOD(void, ReportStatisticsEvent, (StatisticsEventType type, Media::Meta &meta));
    MOCK_METHOD(int32_t, SetCodecPerformanceWithPid, (pid_t pid, CodecPerformanceLevel level));
    MOCK_METHOD(int32_t, VideoCallNotifyPiPState, (const std::string &bundleName, const bool isFloatingWindow));
    MOCK_METHOD(int32_t, NotifyCamRegister, (const bool camRegisterFlag));
    MOCK_METHOD(int32_t, NotifyListenerByProcessName, (const std::string &bundleName, int32_t codecDecision));
    MOCK_METHOD(int32_t, Init, (const sptr<IRemoteObject> &listener));
    MOCK_METHOD(int32_t, NotifyExternalHDecInstances, (const ExternalHDecInstances &instances));
};

class AVCodecServiceStub : public IRemoteStub<IStandardAVCodecService>, public NoCopyable {
public:
    static void RegisterMock(std::shared_ptr<AVCodecServiceStubMock> &mock);

    AVCodecServiceStub();
    ~AVCodecServiceStub();
    int32_t GetSubSystemAbility(IStandardAVCodecService::AVCodecSystemAbility subSystemId,
                                sptr<IRemoteObject> &stubObject) override;
    int32_t SuspendFreeze(const std::vector<pid_t> &pidList);
    int32_t SuspendActive(const std::vector<pid_t> &pidList);
    int32_t SuspendActiveAll();
    int32_t GetActiveSecureDecoderPids(std::vector<pid_t> &pidList);
    int32_t SetDeathListener(const sptr<IRemoteObject> &object);
    int32_t SetCodecPerformanceWithPid(pid_t pid, CodecPerformanceLevel level);
    int32_t VideoCallNotifyPiPState(const std::string &bundleName, const bool isFloatingWindow);
    int32_t NotifyCamRegister(const bool camRegisterFlag);
    int32_t NotifyListenerByProcessName(const std::string &bundleName, int32_t codecDecision);
    int32_t Init(const sptr<IRemoteObject> &listener);
    int32_t NotifyExternalHDecInstances(const ExternalHDecInstances &instances);
    MOCK_METHOD(void, ReportStatisticsEvent, (StatisticsEventType type, Media::Meta &meta));
};

class IStandardAVCodecListener : public IRemoteBroker {
public:
    virtual ~IStandardAVCodecListener() = default;
    DECLARE_INTERFACE_DESCRIPTOR(u"IStandardAVCodecListenerInterface");
};

class AVCodecListenerStub : public IRemoteStub<IStandardAVCodecListener>, public NoCopyable {
public:
    AVCodecListenerStub() = default;
    ~AVCodecListenerStub() = default;
};
} // namespace MediaAVCodec
} // namespace OHOS
#endif // AVCODEC_SERVICE_STUB_H
