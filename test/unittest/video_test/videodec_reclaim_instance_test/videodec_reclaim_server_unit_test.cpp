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

#include "reclaim_common.h"
#include <gmock/gmock.h>
#include <shared_mutex>
#include <unordered_map>
#include <utility>
#include "avcodec_info.h"
#include "avcodec_server_manager.h"
#include "codec_ability_singleton.h"
#include "codec_server.h"
#include "codec_service_stub.h"
#include "codecbase.h"
#include "i_standard_codec_listener.h"
#include "meta/meta.h"
#include "reclaim_manager.h"
#include "surface_buffer.h"

using namespace OHOS;
using namespace OHOS::MediaAVCodec;
using namespace testing;
using namespace testing::ext;

#ifdef ONLY_FOR_FLAGSHIP_CHIP

namespace {
// Test data of the reclaim scenarios below.
// Watermark truncation: the max hardware instance count is not divisible by 10.
constexpr int32_t HW_CAP_NON_DIVISIBLE = 11;
constexpr uint32_t HIGH_WATERMARK_TRUNCATED = 9; // static_cast<uint32_t>(11 * 0.9)
constexpr uint32_t LOW_WATERMARK_TRUNCATED = 8;  // static_cast<uint32_t>(11 * 0.8)
constexpr pid_t WATERMARK_TRIGGER_PID = 6000;
constexpr pid_t WATERMARK_VICTIM_PID = 6001;
constexpr int32_t WATERMARK_FIRST_INSTANCE_ID = 90000;
// Start failure and retry.
constexpr int32_t START_ERROR_TEST_INSTANCE_ID = 3701;
constexpr int32_t START_HW_CAP_TWO = 2;  // high watermark 1, so one extra instance crosses it
constexpr char HW_DECODER_NAME[] = "video.H.Decoder.Name.00";
constexpr pid_t VICTIM_PID = 7201;
constexpr int32_t FIRST_VICTIM_INSTANCE_ID = 92500;
// Insufficient memory.
constexpr pid_t LACK_TRIGGER_PID = 7200;
constexpr int32_t LACK_FIRST_INSTANCE_ID = 92000;
// Reclaim candidate scope.
constexpr pid_t SCOPE_TRIGGER_PID = 7300;
constexpr pid_t OTHER_PID = 7301;
constexpr int32_t SCOPE_FIRST_INSTANCE_ID = 93000;
// Stub survival.
constexpr pid_t TEST_PID = 7601;
constexpr int32_t TEST_INSTANCE_ID = 96000;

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

class TestCodecListener : public IRemoteStub<IStandardCodecListener> {
public:
    TestCodecListener() = default;
    ~TestCodecListener() override = default;
    void OnError(AVCodecErrorType errorType, int32_t errorCode) override
    {
        (void)errorType;
        (void)errorCode;
    }
    void OnOutputFormatChanged(const Format &format) override
    {
        (void)format;
    }
    void OnInputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer) override
    {
        (void)index;
        (void)buffer;
    }
    void OnOutputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer) override
    {
        (void)index;
        (void)buffer;
    }
    void OnOutputBufferBinded(std::map<uint32_t, sptr<SurfaceBuffer>> &bufferMap) override
    {
        (void)bufferMap;
    }
    void OnOutputBufferUnbinded() override {}
};
} // namespace

namespace OHOS {
namespace MediaAVCodec {
class ReclaimHwCapZeroTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp(void) override
    {
        CodecAbilitySingleton::ClearTestCapabilityArray();
    }
    void TearDown(void) override
    {
        CodecAbilitySingleton::ClearTestCapabilityArray();
    }
};

/**
 * @tc.name      : ReclaimManager_HwCapZero_009
 * @tc.desc      : No reclaim when hwCap is zero (capability query failure)
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimHwCapZeroTest, ReclaimManager_HwCapZero_009, TestSize.Level1)
{
    // empty capability array: simulate capability query failure returning hwCap = 0
    CodecAbilitySingleton::SetTestCapabilityArray({});

    uint32_t hwCap = ReclaimManager::GetInstance().GetMaxHwDecInstCnt();
    ASSERT_EQ(0u, hwCap);

    ReclaimManager::EvaluateContext ctx;
    ctx.callerPid = getpid();
    // -1: no extra argument
    bool result = ReclaimManager::GetInstance().Evaluate(ReclaimManager::Trigger::CREATE_HW_OVER_LIMIT, ctx, -1);
    ASSERT_FALSE(result);
}

/**
 * @tc.name      : ReclaimManager_ZeroMaxInstance_009
 * @tc.desc      : When hardware decoder maxInstance is 0, hwCap is 0 and no reclaim happens
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimHwCapZeroTest, ReclaimManager_ZeroMaxInstance_009, TestSize.Level1)
{
    CapabilityData hwDec;
    hwDec.codecName = "OMX.hisilicon.video.decoder.avc";
    hwDec.codecType = AVCodecType::AVCODEC_TYPE_VIDEO_DECODER;
    hwDec.mimeType = "video/avc";
    hwDec.isVendor = true;
    hwDec.maxInstance = 0;
    CodecAbilitySingleton::SetTestCapabilityArray({hwDec});

    uint32_t hwCap = ReclaimManager::GetInstance().GetMaxHwDecInstCnt();
    ASSERT_EQ(0u, hwCap);

    ReclaimManager::EvaluateContext ctx;
    ctx.callerPid = getpid();
    // -1: no extra argument
    bool result = ReclaimManager::GetInstance().Evaluate(ReclaimManager::Trigger::CREATE_HW_OVER_LIMIT, ctx, -1);
    ASSERT_FALSE(result);
}

class ReclaimWatermarkTruncationTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}

    void SetUp(void) override
    {
        CodecAbilitySingleton::ClearTestCapabilityArray();
        RemoveVictimInstances();
    }

    void TearDown(void) override
    {
        RemoveVictimInstances();
        CodecAbilitySingleton::ClearTestCapabilityArray();
    }

    void AddHwDecoderInstance(int32_t instanceId, bool subscribed)
    {
        sptr<CodecServiceStub> stub = CodecServiceStub::Create(instanceId);
        ASSERT_TRUE(stub != nullptr);
        sptr<IRemoteObject> object = stub->AsObject();
        ASSERT_TRUE(object != nullptr);

        auto server = std::static_pointer_cast<CodecServer>(stub->codecServer_);
        ASSERT_NE(nullptr, server);
        server->status_ = CodecServer::CONFIGURED;
        ASSERT_EQ(AVCS_ERR_OK, server->SetReclaimCallback([]() {}));

        InstanceInfo info;
        info.instanceId = instanceId;
        info.caller.pid = WATERMARK_VICTIM_PID;
        info.codecType = AVCODEC_TYPE_VIDEO_DECODER;
        info.videoCodecType = VideoCodecType::DECODER_HARDWARE;
        info.isReclaimSubscribed = subscribed;

        auto &mgr = AVCodecServerManager::GetInstance();
        std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
        mgr.codecStubMap_.emplace(WATERMARK_VICTIM_PID, std::make_pair(object, info));
    }

    static void RemoveVictimInstances()
    {
        auto &mgr = AVCodecServerManager::GetInstance();
        std::vector<sptr<IRemoteObject>> released;
        {
            std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
            for (auto it = mgr.codecStubMap_.begin(); it != mgr.codecStubMap_.end();) {
                if (it->first == WATERMARK_VICTIM_PID) {
                    released.push_back(it->second.first);
                    it = mgr.codecStubMap_.erase(it);
                } else {
                    ++it;
                }
            }
        }
        released.clear();
    }
};

/**
 * @tc.name      : ReclaimManager_TruncateWatermarkTrigger_010
 * @tc.desc      : High watermark truncated when hwCap is not divisible by ratio
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimWatermarkTruncationTest, ReclaimManager_TruncateWatermarkTrigger_010, TestSize.Level1)
{
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(HW_CAP_NON_DIVISIBLE)});
    ASSERT_EQ(static_cast<uint32_t>(HW_CAP_NON_DIVISIBLE), ReclaimManager::GetInstance().GetMaxHwDecInstCnt());

    auto &mgr = AVCodecServerManager::GetInstance();
    for (int32_t i = 0; i < static_cast<int32_t>(HIGH_WATERMARK_TRUNCATED) + 1; ++i) {
        AddHwDecoderInstance(WATERMARK_FIRST_INSTANCE_ID + i, true); // true: subscribed, enters reclaim candidate set
    }
    ASSERT_EQ(HIGH_WATERMARK_TRUNCATED + 1, mgr.CountTotalHwDec());

    ReclaimManager::EvaluateContext ctx;
    ctx.callerPid = WATERMARK_TRIGGER_PID;
    // -1: no extra argument
    bool result = ReclaimManager::GetInstance().Evaluate(ReclaimManager::Trigger::CREATE_HW_OVER_LIMIT, ctx, -1);

    EXPECT_TRUE(result);
    EXPECT_EQ(LOW_WATERMARK_TRUNCATED, mgr.CountTotalHwDec());
}

/**
 * @tc.name      : ReclaimManager_TruncateWatermarkNoTrigger_010
 * @tc.desc      : No reclaim when count+1 equals the truncated high watermark
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimWatermarkTruncationTest, ReclaimManager_TruncateWatermarkNoTrigger_010, TestSize.Level1)
{
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(HW_CAP_NON_DIVISIBLE)});
    ASSERT_EQ(static_cast<uint32_t>(HW_CAP_NON_DIVISIBLE), ReclaimManager::GetInstance().GetMaxHwDecInstCnt());

    auto &mgr = AVCodecServerManager::GetInstance();
    for (int32_t i = 0; i < static_cast<int32_t>(HIGH_WATERMARK_TRUNCATED); ++i) {
        AddHwDecoderInstance(WATERMARK_FIRST_INSTANCE_ID + i, true); // true: subscribed, enters reclaim candidate set
    }
    ASSERT_EQ(HIGH_WATERMARK_TRUNCATED, mgr.CountTotalHwDec());

    ReclaimManager::EvaluateContext ctx;
    ctx.callerPid = WATERMARK_TRIGGER_PID;
    // -1: no extra argument
    bool result = ReclaimManager::GetInstance().Evaluate(ReclaimManager::Trigger::CREATE_HW_OVER_LIMIT, ctx, -1);

    EXPECT_FALSE(result);
    EXPECT_EQ(HIGH_WATERMARK_TRUNCATED, mgr.CountTotalHwDec());
}

class ReclaimStartErrorTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp(void) override
    {
        codecBaseMock_ = std::make_shared<CodecBaseMock>();
        CodecBase::RegisterMock(codecBaseMock_);
    }
    void TearDown(void) override
    {
        codecBaseMock_ = nullptr;
    }

    void ExpectCreateAndInit()
    {
        EXPECT_CALL(*codecBaseMock_, CodecBaseCtor()).Times(1);
        EXPECT_CALL(*codecBaseMock_, GetHCapabilityList()).Times(AtLeast(1))
            .WillRepeatedly(Return(RetAndCaps(AVCS_ERR_OK, HCODEC_CAPS)));
        EXPECT_CALL(*codecBaseMock_, GetFCapabilityList()).Times(AtLeast(1))
            .WillRepeatedly(Return(RetAndCaps(AVCS_ERR_OK, {})));
        EXPECT_CALL(*codecBaseMock_, CreateHCodecByName(HW_DECODER_NAME)).Times(1)
            .WillOnce(Return(std::make_shared<CodecBase>()));
        EXPECT_CALL(*codecBaseMock_, Init()).Times(1).WillOnce(Return(AVCS_ERR_OK));
        EXPECT_CALL(*codecBaseMock_, SetCallback(std::shared_ptr<MediaCodecCallback>(nullptr))).Times(1)
            .WillOnce(Return(AVCS_ERR_OK));
        EXPECT_CALL(*codecBaseMock_, Release()).Times(AnyNumber()).WillRepeatedly(Return(AVCS_ERR_OK));
    }

    sptr<CodecServiceStub> CreateConfiguredHwDecoderStub()
    {
        sptr<CodecServiceStub> stub = CodecServiceStub::Create(START_ERROR_TEST_INSTANCE_ID);
        if (stub == nullptr) {
            return nullptr;
        }
        sptr<TestCodecListener> listener = new (std::nothrow) TestCodecListener();
        if (listener == nullptr) {
            return nullptr;
        }
        stub->listener_ = listener;
        auto server = std::static_pointer_cast<CodecServer>(stub->codecServer_);
        if (server == nullptr) {
            return nullptr;
        }
        Media::Meta callerInfo;
        if (server->Init(AVCODEC_TYPE_VIDEO_DECODER, false, HW_DECODER_NAME, callerInfo) != AVCS_ERR_OK) {
            return nullptr;
        }
        // The capability mock reports UNKNOWN; mark this fixture decoder as hardware explicitly.
        server->vcodecType_ = VideoCodecType::DECODER_HARDWARE;
        server->status_ = CodecServer::CONFIGURED;
        return stub;
    }

    std::shared_ptr<CodecBaseMock> codecBaseMock_ = nullptr;
};

/**
 * @tc.name      : ReclaimStart_InsufficientHwReclaim_019
 * @tc.desc      : Start reports INSUFFICIENT_HARDWARE_RESOURCES below the create watermark: the reclaim
 *                 evaluation is suspended, the original error is returned and no retry happens
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartErrorTest, ReclaimStart_InsufficientHwReclaim_019, TestSize.Level1)
{
    CodecAbilitySingleton::ClearTestCapabilityArray();
    ASSERT_EQ(0u, ReclaimManager::GetInstance().GetMaxHwDecInstCnt());
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(1) // suspended reclaim: the retry never happens
        .WillOnce(Return(AVCS_ERR_INSUFFICIENT_HARDWARE_RESOURCES));

    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);
    auto server = std::static_pointer_cast<CodecServer>(stub->codecServer_);
    ASSERT_TRUE(server != nullptr);

    EXPECT_EQ(AVCS_ERR_INSUFFICIENT_HARDWARE_RESOURCES, stub->Start());
    EXPECT_EQ(CodecServer::ERROR, server->status_);
}

/**
 * @tc.name      : ReclaimStart_NonDmaErrorNoReclaim_013
 * @tc.desc      : Non-DMA start error does not trigger reclaim orchestration or retry
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartErrorTest, ReclaimStart_NonDmaErrorNoReclaim_013, TestSize.Level1)
{
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(1).WillOnce(Return(AVCS_ERR_UNKNOWN));

    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);

    EXPECT_EQ(AVCS_ERR_UNKNOWN, stub->Start());
}

/**
 * @tc.name      : ReclaimStart_SurfaceModeStartFail_017
 * @tc.desc      : An input-surface mode start failure below the create watermark also keeps the original error
 *                 and does not retry
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartErrorTest, ReclaimStart_SurfaceModeStartFail_017, TestSize.Level1)
{
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(1) // surface mode does not change the suspended reclaim
        .WillOnce(Return(AVCS_ERR_INSUFFICIENT_HARDWARE_RESOURCES));

    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);
    auto server = std::static_pointer_cast<CodecServer>(stub->codecServer_);
    ASSERT_TRUE(server != nullptr);
    server->isCreateSurface_ = true;
    server->isSurfaceMode_ = true;

    EXPECT_EQ(AVCS_ERR_INSUFFICIENT_HARDWARE_RESOURCES, stub->Start());
    EXPECT_EQ(CodecServer::ERROR, server->status_);
}

/**
 * @tc.name      : ReclaimStart_FullFunctionAfterRetry_018
 * @tc.desc      : A start failure below the create watermark leaves the instance in ERROR: the retry, flush and
 *                 stop report the state error, a Reset brings the instance back to INITIALIZED
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartErrorTest, ReclaimStart_FullFunctionAfterRetry_018, TestSize.Level1)
{
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(1)
        .WillOnce(Return(AVCS_ERR_INSUFFICIENT_HARDWARE_RESOURCES));
    EXPECT_CALL(*codecBaseMock_, Reset()).WillRepeatedly(Return(AVCS_ERR_OK));

    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);
    auto server = std::static_pointer_cast<CodecServer>(stub->codecServer_);
    ASSERT_TRUE(server != nullptr);

    EXPECT_EQ(AVCS_ERR_INSUFFICIENT_HARDWARE_RESOURCES, stub->Start());
    EXPECT_EQ(CodecServer::ERROR, server->status_);

    // ERROR is not a startable state, so the retry, the flush and the stop are rejected by the state guard
    EXPECT_EQ(AVCS_ERR_INVALID_STATE, stub->Start());
    EXPECT_EQ(AVCS_ERR_INVALID_STATE, stub->Flush());
    EXPECT_EQ(AVCS_ERR_INVALID_STATE, stub->Stop());

    EXPECT_EQ(AVCS_ERR_OK, server->Reset());
    EXPECT_EQ(CodecServer::INITIALIZED, server->status_);
}

class ReclaimStartDmaTest : public ReclaimStartErrorTest {
public:
    void SetUp(void) override
    {
        CodecAbilitySingleton::ClearTestCapabilityArray();
        ReclaimStartErrorTest::SetUp();
    }

    void TearDown(void) override
    {
        ReclaimManager::GetInstance().ClearVictimReservation(START_ERROR_TEST_INSTANCE_ID);
        RemoveVictimInstances();
        CodecAbilitySingleton::ClearTestCapabilityArray();
        ReclaimStartErrorTest::TearDown();
    }

    static void AddVictimInstance(int32_t instanceId, uint32_t dmaUsage)
    {
        sptr<CodecServiceStub> stub = CodecServiceStub::Create(instanceId);
        ASSERT_TRUE(stub != nullptr);
        stub->codecServer_ = CodecServer::Create(instanceId);
        ASSERT_NE(nullptr, stub->codecServer_);
        sptr<IRemoteObject> object = stub->AsObject();
        ASSERT_TRUE(object != nullptr);

        auto server = std::static_pointer_cast<CodecServer>(stub->codecServer_);
        ASSERT_NE(nullptr, server);
        server->status_ = CodecServer::CONFIGURED;
        ASSERT_EQ(AVCS_ERR_OK, server->SetReclaimCallback([]() {}));

        InstanceInfo info;
        info.instanceId = instanceId;
        info.caller.pid = VICTIM_PID;
        info.codecType = AVCODEC_TYPE_VIDEO_DECODER;
        info.videoCodecType = VideoCodecType::DECODER_HARDWARE;
        info.isReclaimSubscribed = true;
        info.dmaUsage = dmaUsage;

        auto &mgr = AVCodecServerManager::GetInstance();
        std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
        mgr.codecStubMap_.emplace(VICTIM_PID, std::make_pair(object, info));
    }

    static bool HasVictim(int32_t instanceId)
    {
        return AVCodecServerManager::GetInstance().GetInstanceInfoByInstanceId(instanceId).has_value();
    }

private:
    static void RemoveVictimInstances()
    {
        auto &mgr = AVCodecServerManager::GetInstance();
        std::vector<sptr<IRemoteObject>> released;
        {
            std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
            auto range = mgr.codecStubMap_.equal_range(VICTIM_PID);
            for (auto it = range.first; it != range.second;) {
                released.push_back(it->second.first);
                it = mgr.codecStubMap_.erase(it);
            }
        }
        released.clear();
    }
};

/**
 * @tc.name      : ReclaimStart_DmaInsufficientReclaimRetry_021
 * @tc.desc      : Start NO_MEMORY with lackSize triggers MEM_INSUFFICIENT reclaim, retry succeeds
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartDmaTest, ReclaimStart_DmaInsufficientReclaimRetry_021, TestSize.Level1)
{
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(2)
        .WillOnce(DoAll(SetArgPointee<0>(250), Return(AVCS_ERR_NO_MEMORY)))
        .WillOnce(Invoke([](uint32_t *) {
            EXPECT_FALSE(HasVictim(FIRST_VICTIM_INSTANCE_ID));
            return AVCS_ERR_OK;
        }));

    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);
    auto triggerServer = std::static_pointer_cast<CodecServer>(stub->codecServer_);
    ASSERT_NE(nullptr, triggerServer);
    ASSERT_EQ(VideoCodecType::DECODER_HARDWARE, triggerServer->vcodecType_);

    AddVictimInstance(FIRST_VICTIM_INSTANCE_ID, 300); // dma 300 >= lack 250: reclaiming this candidate meets the gap
    auto candidates = AVCodecServerManager::GetInstance().SortReclaimCandidates(getpid(), true);
    ASSERT_EQ(1u, candidates.size());
    EXPECT_EQ(FIRST_VICTIM_INSTANCE_ID, candidates.front().instanceId);

    EXPECT_EQ(AVCS_ERR_OK, stub->Start());
    EXPECT_FALSE(HasVictim(FIRST_VICTIM_INSTANCE_ID)); // victim reclaimed to fill the gap
}

/**
 * @tc.name      : ReclaimStart_DmaNoCandidateStillRetry_020
 * @tc.desc      : No candidate: reclaim frees nothing, Start still retries once
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartDmaTest, ReclaimStart_DmaNoCandidateStillRetry_020, TestSize.Level1)
{
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(2)
        .WillOnce(DoAll(SetArgPointee<0>(250), Return(AVCS_ERR_NO_MEMORY)))
        .WillOnce(Return(AVCS_ERR_OK));

    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);

    EXPECT_EQ(AVCS_ERR_OK, stub->Start());
}

/**
 * @tc.name      : ReclaimStart_DmaPartialFreedStillRetry_020
 * @tc.desc      : Candidates exhausted below lack: reclaim all, retry Start anyway
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartDmaTest, ReclaimStart_DmaPartialFreedStillRetry_020, TestSize.Level1)
{
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(2)
        .WillOnce(DoAll(SetArgPointee<0>(1000), Return(AVCS_ERR_NO_MEMORY)))
        .WillOnce(Return(AVCS_ERR_OK));

    AddVictimInstance(FIRST_VICTIM_INSTANCE_ID, 100); // 100 < 1000: candidates exhausted, still retries
    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);

    EXPECT_EQ(AVCS_ERR_OK, stub->Start());
    EXPECT_FALSE(HasVictim(FIRST_VICTIM_INSTANCE_ID)); // the only candidate has been consumed
}

/**
 * @tc.name      : ReclaimStart_DmaZeroLackNoReclaimNoRetry_020
 * @tc.desc      : lackSize 0: short-circuit before reclaim orchestration, original error returned, no retry
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartDmaTest, ReclaimStart_DmaZeroLackNoReclaimNoRetry_020, TestSize.Level1)
{
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(1)
        .WillOnce(DoAll(SetArgPointee<0>(0), Return(AVCS_ERR_NO_MEMORY)));

    AddVictimInstance(FIRST_VICTIM_INSTANCE_ID, 300); // lack 0 short-circuits: victim must stay untouched
    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);

    EXPECT_NE(AVCS_ERR_OK, stub->Start()); // original failure returned as-is (converted upstream), no retry
    EXPECT_TRUE(HasVictim(FIRST_VICTIM_INSTANCE_ID));
}

/**
 * @tc.name      : ReclaimStart_DmaZeroDmaCandidateFiltered_020
 * @tc.desc      : Zero-dma candidate is filtered as useless for the gap (requireNonZeroDma)
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartDmaTest, ReclaimStart_DmaZeroDmaCandidateFiltered_020, TestSize.Level1)
{
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(2)
        .WillOnce(DoAll(SetArgPointee<0>(50), Return(AVCS_ERR_NO_MEMORY)))
        .WillOnce(Return(AVCS_ERR_OK));

    AddVictimInstance(FIRST_VICTIM_INSTANCE_ID, 0);       // dma = 0: killing it would be in vain
    AddVictimInstance(FIRST_VICTIM_INSTANCE_ID + 1, 100); // freed 100 >= lack 50 after reclaim: gap met
    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);

    EXPECT_EQ(AVCS_ERR_OK, stub->Start());
    EXPECT_TRUE(HasVictim(FIRST_VICTIM_INSTANCE_ID));
    EXPECT_FALSE(HasVictim(FIRST_VICTIM_INSTANCE_ID + 1));
}

/**
 * @tc.name      : ReclaimStart_DmaVictimReservedNoRetry_021
 * @tc.desc      : Trigger instance reserved as victim: evaluation canceled, original NO_MEMORY, no retry
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartDmaTest, ReclaimStart_DmaVictimReservedNoRetry_021, TestSize.Level1)
{
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(1)
        .WillOnce(DoAll(SetArgPointee<0>(250), Return(AVCS_ERR_NO_MEMORY)));

    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);

    ReclaimManager::GetInstance().ReserveVictim(START_ERROR_TEST_INSTANCE_ID);
    EXPECT_EQ(AVCS_ERR_NO_MEMORY, stub->Start());
}

/**
 * @tc.name      : ReclaimStart_DmaRetryStillNoMemory_021
 * @tc.desc      : Retry after reclaim still fails with NO_MEMORY
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartDmaTest, ReclaimStart_DmaRetryStillNoMemory_021, TestSize.Level1)
{
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(2)
        .WillOnce(DoAll(SetArgPointee<0>(250), Return(AVCS_ERR_NO_MEMORY)))
        .WillOnce(Return(AVCS_ERR_NO_MEMORY)); // retry still fails: resources still insufficient

    AddVictimInstance(FIRST_VICTIM_INSTANCE_ID, 300);
    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);

    EXPECT_EQ(AVCS_ERR_NO_MEMORY, stub->Start());
    EXPECT_FALSE(HasVictim(FIRST_VICTIM_INSTANCE_ID)); // reclaim happened before the retry
}

/**
 * @tc.name      : ReclaimStart_HwCapAboveWatermarkReclaimRetry_033
 * @tc.desc      : Above the create watermark an INSUFFICIENT_HARDWARE_RESOURCES start failure reclaims down to
 *                 the low watermark and the retry succeeds
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartDmaTest, ReclaimStart_HwCapAboveWatermarkReclaimRetry_033, TestSize.Level1)
{
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(START_HW_CAP_TWO)});
    ASSERT_EQ(static_cast<uint32_t>(START_HW_CAP_TWO), ReclaimManager::GetInstance().GetMaxHwDecInstCnt());
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(2)
        .WillOnce(Return(AVCS_ERR_INSUFFICIENT_HARDWARE_RESOURCES))
        .WillOnce(Invoke([](uint32_t *) {
            EXPECT_FALSE(HasVictim(FIRST_VICTIM_INSTANCE_ID)); // reclaimed before the retry
            return AVCS_ERR_OK;
        }));

    AddVictimInstance(FIRST_VICTIM_INSTANCE_ID, 300);     // largest dma: reclaimed first
    AddVictimInstance(FIRST_VICTIM_INSTANCE_ID + 1, 100); // below the low watermark, kept
    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);

    EXPECT_EQ(AVCS_ERR_OK, stub->Start());
    EXPECT_FALSE(HasVictim(FIRST_VICTIM_INSTANCE_ID));
    EXPECT_TRUE(HasVictim(FIRST_VICTIM_INSTANCE_ID + 1));
    EXPECT_EQ(1u, AVCodecServerManager::GetInstance().CountTotalHwDec());
    CodecAbilitySingleton::ClearTestCapabilityArray();
}

class ReclaimDmaKillFilterTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
};

/**
 * @tc.name      : ReclaimManager_LocalKillCandidateZeroDmaFiltered_026
 * @tc.desc      : DMA route filters zero-dma pids from memory-manager kill candidates; watermark route keeps them
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimDmaKillFilterTest, ReclaimManager_LocalKillCandidateZeroDmaFiltered_026, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    std::vector<KillCandidate> owners = {
        KillCandidate{ 7201, 0, 0, false, "", -1 },    // dma = 0: killing it contributes nothing to the gap
        KillCandidate{ 7202, 100, 0, false, "", -1 },  // dma = 100: counted toward the accumulated freed amount
    };
    std::unordered_map<pid_t, int32_t> prioMap = { { 7201, 500 }, { 7202, 500 } };
    constexpr int32_t triggerPrio = 0;

    std::vector<KillCandidate> cands;
    mgr.AppendLocalKillCandidates(owners, prioMap, triggerPrio, true, cands);
    ASSERT_EQ(1u, cands.size());
    EXPECT_EQ(7202, cands.front().pid);

    cands.clear();
    mgr.AppendLocalKillCandidates(owners, prioMap, triggerPrio, false, cands);
    EXPECT_EQ(2u, cands.size());
}

/**
 * @tc.name      : ReclaimManager_ExternalKillCandidateExcludedDmaRoute_026
 * @tc.desc      : DMA route excludes external (lake-side) kill candidates
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimDmaKillFilterTest, ReclaimManager_ExternalKillCandidateExcludedDmaRoute_026, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    std::vector<KillCandidate> owners = {
        KillCandidate{ 8100, 0, 0, true, "com.example.external", 0 },
    };
    std::unordered_map<pid_t, int32_t> prioMap = { { 8100, 500 } };
    constexpr pid_t triggerPid = 9999;
    constexpr int32_t triggerPrio = 0;

    std::vector<KillCandidate> cands;
    mgr.AppendExternalKillCandidates(triggerPid, triggerPrio, owners, prioMap, true, cands);
    EXPECT_TRUE(cands.empty());

    mgr.AppendExternalKillCandidates(triggerPid, triggerPrio, owners, prioMap, false, cands);
    ASSERT_EQ(1u, cands.size());
    EXPECT_EQ(8100, cands.front().pid);
    EXPECT_EQ("com.example.external", cands.front().bundleName);
}

class ReclaimMemInsufficientTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp(void) override
    {
        RemoveVictimInstances();
    }
    void TearDown(void) override
    {
        RemoveVictimInstances();
    }

    static void AddHwDecoderInstance(int32_t instanceId, uint32_t dmaUsage)
    {
        sptr<CodecServiceStub> stub = CodecServiceStub::Create(instanceId);
        ASSERT_TRUE(stub != nullptr);
        sptr<IRemoteObject> object = stub->AsObject();
        ASSERT_TRUE(object != nullptr);

        auto server = std::static_pointer_cast<CodecServer>(stub->codecServer_);
        ASSERT_NE(nullptr, server);
        server->status_ = CodecServer::CONFIGURED;
        ASSERT_EQ(AVCS_ERR_OK, server->SetReclaimCallback([]() {}));

        InstanceInfo info;
        info.instanceId = instanceId;
        info.caller.pid = VICTIM_PID;
        info.codecType = AVCODEC_TYPE_VIDEO_DECODER;
        info.videoCodecType = VideoCodecType::DECODER_HARDWARE;
        info.isReclaimSubscribed = true;
        info.dmaUsage = dmaUsage;

        auto &mgr = AVCodecServerManager::GetInstance();
        std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
        mgr.codecStubMap_.emplace(VICTIM_PID, std::make_pair(object, info));
    }

    static uint32_t VictimInstanceCount()
    {
        return static_cast<uint32_t>(
            AVCodecServerManager::GetInstance().GetInstanceInfoListByPid(VICTIM_PID).size());
    }

    static bool HasInstance(int32_t instanceId)
    {
        return AVCodecServerManager::GetInstance().GetInstanceInfoByInstanceId(instanceId).has_value();
    }

    static void RemoveVictimInstances()
    {
        auto &mgr = AVCodecServerManager::GetInstance();
        std::vector<sptr<IRemoteObject>> released;
        {
            std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
            auto range = mgr.codecStubMap_.equal_range(VICTIM_PID);
            for (auto it = range.first; it != range.second;) {
                released.push_back(it->second.first);
                it = mgr.codecStubMap_.erase(it);
            }
        }
        released.clear();
    }

    static bool EvaluateMemInsufficient(uint32_t lackMemorySize)
    {
        ReclaimManager::EvaluateContext ctx;
        ctx.callerPid = LACK_TRIGGER_PID;
        ctx.lackMemorySize = lackMemorySize;
        return ReclaimManager::GetInstance().Evaluate(ReclaimManager::Trigger::MEM_INSUFFICIENT, ctx, -1);
    }
};

/**
 * @tc.name      : ReclaimManager_ReclaimToLackStop_014
 * @tc.desc      : Reclaim stops once freed memory meets lackMemorySize
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimMemInsufficientTest, ReclaimManager_ReclaimToLackStop_014, TestSize.Level1)
{
    AddHwDecoderInstance(LACK_FIRST_INSTANCE_ID, 300);     // dma = 300: largest candidate, reclaimed first
    AddHwDecoderInstance(LACK_FIRST_INSTANCE_ID + 1, 200); // dma = 200
    AddHwDecoderInstance(LACK_FIRST_INSTANCE_ID + 2, 100); // dma = 100: reclaiming 300 already meets lack, keep this
    ASSERT_EQ(3u, VictimInstanceCount());

    EXPECT_TRUE(EvaluateMemInsufficient(250));             // lack = 250

    EXPECT_EQ(2u, VictimInstanceCount());
    EXPECT_FALSE(HasInstance(LACK_FIRST_INSTANCE_ID));
    EXPECT_TRUE(HasInstance(LACK_FIRST_INSTANCE_ID + 1));
    EXPECT_TRUE(HasInstance(LACK_FIRST_INSTANCE_ID + 2));
}

/**
 * @tc.name      : ReclaimManager_ReclaimToLackAll_014
 * @tc.desc      : All candidates reclaimed when lack exceeds total freeable memory
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimMemInsufficientTest, ReclaimManager_ReclaimToLackAll_014, TestSize.Level1)
{
    AddHwDecoderInstance(LACK_FIRST_INSTANCE_ID, 100);     // dma = 100
    AddHwDecoderInstance(LACK_FIRST_INSTANCE_ID + 1, 150); // dma = 150
    AddHwDecoderInstance(LACK_FIRST_INSTANCE_ID + 2, 200); // dma = 200
    ASSERT_EQ(3u, VictimInstanceCount());

    EXPECT_TRUE(EvaluateMemInsufficient(450));             // lack = 450: equals total freeable memory 450, reclaim all

    EXPECT_EQ(0u, VictimInstanceCount());
}

/**
 * @tc.name      : ReclaimManager_ReclaimToLackZeroLack_014
 * @tc.desc      : No reclaim when lack is zero
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimMemInsufficientTest, ReclaimManager_ReclaimToLackZeroLack_014, TestSize.Level1)
{
    AddHwDecoderInstance(LACK_FIRST_INSTANCE_ID, 100);     // dma = 100
    AddHwDecoderInstance(LACK_FIRST_INSTANCE_ID + 1, 200); // dma = 200
    ASSERT_EQ(2u, VictimInstanceCount());

    EXPECT_FALSE(EvaluateMemInsufficient(0));              // lack = 0: no shortage, no reclaim
    EXPECT_EQ(2u, VictimInstanceCount());
}

/**
 * @tc.name      : ReclaimManager_ReclaimToLackZeroDma_014
 * @tc.desc      : Candidate with zero DMA usage is filtered out
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimMemInsufficientTest, ReclaimManager_ReclaimToLackZeroDma_014, TestSize.Level1)
{
    AddHwDecoderInstance(LACK_FIRST_INSTANCE_ID, 0);
    AddHwDecoderInstance(LACK_FIRST_INSTANCE_ID + 1, 100); // dma = 100: reclaiming it meets lack = 50
    ASSERT_EQ(2u, VictimInstanceCount());

    EXPECT_TRUE(EvaluateMemInsufficient(50));              // lack = 50: dma = 0 candidate filtered as no contribution
    EXPECT_TRUE(HasInstance(LACK_FIRST_INSTANCE_ID));
    EXPECT_FALSE(HasInstance(LACK_FIRST_INSTANCE_ID + 1));
}

/**
 * @tc.name      : ReclaimManager_AccumulatePartialSum_015
 * @tc.desc      : Accumulated free memory matches exact partial sum
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimMemInsufficientTest, ReclaimManager_AccumulatePartialSum_015, TestSize.Level1)
{
    AddHwDecoderInstance(LACK_FIRST_INSTANCE_ID, 250);     // dma = 250
    AddHwDecoderInstance(LACK_FIRST_INSTANCE_ID + 1, 150); // dma = 150
    AddHwDecoderInstance(LACK_FIRST_INSTANCE_ID + 2, 100); // dma = 100: threshold met after reclaiming the first two
    ASSERT_EQ(3u, VictimInstanceCount());

    EXPECT_TRUE(EvaluateMemInsufficient(400));             // lack = 400: 250+150 accumulated exactly meets it

    EXPECT_EQ(1u, VictimInstanceCount());
    EXPECT_FALSE(HasInstance(LACK_FIRST_INSTANCE_ID));
    EXPECT_FALSE(HasInstance(LACK_FIRST_INSTANCE_ID + 1));
    EXPECT_TRUE(HasInstance(LACK_FIRST_INSTANCE_ID + 2));
}

/**
 * @tc.name      : ReclaimManager_AccumulateSamePid_015
 * @tc.desc      : Memory accumulated across multiple instances of the same pid
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimMemInsufficientTest, ReclaimManager_AccumulateSamePid_015, TestSize.Level1)
{
    AddHwDecoderInstance(LACK_FIRST_INSTANCE_ID, 100);     // same-pid instance 1, dma = 100
    AddHwDecoderInstance(LACK_FIRST_INSTANCE_ID + 1, 100); // same-pid instance 2, dma = 100
    ASSERT_EQ(2u, VictimInstanceCount());

    EXPECT_TRUE(EvaluateMemInsufficient(150));             // lack = 150

    EXPECT_EQ(0u, VictimInstanceCount());
}

class ReclaimCandidateScopeTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp(void) override
    {
        CodecAbilitySingleton::ClearTestCapabilityArray();
        RemoveTestInstances();
    }
    void TearDown(void) override
    {
        RemoveTestInstances();
        CodecAbilitySingleton::ClearTestCapabilityArray();
    }

    static void AddInstance(int32_t instanceId, pid_t pid, VideoCodecType videoCodecType, bool subscribed,
                            uint32_t dmaUsage, const std::string &codecName = "OMX.test.video.decoder.avc")
    {
        sptr<CodecServiceStub> stub = CodecServiceStub::Create(instanceId);
        ASSERT_TRUE(stub != nullptr);
        sptr<IRemoteObject> object = stub->AsObject();
        ASSERT_TRUE(object != nullptr);

        auto server = std::static_pointer_cast<CodecServer>(stub->codecServer_);
        ASSERT_NE(nullptr, server);
        server->status_ = CodecServer::CONFIGURED;
        ASSERT_EQ(AVCS_ERR_OK, server->SetReclaimCallback([]() {}));

        InstanceInfo info;
        info.instanceId = instanceId;
        info.caller.pid = pid;
        info.codecType = (videoCodecType == VideoCodecType::ENCODER_HARDWARE ||
                         videoCodecType == VideoCodecType::ENCODER_SOFTWARE)
                             ? AVCODEC_TYPE_VIDEO_ENCODER
                             : AVCODEC_TYPE_VIDEO_DECODER;
        info.videoCodecType = videoCodecType;
        info.codecName = codecName;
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

    static bool ContainsPid(const std::vector<pid_t> &pids, pid_t pid)
    {
        return std::find(pids.begin(), pids.end(), pid) != pids.end();
    }

    static int32_t CountPid(const std::vector<pid_t> &pids, pid_t pid)
    {
        return static_cast<int32_t>(std::count(pids.begin(), pids.end(), pid));
    }

    static bool EvaluateCreateOverLimit(pid_t triggerPid)
    {
        ReclaimManager::EvaluateContext ctx;
        ctx.callerPid = triggerPid;
        return ReclaimManager::GetInstance().Evaluate(ReclaimManager::Trigger::CREATE_HW_OVER_LIMIT, ctx, -1);
    }

    static void RemoveTestInstances()
    {
        auto &mgr = AVCodecServerManager::GetInstance();
        std::vector<sptr<IRemoteObject>> released;
        {
            std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
            const std::vector<pid_t> pids = {SCOPE_TRIGGER_PID, OTHER_PID};
            for (pid_t pid : pids) {
                auto range = mgr.codecStubMap_.equal_range(pid);
                for (auto it = range.first; it != range.second;) {
                    released.push_back(it->second.first);
                    it = mgr.codecStubMap_.erase(it);
                }
            }
        }
        released.clear();
    }
};

/**
 * @tc.name      : ReclaimManager_CandidateScopeSecure_016
 * @tc.desc      : Secure hardware decoder is a reclaim candidate
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_CandidateScopeSecure_016, TestSize.Level1)
{
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(3)}); // hwCap = 3
    ASSERT_EQ(3u, ReclaimManager::GetInstance().GetMaxHwDecInstCnt());

    // dma = 100: normal hardware decoder
    AddInstance(SCOPE_FIRST_INSTANCE_ID, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 1, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 200,
                "OMX.test.video.decoder.avc.secure"); // secure hardware decoder, dma = 200 (reclaim target)
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 2, SCOPE_TRIGGER_PID, VideoCodecType::DECODER_HARDWARE, true, 0);
    ASSERT_EQ(3u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    EXPECT_TRUE(EvaluateCreateOverLimit(SCOPE_TRIGGER_PID));

    EXPECT_FALSE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 1));
    EXPECT_TRUE(HasInstance(SCOPE_FIRST_INSTANCE_ID));
    EXPECT_TRUE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 2));
}

/**
 * @tc.name      : ReclaimManager_CandidateScopeTriggerSelf_016
 * @tc.desc      : Trigger process itself is excluded from candidates
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_CandidateScopeTriggerSelf_016, TestSize.Level1)
{
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(2)}); // hwCap = 2

    // dma = 100: should be reclaimed
    AddInstance(SCOPE_FIRST_INSTANCE_ID, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    // dma = 1000: trigger process itself: not reclaimed even with largest dma
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 1, SCOPE_TRIGGER_PID, VideoCodecType::DECODER_HARDWARE, true, 1000);
    ASSERT_EQ(2u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    EXPECT_TRUE(EvaluateCreateOverLimit(SCOPE_TRIGGER_PID));

    EXPECT_FALSE(HasInstance(SCOPE_FIRST_INSTANCE_ID));
    EXPECT_TRUE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 1));
}

/**
 * @tc.name      : ReclaimManager_CandidateScopeSwEncoder_016
 * @tc.desc      : Software decoders and encoders are excluded from candidates
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_CandidateScopeSwEncoder_016, TestSize.Level1)
{
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(2)}); // hwCap = 2
    // dma = 100: normal hardware decoder (kept after sw/encoder excluded)
    AddInstance(SCOPE_FIRST_INSTANCE_ID, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    // dma = 200: hardware decoder (reclaim target)
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 1, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 200);
    // dma = 1000: software decoder: excluded regardless of dma
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 2, OTHER_PID, VideoCodecType::DECODER_SOFTWARE, true, 1000);
    // dma = 1000: encoder: excluded
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 3, OTHER_PID, VideoCodecType::ENCODER_HARDWARE, true, 1000);
    ASSERT_EQ(2u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    EXPECT_TRUE(EvaluateCreateOverLimit(SCOPE_TRIGGER_PID));

    EXPECT_FALSE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 1));
    EXPECT_TRUE(HasInstance(SCOPE_FIRST_INSTANCE_ID));
    EXPECT_TRUE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 2));
    EXPECT_TRUE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 3));
}

/**
 * @tc.name      : ReclaimManager_ReclaimedExcludedCandidate_022
 * @tc.desc      : Reclaimed instance is excluded from reclaim candidates
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_ReclaimedExcludedCandidate_022, TestSize.Level1)
{
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(2)}); // hwCap = 2

    // dma = 100 (kept after +11 reclaimed)
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 10, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    // dma = 200 largest (reclaim target)
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 11, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 200);
    ASSERT_EQ(2u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    EXPECT_TRUE(EvaluateCreateOverLimit(SCOPE_TRIGGER_PID));
    EXPECT_FALSE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 11));
    EXPECT_TRUE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 10));

    auto candidates = AVCodecServerManager::GetInstance().SortReclaimCandidates(SCOPE_TRIGGER_PID, false);
    ASSERT_FALSE(candidates.empty());
    EXPECT_EQ(SCOPE_FIRST_INSTANCE_ID + 10, candidates.front().instanceId);
}

/**
 * @tc.name      : ReclaimManager_ReclaimedTwiceIdempotent_022
 * @tc.desc      : Reclaiming the same instance twice is idempotent
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_ReclaimedTwiceIdempotent_022, TestSize.Level1)
{
    // dma = 100: reclaim target instance
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 20, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);

    auto inst = AVCodecServerManager::GetInstance().GetCodecInstanceByInstanceId(SCOPE_FIRST_INSTANCE_ID + 20);
    ASSERT_TRUE(inst.has_value());
    auto *stub = static_cast<CodecServiceStub *>(inst->first.GetRefPtr());
    ASSERT_TRUE(stub != nullptr);

    EXPECT_TRUE(stub->ReclaimInstance()); // first reclaim executes
    EXPECT_FALSE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 20));

    EXPECT_FALSE(stub->ReclaimInstance()); // already reclaimed: filtered, no-op returns false
    EXPECT_FALSE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 20));
}

/**
 * @tc.name      : ReclaimManager_CandidateSortDescending_023
 * @tc.desc      : Candidates sorted by DMA usage descending
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_CandidateSortDescending_023, TestSize.Level1)
{
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 30, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100); // dma = 100
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 31, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 300); // dma = 300
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 32, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 200); // dma = 200

    auto candidates = AVCodecServerManager::GetInstance().SortReclaimCandidates(SCOPE_TRIGGER_PID, false);
    ASSERT_FALSE(candidates.empty());
    EXPECT_EQ(SCOPE_FIRST_INSTANCE_ID + 31, candidates.front().instanceId);
}

/**
 * @tc.name      : ReclaimManager_CandidateSortTopN_023
 * @tc.desc      : Top-N candidates reclaimed by DMA usage descending
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_CandidateSortTopN_023, TestSize.Level1)
{
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(3)}); // hwCap = 3
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 33, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 34, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 300);
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 35, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 200);
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 36, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 50);
    ASSERT_EQ(4u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    EXPECT_TRUE(EvaluateCreateOverLimit(SCOPE_TRIGGER_PID));
    EXPECT_FALSE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 34)); // dma=300
    EXPECT_FALSE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 35)); // dma=200
    EXPECT_TRUE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 33));  // dma=100
    EXPECT_TRUE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 36));  // dma=50
}
// Note: TC-019 "larger adj first" depends on the L11 process-priority interface (IsLowerPriority
// currently always true), which is not landed yet, so it is untestable for now.

/**
 * @tc.name      : ReclaimManager_DynamicMemorySort_024
 * @tc.desc      : Dynamically updated DMA usage participates in sorting
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_DynamicMemorySort_024, TestSize.Level1)
{
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 40, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100); // dma = 100
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 41, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 300); // dma = 300

    auto candidates = AVCodecServerManager::GetInstance().SortReclaimCandidates(SCOPE_TRIGGER_PID, false);
    ASSERT_FALSE(candidates.empty());
    EXPECT_EQ(SCOPE_FIRST_INSTANCE_ID + 41, candidates.front().instanceId);

    // dynamically raise instance 40 dma 100->500, becomes first in sort
    AVCodecServerManager::GetInstance().UpdateInstanceDmaUsage(SCOPE_FIRST_INSTANCE_ID + 40, 500);
    candidates = AVCodecServerManager::GetInstance().SortReclaimCandidates(SCOPE_TRIGGER_PID, false);
    ASSERT_FALSE(candidates.empty());
    EXPECT_EQ(SCOPE_FIRST_INSTANCE_ID + 40, candidates.front().instanceId);
}

/**
 * @tc.name      : ReclaimManager_EmptyCandidateFallback_025
 * @tc.desc      : Empty candidate set returns false and falls back to the memory manager
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_EmptyCandidateFallback_025, TestSize.Level1)
{
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(2)}); // hwCap = 2
    // dma = 100: trigger-process instance (not a candidate)
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 50, SCOPE_TRIGGER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    // dma = 100: trigger-process instance (not a candidate)
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 51, SCOPE_TRIGGER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    ASSERT_EQ(2u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    EXPECT_FALSE(EvaluateCreateOverLimit(SCOPE_TRIGGER_PID));

    EXPECT_TRUE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 50));
    EXPECT_TRUE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 51));
}

/**
 * @tc.name      : ReclaimManager_EmptyCandidateEmptyMap_025
 * @tc.desc      : No candidate found in empty instance map
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_EmptyCandidateEmptyMap_025, TestSize.Level1)
{
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(2)});
    ASSERT_EQ(0u, AVCodecServerManager::GetInstance().CountTotalHwDec());
    EXPECT_TRUE(AVCodecServerManager::GetInstance().SortReclaimCandidates(SCOPE_TRIGGER_PID).empty());
    EXPECT_TRUE(AVCodecServerManager::GetInstance().SortReclaimCandidates(SCOPE_TRIGGER_PID, true).empty());
}

/**
 * @tc.name      : ReclaimManager_CountSecureDec_030
 * @tc.desc      : CountSecureDec counts secure decoders by .secure name suffix
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_CountSecureDec_030, TestSize.Level1)
{
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 60, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100,
                "OMX.test.video.decoder.avc.secure");
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 61, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100,
                "OMX.test.video.decoder.hevc.secure");
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 62, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100,
                "OMX.test.video.decoder.avc");
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 63, SCOPE_TRIGGER_PID, VideoCodecType::DECODER_HARDWARE, true, 100,
                "OMX.test.video.decoder.avc");

    std::vector<pid_t> pids = AVCodecServerManager::GetInstance().GetActiveSecureDecoderPids();
    EXPECT_TRUE(ContainsPid(pids, OTHER_PID));
    EXPECT_FALSE(ContainsPid(pids, SCOPE_TRIGGER_PID));
    EXPECT_EQ(1, CountPid(pids, OTHER_PID));
    EXPECT_EQ(1u, pids.size());
}

/**
 * @tc.name      : ReclaimManager_HighWatermarkBoundaryNoTrigger_031
 * @tc.desc      : No trigger when count+1 equals the high watermark
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_HighWatermarkBoundaryNoTrigger_031, TestSize.Level1)
{
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(10)}); // hwCap = 10
    for (int32_t i = 0; i < 9; ++i) {  // fill 9 instances: count exactly equals high watermark
        // dma = 100: subscribed hardware decoder, dma arbitrary (count-based trigger, dma irrelevant)
        AddInstance(SCOPE_FIRST_INSTANCE_ID + 70 + i, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    }
    ASSERT_EQ(9u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    EXPECT_FALSE(EvaluateCreateOverLimit(SCOPE_TRIGGER_PID));
    EXPECT_EQ(9u, AVCodecServerManager::GetInstance().CountTotalHwDec());
}

/**
 * @tc.name      : ReclaimManager_HighWatermarkBoundaryOverTrigger_031
 * @tc.desc      : One instance over the high watermark triggers reclaim
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_HighWatermarkBoundaryOverTrigger_031, TestSize.Level1)
{
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(10)}); // hwCap = 10
    for (int32_t i = 0; i < 10; ++i) {  // fill 10 instances: count+1 exceeds high watermark
        // dma = 100: subscribed hardware decoder, dma arbitrary (count-based trigger, dma irrelevant)
        AddInstance(SCOPE_FIRST_INSTANCE_ID + 70 + i, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    }
    ASSERT_EQ(10u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    EXPECT_TRUE(EvaluateCreateOverLimit(SCOPE_TRIGGER_PID));
    EXPECT_EQ(8u, AVCodecServerManager::GetInstance().CountTotalHwDec());
}

/**
 * @tc.name      : ReclaimManager_EraseOnReclaim_032
 * @tc.desc      : Erase on reclaim: instance map is the live set, no zombie stub
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_EraseOnReclaim_032, TestSize.Level1)
{
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(2)}); // hwCap = 2
    auto &mgr = AVCodecServerManager::GetInstance();
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 80, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100); // dma = 100
    AddInstance(SCOPE_FIRST_INSTANCE_ID + 81, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 200); // dma = 200
    ASSERT_EQ(2u, mgr.CountTotalHwDec());

    EXPECT_TRUE(EvaluateCreateOverLimit(SCOPE_TRIGGER_PID));

    EXPECT_FALSE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 81));
    EXPECT_TRUE(HasInstance(SCOPE_FIRST_INSTANCE_ID + 80));
    EXPECT_EQ(1u, mgr.CountTotalHwDec());
}

class ReclaimStubSurvivalTest : public testing::Test {
public:
    static void SetUpTestCase(void) {}
    static void TearDownTestCase(void) {}
    void SetUp(void) override
    {
        RemoveTestInstances();
    }
    void TearDown(void) override
    {
        RemoveTestInstances();
    }

    static void RemoveTestInstances()
    {
        auto &mgr = AVCodecServerManager::GetInstance();
        std::vector<sptr<IRemoteObject>> released;
        {
            std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
            auto range = mgr.codecStubMap_.equal_range(TEST_PID);
            for (auto it = range.first; it != range.second;) {
                released.push_back(it->second.first);
                it = mgr.codecStubMap_.erase(it);
            }
        }
        released.clear();
    }
};

/**
 * @tc.name      : ReclaimManager_StubSurviveAfterErase_028
 * @tc.desc      : Stub survives server-side erase and keeps answering AV_ERR_RECLAIM
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStubSurvivalTest, ReclaimManager_StubSurviveAfterErase_028, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    sptr<CodecServiceStub> stub = CodecServiceStub::Create(TEST_INSTANCE_ID);
    ASSERT_TRUE(stub != nullptr);
    sptr<IRemoteObject> object = stub->AsObject();
    ASSERT_TRUE(object != nullptr);
    stub->codecServer_ = CodecServer::Create(TEST_INSTANCE_ID);
    ASSERT_NE(nullptr, stub->codecServer_);
    auto server = std::static_pointer_cast<CodecServer>(stub->codecServer_);
    server->status_ = CodecServer::CONFIGURED;
    ASSERT_EQ(AVCS_ERR_OK, server->SetReclaimCallback([]() {}));
    {
        InstanceInfo info;
        info.instanceId = TEST_INSTANCE_ID;
        info.caller.pid = TEST_PID;
        info.codecType = AVCODEC_TYPE_VIDEO_DECODER;
        info.videoCodecType = VideoCodecType::DECODER_HARDWARE;
        info.isReclaimSubscribed = true;
        std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
        mgr.codecStubMap_.emplace(TEST_PID, std::make_pair(object, info));
    }
    ASSERT_TRUE(mgr.GetInstanceInfoByInstanceId(TEST_INSTANCE_ID).has_value());

    ASSERT_TRUE(stub->ReclaimInstance());
    EXPECT_FALSE(mgr.GetInstanceInfoByInstanceId(TEST_INSTANCE_ID).has_value());

    Media::Format format;
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->Configure(format));
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->Start());
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->Stop());
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->Flush());
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->Reset());
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->SetParameter(format));
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->Start());
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->Start());

    EXPECT_EQ(AVCS_ERR_OK, stub->DestroyStub());
    EXPECT_EQ(AVCS_ERR_OK, stub->DestroyStub());
}

/**
 * @tc.name      : ReclaimManager_LateDestroyStub_029
 * @tc.desc      : Late DestroyStub is idempotent: null codecServer early-return and map miss no-op
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStubSurvivalTest, ReclaimManager_LateDestroyStub_029, TestSize.Level1)
{
    auto &mgr = AVCodecServerManager::GetInstance();
    sptr<CodecServiceStub> stub = CodecServiceStub::Create(TEST_INSTANCE_ID + 1);
    ASSERT_TRUE(stub != nullptr);
    sptr<IRemoteObject> object = stub->AsObject();
    ASSERT_TRUE(object != nullptr);
    stub->codecServer_ = CodecServer::Create(TEST_INSTANCE_ID + 1);
    ASSERT_NE(nullptr, stub->codecServer_);
    auto server = std::static_pointer_cast<CodecServer>(stub->codecServer_);
    server->status_ = CodecServer::CONFIGURED;
    ASSERT_EQ(AVCS_ERR_OK, server->SetReclaimCallback([]() {}));
    {
        InstanceInfo info;
        info.instanceId = TEST_INSTANCE_ID + 1;
        info.caller.pid = TEST_PID;
        info.codecType = AVCODEC_TYPE_VIDEO_DECODER;
        info.videoCodecType = VideoCodecType::DECODER_HARDWARE;
        info.isReclaimSubscribed = true;
        std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
        mgr.codecStubMap_.emplace(TEST_PID, std::make_pair(object, info));
    }

    ASSERT_TRUE(stub->ReclaimInstance());
    ASSERT_FALSE(mgr.GetInstanceInfoByInstanceId(TEST_INSTANCE_ID + 1).has_value());

    EXPECT_EQ(AVCS_ERR_OK, stub->DestroyStub());
    EXPECT_EQ(AVCS_ERR_OK, stub->DestroyStub());

    uint32_t before = mgr.GetInstanceCount();
    mgr.DestroyStubObject(AVCodecServerManager::CODEC, object);
    mgr.DestroyStubObject(AVCodecServerManager::CODEC, object);
    EXPECT_EQ(before, mgr.GetInstanceCount());
}
} // namespace MediaAVCodec
} // namespace OHOS

#endif // ONLY_FOR_FLAGSHIP_CHIP