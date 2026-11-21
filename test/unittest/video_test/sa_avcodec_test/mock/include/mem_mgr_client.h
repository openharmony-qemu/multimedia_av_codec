/*
 * Copyright (C) 2024 Huawei Device Co., Ltd.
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

#ifndef MEM_MGR_CLIENT_MOCK_H
#define MEM_MGR_CLIENT_MOCK_H

#include <gmock/gmock.h>
#include <memory>
#include <vector>
#include <refbase.h>
#include "avcodec_errors.h"
#include "hilog/log.h"
#include "av_codec_service_ipc_interface_code.h"
#include "iremote_broker.h"
#include "iremote_object.h"
#include "iremote_stub.h"
#include "nocopyable.h"

namespace OHOS {
namespace Memory {
class IStandardMemMgrClient : public IRemoteBroker {
public:
    virtual ~IStandardMemMgrClient() = default;

    virtual int32_t NotifyProcessStatus(pid_t pid, int32_t status, int32_t start, int32_t saId) = 0;
    virtual int32_t SetCritical(pid_t pid, bool flag, int32_t saId) = 0;

    DECLARE_INTERFACE_DESCRIPTOR(u"IStandardMemMgrClient");
};

struct ProcessPriority {
    pid_t pid = -1;
    int32_t prio = 0;
};

class ProcessPriorityList {
public:
    ProcessPriorityList() = default;
    ~ProcessPriorityList() = default;

    const std::vector<ProcessPriority> &GetList() const { return list_; }
    std::vector<ProcessPriority> &GetList() { return list_; }
    void AddProcessInfo(pid_t pid, int32_t prio) { list_.push_back({ pid, prio }); }

private:
    std::vector<ProcessPriority> list_;
};

class MemMgrClient;
class MemMgrClientMock {
public:
    MemMgrClientMock() = default;
    ~MemMgrClientMock() = default;

    MOCK_METHOD(int32_t, NotifyProcessStatus, (pid_t pid, int32_t, int32_t, int32_t));
    MOCK_METHOD(int32_t, SetCritical, (pid_t pid, bool, int32_t));
    MOCK_METHOD(int32_t, GetProcessPriority, (const std::vector<pid_t> &pids, ProcessPriorityList &result));
};

class MemMgrClient : public IRemoteStub<IStandardMemMgrClient>, public NoCopyable {
public:
    static MemMgrClient &GetInstance();
    static void RegisterMock(std::shared_ptr<MemMgrClientMock> &mock);
    MemMgrClient();
    ~MemMgrClient();
    int32_t NotifyProcessStatus(pid_t pid, int32_t status, int32_t start, int32_t saId) override;
    int32_t SetCritical(pid_t pid, bool flag, int32_t saId) override;
    int32_t GetProcessPriority(const std::vector<pid_t> &pids, ProcessPriorityList &result);
};

// Mock functions for AVCodecServerManager function pointers
int32_t MockSetCriticalForFuncPtr(int32_t pid, bool critical, int32_t saId);
int32_t MockNotifyProcessStatusForFuncPtr(int32_t pid, int32_t type, int32_t status, int32_t saId);
} // namespace Memory
} // namespace OHOS
#endif // CODECLIST_SERVICE_STUB_MOCK_H