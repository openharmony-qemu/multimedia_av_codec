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
#include "native_avcapability.h"
#include "native_avcodec_videodecoder.h"
#include "native_avcodec_videoencoder.h"
#include "native_avformat.h"

using namespace std;
using namespace OHOS;
using namespace OHOS::MediaAVCodec;
using namespace testing::ext;

#ifdef ONLY_FOR_FLAGSHIP_CHIP

namespace {
class VideoDecReclaimCapiTest : public VideoDecReclaimTestBase {};

/**
 * @tc.name      : VideoDecReclaim_RegisterBeforePrepare_001
 * @tc.desc      : Register reclaim callback before Prepare returns AV_ERR_OK
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_RegisterBeforePrepare_001, TestSize.Level1)
{
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    int32_t ret = victim->RegisterReclaimCallback([](){});
    ASSERT_EQ(AV_ERR_OK, ret);
}

/**
 * @tc.name      : VideoDecReclaim_CodecNull_002
 * @tc.desc      : Registering with codec=NULL returns AV_ERR_INVALID_VAL
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_CodecNull_002, TestSize.Level1)
{
    OH_AVCodec *nullCodec = nullptr;
    auto ret = OH_VideoDecoder_RegisterReclaimCallback(nullCodec, [](OH_AVCodec*, void*){}, nullptr);
    ASSERT_EQ(AV_ERR_INVALID_VAL, ret);
}

/**
 * @tc.name      : VideoDecReclaim_EncoderCodec_003
 * @tc.desc      : Registering with an encoder instance returns AV_ERR_INVALID_VAL
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_EncoderCodec_003, TestSize.Level1)
{
    OH_AVCodec *enc = OH_VideoEncoder_CreateByMime(CodecMimeType::VIDEO_AVC.data());
    ASSERT_NE(enc, nullptr);
    auto ret = OH_VideoDecoder_RegisterReclaimCallback(enc, [](OH_AVCodec*, void*){}, nullptr);
    OH_VideoEncoder_Destroy(enc);
    ASSERT_EQ(AV_ERR_INVALID_VAL, ret);
}

/**
 * @tc.name      : VideoDecReclaim_CallbackNull_004
 * @tc.desc      : Registering with callback=NULL returns AV_ERR_INVALID_VAL
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_CallbackNull_004, TestSize.Level1)
{
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    auto ret = OH_VideoDecoder_RegisterReclaimCallback(victim->GetCodec(), nullptr, nullptr);
    ASSERT_EQ(AV_ERR_INVALID_VAL, ret);
}

/**
 * @tc.name      : VideoDecReclaim_RegisterAfterPrepare_005
 * @tc.desc      : Registering after Prepare succeeds per current implementation
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_RegisterAfterPrepare_005, TestSize.Level1)
{
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_EQ(AV_ERR_OK, victim->SetCallback());
    ASSERT_EQ(AV_ERR_OK, victim->Configure());
    ASSERT_EQ(AV_ERR_OK, victim->Prepare());
    int32_t ret = victim->RegisterReclaimCallback([](){});
    ASSERT_EQ(AV_ERR_OK, ret);
}

/**
 * @tc.name      : VideoDecReclaim_Reregister_006
 * @tc.desc      : Duplicate registration is rejected (no override)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_Reregister_006, TestSize.Level1)
{
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([](){}));
    int32_t ret = victim->RegisterReclaimCallback([](){});
    ASSERT_NE(AV_ERR_OK, ret);
}

/**
 * @tc.name      : VideoDecReclaim_SoftwareCreateNoReclaim_008
 * @tc.desc      : Software decoder creation does not trigger watermark evaluation
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_SoftwareCreateNoReclaim_008, TestSize.Level1)
{
    auto capability = CodecListMockFactory::GetCapabilityByCategory(CodecMimeType::VIDEO_AVC.data(), false,
                                                                  AVCodecCategory::AVCODEC_SOFTWARE);
    if (capability == nullptr) { GTEST_SKIP() << "No software decoder available"; }
    std::atomic<int32_t> callbackCount{0};
    std::vector<std::shared_ptr<VideoDecReclaimSample>> swInstances;
    for (int32_t i = 0; i < SW_INSTANCE_COUNT; ++i) {
        auto dec = std::make_shared<VideoDecReclaimSample>();
        ASSERT_TRUE(dec->CreateByName(capability->GetName()));
        ASSERT_EQ(AV_ERR_OK, dec->RegisterReclaimCallback([&callbackCount](){ callbackCount.fetch_add(1); }));
        ASSERT_FALSE(dec->IsReclaimed());
        swInstances.push_back(dec);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(SHORT_SETTLE_MS));
    for (const auto &dec : swInstances) {
        ASSERT_FALSE(dec->IsReclaimed());
    }
    ASSERT_EQ(0, callbackCount.load());
}

/**
 * @tc.name      : VideoDecReclaim_SecureDecoderByName_011
 * @tc.desc      : byname secure decoder (name ends .secure) is identified as secure
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_SecureDecoderByName_011, TestSize.Level1)
{
    uint32_t capCount = 0;
    OH_AVCapability **capList = OH_AVCodec_GetCapabilityList(OH_AVCODEC_TYPE_VIDEO_DECODER, &capCount);
    if (capList == nullptr || capCount == 0) {
        GTEST_SKIP() << "No video decoder capability available";
    }
    std::string secureCodecName;
    for (uint32_t i = 0; i < capCount; ++i) {
        if (capList[i] == nullptr) {
            continue;
        }
        const char *name = OH_AVCapability_GetName(capList[i]);
        if (name == nullptr) {
            continue;
        }
        std::string codecName(name);
        bool expectedSecure = IsSecureCodecName(codecName);
        EXPECT_EQ(expectedSecure, OH_AVCapability_IsSecure(capList[i])) << "codecName=" << codecName;
        if (expectedSecure && secureCodecName.empty()) {
            secureCodecName = codecName;
        }
    }
    if (secureCodecName.empty()) {
        GTEST_SKIP() << "No secure video decoder capability on this device";
    }

    auto secureDec = std::make_shared<VideoDecReclaimSample>();
    if (!secureDec->CreateByName(secureCodecName)) {
        GTEST_SKIP() << "Create secure decoder by name failed: " << secureCodecName;
    }
    std::vector<pid_t> securePids;
    ASSERT_EQ(AVCS_ERR_OK, AVCodecMonitor::GetActiveSecureDecoderPids(securePids));
    EXPECT_NE(securePids.end(), std::find(securePids.begin(), securePids.end(), getpid()));
    EXPECT_EQ(AV_ERR_OK, secureDec->Release());

    ASSERT_EQ(AVCS_ERR_OK, AVCodecMonitor::GetActiveSecureDecoderPids(securePids));
    EXPECT_EQ(securePids.end(), std::find(securePids.begin(), securePids.end(), getpid()));

    if (!codecName_.empty() && !IsSecureCodecName(codecName_)) {
        auto normalDec = std::make_shared<VideoDecReclaimSample>();
        ASSERT_TRUE(normalDec->CreateByName(codecName_)) << codecName_;
        ASSERT_EQ(AVCS_ERR_OK, AVCodecMonitor::GetActiveSecureDecoderPids(securePids));
        EXPECT_EQ(securePids.end(), std::find(securePids.begin(), securePids.end(), getpid()));
        EXPECT_EQ(AV_ERR_OK, normalDec->Release());
    }
}

uint32_t FindSecureCapability(std::string &secureCodecName)
{
    uint32_t capCount = 0;
    OH_AVCapability **capList = OH_AVCodec_GetCapabilityList(OH_AVCODEC_TYPE_VIDEO_DECODER, &capCount);
    if (capList == nullptr || capCount == 0) {
        return 0;
    }
    for (uint32_t i = 0; i < capCount; ++i) {
        if (capList[i] == nullptr) {
            continue;
        }
        const char *name = OH_AVCapability_GetName(capList[i]);
        if (name != nullptr && IsSecureCodecName(name)) {
            secureCodecName = name;
            return static_cast<uint32_t>(OH_AVCapability_GetMaxSupportedInstances(capList[i]));
        }
    }
    return 0;
}

/**
 * @tc.name      : VideoDecReclaim_SecureDecoderLimit_012
 * @tc.desc      : Secure decoder at capability limit: create fails, no reclaim or kill
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_SecureDecoderLimit_012, TestSize.Level1)
{
    std::string secureCodecName;
    int32_t maxInstances = static_cast<int32_t>(FindSecureCapability(secureCodecName));
    if (secureCodecName.empty() || maxInstances <= 0 || maxInstances > MAX_CREATE_ATTEMPTS) {
        GTEST_SKIP() << "Unsupported secure decoder capability: " << secureCodecName << ", " << maxInstances;
    }

    std::vector<std::shared_ptr<VideoDecReclaimSample>> instances;
    for (int32_t i = 0; i < maxInstances; ++i) {
        auto dec = std::make_shared<VideoDecReclaimSample>();
        if (!dec->CreateByName(secureCodecName)) {
            for (auto &item : instances) {
                (void)item->Release();
            }
            GTEST_SKIP() << "Cannot reach secure decoder limit, created=" << i;
        }
        instances.push_back(dec);
    }

    auto overflow = std::make_shared<VideoDecReclaimSample>();
    EXPECT_FALSE(overflow->CreateByName(secureCodecName));

    for (auto &item : instances) {
        EXPECT_EQ(AV_ERR_OK, item->RegisterReclaimCallback([]() {}));
        EXPECT_FALSE(item->IsReclaimed());
    }
    for (auto &item : instances) {
        EXPECT_EQ(AV_ERR_OK, item->Release());
    }
}

/**
 * @tc.name      : VideoDecReclaim_UnreclaimedNoCallback_027
 * @tc.desc      : Non-reclaimed instance never receives reclaim callback during lifecycle
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_UnreclaimedNoCallback_027, TestSize.Level1)
{
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    std::atomic<bool> invoked{false};
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([&invoked](){ invoked.store(true); }));

    ASSERT_EQ(AV_ERR_OK, victim->Configure());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Prepare());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Start());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Flush());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Stop());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Reset());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Release());
    ASSERT_FALSE(invoked.load());

    std::this_thread::sleep_for(std::chrono::milliseconds(SHORT_SETTLE_MS));
    ASSERT_FALSE(invoked.load());
}

/**
 * @tc.name      : VideoDecReclaim_CreateLatencyBelow_033
 * @tc.desc      : Create latency below watermark, print statistics
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_CreateLatencyBelow_033, TestSize.Level1)
{
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureCreateOnce(codecName_); }, MEASURE_TIMES);
    if (samples.empty()) { GTEST_SKIP() << "Create failed below watermark"; }
    PrintLatencyStats("create_below_watermark", samples);
}

/**
 * @tc.name      : VideoDecReclaim_CreateLatencyAt_033
 * @tc.desc      : Create latency at watermark including reclaim evaluation overhead
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_CreateLatencyAt_033, TestSize.Level1)
{
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    auto fillers = FillHwDecoders(codecName_, TRIGGER_MAX_INSTANCES);
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureCreateOnce(codecName_); }, MEASURE_TIMES);
    PrintLatencyStats("create_at_watermark", samples);
    ReleaseInstances(fillers);
}

/**
 * @tc.name      : VideoDecReclaim_StartLatencyBelow_034
 * @tc.desc      : Start latency below DMA watermark, print statistics
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_StartLatencyBelow_034, TestSize.Level1)
{
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureStartOnce(codecName_); }, MEASURE_TIMES);
    if (samples.empty()) { GTEST_SKIP() << "Start failed below dma watermark"; }
    PrintLatencyStats("start_below_dma_watermark", samples);
}

/**
 * @tc.name      : VideoDecReclaim_StartLatencyAt_034
 * @tc.desc      : Start latency at DMA watermark, print statistics
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_StartLatencyAt_034, TestSize.Level1)
{
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    auto fillers = FillHwDecoders(codecName_, TRIGGER_MAX_INSTANCES);
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureStartOnce(codecName_); }, MEASURE_TIMES);
    PrintLatencyStats("start_at_dma_watermark", samples);
    ReleaseInstances(fillers);
}

/**
 * @tc.name      : VideoDecReclaim_ReregisterAfterReset_035
 * @tc.desc      : Duplicate registration is rejected, a successful Reset allows registering again
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimCapiTest, VideoDecReclaim_ReregisterAfterReset_035, TestSize.Level1)
{
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([](){}));
    ASSERT_NE(AV_ERR_OK, victim->RegisterReclaimCallback([](){}));

    ASSERT_EQ(AV_ERR_OK, victim->Configure());
    ASSERT_EQ(AV_ERR_OK, victim->Prepare());
    ASSERT_EQ(AV_ERR_OK, victim->Start());
    ASSERT_EQ(AV_ERR_OK, victim->Flush());
    ASSERT_EQ(AV_ERR_OK, victim->Stop());
    ASSERT_EQ(AV_ERR_OK, victim->Reset());

    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([](){}));
}
} // namespace

#endif // ONLY_FOR_FLAGSHIP_CHIP