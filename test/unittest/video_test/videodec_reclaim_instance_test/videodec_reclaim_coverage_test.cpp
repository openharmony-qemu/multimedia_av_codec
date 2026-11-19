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

#include "reclaim_detached_task_mock.h"
#include <pthread.h>
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "ability_manager_client.h"
#include "avcodec_common.h"
#include "avcodec_errors.h"
#include "avcodec_info.h"
#include "avcodec_server_manager.h"
#include "avcodec_video_decoder_impl.h"
#include "codec_ability_singleton.h"
#include "codec_server.h"
#include "codec_service_stub.h"
#include "codecbase.h"
#include "event_info_extented_key.h"
#include "mem_mgr_priority_stub.h"
#include "meta/meta.h"
#include "meta/meta_key.h"
#include "reclaim_manager.h"
#include "statistics_event_handler.h"

using namespace std;
using namespace OHOS;
using namespace OHOS::MediaAVCodec;
using namespace testing;
using namespace testing::ext;

#ifdef ONLY_FOR_FLAGSHIP_CHIP

namespace {
// AVCodecVideoDecoderImpl::OnReclaim()
constexpr int32_t RECLAIM_CALLBACK_TIMEOUT_MS = 1000;
constexpr int32_t RECLAIM_SETTLE_MS = 100;
constexpr int32_t THREAD_NAME_LEN = 16;
constexpr int32_t CONCURRENT_RECLAIM_THREADS = 8;
constexpr const char *RECLAIM_THREAD_NAME = "AvcodecReclaim";

// ReclaimManager::ReportReclaimEvent()
constexpr int32_t REPORT_EVENT_TEST_CALLER_PID = 7801;
constexpr int32_t REPORT_EVENT_TEST_APP_INDEX = 2;

// ReserveVictim() / ClearVictimReservation() / IsVictimReserved()
constexpr int32_t INVALID_VICTIM_INSTANCE_ID = -1;
constexpr int32_t VALID_VICTIM_INSTANCE_ID = 97500;

// ReclaimManager::KillByPid()
constexpr pid_t KILL_BY_PID_EXTERNAL_PID = 7950;
constexpr pid_t KILL_BY_PID_INTERNAL_PID = 7951;
constexpr int32_t KILL_BY_PID_INSTANCE_ID = 97600;
constexpr int32_t KILL_BY_PID_APP_INDEX = 3;
constexpr uint32_t KILL_BY_PID_DMA_USAGE = 900;
constexpr uint32_t KILL_BY_PID_UNTOUCHED_FREED_MEM = 1234;
constexpr char KILL_BY_PID_BUNDLE_NAME[] = "com.avcodec.reclaim.kill";

// AVCodecServerManager::SetReclaimSubscribed() / UpdateInstanceDmaUsage() / UpdateInstanceInitInfo()
constexpr pid_t SERVER_MANAGER_TEST_PID = 7990;
constexpr int32_t SERVER_MANAGER_FIRST_INSTANCE_ID = 97700;
constexpr int32_t SERVER_MANAGER_UNKNOWN_INSTANCE_ID = 99999;

// AVCodecServerManager::RemoveExternalHwDecoderInstances()
constexpr pid_t EXTERNAL_INSTANCE_PID_BASE = 7970;
constexpr char EXTERNAL_BUNDLE_A[] = "com.avcodec.reclaim.external.a";
constexpr char EXTERNAL_BUNDLE_B[] = "com.avcodec.reclaim.external.b";
constexpr char EXTERNAL_BUNDLE_UNKNOWN[] = "com.avcodec.reclaim.external.unknown";
constexpr int32_t EXTERNAL_APP_INDEX_A = 1;
constexpr int32_t EXTERNAL_APP_INDEX_B = 2;

// AVCodecServerManager::CollectKillOwners()
constexpr pid_t KILL_OWNER_PID_A = 7991;
constexpr pid_t KILL_OWNER_PID_B = 7992;
constexpr int32_t KILL_OWNER_FIRST_INSTANCE_ID = 97950;
constexpr int32_t KILL_OWNER_APP_INDEX = 4;
constexpr char KILL_OWNER_BUNDLE_A[] = "com.avcodec.reclaim.killowner.a";
constexpr char KILL_OWNER_BUNDLE_B[] = "com.avcodec.reclaim.killowner.b";

// AVCodecServerManager::AppendExternalKillCandidates()
constexpr pid_t EXT_KILL_TRIGGER_PID = 7930;
constexpr int32_t EXT_KILL_TRIGGER_PRIO = 0;

// CodecServer::Init() create-time reclaim gate
constexpr char HW_DECODER_NAME[] = "video.H.Decoder.Name.00";
constexpr char HW_ENCODER_NAME[] = "video.H.Encoder.Name.00";
constexpr pid_t CREATE_HW_TEST_OTHER_PID = 7301;
constexpr int32_t CREATE_HW_TEST_INSTANCE_ID = 97000;
constexpr int32_t CREATE_HW_TEST_FIRST_INSTANCE_ID = 97100;
constexpr int32_t CREATE_HW_TEST_HW_CAP = 10;         // hwCap = 10: high watermark 9, low watermark 8
constexpr uint32_t CREATE_HW_TEST_LOW_WATERMARK = 8;  // static_cast<uint32_t>(10 * 0.8)
constexpr uint32_t CREATE_HW_TEST_DMA_BASE = 100;     // distinct dma: the larger dma is reclaimed first
constexpr int32_t CREATE_HW_TEST_ASYNC_TIMEOUT_MS = 2000;
constexpr int32_t CREATE_HW_TEST_SETTLE_MS = 300;

// ReclaimManager / AVCodecServerManager::SortReclaimCandidates() and SortKillCandidates()
constexpr pid_t SORT_TRIGGER_PID = 7985;
constexpr pid_t SORT_PID_A = 7986;
constexpr pid_t SORT_PID_B = 7987;
constexpr pid_t SORT_PID_C = 7988;
constexpr int32_t SORT_FIRST_INSTANCE_ID = 97900;
constexpr int32_t SORT_TRIGGER_PRIORITY = 0;
constexpr pid_t KILL_SORT_TRIGGER_PID = 7960;
constexpr pid_t KILL_SORT_PID_A = 7961;
constexpr pid_t KILL_SORT_PID_B = 7962;
constexpr pid_t KILL_SORT_PID_C = 7963;
constexpr pid_t KILL_SORT_PID_D = 7964;
constexpr pid_t KILL_SORT_PID_E = 7965;
constexpr pid_t KILL_SORT_PID_F = 7966;
constexpr pid_t KILL_SORT_PID_L = 7967;
constexpr pid_t KILL_SORT_PID_EX1 = 7969;
constexpr pid_t KILL_SORT_PID_EX2 = 7970;
constexpr pid_t KILL_SORT_PID_EX3 = 7971;
constexpr pid_t KILL_SORT_PID_EX4 = 7972;
constexpr pid_t KILL_SORT_PID_EX5 = 7973;
constexpr pid_t KILL_SORT_PID_EX6 = 7974;
constexpr pid_t KILL_SORT_PID_EX7 = 7975;
constexpr int32_t KILL_SORT_FIRST_INSTANCE_ID = 98000;
constexpr int32_t KILL_SORT_TRIGGER_PRIORITY = 0;
constexpr int32_t KILL_SORT_KILLABLE_PRIORITY = 500;         // above KILL_PRIORITY_THRESHOLD (250)
constexpr int32_t KILL_SORT_LOWER_PRIORITY = 400;
constexpr int32_t KILL_SORT_HIGHER_PRIORITY = 600;
constexpr int32_t KILL_SORT_BELOW_THRESHOLD_PRIORITY = 100;  // below KILL_PRIORITY_THRESHOLD (250)
constexpr char KILL_SORT_BUNDLE_TRIGGER[] = "com.avcodec.reclaim.kill.trigger";
constexpr char KILL_SORT_BUNDLE_1[] = "com.avcodec.reclaim.kill.one";
constexpr char KILL_SORT_BUNDLE_2[] = "com.avcodec.reclaim.kill.two";
constexpr char KILL_SORT_BUNDLE_3[] = "com.avcodec.reclaim.kill.three";
constexpr char KILL_SORT_BUNDLE_4[] = "com.avcodec.reclaim.kill.four";
constexpr char KILL_SORT_BUNDLE_LOCAL[] = "com.avcodec.reclaim.kill.local";

class VideoDecReclaimCoverageTest : public testing::Test {
public:
    void SetUp() override
    {
        ReclaimTestMock::ResetDetachedTaskMock();
    }

    void TearDown() override
    {
        ReclaimTestMock::ResetDetachedTaskMock();
    }

protected:
    static shared_ptr<AVCodecVideoDecoderImpl> CreateDecoder()
    {
        return make_shared<AVCodecVideoDecoderImpl>();
    }

    static void InstallReclaimCallback(AVCodecVideoDecoderImpl &decoder, const function<void()> &callback)
    {
        decoder.reclaimCallback_ = make_shared<function<void()>>(callback);
    }

    static bool WaitUntil(const function<bool()> &condition, int32_t timeoutMs)
    {
        auto deadline = chrono::steady_clock::now() + chrono::milliseconds(timeoutMs);
        while (chrono::steady_clock::now() < deadline) {
            if (condition()) {
                return true;
            }
            this_thread::sleep_for(chrono::milliseconds(1));
        }
        return condition();
    }

    static void Settle()
    {
        this_thread::sleep_for(chrono::milliseconds(RECLAIM_SETTLE_MS));
    }
};

/**
 * @tc.name: VideoDecReclaimCoverage_NotHeldBySharedPtr_001
 * @tc.desc: OnReclaim on an instance which is not held by a shared_ptr: the reclaimed flag is
 *           still set, but the callback is not dispatched
 * @tc.type: FUNC
 */
HWTEST_F(VideoDecReclaimCoverageTest, VideoDecReclaimCoverage_NotHeldBySharedPtr_001, TestSize.Level1)
{
    AVCodecVideoDecoderImpl decoder; // stack object, weak_from_this().lock() returns nullptr
    atomic<int32_t> invokedCount{0};
    InstallReclaimCallback(decoder, [&invokedCount]() { invokedCount.fetch_add(1); });

    decoder.OnReclaim();

    EXPECT_TRUE(decoder.IsReclaimed());
    EXPECT_EQ(0, ReclaimTestMock::GetDetachedTaskStartCount());
    Settle();
    EXPECT_EQ(0, invokedCount.load());
}

/**
 * @tc.name: VideoDecReclaimCoverage_NoCallback_002
 * @tc.desc: OnReclaim without any registered callback: the reclaimed flag is set, nothing is 
 *           dispatched and no crash happens
 * @tc.type: FUNC
 */
HWTEST_F(VideoDecReclaimCoverageTest, VideoDecReclaimCoverage_NoCallback_002, TestSize.Level1)
{
    auto decoder = CreateDecoder();
    ASSERT_NE(nullptr, decoder);
    ASSERT_EQ(nullptr, decoder->reclaimCallback_);
    ASSERT_FALSE(decoder->IsReclaimed());

    decoder->OnReclaim();

    EXPECT_TRUE(decoder->IsReclaimed());
    EXPECT_EQ(0, ReclaimTestMock::GetDetachedTaskStartCount());
    Settle();
    EXPECT_TRUE(decoder->IsReclaimed());
}

/**
 * @tc.name: VideoDecReclaimCoverage_EmptyCallback_003
 * @tc.desc: OnReclaim with a registered but empty callback: the empty callback is skipped and no
 *           detached task is created
 * @tc.type: FUNC
 */
HWTEST_F(VideoDecReclaimCoverageTest, VideoDecReclaimCoverage_EmptyCallback_003, TestSize.Level1)
{
    auto decoder = CreateDecoder();
    ASSERT_NE(nullptr, decoder);
    decoder->reclaimCallback_ = make_shared<function<void()>>();
    ASSERT_NE(nullptr, decoder->reclaimCallback_);
    ASSERT_FALSE(*decoder->reclaimCallback_); // stored callback is empty, not invocable

    decoder->OnReclaim();

    EXPECT_TRUE(decoder->IsReclaimed());
    EXPECT_EQ(0, ReclaimTestMock::GetDetachedTaskStartCount());
    Settle();
    EXPECT_TRUE(decoder->IsReclaimed());
}

/**
 * @tc.name: VideoDecReclaimCoverage_CallbackDispatched_004
 * @tc.desc: OnReclaim with a valid callback: the callback runs on a detached thread named
 *           AvcodecReclaim, after the reclaimed flag is visible
 * @tc.type: FUNC
 */
HWTEST_F(VideoDecReclaimCoverageTest, VideoDecReclaimCoverage_CallbackDispatched_004, TestSize.Level1)
{
    auto decoder = CreateDecoder();
    ASSERT_NE(nullptr, decoder);
    atomic<int32_t> invokedCount{0};
    atomic<bool> invoked{false};
    atomic<bool> reclaimedInCallback{false};
    atomic<bool> nameMatched{false};
    pthread_t callbackThread = 0;
    InstallReclaimCallback(*decoder, [&]() {
        reclaimedInCallback.store(decoder->IsReclaimed());
        char name[THREAD_NAME_LEN] = {0};
        nameMatched.store((pthread_getname_np(pthread_self(), name, sizeof(name)) == 0) &&
                          (string(name) == RECLAIM_THREAD_NAME));
        callbackThread = pthread_self();
        invokedCount.fetch_add(1);
        invoked.store(true);
    });

    decoder->OnReclaim();

    EXPECT_TRUE(WaitUntil([&]() { return invoked.load(); }, RECLAIM_CALLBACK_TIMEOUT_MS));
    EXPECT_EQ(1, invokedCount.load());
    EXPECT_EQ(1, ReclaimTestMock::GetDetachedTaskStartCount());
    EXPECT_EQ(0, ReclaimTestMock::GetDetachedTaskDroppedCount());
    EXPECT_TRUE(decoder->IsReclaimed());
    EXPECT_TRUE(reclaimedInCallback.load());
    EXPECT_TRUE(nameMatched.load());
    EXPECT_NE(callbackThread, pthread_self());
}

/**
 * @tc.name: VideoDecReclaimCoverage_DispatchFailed_005
 * @tc.desc: OnReclaim when the detached task cannot be created: the reclaimed flag is set, the
 *           task is dropped and the callback is never invoked
 * @tc.type: FUNC
 */
HWTEST_F(VideoDecReclaimCoverageTest, VideoDecReclaimCoverage_DispatchFailed_005, TestSize.Level1)
{
    auto decoder = CreateDecoder();
    ASSERT_NE(nullptr, decoder);
    atomic<int32_t> invokedCount{0};
    InstallReclaimCallback(*decoder, [&invokedCount]() { invokedCount.fetch_add(1); });
    ReclaimTestMock::SetDetachedTaskCreateErrCode(ReclaimTestMock::DETACHED_TASK_CREATE_FAILED);

    decoder->OnReclaim();

    EXPECT_TRUE(decoder->IsReclaimed());
    EXPECT_EQ(1, ReclaimTestMock::GetDetachedTaskStartCount());
    EXPECT_EQ(1, ReclaimTestMock::GetDetachedTaskDroppedCount());
    Settle();
    EXPECT_EQ(0, invokedCount.load());
}

/**
 * @tc.name: VideoDecReclaimCoverage_KeepInstanceAlive_006
 * @tc.desc: The dispatched task holds the decoder, so the instance stays alive until the
 *           callback returns and is destroyed right after that
 * @tc.type: FUNC
 */
HWTEST_F(VideoDecReclaimCoverageTest, VideoDecReclaimCoverage_KeepInstanceAlive_006, TestSize.Level1)
{
    auto decoder = CreateDecoder();
    ASSERT_NE(nullptr, decoder);
    weak_ptr<AVCodecVideoDecoderImpl> weakDecoder = decoder;
    atomic<bool> callbackEntered{false};
    atomic<bool> callbackReleased{false};
    atomic<bool> callbackFinished{false};
    InstallReclaimCallback(*decoder, [&]() {
        callbackEntered.store(true);
        while (!callbackReleased.load()) {
            this_thread::sleep_for(chrono::milliseconds(1));
        }
        callbackFinished.store(true);
    });

    decoder->OnReclaim();
    ASSERT_TRUE(WaitUntil([&]() { return callbackEntered.load(); }, RECLAIM_CALLBACK_TIMEOUT_MS));

    decoder.reset();
    EXPECT_FALSE(weakDecoder.expired());

    callbackReleased.store(true);
    EXPECT_TRUE(WaitUntil([&]() { return callbackFinished.load(); }, RECLAIM_CALLBACK_TIMEOUT_MS));
    EXPECT_TRUE(WaitUntil([&]() { return weakDecoder.expired(); }, RECLAIM_CALLBACK_TIMEOUT_MS));
}

/**
 * @tc.name: VideoDecReclaimCoverage_ResetHolderImmediately_007
 * @tc.desc: The caller drops its reference right after OnReclaim: the callback still runs
 *           exactly once and no use-after-free happens
 * @tc.type: FUNC
 */
HWTEST_F(VideoDecReclaimCoverageTest, VideoDecReclaimCoverage_ResetHolderImmediately_007, TestSize.Level1)
{
    auto decoder = CreateDecoder();
    ASSERT_NE(nullptr, decoder);
    atomic<int32_t> invokedCount{0};
    InstallReclaimCallback(*decoder, [&invokedCount]() { invokedCount.fetch_add(1); });

    decoder->OnReclaim();
    decoder.reset();

    EXPECT_TRUE(WaitUntil([&]() { return invokedCount.load() == 1; }, RECLAIM_CALLBACK_TIMEOUT_MS));
    Settle();
    EXPECT_EQ(1, invokedCount.load());
}

/**
 * @tc.name: VideoDecReclaimCoverage_RepeatedReclaim_008
 * @tc.desc: OnReclaim is not one-shot by itself: every notification dispatches the callback once
 * @tc.type: FUNC
 */
HWTEST_F(VideoDecReclaimCoverageTest, VideoDecReclaimCoverage_RepeatedReclaim_008, TestSize.Level1)
{
    auto decoder = CreateDecoder();
    ASSERT_NE(nullptr, decoder);
    atomic<int32_t> invokedCount{0};
    InstallReclaimCallback(*decoder, [&invokedCount]() { invokedCount.fetch_add(1); });

    decoder->OnReclaim();
    EXPECT_TRUE(decoder->IsReclaimed());
    decoder->OnReclaim();

    EXPECT_TRUE(WaitUntil([&]() { return invokedCount.load() == 2; }, RECLAIM_CALLBACK_TIMEOUT_MS));
    EXPECT_EQ(2, ReclaimTestMock::GetDetachedTaskStartCount());
    EXPECT_EQ(0, ReclaimTestMock::GetDetachedTaskDroppedCount());
}

/**
 * @tc.name: VideoDecReclaimCoverage_ReclaimedStateBlocksApis_009
 * @tc.desc: After OnReclaim every interface except Release returns AVCS_ERR_RECLAIM
 * @tc.type: FUNC
 */
HWTEST_F(VideoDecReclaimCoverageTest, VideoDecReclaimCoverage_ReclaimedStateBlocksApis_009, TestSize.Level1)
{
    auto decoder = CreateDecoder();
    ASSERT_NE(nullptr, decoder);
    ASSERT_EQ(nullptr, decoder->codecClient_);
    ASSERT_FALSE(decoder->IsReclaimed());

    decoder->OnReclaim();
    ASSERT_TRUE(decoder->IsReclaimed());

    Format format;
    int32_t channelId = 0;
    EXPECT_EQ(static_cast<int32_t>(AVCS_ERR_RECLAIM), decoder->Configure(format));
    EXPECT_EQ(static_cast<int32_t>(AVCS_ERR_RECLAIM), decoder->Prepare());
    EXPECT_EQ(static_cast<int32_t>(AVCS_ERR_RECLAIM), decoder->Start());
    EXPECT_EQ(static_cast<int32_t>(AVCS_ERR_RECLAIM), decoder->GetChannelId(channelId));
    EXPECT_EQ(static_cast<int32_t>(AVCS_ERR_RECLAIM), decoder->SetLowPowerPlayerMode(true));
    EXPECT_EQ(static_cast<int32_t>(AVCS_ERR_RECLAIM), decoder->NotifyMemoryExchange(true));
    EXPECT_EQ(static_cast<int32_t>(AVCS_ERR_RECLAIM), decoder->SetReclaimCallback([]() {}));
    EXPECT_EQ(static_cast<int32_t>(AVCS_ERR_INVALID_OPERATION), decoder->Release());
}

/**
 * @tc.name: VideoDecReclaimCoverage_ConcurrentReclaim_010
 * @tc.desc: Concurrent OnReclaim notifications dispatch one callback per notification, the reclaimed flag
 *           is set for all callers
 * @tc.type: FUNC
 */
HWTEST_F(VideoDecReclaimCoverageTest, VideoDecReclaimCoverage_ConcurrentReclaim_010, TestSize.Level1)
{
    auto decoder = CreateDecoder();
    ASSERT_NE(nullptr, decoder);
    atomic<int32_t> invokedCount{0};
    InstallReclaimCallback(*decoder, [&invokedCount]() { invokedCount.fetch_add(1); });

    vector<thread> threads;
    for (int32_t i = 0; i < CONCURRENT_RECLAIM_THREADS; ++i) {
        threads.emplace_back([&decoder]() { decoder->OnReclaim(); });
    }
    for (auto &item : threads) {
        item.join();
    }

    EXPECT_TRUE(WaitUntil([&]() { return invokedCount.load() == CONCURRENT_RECLAIM_THREADS; },
                RECLAIM_CALLBACK_TIMEOUT_MS));
    EXPECT_TRUE(decoder->IsReclaimed());
    EXPECT_EQ(CONCURRENT_RECLAIM_THREADS, ReclaimTestMock::GetDetachedTaskStartCount());
}

class ReclaimCodecServerTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp(void) override
    {
        codecBaseMock_ = std::make_shared<CodecBaseMock>();
        CodecBase::RegisterMock(codecBaseMock_);
        server_ = std::static_pointer_cast<CodecServer>(CodecServer::Create());
        ASSERT_NE(nullptr, server_);
    }
    void TearDown(void) override
    {
        server_->Release();
        server_ = nullptr;
        codecBaseMock_ = nullptr;
    }

protected:
    std::shared_ptr<CodecBaseMock> codecBaseMock_ = nullptr;
    std::shared_ptr<CodecServer> server_ = nullptr;
};

/**
 * @tc.name: CodecServer_SetReclaimCallback_011
 * @tc.desc: 1. register the reclaim callback on a never initialized instance
 *           2. status_ != INITIALIZED and status_ != CONFIGURED -> AVCS_ERR_INVALID_STATE
 *           3. nothing is registered
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimCodecServerTest, CodecServer_SetReclaimCallback_011, TestSize.Level1)
{
    ASSERT_EQ(server_->status_, CodecServer::UNINITIALIZED);
    ASSERT_FALSE(server_->reclaimRegistered_);

    int32_t ret = server_->SetReclaimCallback([]() {});
    EXPECT_EQ(ret, AVCS_ERR_INVALID_STATE);
    EXPECT_FALSE(server_->reclaimRegistered_);
}

/**
 * @tc.name: CodecServer_SetReclaimCallback_012
 * @tc.desc: 1. every state after the first Start (and the error state) is rejected
 *           2. status_ != INITIALIZED true, status_ != CONFIGURED true -> AVCS_ERR_INVALID_STATE
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimCodecServerTest, CodecServer_SetReclaimCallback_012, TestSize.Level1)
{
    std::vector<CodecServer::CodecStatus> testList = {
        CodecServer::UNINITIALIZED, CodecServer::RUNNING, CodecServer::FLUSHED,
        CodecServer::END_OF_STREAM, CodecServer::ERROR,
    };
    for (auto &val : testList) {
        server_->status_ = val;
        int32_t ret = server_->SetReclaimCallback([]() {});
        EXPECT_EQ(ret, AVCS_ERR_INVALID_STATE) << "status: " << static_cast<int32_t>(val);
        EXPECT_FALSE(server_->reclaimRegistered_) << "status: " << static_cast<int32_t>(val);
    }
}

/**
 * @tc.name: CodecServer_SetReclaimCallback_013
 * @tc.desc: 1. INITIALIZED instance: status_ != INITIALIZED is false and short-circuits the condition
 *           2. registration succeeds and the instance is marked as registered
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimCodecServerTest, CodecServer_SetReclaimCallback_013, TestSize.Level1)
{
    server_->status_ = CodecServer::INITIALIZED;
    ASSERT_FALSE(server_->reclaimRegistered_);

    int32_t ret = server_->SetReclaimCallback([]() {});
    EXPECT_EQ(ret, AVCS_ERR_OK);
    EXPECT_TRUE(server_->reclaimRegistered_);
}

/**
 * @tc.name: CodecServer_SetReclaimCallback_014
 * @tc.desc: 1. CONFIGURED instance: status_ != INITIALIZED true, status_ != CONFIGURED false
 *           2. registration succeeds and the instance is marked as registered
 *           3. the callback payload is not stored here, CodecServiceStub registers with a null callback
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimCodecServerTest, CodecServer_SetReclaimCallback_014, TestSize.Level1)
{
    server_->status_ = CodecServer::CONFIGURED;
    ASSERT_FALSE(server_->reclaimRegistered_);

    int32_t ret = server_->SetReclaimCallback(nullptr);
    EXPECT_EQ(ret, AVCS_ERR_OK);
    EXPECT_TRUE(server_->reclaimRegistered_);
}

/**
 * @tc.name: CodecServer_SetReclaimCallback_015
 * @tc.desc: 1. the first registration succeeds
 *           2. the duplicate registration hits reclaimRegistered_ true -> AVCS_ERR_INVALID_OPERATION
 *           3. the existing registration is kept
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimCodecServerTest, CodecServer_SetReclaimCallback_015, TestSize.Level1)
{
    server_->status_ = CodecServer::CONFIGURED;
    ASSERT_EQ(server_->SetReclaimCallback([]() {}), AVCS_ERR_OK);
    ASSERT_TRUE(server_->reclaimRegistered_);

    int32_t ret = server_->SetReclaimCallback([]() {});
    EXPECT_EQ(ret, AVCS_ERR_INVALID_OPERATION);
    EXPECT_TRUE(server_->reclaimRegistered_);
}

/**
 * @tc.name: CodecServer_SetReclaimCallback_016
 * @tc.desc: 1. a registered instance is reset back to INITIALIZED
 *           2. Reset clears the registration, so the callback can be registered again
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimCodecServerTest, CodecServer_SetReclaimCallback_016, TestSize.Level1)
{
    server_->status_ = CodecServer::CONFIGURED;
    EXPECT_CALL(*codecBaseMock_, CodecBaseCtor()).Times(1);
    server_->codecBase_ = std::make_shared<CodecBase>();
    ASSERT_EQ(server_->SetReclaimCallback([]() {}), AVCS_ERR_OK);
    ASSERT_TRUE(server_->reclaimRegistered_);

    EXPECT_CALL(*codecBaseMock_, Reset()).Times(1).WillOnce(Return(AVCS_ERR_OK));
    ASSERT_EQ(server_->Reset(), AVCS_ERR_OK);
    EXPECT_EQ(server_->status_, CodecServer::INITIALIZED);
    EXPECT_FALSE(server_->reclaimRegistered_);

    int32_t ret = server_->SetReclaimCallback([]() {});
    EXPECT_EQ(ret, AVCS_ERR_OK);
    EXPECT_TRUE(server_->reclaimRegistered_);

    server_->codecBase_ = nullptr;
}

namespace {
struct ReclaimEventCapture {
    int32_t eventCount = 0;
    std::string trigger;
    std::string operation;
    bool result = false;
    pid_t pid = -1;
    int32_t appIndex = -1;
    bool hasTrigger = false;
    bool hasOperation = false;
    bool hasResult = false;
    bool hasPid = false;
    bool hasAppIndex = false;
};

std::shared_ptr<ReclaimEventCapture> CaptureNextReclaimEvent()
{
    auto capture = std::make_shared<ReclaimEventCapture>();
    StatisticsEventInfo::GetInstance().RegisterEventHook(StatisticsEventType::RECLAIM_INFO,
        [capture](const Media::Meta &eventMeta) {
            capture->eventCount++;
            capture->hasTrigger = eventMeta.GetData(EventInfoExtentedKey::RECLAIM_TRIGGER.data(), capture->trigger);
            capture->hasOperation = eventMeta.GetData(EventInfoExtentedKey::RECLAIM_OPERATION.data(),
                                                      capture->operation);
            capture->hasResult = eventMeta.GetData(EventInfoExtentedKey::RECLAIM_RESULT.data(), capture->result);
            capture->hasPid = eventMeta.GetData(Media::Tag::AV_CODEC_CALLER_PID, capture->pid);
            capture->hasAppIndex = eventMeta.GetData(EventInfoExtentedKey::APP_INDEX.data(), capture->appIndex);
            return true;
        });
    return capture;
}
} // namespace

class ReclaimReportEventTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp(void) override {}
    void TearDown(void) override
    {
        StatisticsEventInfo::GetInstance().RegisterEventHook(StatisticsEventType::RECLAIM_INFO,
            [](const Media::Meta &) { return true; });
    }
};

/**
 * @tc.name: ReclaimManager_ReportEventWithAppIndex_017
 * @tc.desc: appIndex >= 0 appends APP_INDEX to the reclaim event payload, while appIndex < 0
 *           reports the same event without APP_INDEX
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimReportEventTest, ReclaimManager_ReportEventWithAppIndex_017, TestSize.Level1)
{
    auto &reclaimManager = ReclaimManager::GetInstance();

    // appIndex >= 0: the branch under test appends APP_INDEX on top of the common reclaim fields
    auto withAppIndex = CaptureNextReclaimEvent();
    reclaimManager.ReportReclaimEvent(ReclaimManager::Trigger::CREATE_HW_OVER_LIMIT,
        ReclaimManager::Operation::INSTANCE_RECLAIM, true, REPORT_EVENT_TEST_CALLER_PID, REPORT_EVENT_TEST_APP_INDEX);
    ASSERT_EQ(1, withAppIndex->eventCount);
    EXPECT_TRUE(withAppIndex->hasTrigger);
    EXPECT_EQ("CreateOverLimit", withAppIndex->trigger);
    EXPECT_TRUE(withAppIndex->hasOperation);
    EXPECT_EQ("InstanceReclaim", withAppIndex->operation);
    EXPECT_TRUE(withAppIndex->hasResult);
    EXPECT_TRUE(withAppIndex->result);
    EXPECT_TRUE(withAppIndex->hasPid);
    EXPECT_EQ(REPORT_EVENT_TEST_CALLER_PID, withAppIndex->pid);
    EXPECT_TRUE(withAppIndex->hasAppIndex);
    EXPECT_EQ(REPORT_EVENT_TEST_APP_INDEX, withAppIndex->appIndex);

    // appIndex < 0: the same event is reported without APP_INDEX
    auto withoutAppIndex = CaptureNextReclaimEvent();
    reclaimManager.ReportReclaimEvent(ReclaimManager::Trigger::MEM_INSUFFICIENT,
        ReclaimManager::Operation::PROCESS_KILL, false, REPORT_EVENT_TEST_CALLER_PID, -1);
    ASSERT_EQ(1, withoutAppIndex->eventCount);
    EXPECT_FALSE(withoutAppIndex->hasAppIndex);
    EXPECT_TRUE(withoutAppIndex->hasPid);
    EXPECT_TRUE(withoutAppIndex->hasResult);
    EXPECT_FALSE(withoutAppIndex->result);
    EXPECT_EQ("MemInsufficient", withoutAppIndex->trigger);
    EXPECT_EQ("ProcessKill", withoutAppIndex->operation);
}

class ReclaimVictimReservationTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp(void) override {}
    void TearDown(void) override {}
};

/**
 * @tc.name: ReclaimManager_VictimReservationInvalidId_018
 * @tc.desc: instanceId == -1 never enters the reservation set, is never reported as reserved and
 *           cannot clear the reservation of a valid instance
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimVictimReservationTest, ReclaimManager_VictimReservationInvalidId_018, TestSize.Level1)
{
    auto &reclaimManager = ReclaimManager::GetInstance();
    reclaimManager.ClearVictimReservation(VALID_VICTIM_INSTANCE_ID);
    ASSERT_FALSE(reclaimManager.IsVictimReserved(VALID_VICTIM_INSTANCE_ID));

    // ReserveVictim(-1): early return, -1 is not a real instance and must not be recorded
    reclaimManager.ReserveVictim(INVALID_VICTIM_INSTANCE_ID);
    EXPECT_FALSE(reclaimManager.IsVictimReserved(INVALID_VICTIM_INSTANCE_ID));
    {
        std::lock_guard<std::mutex> lock(reclaimManager.evalGateMutex_);
        EXPECT_EQ(0u, reclaimManager.victimReservations_.count(INVALID_VICTIM_INSTANCE_ID));
    }

    // a valid reservation is still created and visible
    reclaimManager.ReserveVictim(VALID_VICTIM_INSTANCE_ID);
    EXPECT_TRUE(reclaimManager.IsVictimReserved(VALID_VICTIM_INSTANCE_ID));

    // ClearVictimReservation(-1): early return, the valid reservation is kept
    reclaimManager.ClearVictimReservation(INVALID_VICTIM_INSTANCE_ID);
    EXPECT_TRUE(reclaimManager.IsVictimReserved(VALID_VICTIM_INSTANCE_ID));

    // IsVictimReserved(-1): early return false even while another instance is reserved
    EXPECT_FALSE(reclaimManager.IsVictimReserved(INVALID_VICTIM_INSTANCE_ID));

    // the valid instance can still be cleared through the normal path
    reclaimManager.ClearVictimReservation(VALID_VICTIM_INSTANCE_ID);
    EXPECT_FALSE(reclaimManager.IsVictimReserved(VALID_VICTIM_INSTANCE_ID));
}

class ReclaimKillByPidTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp(void) override
    {
        AAFwk::AbilityManagerClientTest::ResetMock();
        Cleanup();
    }
    void TearDown(void) override
    {
        Cleanup();
        AAFwk::AbilityManagerClientTest::ResetMock();
    }

protected:
    static void AddExternalInstance(uint32_t instanceCount)
    {
        ExternalHDecInstances instances;
        instances.triggerPid = KILL_BY_PID_EXTERNAL_PID;
        instances.pids = {KILL_BY_PID_EXTERNAL_PID};
        instances.bundleNames = {KILL_BY_PID_BUNDLE_NAME};
        instances.appIndexes = {KILL_BY_PID_APP_INDEX};
        instances.instanceCounts = {instanceCount};
        AVCodecServerManager::GetInstance().UpdateExternalHwDecoderInstances(instances);
    }

    static void AddInternalInstance()
    {
        sptr<CodecServiceStub> stub = CodecServiceStub::Create(KILL_BY_PID_INSTANCE_ID);
        ASSERT_TRUE(stub != nullptr);
        sptr<IRemoteObject> object = stub->AsObject();
        ASSERT_TRUE(object != nullptr);

        InstanceInfo info;
        info.instanceId = KILL_BY_PID_INSTANCE_ID;
        info.caller.pid = KILL_BY_PID_INTERNAL_PID;
        info.codecType = AVCODEC_TYPE_VIDEO_DECODER;
        info.videoCodecType = VideoCodecType::DECODER_HARDWARE;
        info.isReclaimSubscribed = true;
        info.dmaUsage = KILL_BY_PID_DMA_USAGE;

        auto &mgr = AVCodecServerManager::GetInstance();
        std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
        mgr.codecStubMap_.emplace(KILL_BY_PID_INTERNAL_PID, std::make_pair(object, info));
    }

    static void Cleanup()
    {
        auto &mgr = AVCodecServerManager::GetInstance();
        mgr.UpdateExternalHwDecoderInstances(ExternalHDecInstances());
        mgr.DestroyStubObjectForPid(KILL_BY_PID_INTERNAL_PID);
    }

    static KillCandidate MakeExternalVictim()
    {
        KillCandidate victim;
        victim.pid = KILL_BY_PID_EXTERNAL_PID;
        victim.dmaUsage = KILL_BY_PID_DMA_USAGE;
        victim.priority = 500;
        victim.isExternal = true;
        victim.bundleName = KILL_BY_PID_BUNDLE_NAME;
        victim.appIndex = KILL_BY_PID_APP_INDEX;
        return victim;
    }

    static KillCandidate MakeInternalVictim()
    {
        KillCandidate victim;
        victim.pid = KILL_BY_PID_INTERNAL_PID;
        victim.dmaUsage = KILL_BY_PID_DMA_USAGE;
        victim.priority = 500;
        victim.isExternal = false;
        return victim;
    }
};

/**
 * @tc.name: ReclaimManager_KillExternalSuccess_019
 * @tc.desc: isExternal true and KillProcess() succeeds: the victim is killed by bundle name and
 *           app index, its external instances are dropped and the freed dma is reported
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimKillByPidTest, ReclaimManager_KillExternalSuccess_019, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    uint32_t beforeCount = mgr.CountTotalHwDec();
    AddExternalInstance(2);
    ASSERT_EQ(beforeCount + 2, mgr.CountTotalHwDec());

    AAFwk::AbilityManagerClientTest::SetKillProcessResult(AAFwk::AbilityManagerClientTest::KILL_PROCESS_OK);
    KillCandidate victim = MakeExternalVictim();
    uint32_t freedMem = 0;
    EXPECT_TRUE(ReclaimManager::GetInstance().KillByPid(victim, ReclaimManager::Trigger::MEM_INSUFFICIENT,
                                                        freedMem));
    EXPECT_EQ(KILL_BY_PID_DMA_USAGE, freedMem);
    // the external path kills by bundle name + app index, not by pid
    EXPECT_EQ(1, AAFwk::AbilityManagerClientTest::GetKillProcessCallCount());
    EXPECT_EQ(0, AAFwk::AbilityManagerClientTest::GetKillProcessWithReasonCallCount());
    EXPECT_EQ(std::string(KILL_BY_PID_BUNDLE_NAME), AAFwk::AbilityManagerClientTest::GetLastBundleName());
    EXPECT_EQ(KILL_BY_PID_APP_INDEX, AAFwk::AbilityManagerClientTest::GetLastAppIndex());
    // the killed process no longer holds any external hardware decoder instance
    EXPECT_EQ(beforeCount, mgr.CountTotalHwDec());
}

/**
 * @tc.name: ReclaimManager_KillExternalFailed_020
 * @tc.desc: isExternal true and KillProcess() fails: nothing is freed, the external instances of
 *           the victim are kept and false is returned
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimKillByPidTest, ReclaimManager_KillExternalFailed_020, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    uint32_t beforeCount = mgr.CountTotalHwDec();
    AddExternalInstance(2);
    ASSERT_EQ(beforeCount + 2, mgr.CountTotalHwDec());

    AAFwk::AbilityManagerClientTest::SetKillProcessResult(AAFwk::AbilityManagerClientTest::KILL_PROCESS_FAILED);
    KillCandidate victim = MakeExternalVictim();
    uint32_t freedMem = KILL_BY_PID_UNTOUCHED_FREED_MEM;
    EXPECT_FALSE(ReclaimManager::GetInstance().KillByPid(victim, ReclaimManager::Trigger::MEM_INSUFFICIENT,
                                                         freedMem));
    EXPECT_EQ(KILL_BY_PID_UNTOUCHED_FREED_MEM, freedMem);
    EXPECT_EQ(beforeCount + 2, mgr.CountTotalHwDec());
    EXPECT_EQ(1, AAFwk::AbilityManagerClientTest::GetKillProcessCallCount());
    EXPECT_EQ(0, AAFwk::AbilityManagerClientTest::GetKillProcessWithReasonCallCount());
}

/**
 * @tc.name: ReclaimManager_KillInternalSuccess_021
 * @tc.desc: isExternal false and KillProcessWithReason() succeeds: the victim is killed by pid, its
 *           stubs are destroyed and the freed dma is reported
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimKillByPidTest, ReclaimManager_KillInternalSuccess_021, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    AddInternalInstance();
    ASSERT_TRUE(mgr.GetInstanceInfoByInstanceId(KILL_BY_PID_INSTANCE_ID).has_value());

    AAFwk::AbilityManagerClientTest::SetKillProcessWithReasonResult(
        AAFwk::AbilityManagerClientTest::KILL_PROCESS_OK);
    KillCandidate victim = MakeInternalVictim();
    uint32_t freedMem = 0;
    EXPECT_TRUE(ReclaimManager::GetInstance().KillByPid(victim, ReclaimManager::Trigger::CREATE_HW_OVER_LIMIT,
                                                        freedMem));
    EXPECT_EQ(KILL_BY_PID_DMA_USAGE, freedMem);
    // the internal path kills by pid, the bundle based interface is not used
    EXPECT_EQ(1, AAFwk::AbilityManagerClientTest::GetKillProcessWithReasonCallCount());
    EXPECT_EQ(0, AAFwk::AbilityManagerClientTest::GetKillProcessCallCount());
    EXPECT_EQ(KILL_BY_PID_INTERNAL_PID, AAFwk::AbilityManagerClientTest::GetLastKilledPid());
    // the stubs owned by the killed pid are destroyed
    EXPECT_FALSE(mgr.GetInstanceInfoByInstanceId(KILL_BY_PID_INSTANCE_ID).has_value());
}

/**
 * @tc.name: ReclaimManager_KillInternalFailed_022
 * @tc.desc: isExternal false and KillProcessWithReason() fails: nothing is freed, the stubs of the
 *           victim are kept and false is returned
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimKillByPidTest, ReclaimManager_KillInternalFailed_022, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    AddInternalInstance();
    ASSERT_TRUE(mgr.GetInstanceInfoByInstanceId(KILL_BY_PID_INSTANCE_ID).has_value());

    AAFwk::AbilityManagerClientTest::SetKillProcessWithReasonResult(
        AAFwk::AbilityManagerClientTest::KILL_PROCESS_FAILED);
    KillCandidate victim = MakeInternalVictim();
    uint32_t freedMem = KILL_BY_PID_UNTOUCHED_FREED_MEM;
    EXPECT_FALSE(ReclaimManager::GetInstance().KillByPid(victim, ReclaimManager::Trigger::CREATE_HW_OVER_LIMIT,
                                                         freedMem));
    EXPECT_EQ(KILL_BY_PID_UNTOUCHED_FREED_MEM, freedMem);
    EXPECT_TRUE(mgr.GetInstanceInfoByInstanceId(KILL_BY_PID_INSTANCE_ID).has_value());
    EXPECT_EQ(1, AAFwk::AbilityManagerClientTest::GetKillProcessWithReasonCallCount());
    EXPECT_EQ(0, AAFwk::AbilityManagerClientTest::GetKillProcessCallCount());
}

class ServerManagerInstanceInfoTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp(void) override
    {
        Cleanup();
    }
    void TearDown(void) override
    {
        Cleanup();
    }

protected:
    static void AddInstance(int32_t instanceId, uint32_t dmaUsage, bool subscribed)
    {
        sptr<CodecServiceStub> stub = CodecServiceStub::Create(instanceId);
        ASSERT_TRUE(stub != nullptr);
        sptr<IRemoteObject> object = stub->AsObject();
        ASSERT_TRUE(object != nullptr);

        InstanceInfo info;
        info.instanceId = instanceId;
        info.caller.pid = SERVER_MANAGER_TEST_PID;
        info.codecType = AVCODEC_TYPE_VIDEO_DECODER;
        info.videoCodecType = VideoCodecType::DECODER_HARDWARE;
        info.isReclaimSubscribed = subscribed;
        info.dmaUsage = dmaUsage;

        auto &mgr = AVCodecServerManager::GetInstance();
        std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
        mgr.codecStubMap_.emplace(SERVER_MANAGER_TEST_PID, std::make_pair(object, info));
    }

    static void Cleanup()
    {
        AVCodecServerManager::GetInstance().DestroyStubObjectForPid(SERVER_MANAGER_TEST_PID);
    }
};

/**
 * @tc.name: ServerManager_SetReclaimSubscribed_Branches_023
 * @tc.desc: 1. an unknown instance id makes the scan skip every entry and report not found
 *           2. the matching entry is marked as subscribed, the other instance is untouched
 * @tc.type: FUNC
 */
HWTEST_F(ServerManagerInstanceInfoTest, ServerManager_SetReclaimSubscribed_Branches_023, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    constexpr int32_t targetInstanceId = SERVER_MANAGER_FIRST_INSTANCE_ID;
    constexpr int32_t otherInstanceId = SERVER_MANAGER_FIRST_INSTANCE_ID + 1;
    AddInstance(targetInstanceId, 100, false);
    AddInstance(otherInstanceId, 200, false);

    // instanceId differs for every entry: continue on each of them and no instance is subscribed
    int32_t ret = mgr.SetReclaimSubscribed(SERVER_MANAGER_UNKNOWN_INSTANCE_ID);
    EXPECT_EQ(ret, AVCS_ERR_INVALID_OPERATION);
    auto targetInfo = mgr.GetInstanceInfoByInstanceId(targetInstanceId);
    ASSERT_TRUE(targetInfo.has_value());
    EXPECT_FALSE(targetInfo->isReclaimSubscribed);
    auto otherInfo = mgr.GetInstanceInfoByInstanceId(otherInstanceId);
    ASSERT_TRUE(otherInfo.has_value());
    EXPECT_FALSE(otherInfo->isReclaimSubscribed);

    // instanceId matches: the instance is marked as subscribed, the other instance stays untouched
    ret = mgr.SetReclaimSubscribed(targetInstanceId);
    EXPECT_EQ(ret, AVCS_ERR_OK);
    targetInfo = mgr.GetInstanceInfoByInstanceId(targetInstanceId);
    ASSERT_TRUE(targetInfo.has_value());
    EXPECT_TRUE(targetInfo->isReclaimSubscribed);
    otherInfo = mgr.GetInstanceInfoByInstanceId(otherInstanceId);
    ASSERT_TRUE(otherInfo.has_value());
    EXPECT_FALSE(otherInfo->isReclaimSubscribed);
}

/**
 * @tc.name: ServerManager_UpdateInstanceDmaUsage_Branches_024
 * @tc.desc: 1. an unknown instance id makes the scan skip every entry, nothing is updated
 *           2. an unchanged dma usage makes the matched entry return early
 *           3. a changed dma usage updates the matched entry, the other instance is untouched
 * @tc.type: FUNC
 */
HWTEST_F(ServerManagerInstanceInfoTest, ServerManager_UpdateInstanceDmaUsage_Branches_024, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    constexpr int32_t targetInstanceId = SERVER_MANAGER_FIRST_INSTANCE_ID + 2;
    constexpr int32_t otherInstanceId = SERVER_MANAGER_FIRST_INSTANCE_ID + 3;
    constexpr uint32_t targetDma = 300;
    constexpr uint32_t otherDma = 400;
    constexpr uint32_t updatedDma = 600;
    AddInstance(targetInstanceId, targetDma, true);
    AddInstance(otherInstanceId, otherDma, true);

    // instanceId differs for every entry: continue on each of them and no instance is updated
    mgr.UpdateInstanceDmaUsage(SERVER_MANAGER_UNKNOWN_INSTANCE_ID, 500);
    auto targetInfo = mgr.GetInstanceInfoByInstanceId(targetInstanceId);
    ASSERT_TRUE(targetInfo.has_value());
    EXPECT_EQ(targetInfo->dmaUsage, targetDma);
    auto otherInfo = mgr.GetInstanceInfoByInstanceId(otherInstanceId);
    ASSERT_TRUE(otherInfo.has_value());
    EXPECT_EQ(otherInfo->dmaUsage, otherDma);

    // dma usage equals the stored one: return early, the stored value is kept
    mgr.UpdateInstanceDmaUsage(targetInstanceId, targetDma);
    targetInfo = mgr.GetInstanceInfoByInstanceId(targetInstanceId);
    ASSERT_TRUE(targetInfo.has_value());
    EXPECT_EQ(targetInfo->dmaUsage, targetDma);
    otherInfo = mgr.GetInstanceInfoByInstanceId(otherInstanceId);
    ASSERT_TRUE(otherInfo.has_value());
    EXPECT_EQ(otherInfo->dmaUsage, otherDma);

    // dma usage changed: the matched instance is updated, the other instance stays untouched
    mgr.UpdateInstanceDmaUsage(targetInstanceId, updatedDma);
    targetInfo = mgr.GetInstanceInfoByInstanceId(targetInstanceId);
    ASSERT_TRUE(targetInfo.has_value());
    EXPECT_EQ(targetInfo->dmaUsage, updatedDma);
    otherInfo = mgr.GetInstanceInfoByInstanceId(otherInstanceId);
    ASSERT_TRUE(otherInfo.has_value());
    EXPECT_EQ(otherInfo->dmaUsage, otherDma);
}

class ServerManagerExternalInstanceTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp(void) override
    {
        ClearExternalInstances();
    }
    void TearDown(void) override
    {
        ClearExternalInstances();
    }

protected:
    struct ExternalInstanceSpec {
        pid_t pid;
        std::string bundleName;
        int32_t appIndex;
        uint32_t count;
    };

    static void SetExternalInstances(const std::vector<ExternalInstanceSpec> &specs)
    {
        ExternalHDecInstances instances;
        for (const auto &spec : specs) {
            instances.triggerPid = spec.pid;
            instances.pids.push_back(spec.pid);
            instances.bundleNames.push_back(spec.bundleName);
            instances.appIndexes.push_back(spec.appIndex);
            instances.instanceCounts.push_back(spec.count);
        }
        AVCodecServerManager::GetInstance().UpdateExternalHwDecoderInstances(instances);
    }

    static void ClearExternalInstances()
    {
        AVCodecServerManager::GetInstance().UpdateExternalHwDecoderInstances(ExternalHDecInstances());
    }
};

/**
 * @tc.name: ServerManager_RemoveExternalHwDecoderInstances_025
 * @tc.desc: 1. an empty holder map is a no-op
 *           2. bundle name and app index both match: only that holder is erased
 *           3. a different bundle name or a different app index keeps every holder
 *           4. the remaining holders are erased one by one until the map is empty
 * @tc.type: FUNC
 */
HWTEST_F(ServerManagerExternalInstanceTest, ServerManager_RemoveExternalHwDecoderInstances_025,
         TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    uint32_t beforeCount = mgr.CountTotalHwDec();

    // empty holder map: the loop is not entered and nothing changes
    mgr.RemoveExternalHwDecoderInstances(EXTERNAL_BUNDLE_A, EXTERNAL_APP_INDEX_A);
    EXPECT_EQ(beforeCount, mgr.CountTotalHwDec());

    // two holders of bundle A with different app indexes, plus one holder of bundle B
    SetExternalInstances({
        {EXTERNAL_INSTANCE_PID_BASE, EXTERNAL_BUNDLE_A, EXTERNAL_APP_INDEX_A, 2},
        {EXTERNAL_INSTANCE_PID_BASE + 1, EXTERNAL_BUNDLE_B, EXTERNAL_APP_INDEX_A, 3},
        {EXTERNAL_INSTANCE_PID_BASE + 2, EXTERNAL_BUNDLE_A, EXTERNAL_APP_INDEX_B, 4},
    });
    ASSERT_EQ(beforeCount + 9, mgr.CountTotalHwDec());

    // bundle name and app index both match: only the holder with 2 instances is erased
    mgr.RemoveExternalHwDecoderInstances(EXTERNAL_BUNDLE_A, EXTERNAL_APP_INDEX_A);
    EXPECT_EQ(beforeCount + 7, mgr.CountTotalHwDec());
    {
        std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
        EXPECT_EQ(2u, mgr.externalHwDecoderInstances_.size());
    }

    // no holder uses this bundle name: nothing is erased
    mgr.RemoveExternalHwDecoderInstances(EXTERNAL_BUNDLE_UNKNOWN, EXTERNAL_APP_INDEX_A);
    EXPECT_EQ(beforeCount + 7, mgr.CountTotalHwDec());

    // bundle name matches but the app index differs: nothing is erased
    mgr.RemoveExternalHwDecoderInstances(EXTERNAL_BUNDLE_A, EXTERNAL_APP_INDEX_B + 1);
    EXPECT_EQ(beforeCount + 7, mgr.CountTotalHwDec());

    // the remaining holders can still be erased one by one
    mgr.RemoveExternalHwDecoderInstances(EXTERNAL_BUNDLE_B, EXTERNAL_APP_INDEX_A);
    EXPECT_EQ(beforeCount + 4, mgr.CountTotalHwDec());
    mgr.RemoveExternalHwDecoderInstances(EXTERNAL_BUNDLE_A, EXTERNAL_APP_INDEX_B);
    EXPECT_EQ(beforeCount, mgr.CountTotalHwDec());
    {
        std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
        EXPECT_EQ(0u, mgr.externalHwDecoderInstances_.size());
    }
}

class ServerManagerKillOwnerTest : public ServerManagerExternalInstanceTest {
public:
    void SetUp(void) override
    {
        ServerManagerExternalInstanceTest::SetUp();
        CleanupLocalInstances();
    }
    void TearDown(void) override
    {
        CleanupLocalInstances();
        ServerManagerExternalInstanceTest::TearDown();
    }

protected:
    static void AddLocalInstance(pid_t pid, int32_t instanceId, VideoCodecType videoCodecType, uint32_t dmaUsage)
    {
        sptr<CodecServiceStub> stub = CodecServiceStub::Create(instanceId);
        ASSERT_TRUE(stub != nullptr);
        sptr<IRemoteObject> object = stub->AsObject();
        ASSERT_TRUE(object != nullptr);

        InstanceInfo info;
        info.instanceId = instanceId;
        info.caller.pid = pid;
        info.codecType = (videoCodecType == VideoCodecType::ENCODER_HARDWARE ||
                         videoCodecType == VideoCodecType::ENCODER_SOFTWARE)
                             ? AVCODEC_TYPE_VIDEO_ENCODER
                             : AVCODEC_TYPE_VIDEO_DECODER;
        info.videoCodecType = videoCodecType;
        info.isReclaimSubscribed = true;
        info.dmaUsage = dmaUsage;

        auto &mgr = AVCodecServerManager::GetInstance();
        std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
        mgr.codecStubMap_.emplace(pid, std::make_pair(object, info));
    }

    static void CleanupLocalInstances()
    {
        auto &mgr = AVCodecServerManager::GetInstance();
        for (pid_t pid : {KILL_OWNER_PID_A, KILL_OWNER_PID_B}) {
            mgr.DestroyStubObjectForPid(pid);
        }
    }
};

/**
 * @tc.name: ServerManager_CollectKillOwners_Branches_026
 * @tc.desc: 1. two hardware decoders of one pid create one owner and accumulate their dma usage
 *           2. software decoders and encoders are skipped by the hardware filter
 *           3. an external holder of a pid that already owns a local instance is ignored
 *           4. an external holder without local instance becomes an external owner with dma usage 0
 * @tc.type: FUNC
 */
HWTEST_F(ServerManagerKillOwnerTest, ServerManager_CollectKillOwners_Branches_026, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    uint32_t beforeCount = mgr.CountTotalHwDec();
    AddLocalInstance(KILL_OWNER_PID_A, KILL_OWNER_FIRST_INSTANCE_ID, VideoCodecType::DECODER_HARDWARE, 100);
    AddLocalInstance(KILL_OWNER_PID_A, KILL_OWNER_FIRST_INSTANCE_ID + 1, VideoCodecType::DECODER_HARDWARE, 300);
    AddLocalInstance(KILL_OWNER_PID_B, KILL_OWNER_FIRST_INSTANCE_ID + 2, VideoCodecType::DECODER_SOFTWARE, 500);
    AddLocalInstance(KILL_OWNER_PID_B, KILL_OWNER_FIRST_INSTANCE_ID + 3, VideoCodecType::ENCODER_HARDWARE, 700);
    ASSERT_EQ(beforeCount + 2, mgr.CountTotalHwDec());

    SetExternalInstances({
        {KILL_OWNER_PID_A, KILL_OWNER_BUNDLE_A, KILL_OWNER_APP_INDEX, 2},
        {KILL_OWNER_PID_B, KILL_OWNER_BUNDLE_B, KILL_OWNER_APP_INDEX, 1},
    });

    auto owners = mgr.CollectKillOwners();
    std::map<pid_t, KillCandidate> byPid;
    for (const auto &owner : owners) {
        byPid[owner.pid] = owner;
    }
    ASSERT_EQ(2u, byPid.size());

    // pid A: only the two hardware decoders are summed up, the external holder is ignored
    auto iterA = byPid.find(KILL_OWNER_PID_A);
    ASSERT_NE(iterA, byPid.end());
    EXPECT_EQ(400u, iterA->second.dmaUsage);
    EXPECT_FALSE(iterA->second.isExternal);
    EXPECT_TRUE(iterA->second.bundleName.empty());

    // pid B: the filtered local instances are not counted, the external holder carries the bundle info
    auto iterB = byPid.find(KILL_OWNER_PID_B);
    ASSERT_NE(iterB, byPid.end());
    EXPECT_EQ(0u, iterB->second.dmaUsage);
    EXPECT_TRUE(iterB->second.isExternal);
    EXPECT_EQ(std::string(KILL_OWNER_BUNDLE_B), iterB->second.bundleName);
    EXPECT_EQ(KILL_OWNER_APP_INDEX, iterB->second.appIndex);
}

class ServerManagerExternalKillCandidateTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp(void) override {}
    void TearDown(void) override {}
};

/**
 * @tc.name: ServerManager_AppendExternalKillCandidates_Branches_027
 * @tc.desc: 1. local owners, owner processes without priority and owners below the trigger priority or below
 *              the kill threshold are skipped
 *           2. one clone is represented by its highest priority owner, the clone owned by the trigger is
 *              skipped
 *           3. requireNonZeroDma drops every external candidate
 * @tc.type: FUNC
 */
HWTEST_F(ServerManagerExternalKillCandidateTest, ServerManager_AppendExternalKillCandidates_Branches_027,
         TestSize.Level1)
{
    auto makeOwner = [](pid_t pid, const std::string &bundleName, int32_t appIndex, bool isExternal) {
        KillCandidate owner;
        owner.pid = pid;
        owner.isExternal = isExternal;
        owner.bundleName = bundleName;
        owner.appIndex = appIndex;
        return owner;
    };
    std::vector<KillCandidate> owners = {
        makeOwner(EXT_KILL_TRIGGER_PID + 1, "", -1, false),              // local owner: not handled here
        makeOwner(EXT_KILL_TRIGGER_PID, "bundle.trigger", 0, true),      // clone of the trigger process
        makeOwner(EXT_KILL_TRIGGER_PID + 2, "bundle.trigger", 0, true),  // same clone as the trigger
        makeOwner(EXT_KILL_TRIGGER_PID + 3, "bundle.one", 1, true),      // creates the clone
        makeOwner(EXT_KILL_TRIGGER_PID + 4, "bundle.one", 1, true),      // higher priority: takes the clone
        makeOwner(EXT_KILL_TRIGGER_PID + 5, "bundle.one", 1, true),      // lower priority: ignored
        makeOwner(EXT_KILL_TRIGGER_PID + 6, "bundle.two", 2, true),      // no priority entry
        makeOwner(EXT_KILL_TRIGGER_PID + 7, "bundle.three", 3, true),    // below the kill threshold (250)
        makeOwner(EXT_KILL_TRIGGER_PID + 8, "bundle.four", 4, true),     // equals the trigger priority
    };
    std::unordered_map<pid_t, int32_t> prioMap = {
        {EXT_KILL_TRIGGER_PID, EXT_KILL_TRIGGER_PRIO},
        {EXT_KILL_TRIGGER_PID + 2, 500},
        {EXT_KILL_TRIGGER_PID + 3, 500},
        {EXT_KILL_TRIGGER_PID + 4, 400},
        {EXT_KILL_TRIGGER_PID + 5, 600},
        {EXT_KILL_TRIGGER_PID + 7, 100},
        {EXT_KILL_TRIGGER_PID + 8, EXT_KILL_TRIGGER_PRIO},
    };
    auto &mgr = AVCodecServerManager::GetInstance();

    // only the clone of bundle.one survives, represented by its highest priority owner
    std::vector<KillCandidate> cands;
    mgr.AppendExternalKillCandidates(EXT_KILL_TRIGGER_PID, EXT_KILL_TRIGGER_PRIO, owners, prioMap, false, cands);
    ASSERT_EQ(1u, cands.size());
    EXPECT_EQ(EXT_KILL_TRIGGER_PID + 4, cands[0].pid);
    EXPECT_EQ(400, cands[0].priority);
    EXPECT_TRUE(cands[0].isExternal);
    EXPECT_EQ(std::string("bundle.one"), cands[0].bundleName);
    EXPECT_EQ(1, cands[0].appIndex);

    // external owners never report a dma usage, so requireNonZeroDma drops all of them
    cands.clear();
    mgr.AppendExternalKillCandidates(EXT_KILL_TRIGGER_PID, EXT_KILL_TRIGGER_PRIO, owners, prioMap, true, cands);
    EXPECT_TRUE(cands.empty());
}

/**
 * @tc.name: ServerManager_UpdateInstanceInitInfo_Branches_028
 * @tc.desc: 1. the matching instance copies the caller, codec name and codec type, the other instance is
 *              untouched
 *           2. an unknown instance id skips every entry and updates nothing
 * @tc.type: FUNC
 */
HWTEST_F(ServerManagerInstanceInfoTest, ServerManager_UpdateInstanceInitInfo_Branches_028, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    constexpr int32_t targetInstanceId = SERVER_MANAGER_FIRST_INSTANCE_ID + 4;
    constexpr int32_t otherInstanceId = SERVER_MANAGER_FIRST_INSTANCE_ID + 5;
    AddInstance(targetInstanceId, 100, false);
    AddInstance(otherInstanceId, 200, false);

    CallerInfo caller;
    caller.pid = 7001;
    caller.uid = 1001;
    caller.processName = "reclaim.caller";
    CallerInfo forwardCaller;
    forwardCaller.pid = 7002;
    forwardCaller.uid = 1002;
    forwardCaller.processName = "reclaim.forward.caller";
    const std::string codecName = "video.H.Decoder.Name.03";

    // instanceId matches: the whole init info is copied to that instance
    mgr.UpdateInstanceInitInfo(targetInstanceId, caller, forwardCaller, AVCODEC_TYPE_VIDEO_ENCODER, codecName,
                               VideoCodecType::ENCODER_HARDWARE);
    auto targetInfo = mgr.GetInstanceInfoByInstanceId(targetInstanceId);
    ASSERT_TRUE(targetInfo.has_value());
    EXPECT_EQ(caller.pid, targetInfo->caller.pid);
    EXPECT_EQ(caller.uid, targetInfo->caller.uid);
    EXPECT_EQ(caller.processName, targetInfo->caller.processName);
    EXPECT_EQ(forwardCaller.pid, targetInfo->forwardCaller.pid);
    EXPECT_EQ(forwardCaller.uid, targetInfo->forwardCaller.uid);
    EXPECT_EQ(forwardCaller.processName, targetInfo->forwardCaller.processName);
    EXPECT_EQ(AVCODEC_TYPE_VIDEO_ENCODER, targetInfo->codecType);
    EXPECT_EQ(codecName, targetInfo->codecName);
    EXPECT_EQ(VideoCodecType::ENCODER_HARDWARE, targetInfo->videoCodecType);

    // the other instance is not touched
    auto otherInfo = mgr.GetInstanceInfoByInstanceId(otherInstanceId);
    ASSERT_TRUE(otherInfo.has_value());
    EXPECT_EQ(SERVER_MANAGER_TEST_PID, otherInfo->caller.pid);
    EXPECT_TRUE(otherInfo->codecName.empty());

    // instanceId differs for every entry: nothing is updated
    mgr.UpdateInstanceInitInfo(SERVER_MANAGER_UNKNOWN_INSTANCE_ID, caller, forwardCaller,
                               AVCODEC_TYPE_VIDEO_DECODER, "video.H.Decoder.Name.04",
                               VideoCodecType::DECODER_SOFTWARE);
    targetInfo = mgr.GetInstanceInfoByInstanceId(targetInstanceId);
    ASSERT_TRUE(targetInfo.has_value());
    EXPECT_EQ(AVCODEC_TYPE_VIDEO_ENCODER, targetInfo->codecType);
    EXPECT_EQ(codecName, targetInfo->codecName);
}

CapabilityData MakeHwCapability(int32_t maxInstance)
{
    CapabilityData cap;
    cap.codecName = "OMX.test.video.decoder.avc";
    cap.codecType = AVCodecType::AVCODEC_TYPE_VIDEO_DECODER;
    cap.mimeType = "video/avc";
    cap.isVendor = true;
    cap.maxInstance = maxInstance;
    return cap;
}

class ReclaimCreateOverLimitTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp(void) override
    {
        ReclaimTestMock::ResetDetachedTaskMock();
        Memory::MemMgrClientTest::ResetMock();
        CodecAbilitySingleton::ClearTestCapabilityArray();
        RemoveTestInstances();
        codecBaseMock_ = std::make_shared<CodecBaseMock>();
        CodecBase::RegisterMock(codecBaseMock_);
    }

    void TearDown(void) override
    {
        CodecAbilitySingleton::ClearTestVideoCodecType();
        codecBaseMock_ = nullptr;
        RemoveTestInstances();
        CodecAbilitySingleton::ClearTestCapabilityArray();
    }

protected:
    static void AddInstance(int32_t instanceId, pid_t pid, VideoCodecType videoCodecType, bool subscribed,
                            uint32_t dmaUsage)
    {
        sptr<CodecServiceStub> stub = CodecServiceStub::Create(instanceId);
        ASSERT_TRUE(stub != nullptr);
        sptr<IRemoteObject> object = stub->AsObject();
        ASSERT_TRUE(object != nullptr);

        InstanceInfo info;
        info.instanceId = instanceId;
        info.caller.pid = pid;
        info.codecType = (videoCodecType == VideoCodecType::ENCODER_HARDWARE ||
                         videoCodecType == VideoCodecType::ENCODER_SOFTWARE)
                             ? AVCODEC_TYPE_VIDEO_ENCODER
                             : AVCODEC_TYPE_VIDEO_DECODER;
        info.videoCodecType = videoCodecType;
        info.isReclaimSubscribed = subscribed;
        info.dmaUsage = dmaUsage;

        auto &mgr = AVCodecServerManager::GetInstance();
        std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
        mgr.codecStubMap_.emplace(pid, std::make_pair(object, info));
    }

    static bool HasInstance(int32_t instanceId)
    {
        return AVCodecServerManager::GetInstance().GetInstanceInfoByInstanceId(instanceId).has_value();
    }

    static void RemoveTestInstances()
    {
        AVCodecServerManager::GetInstance().DestroyStubObjectForPid(CREATE_HW_TEST_OTHER_PID);
    }

    // The video codec type reported for every codec name decides the second condition of the gate.
    static void InjectVideoCodecType(VideoCodecType videoCodecType)
    {
        CodecAbilitySingleton::SetTestVideoCodecType(static_cast<int32_t>(videoCodecType));
    }

    // 10 live hardware decoders are one more than the truncated high watermark of hwCap = 10.
    static void FillHwDecodersOverHighWatermark()
    {
        CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(CREATE_HW_TEST_HW_CAP)});
        for (int32_t i = 0; i < CREATE_HW_TEST_HW_CAP; ++i) {
            AddInstance(CREATE_HW_TEST_FIRST_INSTANCE_ID + i, CREATE_HW_TEST_OTHER_PID,
                        VideoCodecType::DECODER_HARDWARE, true, CREATE_HW_TEST_DMA_BASE + static_cast<uint32_t>(i));
        }
        ASSERT_EQ(static_cast<uint32_t>(CREATE_HW_TEST_HW_CAP),
                  AVCodecServerManager::GetInstance().CountTotalHwDec());
    }

    void ExpectCreateHCodecAndInit(const std::string &codecName)
    {
        EXPECT_CALL(*codecBaseMock_, CodecBaseCtor()).Times(1);
        EXPECT_CALL(*codecBaseMock_, GetHCapabilityList()).Times(AtLeast(1))
            .WillRepeatedly(Return(RetAndCaps(AVCS_ERR_OK, HCODEC_CAPS)));
        EXPECT_CALL(*codecBaseMock_, GetFCapabilityList()).Times(AtLeast(1))
            .WillRepeatedly(Return(RetAndCaps(AVCS_ERR_OK, {})));
        EXPECT_CALL(*codecBaseMock_, CreateHCodecByName(codecName)).Times(1)
            .WillOnce(Return(std::make_shared<CodecBase>()));
        EXPECT_CALL(*codecBaseMock_, Init()).Times(1).WillOnce(Return(AVCS_ERR_OK));
        EXPECT_CALL(*codecBaseMock_, SetCallback(std::shared_ptr<MediaCodecCallback>(nullptr))).Times(1)
            .WillOnce(Return(AVCS_ERR_OK));
        EXPECT_CALL(*codecBaseMock_, Release()).Times(AnyNumber()).WillRepeatedly(Return(AVCS_ERR_OK));
    }

    std::shared_ptr<CodecServer> CreateAndInitServer(AVCodecType type, const std::string &codecName)
    {
        auto server = std::static_pointer_cast<CodecServer>(CodecServer::Create(CREATE_HW_TEST_INSTANCE_ID));
        if (server == nullptr) {
            return nullptr;
        }
        Media::Meta callerInfo;
        // The trigger process of the reclaim evaluation is the caller pid of this instance, i.e. getpid().
        if (server->Init(type, false, codecName, callerInfo) != AVCS_ERR_OK) {
            return nullptr;
        }
        return server;
    }

    // The evaluation dispatched by Init() runs on a detached thread, wait for its end state.
    static bool WaitTotalHwDec(uint32_t expected)
    {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(CREATE_HW_TEST_ASYNC_TIMEOUT_MS);
        while (std::chrono::steady_clock::now() < deadline) {
            if (AVCodecServerManager::GetInstance().CountTotalHwDec() == expected) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return AVCodecServerManager::GetInstance().CountTotalHwDec() == expected;
    }

    static void SettleAsyncEvaluate()
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(CREATE_HW_TEST_SETTLE_MS));
    }

    static bool AllHwDecodersAlive()
    {
        for (int32_t i = 0; i < CREATE_HW_TEST_HW_CAP; ++i) {
            if (!HasInstance(CREATE_HW_TEST_FIRST_INSTANCE_ID + i)) {
                return false;
            }
        }
        return true;
    }

    std::shared_ptr<CodecBaseMock> codecBaseMock_ = nullptr;
};
/**
 * @tc.name: ReclaimCreate_HwDecoderInitTriggersReclaim_035
 * @tc.desc: codecType == video decoder and vcodecType == hardware: Init dispatches the create-time
 *           reclaim, the async evaluation reclaims candidates down to the low watermark
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimCreateOverLimitTest, ReclaimCreate_HwDecoderInitTriggersReclaim_035, TestSize.Level1)
{
    InjectVideoCodecType(VideoCodecType::DECODER_HARDWARE);
    FillHwDecodersOverHighWatermark();
    ExpectCreateHCodecAndInit(HW_DECODER_NAME);

    auto server = CreateAndInitServer(AVCODEC_TYPE_VIDEO_DECODER, HW_DECODER_NAME);
    ASSERT_NE(nullptr, server);
    EXPECT_EQ(AVCODEC_TYPE_VIDEO_DECODER, server->codecType_);
    EXPECT_EQ(VideoCodecType::DECODER_HARDWARE, server->vcodecType_);

    EXPECT_TRUE(WaitTotalHwDec(CREATE_HW_TEST_LOW_WATERMARK));
    // Candidates are sorted by process priority then dma usage: the two largest dma go first
    EXPECT_FALSE(HasInstance(CREATE_HW_TEST_FIRST_INSTANCE_ID + CREATE_HW_TEST_HW_CAP - 1));
    EXPECT_FALSE(HasInstance(CREATE_HW_TEST_FIRST_INSTANCE_ID + CREATE_HW_TEST_HW_CAP - 2));
    EXPECT_TRUE(HasInstance(CREATE_HW_TEST_FIRST_INSTANCE_ID));
}

/**
 * @tc.name: ReclaimCreate_SoftDecoderNoReclaim_036
 * @tc.desc: codecType == video decoder, vcodecType == software: the gate short-circuits on the
 *           second condition, Init dispatches no reclaim evaluation
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimCreateOverLimitTest, ReclaimCreate_SoftDecoderNoReclaim_036, TestSize.Level1)
{
    InjectVideoCodecType(VideoCodecType::DECODER_SOFTWARE);
    FillHwDecodersOverHighWatermark();
    ExpectCreateHCodecAndInit(HW_DECODER_NAME);

    auto server = CreateAndInitServer(AVCODEC_TYPE_VIDEO_DECODER, HW_DECODER_NAME);
    ASSERT_NE(nullptr, server);
    EXPECT_EQ(AVCODEC_TYPE_VIDEO_DECODER, server->codecType_);
    EXPECT_EQ(VideoCodecType::DECODER_SOFTWARE, server->vcodecType_);

    SettleAsyncEvaluate();
    // Above the watermark without the trigger: no candidate may be reclaimed
    EXPECT_EQ(static_cast<uint32_t>(CREATE_HW_TEST_HW_CAP),
              AVCodecServerManager::GetInstance().CountTotalHwDec());
    EXPECT_TRUE(AllHwDecodersAlive());
}

/**
 * @tc.name: ReclaimCreate_EncoderHwTypeNoReclaim_037
 * @tc.desc: codecType == video encoder, vcodecType == hardware decoder type: the gate short-circuits
 *           on the first condition, Init dispatches no reclaim evaluation
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimCreateOverLimitTest, ReclaimCreate_EncoderHwTypeNoReclaim_037, TestSize.Level1)
{
    InjectVideoCodecType(VideoCodecType::DECODER_HARDWARE);
    FillHwDecodersOverHighWatermark();
    ExpectCreateHCodecAndInit(HW_ENCODER_NAME);

    auto server = CreateAndInitServer(AVCODEC_TYPE_VIDEO_ENCODER, HW_ENCODER_NAME);
    ASSERT_NE(nullptr, server);
    EXPECT_EQ(AVCODEC_TYPE_VIDEO_ENCODER, server->codecType_);
    EXPECT_EQ(VideoCodecType::DECODER_HARDWARE, server->vcodecType_);

    SettleAsyncEvaluate();
    // Above the watermark without the trigger: no candidate may be reclaimed
    EXPECT_EQ(static_cast<uint32_t>(CREATE_HW_TEST_HW_CAP),
              AVCodecServerManager::GetInstance().CountTotalHwDec());
    EXPECT_TRUE(AllHwDecodersAlive());
}

/**
 * @tc.name: ReclaimCreate_EncoderSwTypeNoReclaim_038
 * @tc.desc: codecType == video encoder, vcodecType == software: both conditions are false, Init
 *           dispatches no reclaim evaluation
 * @tc.type: FUNC
 */
HWTEST_F(ReclaimCreateOverLimitTest, ReclaimCreate_EncoderSwTypeNoReclaim_038, TestSize.Level1)
{
    InjectVideoCodecType(VideoCodecType::DECODER_SOFTWARE);
    FillHwDecodersOverHighWatermark();
    ExpectCreateHCodecAndInit(HW_ENCODER_NAME);

    auto server = CreateAndInitServer(AVCODEC_TYPE_VIDEO_ENCODER, HW_ENCODER_NAME);
    ASSERT_NE(nullptr, server);
    EXPECT_EQ(AVCODEC_TYPE_VIDEO_ENCODER, server->codecType_);
    EXPECT_EQ(VideoCodecType::DECODER_SOFTWARE, server->vcodecType_);

    SettleAsyncEvaluate();
    // Above the watermark without the trigger: no candidate may be reclaimed
    EXPECT_EQ(static_cast<uint32_t>(CREATE_HW_TEST_HW_CAP),
              AVCodecServerManager::GetInstance().CountTotalHwDec());
    EXPECT_TRUE(AllHwDecodersAlive());
}

class ServerManagerSortCandidateTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp(void) override
    {
        Memory::MemMgrClientTest::ResetMock();
        Cleanup();
    }
    void TearDown(void) override
    {
        Cleanup();
        Memory::MemMgrClientTest::ResetMock();
    }

protected:
    static void AddInstance(pid_t pid, int32_t instanceId, uint32_t dmaUsage)
    {
        sptr<CodecServiceStub> stub = CodecServiceStub::Create(instanceId);
        ASSERT_TRUE(stub != nullptr);
        sptr<IRemoteObject> object = stub->AsObject();
        ASSERT_TRUE(object != nullptr);

        InstanceInfo info;
        info.instanceId = instanceId;
        info.caller.pid = pid;
        info.codecType = AVCODEC_TYPE_VIDEO_DECODER;
        info.videoCodecType = VideoCodecType::DECODER_HARDWARE;
        info.isReclaimSubscribed = true;
        info.dmaUsage = dmaUsage;

        auto &mgr = AVCodecServerManager::GetInstance();
        std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
        mgr.codecStubMap_.emplace(pid, std::make_pair(object, info));
    }

    // one hardware decoder instance per pid, dma usage increasing from A to C
    static void AddCandidateInstances()
    {
        AddInstance(SORT_PID_A, SORT_FIRST_INSTANCE_ID, 100);
        AddInstance(SORT_PID_B, SORT_FIRST_INSTANCE_ID + 1, 200);
        AddInstance(SORT_PID_C, SORT_FIRST_INSTANCE_ID + 2, 300);
    }

    static void Cleanup()
    {
        auto &mgr = AVCodecServerManager::GetInstance();
        for (pid_t pid : {SORT_TRIGGER_PID, SORT_PID_A, SORT_PID_B, SORT_PID_C}) {
            mgr.DestroyStubObjectForPid(pid);
        }
    }
};

/**
 * @tc.name: ReclaimManager_SortCandidates_PriorityQueryBranches_047
 * @tc.desc: 1. a failed priority query suspends the sort and returns no candidate
 *           2. a trigger process without priority entry returns no candidate
 *           3. a successful query sorts the candidates by priority, highest first
 * @tc.type: FUNC
 */
HWTEST_F(ServerManagerSortCandidateTest, ReclaimManager_SortCandidates_PriorityQueryBranches_047,
         TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    uint32_t beforeCount = mgr.CountTotalHwDec();
    AddCandidateInstances();
    ASSERT_EQ(beforeCount + 3, mgr.CountTotalHwDec());

    // priority query failure: reclaim is suspended, no candidate is returned
    Memory::MemMgrClientTest::SetGetProcessPriorityResult(Memory::MemMgrClientTest::PROCESS_PRIORITY_QUERY_FAILED);
    EXPECT_TRUE(mgr.SortReclaimCandidates(SORT_TRIGGER_PID).empty());

    // the trigger process has no priority entry: reclaim is suspended as well
    Memory::MemMgrClientTest::SetProcessPriorities({{SORT_PID_A, 500}, {SORT_PID_B, 500}, {SORT_PID_C, 500}});
    EXPECT_TRUE(mgr.SortReclaimCandidates(SORT_TRIGGER_PID).empty());

    // query succeeded and the trigger has a priority: candidates are sorted by priority, highest first
    Memory::MemMgrClientTest::SetProcessPriorities({
        {SORT_TRIGGER_PID, SORT_TRIGGER_PRIORITY}, {SORT_PID_A, 100}, {SORT_PID_B, 300}, {SORT_PID_C, 200}});
    auto candidates = mgr.SortReclaimCandidates(SORT_TRIGGER_PID);
    ASSERT_EQ(3u, candidates.size());
    EXPECT_EQ(SORT_PID_B, candidates[0].pid);
    EXPECT_EQ(SORT_PID_C, candidates[1].pid);
    EXPECT_EQ(SORT_PID_A, candidates[2].pid);
    EXPECT_EQ(300, candidates[0].priority);
    EXPECT_EQ(200, candidates[1].priority);
    EXPECT_EQ(100, candidates[2].priority);
    EXPECT_EQ(300u, candidates[1].dmaUsage);
}

/**
 * @tc.name: ReclaimManager_SortCandidates_SamePrioritySort_048
 * @tc.desc: 1. equal priorities fall back to the dma usage comparison, largest first
 *           2. two instances of the same pid are collected once but both stay candidates
 * @tc.type: FUNC
 */
HWTEST_F(ServerManagerSortCandidateTest, ReclaimManager_SortCandidates_SamePrioritySort_048, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    uint32_t beforeCount = mgr.CountTotalHwDec();
    constexpr uint32_t samePriority = 200;
    // pid A owns two instances (dma 100 and 400), pid B owns one (dma 200): all of them share one priority
    AddInstance(SORT_PID_A, SORT_FIRST_INSTANCE_ID, 100);
    AddInstance(SORT_PID_A, SORT_FIRST_INSTANCE_ID + 1, 400);
    AddInstance(SORT_PID_B, SORT_FIRST_INSTANCE_ID + 2, samePriority);
    ASSERT_EQ(beforeCount + 3, mgr.CountTotalHwDec());

    Memory::MemMgrClientTest::SetProcessPriorities({
        {SORT_TRIGGER_PID, SORT_TRIGGER_PRIORITY},
        {SORT_PID_A, static_cast<int32_t>(samePriority)},
        {SORT_PID_B, static_cast<int32_t>(samePriority)}});
    auto candidates = mgr.SortReclaimCandidates(SORT_TRIGGER_PID);
    ASSERT_EQ(3u, candidates.size());
    // same priority: the dma usage decides, the largest one comes first
    EXPECT_EQ(400u, candidates[0].dmaUsage);
    EXPECT_EQ(SORT_PID_A, candidates[0].pid);
    EXPECT_EQ(samePriority, candidates[1].dmaUsage);
    EXPECT_EQ(SORT_PID_B, candidates[1].pid);
    EXPECT_EQ(100u, candidates[2].dmaUsage);
    EXPECT_EQ(SORT_PID_A, candidates[2].pid);
}

class ServerManagerSortKillCandidateTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp(void) override
    {
        Memory::MemMgrClientTest::ResetMock();
        Cleanup();
    }
    void TearDown(void) override
    {
        Cleanup();
        Memory::MemMgrClientTest::ResetMock();
    }

protected:
    struct ExternalSpec {
        pid_t pid;
        std::string bundleName;
        int32_t appIndex;
        uint32_t count;
    };

    static void AddLocalInstance(pid_t pid, int32_t instanceId, uint32_t dmaUsage)
    {
        sptr<CodecServiceStub> stub = CodecServiceStub::Create(instanceId);
        ASSERT_TRUE(stub != nullptr);
        sptr<IRemoteObject> object = stub->AsObject();
        ASSERT_TRUE(object != nullptr);

        InstanceInfo info;
        info.instanceId = instanceId;
        info.caller.pid = pid;
        info.codecType = AVCODEC_TYPE_VIDEO_DECODER;
        info.videoCodecType = VideoCodecType::DECODER_HARDWARE;
        info.isReclaimSubscribed = true;
        info.dmaUsage = dmaUsage;

        auto &mgr = AVCodecServerManager::GetInstance();
        std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
        mgr.codecStubMap_.emplace(pid, std::make_pair(object, info));
    }

    static void SetExternalInstances(const std::vector<ExternalSpec> &specs)
    {
        ExternalHDecInstances instances;
        for (const auto &spec : specs) {
            instances.triggerPid = spec.pid;
            instances.pids.push_back(spec.pid);
            instances.bundleNames.push_back(spec.bundleName);
            instances.appIndexes.push_back(spec.appIndex);
            instances.instanceCounts.push_back(spec.count);
        }
        AVCodecServerManager::GetInstance().UpdateExternalHwDecoderInstances(instances);
    }

    static void Cleanup()
    {
        auto &mgr = AVCodecServerManager::GetInstance();
        mgr.UpdateExternalHwDecoderInstances(ExternalHDecInstances());
        for (pid_t pid : {KILL_SORT_PID_A, KILL_SORT_PID_B, KILL_SORT_PID_C, KILL_SORT_PID_D, KILL_SORT_PID_E,
                          KILL_SORT_PID_F, KILL_SORT_PID_L}) {
            mgr.DestroyStubObjectForPid(pid);
        }
    }
};

/**
 * @tc.name: ServerManager_SortKillCandidates_Gates_049
 * @tc.desc: 1. no owner: no kill candidate
 *           2. priority query failure or a trigger without priority: killing is suspended
 *           3. the trigger pid that owns no instance is added to the priority query
 *           4. the trigger pid that owns an instance is not added twice and its own instance is filtered
 * @tc.type: FUNC
 */
HWTEST_F(ServerManagerSortKillCandidateTest, ServerManager_SortKillCandidates_Gates_049, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    // no owner at all: the function returns before querying any priority
    ASSERT_EQ(0u, mgr.CountTotalHwDec());
    EXPECT_TRUE(mgr.SortKillCandidates(KILL_SORT_TRIGGER_PID).empty());

    // one local hardware decoder owner
    AddLocalInstance(KILL_SORT_PID_A, KILL_SORT_FIRST_INSTANCE_ID, 300);
    ASSERT_EQ(1u, mgr.CountTotalHwDec());

    // priority query failure: killing is suspended
    Memory::MemMgrClientTest::SetGetProcessPriorityResult(Memory::MemMgrClientTest::PROCESS_PRIORITY_QUERY_FAILED);
    EXPECT_TRUE(mgr.SortKillCandidates(KILL_SORT_TRIGGER_PID).empty());

    // the trigger process has no priority entry: killing is suspended as well
    Memory::MemMgrClientTest::SetProcessPriorities({{KILL_SORT_PID_A, KILL_SORT_KILLABLE_PRIORITY}});
    EXPECT_TRUE(mgr.SortKillCandidates(KILL_SORT_TRIGGER_PID).empty());

    // the trigger pid owns no instance: it is appended to the priority query and the owner becomes a candidate
    Memory::MemMgrClientTest::SetProcessPriorities(
        {{KILL_SORT_TRIGGER_PID, KILL_SORT_TRIGGER_PRIORITY}, {KILL_SORT_PID_A, KILL_SORT_KILLABLE_PRIORITY}});
    auto cands = mgr.SortKillCandidates(KILL_SORT_TRIGGER_PID);
    ASSERT_EQ(1u, cands.size());
    EXPECT_EQ(KILL_SORT_PID_A, cands[0].pid);
    EXPECT_EQ(KILL_SORT_KILLABLE_PRIORITY, cands[0].priority);

    // the trigger pid owns the instance: it is not appended twice and its own instance is filtered out
    cands = mgr.SortKillCandidates(KILL_SORT_PID_A);
    EXPECT_TRUE(cands.empty());
}

/**
 * @tc.name: ServerManager_SortKillCandidates_LocalFilter_050
 * @tc.desc: 1. owners below the priority threshold, without priority entry or at the trigger priority
 *              are not kill candidates
 *           2. owners with a killable priority are candidates, an external holder is appended after them
 *           3. requireNonZeroDma drops the zero dma owner and the external holder
 *           4. equal priorities are ordered by dma usage, different priorities by priority
 * @tc.type: FUNC
 */
HWTEST_F(ServerManagerSortKillCandidateTest, ServerManager_SortKillCandidates_LocalFilter_050, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    AddLocalInstance(KILL_SORT_PID_A, KILL_SORT_FIRST_INSTANCE_ID, 400);
    AddLocalInstance(KILL_SORT_PID_B, KILL_SORT_FIRST_INSTANCE_ID + 1, 0);
    AddLocalInstance(KILL_SORT_PID_C, KILL_SORT_FIRST_INSTANCE_ID + 2, 200);
    AddLocalInstance(KILL_SORT_PID_D, KILL_SORT_FIRST_INSTANCE_ID + 3, 150);
    AddLocalInstance(KILL_SORT_PID_E, KILL_SORT_FIRST_INSTANCE_ID + 4, 250);
    AddLocalInstance(KILL_SORT_PID_F, KILL_SORT_FIRST_INSTANCE_ID + 5, 50);
    SetExternalInstances({{KILL_SORT_PID_EX1, KILL_SORT_BUNDLE_LOCAL, 0, 1}});

    // C is below KILL_PRIORITY_THRESHOLD, D equals the trigger priority and E has no priority entry at all
    Memory::MemMgrClientTest::SetProcessPriorities({
        {KILL_SORT_TRIGGER_PID, KILL_SORT_TRIGGER_PRIORITY},
        {KILL_SORT_PID_A, KILL_SORT_KILLABLE_PRIORITY},
        {KILL_SORT_PID_B, KILL_SORT_KILLABLE_PRIORITY},
        {KILL_SORT_PID_C, KILL_SORT_BELOW_THRESHOLD_PRIORITY},
        {KILL_SORT_PID_D, KILL_SORT_TRIGGER_PRIORITY},
        {KILL_SORT_PID_F, KILL_SORT_LOWER_PRIORITY},
        {KILL_SORT_PID_EX1, KILL_SORT_KILLABLE_PRIORITY}});

    auto cands = mgr.SortKillCandidates(KILL_SORT_TRIGGER_PID);
    // A, B and the external holder share the highest priority, F follows with the lower one
    ASSERT_EQ(4u, cands.size());
    EXPECT_EQ(KILL_SORT_PID_A, cands[0].pid);
    EXPECT_EQ(400u, cands[0].dmaUsage);
    EXPECT_EQ(KILL_SORT_KILLABLE_PRIORITY, cands[0].priority);
    EXPECT_EQ(KILL_SORT_PID_B, cands[1].pid);
    EXPECT_EQ(KILL_SORT_PID_EX1, cands[2].pid);
    EXPECT_TRUE(cands[2].isExternal);
    EXPECT_EQ(KILL_SORT_PID_F, cands[3].pid);
    EXPECT_EQ(KILL_SORT_LOWER_PRIORITY, cands[3].priority);

    // requireNonZeroDma: the zero dma owner and every external holder are dropped
    cands = mgr.SortKillCandidates(KILL_SORT_TRIGGER_PID, true);
    ASSERT_EQ(2u, cands.size());
    EXPECT_EQ(KILL_SORT_PID_A, cands[0].pid);
    EXPECT_EQ(KILL_SORT_PID_F, cands[1].pid);
}

/**
 * @tc.name: ServerManager_SortKillCandidates_ExternalFilter_051
 * @tc.desc: 1. the clone owned by the trigger process is skipped
 *           2. an external owner without priority entry or below the threshold is skipped
 *           3. one clone is represented by the owner with the highest priority
 *           4. requireNonZeroDma drops every external candidate
 * @tc.type: FUNC
 */
HWTEST_F(ServerManagerSortKillCandidateTest, ServerManager_SortKillCandidates_ExternalFilter_051, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    AddLocalInstance(KILL_SORT_PID_L, KILL_SORT_FIRST_INSTANCE_ID + 10, 300);
    // the trigger process holds an external holder itself, EX1 shares its clone, EX2..EX4 share one clone,
    // EX5 has no priority entry, EX6 is below the threshold and EX7 equals the trigger priority
    SetExternalInstances({
        {KILL_SORT_TRIGGER_PID, KILL_SORT_BUNDLE_TRIGGER, 0, 1},
        {KILL_SORT_PID_EX1, KILL_SORT_BUNDLE_TRIGGER, 0, 1},
        {KILL_SORT_PID_EX2, KILL_SORT_BUNDLE_1, 1, 1},
        {KILL_SORT_PID_EX3, KILL_SORT_BUNDLE_1, 1, 1},
        {KILL_SORT_PID_EX4, KILL_SORT_BUNDLE_1, 1, 1},
        {KILL_SORT_PID_EX5, KILL_SORT_BUNDLE_2, 2, 1},
        {KILL_SORT_PID_EX6, KILL_SORT_BUNDLE_3, 3, 1},
        {KILL_SORT_PID_EX7, KILL_SORT_BUNDLE_4, 4, 1},
    });

    Memory::MemMgrClientTest::SetProcessPriorities({
        {KILL_SORT_TRIGGER_PID, KILL_SORT_TRIGGER_PRIORITY},
        {KILL_SORT_PID_L, KILL_SORT_KILLABLE_PRIORITY},
        {KILL_SORT_PID_EX1, KILL_SORT_KILLABLE_PRIORITY},
        {KILL_SORT_PID_EX2, KILL_SORT_KILLABLE_PRIORITY},
        {KILL_SORT_PID_EX3, KILL_SORT_LOWER_PRIORITY},
        {KILL_SORT_PID_EX4, KILL_SORT_HIGHER_PRIORITY},
        {KILL_SORT_PID_EX6, KILL_SORT_BELOW_THRESHOLD_PRIORITY},
        {KILL_SORT_PID_EX7, KILL_SORT_TRIGGER_PRIORITY}});

    auto cands = mgr.SortKillCandidates(KILL_SORT_TRIGGER_PID);
    ASSERT_EQ(2u, cands.size());
    // the local owner comes first, then the clone of EX2..EX4 represented by the highest priority owner EX3
    EXPECT_EQ(KILL_SORT_PID_L, cands[0].pid);
    EXPECT_EQ(KILL_SORT_KILLABLE_PRIORITY, cands[0].priority);
    EXPECT_EQ(300u, cands[0].dmaUsage);
    EXPECT_FALSE(cands[0].isExternal);
    EXPECT_EQ(KILL_SORT_PID_EX3, cands[1].pid);
    EXPECT_EQ(KILL_SORT_LOWER_PRIORITY, cands[1].priority);
    EXPECT_TRUE(cands[1].isExternal);
    EXPECT_EQ(0u, cands[1].dmaUsage);
    EXPECT_EQ(std::string(KILL_SORT_BUNDLE_1), cands[1].bundleName);
    EXPECT_EQ(1, cands[1].appIndex);

    // requireNonZeroDma: external holders never report a dma usage, so they are all dropped
    cands = mgr.SortKillCandidates(KILL_SORT_TRIGGER_PID, true);
    ASSERT_EQ(1u, cands.size());
    EXPECT_EQ(KILL_SORT_PID_L, cands[0].pid);
}
} // namespace

#endif // ONLY_FOR_FLAGSHIP_CHIP