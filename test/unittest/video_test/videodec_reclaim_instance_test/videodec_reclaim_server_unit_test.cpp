/*
 * Copyright (C) 2025 Huawei Device Co., Ltd.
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

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <algorithm>
#include <memory>
#include <shared_mutex>
#include <string>
#include <sys/types.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include "avcodec_errors.h"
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

namespace {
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

// Start 只用到 listener 的 UpdateGeneration/RestoreGeneration，测试用最小实现即可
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

// ===================== TC-025：hwCap=0(能力查询异常)不回收 =====================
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
 * @tc.number    : TC-025
 * @tc.name      : ReclaimManager_HwCapZero_NoReclaim
 * @tc.desc      : When GetMaxHwDecInstCnt returns 0, Evaluate(CREATE_HW_OVER_LIMIT) returns false immediately
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimHwCapZeroTest, ReclaimManager_HwCapZero_NoReclaim, TestSize.Level1)
{
    // Inject an empty capability array, simulating GetMaxDecInstCnt() returning 0
    CodecAbilitySingleton::SetTestCapabilityArray({});

    uint32_t hwCap = ReclaimManager::GetInstance().GetMaxHwDecInstCnt();
    ASSERT_EQ(0u, hwCap);

    ReclaimManager::EvaluateContext ctx;
    ctx.callerPid = getpid();
    bool result = ReclaimManager::GetInstance().Evaluate(ReclaimManager::Trigger::CREATE_HW_OVER_LIMIT, ctx, -1);
    ASSERT_FALSE(result);
}

/**
 * @tc.number    : TC-025-EXT
 * @tc.name      : ReclaimManager_HwCapZero_HardwareDecoderMaxInstanceZero
 * @tc.desc      : When hardware decoder maxInstance is 0, hwCap is 0 and no reclaim happens
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimHwCapZeroTest, ReclaimManager_HwCapZero_HardwareDecoderMaxInstanceZero, TestSize.Level1)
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
    bool result = ReclaimManager::GetInstance().Evaluate(ReclaimManager::Trigger::CREATE_HW_OVER_LIMIT, ctx, -1);
    ASSERT_FALSE(result);
}

// ===================== TC-027：水位取整截断(hwCap与90%/80%非整除) =====================
class ReclaimWatermarkTruncationTest : public testing::Test {
public:
    static constexpr int32_t HW_CAP_NON_DIVISIBLE = 11;
    static constexpr uint32_t HIGH_WATERMARK_TRUNCATED = 9; // static_cast<uint32_t>(11 * 0.9)
    static constexpr uint32_t LOW_WATERMARK_TRUNCATED = 8;  // static_cast<uint32_t>(11 * 0.8)
    static constexpr pid_t TRIGGER_PID = 6000;
    static constexpr pid_t VICTIM_PID = 6001;
    static constexpr int32_t FIRST_TEST_INSTANCE_ID = 90000;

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

    // 直接从 AVCodecServerManager 登记硬解解码实例（codecStubMap_ 即 CountTotalHwDec 的数据源）。
    // stub 走真实 CodecServiceStub::Create，使 ReclaimLoop 的 ReclaimInstance 能真正生效，
    // 从而可通过回收前后的整机实例数观察水位判定结果。
    void AddHwDecoderInstance(int32_t instanceId, bool subscribed)
    {
        sptr<CodecServiceStub> stub = CodecServiceStub::Create(instanceId);
        ASSERT_TRUE(stub != nullptr);
        sptr<IRemoteObject> object = stub->AsObject();
        ASSERT_TRUE(object != nullptr);

        InstanceInfo info;
        info.instanceId = instanceId;
        info.caller.pid = VICTIM_PID;
        info.codecType = AVCODEC_TYPE_VIDEO_DECODER;
        info.videoCodecType = VideoCodecType::DECODER_HARDWARE;
        info.isReclaimSubscribed = subscribed;

        auto &mgr = AVCodecServerManager::GetInstance();
        std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
        mgr.codecStubMap_.emplace(VICTIM_PID, std::make_pair(object, info));
    }

    // 清理测试登记的 victim 实例；在锁外释放 stub，避免持 map 锁时触发 stub 回调
    static void RemoveVictimInstances()
    {
        auto &mgr = AVCodecServerManager::GetInstance();
        std::vector<sptr<IRemoteObject>> released;
        {
            std::lock_guard<std::shared_mutex> lock(mgr.mutex_);
            for (auto it = mgr.codecStubMap_.begin(); it != mgr.codecStubMap_.end();) {
                if (it->first == VICTIM_PID) {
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
 * @tc.number    : TC-027
 * @tc.name      : ReclaimManager_TC_027_NonDivisible_TruncatedHighWatermark
 * @tc.desc      : 整机管控场景 / 场景一·回收目标 / 水位取整截断(hwCap与90%/80%非整除)
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimWatermarkTruncationTest, ReclaimManager_TC_027_NonDivisible_TruncatedHighWatermark, TestSize.Level1)
{
    // hwCap=11 → 上水线 static_cast<uint32_t>(11*0.9)=9、下水线 static_cast<uint32_t>(11*0.8)=8
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(HW_CAP_NON_DIVISIBLE)});
    ASSERT_EQ(static_cast<uint32_t>(HW_CAP_NON_DIVISIBLE), ReclaimManager::GetInstance().GetMaxHwDecInstCnt());

    auto &mgr = AVCodecServerManager::GetInstance();
    // 构造整机硬解实例数 = 截断上水线 + 1 = 10：
    // 截断口径 10 > 9 应触发回收；若误用四舍五入（上水线=10）则 10 <= 10 不触发，会在此暴露
    for (int32_t i = 0; i < static_cast<int32_t>(HIGH_WATERMARK_TRUNCATED) + 1; ++i) {
        AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID + i, true);
    }
    ASSERT_EQ(HIGH_WATERMARK_TRUNCATED + 1, mgr.CountTotalHwDec());

    ReclaimManager::EvaluateContext ctx;
    ctx.callerPid = TRIGGER_PID;
    bool result = ReclaimManager::GetInstance().Evaluate(ReclaimManager::Trigger::CREATE_HW_OVER_LIMIT, ctx, -1);

    // 按截断口径触发，并回收到下水线 floor(11*0.8)=8（严格大于才触发、回收至 <= 下水线即停）
    EXPECT_TRUE(result);
    EXPECT_EQ(LOW_WATERMARK_TRUNCATED, mgr.CountTotalHwDec());
}

/**
 * @tc.number    : TC-027
 * @tc.name      : ReclaimManager_TC_027_NonDivisible_AtTruncatedHighWatermark_NoReclaim
 * @tc.desc      : 整机管控场景 / 场景一·回收目标 / 整机数恰好==截断上水线不触发(严格大于才触发)
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimWatermarkTruncationTest, ReclaimManager_TC_027_NonDivisible_AtTruncatedHighWatermark_NoReclaim,
         TestSize.Level1)
{
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(HW_CAP_NON_DIVISIBLE)});
    ASSERT_EQ(static_cast<uint32_t>(HW_CAP_NON_DIVISIBLE), ReclaimManager::GetInstance().GetMaxHwDecInstCnt());

    auto &mgr = AVCodecServerManager::GetInstance();
    // 整机硬解实例数 == 截断上水线(9)：未超过，不触发回收，实例数保持不变
    for (int32_t i = 0; i < static_cast<int32_t>(HIGH_WATERMARK_TRUNCATED); ++i) {
        AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID + i, true);
    }
    ASSERT_EQ(HIGH_WATERMARK_TRUNCATED, mgr.CountTotalHwDec());

    ReclaimManager::EvaluateContext ctx;
    ctx.callerPid = TRIGGER_PID;
    bool result = ReclaimManager::GetInstance().Evaluate(ReclaimManager::Trigger::CREATE_HW_OVER_LIMIT, ctx, -1);

    EXPECT_FALSE(result);
    EXPECT_EQ(HIGH_WATERMARK_TRUNCATED, mgr.CountTotalHwDec());
}

// ===================== TC-036/038/042/043：Start 失败触发/重试 =====================
// CodecServiceStub::Start 的失败触发路径（TC-036/TC-037）服务端故障注入测试。
// 业务代码口径（CodecServiceStub::Start）：
//   Start 返回 AVCS_ERR_NO_MEMORY（DMA 不足）          -> MEM_INSUFFICIENT 回收编排后重试一次
//   Start 返回 AVCS_ERR_INSUFFICIENT_HARDWARE_RESOURCES -> CREATE_HW_OVER_LIMIT 回收编排后重试一次
//   Start 返回其他错误码                              -> 不进回收编排、不重试、错误码原样返回
class ReclaimStartErrorTest : public testing::Test {
public:
    static constexpr int32_t TEST_INSTANCE_ID = 3701;
    static constexpr char HW_DECODER_NAME[] = "video.H.Decoder.Name.00";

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

    // 创建 stub + 完成 Init，并置为可 Start 的 CONFIGURED 状态的硬解视频解码实例
    sptr<CodecServiceStub> CreateConfiguredHwDecoderStub()
    {
        sptr<CodecServiceStub> stub = CodecServiceStub::Create(TEST_INSTANCE_ID);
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
        stub->isHwVideoDecoder_ = true;
        server->status_ = CodecServer::CONFIGURED;
        return stub;
    }

    std::shared_ptr<CodecBaseMock> codecBaseMock_ = nullptr;
};

/**
 * @tc.number    : TC-036
 * @tc.name      : ReclaimStart_TC_036_InsufficientHw_ReclaimAndRetry
 * @tc.desc      : 整机管控场景 / 场景三·触发 / Start返回INSUFFICIENT_HARDWARE_RESOURCES触发回收编排
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartErrorTest, ReclaimStart_TC_036_InsufficientHw_ReclaimAndRetry, TestSize.Level1)
{
    // Start 返回 INSUFFICIENT_HARDWARE_RESOURCES -> CREATE_HW_OVER_LIMIT 回收编排,重试 Start 一次
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(2)
        .WillOnce(Return(AVCS_ERR_INSUFFICIENT_HARDWARE_RESOURCES))
        .WillOnce(Return(AVCS_ERR_OK));

    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);

    // 首次失败已触发回收编排,重试 Start 成功
    EXPECT_EQ(AVCS_ERR_OK, stub->Start());
}

/**
 * @tc.number    : TC-037
 * @tc.name      : ReclaimStart_TC_037_NonDmaError_NoReclaimRetry
 * @tc.desc      : 整机管控场景 / 场景三·触发 / 非DMA错误码Start失败
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartErrorTest, ReclaimStart_TC_037_NonDmaError_NoReclaimRetry, TestSize.Level1)
{
    // Start 返回非 DMA(NO_MEMORY)/非硬件实例不足(INSUFFICIENT_HARDWARE_RESOURCES) 错误码:
    // 不进回收编排、不重试(Start 仅被调用一次),错误码原样返回
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(1).WillOnce(Return(AVCS_ERR_UNKNOWN));

    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);

    EXPECT_EQ(AVCS_ERR_UNKNOWN, stub->Start());
}

/**
 * @tc.number    : TC-041
 * @tc.name      : ReclaimStart_TC_041_SurfaceModeStartFailure_Retries
 * @tc.desc      : 整机管控场景 / 重试·边界 / 输入surface模式(CreateInputSurface)Start失败
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartErrorTest, ReclaimStart_TC_041_SurfaceModeStartFailure_Retries, TestSize.Level1)
{
    // 以业务代码为准：Start 重试只按错误码区分(NO_MEMORY/INSUFFICIENT_HARDWARE_RESOURCES)，
    // 不按 surface/buffer 模式区分。输入 surface 模式的硬解视频解码，Start 返回资源不足错误时
    // 同样先回收编排再重试一次。当前实现未对 surface 模式豁免重试。
    // 注：TC-041 文档预期"直接返回错误,不做透明重试"(备注 L8 取舍，待确认)，与当前实现不一致；
    //     若最终拍板豁免 surface 模式，须在 CodecServiceStub::Start 增加模式判断，届时改本用例。
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(2)
        .WillOnce(Return(AVCS_ERR_INSUFFICIENT_HARDWARE_RESOURCES))
        .WillOnce(Return(AVCS_ERR_OK));

    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);
    auto server = std::static_pointer_cast<CodecServer>(stub->codecServer_);
    ASSERT_TRUE(server != nullptr);
    // 模拟输入 surface 模式
    server->isCreateSurface_ = true;
    server->isSurfaceMode_ = true;

    // 当前实现：surface 模式同样走回收编排 + 重试一次成功
    EXPECT_EQ(AVCS_ERR_OK, stub->Start());
}

/**
 * @tc.number    : TC-042
 * @tc.name      : ReclaimStart_TC_042_FullFunctionAfterReclaimRetry
 * @tc.desc      : 整机管控场景 / 重试·完整性 / 重试成功后全功能(Start/Flush/Stop/Reset 全生命周期)
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStartErrorTest, ReclaimStart_TC_042_FullFunctionAfterReclaimRetry, TestSize.Level1)
{
    // 以业务代码为准：Start 资源不足失败 → 回收编排 → 直接重试 Start 成功（不重建实例、配置保持，
    // 方案 5.6：插件消化恢复操作）。重试成功后实例保持完整功能，可继续 Start/Flush/Stop/Reset。
    // （动态参数 SetParameter 依赖 GetCapabilityByName 能力注入，mock 不走该数组，属参数校验范围，不在本用例。）
    ExpectCreateAndInit();
    EXPECT_CALL(*codecBaseMock_, Start(_)).Times(3)
        .WillOnce(Return(AVCS_ERR_INSUFFICIENT_HARDWARE_RESOURCES)) // 首次失败(带参)
        .WillOnce(Return(AVCS_ERR_OK))                              // 回收编排后重试成功
        .WillOnce(Return(AVCS_ERR_OK));                             // Flush 后再次 Start
    EXPECT_CALL(*codecBaseMock_, Flush()).WillRepeatedly(Return(AVCS_ERR_OK));
    EXPECT_CALL(*codecBaseMock_, Stop()).WillRepeatedly(Return(AVCS_ERR_OK));
    EXPECT_CALL(*codecBaseMock_, Reset()).WillRepeatedly(Return(AVCS_ERR_OK));

    sptr<CodecServiceStub> stub = CreateConfiguredHwDecoderStub();
    ASSERT_TRUE(stub != nullptr);
    auto server = std::static_pointer_cast<CodecServer>(stub->codecServer_);
    ASSERT_TRUE(server != nullptr);

    // 重试成功：Start 返回 OK，实例进入 RUNNING（功能正常）
    EXPECT_EQ(AVCS_ERR_OK, stub->Start());
    EXPECT_EQ(CodecServer::RUNNING, server->status_);

    // 重试成功后全功能：Flush / Start / Stop / Reset 均正常
    EXPECT_EQ(AVCS_ERR_OK, server->Flush());
    EXPECT_EQ(CodecServer::FLUSHED, server->status_);

    EXPECT_EQ(AVCS_ERR_OK, server->Start());
    EXPECT_EQ(CodecServer::RUNNING, server->status_);

    EXPECT_EQ(AVCS_ERR_OK, server->Stop());
    EXPECT_EQ(CodecServer::CONFIGURED, server->status_);

    EXPECT_EQ(AVCS_ERR_OK, server->Reset());
    EXPECT_EQ(CodecServer::INITIALIZED, server->status_);
}

// ===================== TC-038/040：MEM_INSUFFICIENT 回收策略 =====================
// TC-038：MEM_INSUFFICIENT 回收策略——按候选 dmaUsage 降序回收，累计释放量 >= lackMemorySize 即停。
// 候选（InstanceInfo.dmaUsage/isReclaimSubscribed/videoCodecType）直接注入 codecStubMap_，
// stub 走真实 CodecServiceStub::Create，使 ReclaimInstance 真正生效（回收即出 map）。
class ReclaimMemInsufficientTest : public testing::Test {
public:
    static constexpr pid_t TRIGGER_PID = 7200;
    static constexpr pid_t VICTIM_PID = 7201;
    static constexpr int32_t FIRST_TEST_INSTANCE_ID = 92000;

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
        ctx.callerPid = TRIGGER_PID;
        ctx.lackMemorySize = lackMemorySize;
        return ReclaimManager::GetInstance().Evaluate(ReclaimManager::Trigger::MEM_INSUFFICIENT, ctx, -1);
    }
};

/**
 * @tc.number    : TC-038
 * @tc.name      : ReclaimManager_TC_038_StopWhenFreedMeetsLack
 * @tc.desc      : 整机管控场景 / 场景三·回收策略 / 回收至累计释放量>=lackMemorySize即停
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimMemInsufficientTest, ReclaimManager_TC_038_StopWhenFreedMeetsLack, TestSize.Level1)
{
    // 候选按 dmaUsage 降序回收：300 先回收即凑够 250，200/100 不再回收
    AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID, 300);
    AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID + 1, 200);
    AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID + 2, 100);
    ASSERT_EQ(3u, VictimInstanceCount());

    EXPECT_TRUE(EvaluateMemInsufficient(250));

    EXPECT_EQ(2u, VictimInstanceCount());
    EXPECT_FALSE(HasInstance(FIRST_TEST_INSTANCE_ID));
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID + 1));
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID + 2));
}

/**
 * @tc.number    : TC-038
 * @tc.name      : ReclaimManager_TC_038_ReclaimAllWhenLackExceedsSum
 * @tc.desc      : 整机管控场景 / 场景三·回收策略 / 缺口大于全部候选释放量时全部回收
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimMemInsufficientTest, ReclaimManager_TC_038_ReclaimAllWhenLackExceedsSum, TestSize.Level1)
{
    // 候选按 dmaUsage 降序依次回收 200、150、100，直到累计 >= 450
    AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID, 100);
    AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID + 1, 150);
    AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID + 2, 200);
    ASSERT_EQ(3u, VictimInstanceCount());

    EXPECT_TRUE(EvaluateMemInsufficient(450));

    EXPECT_EQ(0u, VictimInstanceCount());
}

/**
 * @tc.number    : TC-038
 * @tc.name      : ReclaimManager_TC_038_ZeroLackNoReclaim
 * @tc.desc      : 整机管控场景 / 场景三·回收策略 / lackMemorySize=0 时不做任何回收
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimMemInsufficientTest, ReclaimManager_TC_038_ZeroLackNoReclaim, TestSize.Level1)
{
    AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID, 100);
    AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID + 1, 200);
    ASSERT_EQ(2u, VictimInstanceCount());

    // freed(0) >= lack(0) 恒满足，不回收
    EXPECT_FALSE(EvaluateMemInsufficient(0));
    EXPECT_EQ(2u, VictimInstanceCount());
}

/**
 * @tc.number    : TC-038
 * @tc.name      : ReclaimManager_TC_038_ZeroDmaUsageCandidateFiltered
 * @tc.desc      : 整机管控场景 / 场景三·回收策略 / dmaUsage=0 的候选对凑缺口无贡献，不纳入回收
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimMemInsufficientTest, ReclaimManager_TC_038_ZeroDmaUsageCandidateFiltered, TestSize.Level1)
{
    AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID, 0);   // 计量为 0，回收它无贡献
    AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID + 1, 100);
    ASSERT_EQ(2u, VictimInstanceCount());

    // 只应回收 dmaUsage=100 的候选，dmaUsage=0 的保留
    EXPECT_TRUE(EvaluateMemInsufficient(50));
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID));
    EXPECT_FALSE(HasInstance(FIRST_TEST_INSTANCE_ID + 1));
}

/**
 * @tc.number    : TC-039
 * @tc.name      : ReclaimManager_TC_039_AccumulateExactPartialSum
 * @tc.desc      : 整机管控场景 / 场景三·回收策略 / 累计释放量口径:候选按 dmaUsage 逐例累加
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimMemInsufficientTest, ReclaimManager_TC_039_AccumulateExactPartialSum, TestSize.Level1)
{
    // 候选侧 freed 累计口径 = 每个被回收候选的 dmaUsage 逐例相加。
    // 250 + 150 = 400 恰好满足 lack=400：应回收 250 和 150 两个，100 保留；
    // 若不是"逐例累加"(例如只取最大一个)，250 >= 400 不成立，行为会不同
    AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID, 250);
    AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID + 1, 150);
    AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID + 2, 100);
    ASSERT_EQ(3u, VictimInstanceCount());

    EXPECT_TRUE(EvaluateMemInsufficient(400));

    EXPECT_EQ(1u, VictimInstanceCount());
    EXPECT_FALSE(HasInstance(FIRST_TEST_INSTANCE_ID));
    EXPECT_FALSE(HasInstance(FIRST_TEST_INSTANCE_ID + 1));
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID + 2));
}

/**
 * @tc.number    : TC-039
 * @tc.name      : ReclaimManager_TC_039_AccumulateMultiInstancesSamePid
 * @tc.desc      : 整机管控场景 / 场景三·回收策略 / 同进程多个实例按实例逐例累加释放量
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimMemInsufficientTest, ReclaimManager_TC_039_AccumulateMultiInstancesSamePid, TestSize.Level1)
{
    // 同一 pid 下两个实例各 100：lack=150 时单个不够，须累计 100+100=200 才停，两个都回收
    AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID, 100);
    AddHwDecoderInstance(FIRST_TEST_INSTANCE_ID + 1, 100);
    ASSERT_EQ(2u, VictimInstanceCount());

    EXPECT_TRUE(EvaluateMemInsufficient(150));

    EXPECT_EQ(0u, VictimInstanceCount());
}
// 注：AMS 按 pid 累加（KillByPid 查杀后按 victim pid 汇总其全部实例释放量）依赖 L11 adj/AMS 接口，
//     当前 KillByPid 未实现（恒返回 false，不进入兜底循环），待接口落地后补测。

// ===================== TC-040/047/049/050/051/062/064/065：候选范围/过滤/排序/空集/计数/水位边界 =====================
// TC-040：候选范围过滤——仅硬解/安全硬解可入候选；软解、编码器、触发进程自身被排除。
// 直接注入不同 videoCodecType / caller.pid 的实例到 codecStubMap_，
// 以 CREATE_HW_OVER_LIMIT 触发回收编排，观察哪些实例被回收（出 map）。
class ReclaimCandidateScopeTest : public testing::Test {
public:
    static constexpr pid_t TRIGGER_PID = 7300;
    static constexpr pid_t OTHER_PID = 7301;
    static constexpr int32_t FIRST_TEST_INSTANCE_ID = 93000;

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
            const std::vector<pid_t> pids = {TRIGGER_PID, OTHER_PID};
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
 * @tc.number    : TC-040
 * @tc.name      : ReclaimManager_TC_040_SecureHardwareDecoderIsCandidate
 * @tc.desc      : 整机管控场景 / 场景三·候选范围 / 安全硬解(DECODER_HARDWARE)可入候选
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_TC_040_SecureHardwareDecoderIsCandidate, TestSize.Level1)
{
    // hwCap=3 -> 上水线 floor(3*0.9)=2、下水线 floor(3*0.8)=2
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(3)});
    ASSERT_EQ(3u, ReclaimManager::GetInstance().GetMaxHwDecInstCnt());

    // A1 普通硬解(dma=100)、A2 安全硬解(dma=200)、C 触发进程自身硬解(dma=0)
    AddInstance(FIRST_TEST_INSTANCE_ID, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    AddInstance(FIRST_TEST_INSTANCE_ID + 1, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 200,
                "OMX.test.video.decoder.avc.secure");
    AddInstance(FIRST_TEST_INSTANCE_ID + 2, TRIGGER_PID, VideoCodecType::DECODER_HARDWARE, true, 0);
    ASSERT_EQ(3u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    // count=3 > 上水线2：回收一个到下水线2，安全硬解(更大 dma)被选中
    EXPECT_TRUE(EvaluateCreateOverLimit(TRIGGER_PID));

    EXPECT_FALSE(HasInstance(FIRST_TEST_INSTANCE_ID + 1)); // 安全硬解被回收 => 安全硬解可入候选
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID));
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID + 2));
}

/**
 * @tc.number    : TC-040
 * @tc.name      : ReclaimManager_TC_040_TriggerProcessSelfExcluded
 * @tc.desc      : 整机管控场景 / 场景三·候选范围 / 触发进程自身实例不参与候选
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_TC_040_TriggerProcessSelfExcluded, TestSize.Level1)
{
    // hwCap=2 -> 上水线 floor(2*0.9)=1、下水线 floor(2*0.8)=1
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(2)});

    // A 其他进程硬解(dma=100)、C 触发进程自身硬解(dma=1000，占用最大)
    AddInstance(FIRST_TEST_INSTANCE_ID, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    AddInstance(FIRST_TEST_INSTANCE_ID + 1, TRIGGER_PID, VideoCodecType::DECODER_HARDWARE, true, 1000);
    ASSERT_EQ(2u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    // count=2 > 上水线1：回收一个；触发进程自身(即使占用最大)不被选为候选
    EXPECT_TRUE(EvaluateCreateOverLimit(TRIGGER_PID));

    EXPECT_FALSE(HasInstance(FIRST_TEST_INSTANCE_ID));
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID + 1)); // 自身实例未被回收
}

/**
 * @tc.number    : TC-040
 * @tc.name      : ReclaimManager_TC_040_SoftwareAndEncoderExcluded
 * @tc.desc      : 整机管控场景 / 场景三·候选范围 / 软解、编码器实例不被纳入候选
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_TC_040_SoftwareAndEncoderExcluded, TestSize.Level1)
{
    // hwCap=2 -> 上水线1、下水线1
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(2)});

    // 候选硬解 A1(dma=100)、A2(dma=200)；软解 B 与编码器 D 即使占用最大(1000)也不进候选
    AddInstance(FIRST_TEST_INSTANCE_ID, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    AddInstance(FIRST_TEST_INSTANCE_ID + 1, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 200);
    AddInstance(FIRST_TEST_INSTANCE_ID + 2, OTHER_PID, VideoCodecType::DECODER_SOFTWARE, true, 1000);
    AddInstance(FIRST_TEST_INSTANCE_ID + 3, OTHER_PID, VideoCodecType::ENCODER_HARDWARE, true, 1000);
    // CountTotalHwDec 只统计 DECODER_HARDWARE：A1、A2 => 2
    ASSERT_EQ(2u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    // count=2 > 上水线1：回收一个；软解/编码器不受影响
    EXPECT_TRUE(EvaluateCreateOverLimit(TRIGGER_PID));

    EXPECT_FALSE(HasInstance(FIRST_TEST_INSTANCE_ID + 1));
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID));
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID + 2)); // 软解未被回收
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID + 3)); // 编码器未被回收
}

/**
 * @tc.number    : TC-044
 * @tc.name      : ReclaimManager_TC_044_ReclaimedExcludedFromCandidate
 * @tc.desc      : 候选与兜底 / 候选·过滤规则 / 已回收(isReclaimed_=true)实例不再入选
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_TC_044_ReclaimedExcludedFromCandidate, TestSize.Level1)
{
    // 业务代码口径：回收即 erase（ReclaimInstance -> DestroyStubObject），已回收实例不在 map 中，
    // SortReclaimCandidates 遍历不到，天然不再入选
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(2)}); // hwCap=2 -> 上水线1、下水线1

    // A(dma=100)、B(dma=200) 均为其他进程已订阅硬解候选
    AddInstance(FIRST_TEST_INSTANCE_ID + 10, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    AddInstance(FIRST_TEST_INSTANCE_ID + 11, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 200);
    ASSERT_EQ(2u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    // 触发一次回收：回收 dmaUsage 最大的 B 并出 map
    EXPECT_TRUE(EvaluateCreateOverLimit(TRIGGER_PID));
    EXPECT_FALSE(HasInstance(FIRST_TEST_INSTANCE_ID + 11));
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID + 10));

    // 再次选候选：返回 A，已回收的 B 不再被选中
    auto candidates = AVCodecServerManager::GetInstance().SortReclaimCandidates(TRIGGER_PID, false);
    ASSERT_FALSE(candidates.empty());
    EXPECT_EQ(FIRST_TEST_INSTANCE_ID + 10, candidates.front().instanceId);
}

/**
 * @tc.number    : TC-044
 * @tc.name      : ReclaimManager_TC_044_ReclaimInstanceTwiceIdempotent
 * @tc.desc      : 候选与兜底 / 候选·过滤规则 / 同一实例重复回收幂等安全(isReclaimed_ CAS)
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_TC_044_ReclaimInstanceTwiceIdempotent, TestSize.Level1)
{
    AddInstance(FIRST_TEST_INSTANCE_ID + 20, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);

    auto inst = AVCodecServerManager::GetInstance().GetCodecInstanceByInstanceId(FIRST_TEST_INSTANCE_ID + 20);
    ASSERT_TRUE(inst.has_value());
    auto *stub = static_cast<CodecServiceStub *>(inst->first.GetRefPtr());
    ASSERT_TRUE(stub != nullptr);

    // 第一次回收：正常回收并出 map
    EXPECT_EQ(AVCS_ERR_OK, stub->ReclaimInstance());
    EXPECT_FALSE(HasInstance(FIRST_TEST_INSTANCE_ID + 20));

    // 第二次回收：isReclaimed_ CAS 幂等早退，不重复释放、不崩溃
    EXPECT_EQ(AVCS_ERR_OK, stub->ReclaimInstance());
    EXPECT_FALSE(HasInstance(FIRST_TEST_INSTANCE_ID + 20));
}

/**
 * @tc.number    : TC-046
 * @tc.name      : ReclaimManager_TC_046_SelectCandidateByDmaUsageDescending
 * @tc.desc      : 候选与兜底 / 候选·排序 / victim排序:adj数值大优先→value(memoryUsage)降序
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_TC_046_SelectCandidateByDmaUsageDescending, TestSize.Level1)
{
    // 以业务代码为准(SortReclaimCandidates):adj 尚未对接(仅 IsLowerPriority 占位恒 true),
    // 当前仅按 dmaUsage 降序取最大者。此处验证 value 降序选择
    AddInstance(FIRST_TEST_INSTANCE_ID + 30, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    AddInstance(FIRST_TEST_INSTANCE_ID + 31, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 300);
    AddInstance(FIRST_TEST_INSTANCE_ID + 32, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 200);

    auto candidates = AVCodecServerManager::GetInstance().SortReclaimCandidates(TRIGGER_PID, false);
    ASSERT_FALSE(candidates.empty());
    EXPECT_EQ(FIRST_TEST_INSTANCE_ID + 31, candidates.front().instanceId); // dmaUsage 最大(300)者优先
}

/**
 * @tc.number    : TC-046
 * @tc.name      : ReclaimManager_TC_046_ReclaimTopNByDmaUsageDescending
 * @tc.desc      : 候选与兜底 / 候选·排序 / 按 dmaUsage 降序依次回收最大的前 N 个
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_TC_046_ReclaimTopNByDmaUsageDescending, TestSize.Level1)
{
    // hwCap=3 -> 上水线 floor(3*0.9)=2、下水线 floor(3*0.8)=2
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(3)});
    AddInstance(FIRST_TEST_INSTANCE_ID + 33, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    AddInstance(FIRST_TEST_INSTANCE_ID + 34, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 300);
    AddInstance(FIRST_TEST_INSTANCE_ID + 35, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 200);
    AddInstance(FIRST_TEST_INSTANCE_ID + 36, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 50);
    ASSERT_EQ(4u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    // count=4 > 上水线2：回收 2 个到下水线2，应为 dmaUsage 最大的两个(300、200)
    EXPECT_TRUE(EvaluateCreateOverLimit(TRIGGER_PID));
    EXPECT_FALSE(HasInstance(FIRST_TEST_INSTANCE_ID + 34)); // dma=300
    EXPECT_FALSE(HasInstance(FIRST_TEST_INSTANCE_ID + 35)); // dma=200
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID + 33));  // dma=100
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID + 36));  // dma=50
}
// 注：TC-046 的"adj 数值大优先"依赖 L11 adj/AMS 接口(IsLowerPriority 当前恒 true)，未落地，暂不可测。

/**
 * @tc.number    : TC-047
 * @tc.name      : ReclaimManager_TC_047_DmaUsageDynamicUpdateUsedInSort
 * @tc.desc      : 候选与兜底 / 候选·排序 / memoryUsage(dmaUsage)动态更新后参与排序
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_TC_047_DmaUsageDynamicUpdateUsedInSort, TestSize.Level1)
{
    // 以业务代码为准:候选排序读取 map 中 InstanceInfo.dmaUsage 的当前快照;
    // UpdateInstanceDmaUsage 锁内更新后,最新值参与排序
    AddInstance(FIRST_TEST_INSTANCE_ID + 40, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    AddInstance(FIRST_TEST_INSTANCE_ID + 41, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 300);

    // 初始:dmaUsage 最大(300)者被选中
    auto candidates = AVCodecServerManager::GetInstance().SortReclaimCandidates(TRIGGER_PID, false);
    ASSERT_FALSE(candidates.empty());
    EXPECT_EQ(FIRST_TEST_INSTANCE_ID + 41, candidates.front().instanceId);

    // 动态更新 A 的 dmaUsage 为 500 后,最新值参与排序:A(500) 被选中
    AVCodecServerManager::GetInstance().UpdateInstanceDmaUsage(FIRST_TEST_INSTANCE_ID + 40, 500);
    candidates = AVCodecServerManager::GetInstance().SortReclaimCandidates(TRIGGER_PID, false);
    ASSERT_FALSE(candidates.empty());
    EXPECT_EQ(FIRST_TEST_INSTANCE_ID + 40, candidates.front().instanceId);
}

/**
 * @tc.number    : TC-048
 * @tc.name      : ReclaimManager_TC_048_EmptyCandidateReturnsFalse
 * @tc.desc      : 候选与兜底 / 候选·空集 / 候选为空→返回false转AMS
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_TC_048_EmptyCandidateReturnsFalse, TestSize.Level1)
{
    // 以业务代码为准:候选为空(实例全部属于触发进程自身,自身不入候选)时,
    // ReclaimLoop 候选阶段返回 false,随后进入 AMS 兜底(KillByPid,当前 L11 未落地恒返回 false),
    // 不做任何回收。
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(2)}); // 上水线1、下水线1
    AddInstance(FIRST_TEST_INSTANCE_ID + 50, TRIGGER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    AddInstance(FIRST_TEST_INSTANCE_ID + 51, TRIGGER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    ASSERT_EQ(2u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    // count=2 > 上水线1 触发评估,但候选为空
    EXPECT_FALSE(EvaluateCreateOverLimit(TRIGGER_PID));

    // 实例均未被回收
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID + 50));
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID + 51));
}

/**
 * @tc.number    : TC-048
 * @tc.name      : ReclaimManager_TC_048_NoCandidateInEmptyMap
 * @tc.desc      : 候选与兜底 / 候选·空集 / 整机无硬解实例时不触发回收
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_TC_048_NoCandidateInEmptyMap, TestSize.Level1)
{
    // 整机无任何实例:不超上水线(0 <= high),评估返回 false,不做回收
    ASSERT_EQ(0u, AVCodecServerManager::GetInstance().CountTotalHwDec());
    EXPECT_FALSE(EvaluateCreateOverLimit(TRIGGER_PID));
}
// 注：AMS 兜底(KillByPid)依赖 L11 adj/AMS 接口,当前恒返回 false,兜底查杀动作暂不可测。

/**
 * @tc.number    : TC-059
 * @tc.name      : ReclaimManager_TC_059_CountSecureDecBySecureSuffix
 * @tc.desc      : 回收执行与生命周期 / 计数·口径 / CountSecureDec按.secure计数
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_TC_059_CountSecureDecBySecureSuffix, TestSize.Level1)
{
    // 以业务代码为准:CountSecureDec 已删除(补91),安全解码实例计数由
    // GetActiveSecureDecoderPids 按 name 含 ".secure" 收集创建方 pid(同进程多实例按 pid 去重)
    // OTHER_PID: 2 个安全实例 + 1 个普通实例;TRIGGER_PID: 仅 1 个普通实例
    AddInstance(FIRST_TEST_INSTANCE_ID + 60, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100,
                "OMX.test.video.decoder.avc.secure");
    AddInstance(FIRST_TEST_INSTANCE_ID + 61, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100,
                "OMX.test.video.decoder.hevc.secure");
    AddInstance(FIRST_TEST_INSTANCE_ID + 62, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100,
                "OMX.test.video.decoder.avc");
    AddInstance(FIRST_TEST_INSTANCE_ID + 63, TRIGGER_PID, VideoCodecType::DECODER_HARDWARE, true, 100,
                "OMX.test.video.decoder.avc");

    std::vector<pid_t> pids = AVCodecServerManager::GetInstance().GetActiveSecureDecoderPids();
    // 按 .secure 计数:仅含安全实例的 pid 被计入(OTHER_PID 有、TRIGGER_PID 只有普通实例故无)
    EXPECT_TRUE(ContainsPid(pids, OTHER_PID));
    EXPECT_FALSE(ContainsPid(pids, TRIGGER_PID));
    // 同进程多个安全实例按 pid 只计一次(去重)
    EXPECT_EQ(1, CountPid(pids, OTHER_PID));
    EXPECT_EQ(1u, pids.size());
}

/**
 * @tc.number    : TC-061
 * @tc.name      : ReclaimManager_TC_061_AtHighWatermarkNoTrigger
 * @tc.desc      : 边界值 / 边界·水位 / count 恰好等于上水线时不触发
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_TC_061_AtHighWatermarkNoTrigger, TestSize.Level1)
{
    // hwCap=10 -> 上水线 floor(10*0.9)=9、下水线 floor(10*0.8)=8
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(10)});
    // count 恰好等于上水线(9):严格大于才触发,故不触发、无回收
    for (int32_t i = 0; i < 9; ++i) {
        AddInstance(FIRST_TEST_INSTANCE_ID + 70 + i, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    }
    ASSERT_EQ(9u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    EXPECT_FALSE(EvaluateCreateOverLimit(TRIGGER_PID));
    EXPECT_EQ(9u, AVCodecServerManager::GetInstance().CountTotalHwDec());
}

/**
 * @tc.number    : TC-061
 * @tc.name      : ReclaimManager_TC_061_OneOverHighWatermarkTriggers
 * @tc.desc      : 边界值 / 边界·水位 / count 超出上水线1个时触发回收
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_TC_061_OneOverHighWatermarkTriggers, TestSize.Level1)
{
    // hwCap=10 -> 上水线9、下水线8
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(10)});
    // count 超出上水线1个(10):触发回收,回收到下水线(8)
    for (int32_t i = 0; i < 10; ++i) {
        AddInstance(FIRST_TEST_INSTANCE_ID + 70 + i, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    }
    ASSERT_EQ(10u, AVCodecServerManager::GetInstance().CountTotalHwDec());

    EXPECT_TRUE(EvaluateCreateOverLimit(TRIGGER_PID));
    EXPECT_EQ(8u, AVCodecServerManager::GetInstance().CountTotalHwDec());
}

/**
 * @tc.number    : TC-062
 * @tc.name      : ReclaimManager_TC_062_EraseOnReclaimMapIsLiveSet
 * @tc.desc      : 性能长稳与回归 / stub·记账 / 回收即erase:map即真实存活集合,无僵尸stub
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimCandidateScopeTest, ReclaimManager_TC_062_EraseOnReclaimMapIsLiveSet, TestSize.Level1)
{
    // 业务代码:ReclaimInstance 内同步 erase(ReclaimInstance -> DestroyStubObject),
    // codecStubMap_ 即真实存活集合,回收后 map 中无该 stub(无僵尸),计数无污染
    CodecAbilitySingleton::SetTestCapabilityArray({MakeHwCapability(2)}); // 上水线1、下水线1
    auto &mgr = AVCodecServerManager::GetInstance();
    AddInstance(FIRST_TEST_INSTANCE_ID + 80, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 100);
    AddInstance(FIRST_TEST_INSTANCE_ID + 81, OTHER_PID, VideoCodecType::DECODER_HARDWARE, true, 200);
    ASSERT_EQ(2u, mgr.CountTotalHwDec());

    // 触发回收:count=2 > 上水线1,回收 dmaUsage 最大的一个(ID+81)
    EXPECT_TRUE(EvaluateCreateOverLimit(TRIGGER_PID));

    // 回收后即 erase:map 中无该 stub(无僵尸),计数无污染
    EXPECT_FALSE(HasInstance(FIRST_TEST_INSTANCE_ID + 81));
    EXPECT_TRUE(HasInstance(FIRST_TEST_INSTANCE_ID + 80));
    EXPECT_EQ(1u, mgr.CountTotalHwDec());
}

// ===================== TC-056/060：stub 记账/幂等 =====================
// TC-056：stub 记账——回收即从 codecStubMap_ erase，但 stub 对象靠客户端引用存活，
// 回收后持续应答 AVCS_ERR_RECLAIM，直至引用断开。
class ReclaimStubSurvivalTest : public testing::Test {
public:
    static constexpr pid_t TEST_PID = 7601;
    static constexpr int32_t TEST_INSTANCE_ID = 96000;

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
 * @tc.number    : TC-056
 * @tc.name      : ReclaimManager_TC_056_StubSurvivesAfterEraseAndPersistentReclaim
 * @tc.desc      : 回收执行与生命周期 / stub·记账 / erase后stub对象存活,持续应答AV_ERR_RECLAIM
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStubSurvivalTest, ReclaimManager_TC_056_StubSurvivesAfterEraseAndPersistentReclaim, TestSize.Level1)
{
    // 以业务代码为准：ReclaimInstance 内完成 Release + DestroyStubObject(出 map)，
    // 对象靠客户端 binder 引用存活，回收后各接口经 CHECK_RECLAIMED 持续应答 AVCS_ERR_RECLAIM
    auto &mgr = AVCodecServerManager::GetInstance();

    // 1. 创建并注册一个硬解实例 stub，并持有其引用(模拟客户端 binder 引用)
    sptr<CodecServiceStub> stub = CodecServiceStub::Create(TEST_INSTANCE_ID);
    ASSERT_TRUE(stub != nullptr);
    sptr<IRemoteObject> object = stub->AsObject();
    ASSERT_TRUE(object != nullptr);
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

    // 2. 回收：释放 codecServer_ 并从 map erase
    ASSERT_EQ(AVCS_ERR_OK, stub->ReclaimInstance());
    EXPECT_FALSE(mgr.GetInstanceInfoByInstanceId(TEST_INSTANCE_ID).has_value());

    // 3. stub 对象仍存活(持有引用)，回收后各接口持续应答 AVCS_ERR_RECLAIM
    Media::Format format;
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->Configure(format));
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->Start());
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->Stop());
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->Flush());
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->Reset());
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->SetParameter(format));
    // 重复调用，持续应答(幂等)
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->Start());
    EXPECT_EQ(AVCS_ERR_RECLAIM, stub->Start());

    // 4. 回收后唯一可用接口 Destroy 幂等正常(直至客户端引用断开)
    EXPECT_EQ(AVCS_ERR_OK, stub->DestroyStub());
    EXPECT_EQ(AVCS_ERR_OK, stub->DestroyStub());
    // 5. 离开作用域后引用释放，~CodecServiceStub 析构不崩溃
}

/**
 * @tc.number    : TC-057
 * @tc.name      : ReclaimManager_TC_057_LateDestroyStubIdempotent
 * @tc.desc      : 回收执行与生命周期 / stub·幂等 / 晚到DestroyStub:codecServer_==nullptr早退+map未命中no-op
 * @tc.type      : FUNC
 */
HWTEST_F(ReclaimStubSurvivalTest, ReclaimManager_TC_057_LateDestroyStubIdempotent, TestSize.Level1)
{
    // 以业务代码为准:DestroyStub 在 isReclaimed_/codecServer_==nullptr 时早退返回 OK(幂等);
    // DestroyStubObject 对已从 map 移除的对象 find 失败即 no-op
    auto &mgr = AVCodecServerManager::GetInstance();
    sptr<CodecServiceStub> stub = CodecServiceStub::Create(TEST_INSTANCE_ID + 1);
    ASSERT_TRUE(stub != nullptr);
    sptr<IRemoteObject> object = stub->AsObject();
    ASSERT_TRUE(object != nullptr);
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

    // 回收:codecServer_ 置空、出 map
    ASSERT_EQ(AVCS_ERR_OK, stub->ReclaimInstance());
    ASSERT_FALSE(mgr.GetInstanceInfoByInstanceId(TEST_INSTANCE_ID + 1).has_value());

    // 晚到 DestroyStub:codecServer_==nullptr/isReclaimed_ 早退,重复调用幂等无副作用
    EXPECT_EQ(AVCS_ERR_OK, stub->DestroyStub());
    EXPECT_EQ(AVCS_ERR_OK, stub->DestroyStub());

    // map 未命中 no-op:对已从 map 移除的对象再 erase,不崩溃、计数不变
    uint32_t before = mgr.GetInstanceCount();
    mgr.DestroyStubObject(AVCodecServerManager::CODEC, object);
    mgr.DestroyStubObject(AVCodecServerManager::CODEC, object);
    EXPECT_EQ(before, mgr.GetInstanceCount());
}
} // namespace MediaAVCodec
} // namespace OHOS
