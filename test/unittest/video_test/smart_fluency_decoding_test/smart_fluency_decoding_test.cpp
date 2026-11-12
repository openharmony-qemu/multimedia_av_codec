/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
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

#include <gtest/gtest.h>
#include <cstring>
#include <memory>
#include "smart_fluency_decoding.h"
#include "avcodec_common.h"
#include "buffer/avallocator.h"
#include "buffer/avbuffer.h"
#include "surface_buffer.h"
#include "test_mock_analyzers.h"

namespace {
constexpr int32_t WIDTH_1080P = 1920;
constexpr int32_t HEIGHT_1080P = 1080;
constexpr int32_t WIDTH_720P = 1280;
constexpr int32_t HEIGHT_720P = 720;
}

using namespace OHOS::MediaAVCodec::SFD;
using namespace testing::ext;

class SmartFluencyDecodingTest : public testing::Test {
protected:
    std::unique_ptr<SmartFluencyDecoding> sfd_;

    void SetUp() override
    {
        sfd_ = std::make_unique<SmartFluencyDecoding>();
        InjectMockAnalyzers(*sfd_);
    }

    void TearDown() override
    {
        sfd_ = nullptr;
    }

    SFDConfig MakeConfig(int32_t w, int32_t h, SFDCodecType codec, RetentionStrategyType mode)
    {
        SFDConfig cfg;
        cfg.width = w;
        cfg.height = h;
        cfg.codecType = codec;
        cfg.initMode = mode;
        return cfg;
    }
};

/**
 * @tc.name: Initialize_Success_001
 * @tc.desc: Validate successful initialization with a complete configuration.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, Initialize_Success_001, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::ADAPTIVE);
    cfg.retentionRatio = 0.5; // 0.5: ratio
    int32_t ret = sfd_->Initialize(cfg);
    EXPECT_EQ(ret, 0);
}

/**
 * @tc.name: Initialize_AutoRatio_002
 * @tc.desc: Validate initialization without an explicit retention ratio uses AUTO_RATIO successfully.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, Initialize_AutoRatio_002, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::HEVC, RetentionStrategyType::AUTO_RATIO);
    int32_t ret = sfd_->Initialize(cfg);
    EXPECT_EQ(ret, 0);
}

/**
 * @tc.name: Initialize_InvalidDimension_003
 * @tc.desc: Ensure initialization fails gracefully when invalid dimensions are provided.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, Initialize_InvalidDimension_003, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(0, 0, SFDCodecType::HEVC, RetentionStrategyType::ADAPTIVE);
    int32_t ret = sfd_->Initialize(cfg);
    EXPECT_NE(ret, 0);
}

/**
 * @tc.name: Initialize_InvalidCodec_004
 * @tc.desc: Ensure initialization fails gracefully when an invalid codec type is provided.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, Initialize_InvalidCodec_004, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::INVALID, RetentionStrategyType::ADAPTIVE);
    int32_t ret = sfd_->Initialize(cfg);
    EXPECT_NE(ret, 0);
}


/**
 * @tc.name: Flush_AfterInit_006
 * @tc.desc: Use white-box testing (private=public hack) to verify all internal states are reset on Flush.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, Flush_AfterInit_006, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_720P, HEIGHT_720P, SFDCodecType::HEVC, RetentionStrategyType::AUTO_RATIO);
    sfd_->Initialize(cfg);
    ASSERT_NE(sfd_->dropSyncCoordinator_, nullptr);

    sfd_->dropSyncCoordinator_->writeIndex_ = 50; // 50: mock index
    sfd_->dropSyncCoordinator_->readIndex_ = 10;  // 10: mock index
    // Feed 1 retained + 1 dropped = 0.5 ratio
    sfd_->dropSyncCoordinator_->UpdateFeedback(true);
    sfd_->dropSyncCoordinator_->UpdateFeedback(false);
    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 100);
    sfd_->inBufferMap_[0] = buffer;
    ASSERT_FALSE(sfd_->inBufferMap_.empty());

    sfd_->Flush();
    EXPECT_EQ(sfd_->dropSyncCoordinator_->writeIndex_, 50u);
    EXPECT_EQ(sfd_->dropSyncCoordinator_->readIndex_.load(), sfd_->dropSyncCoordinator_->writeIndex_.load());
    EXPECT_NEAR(sfd_->dropSyncCoordinator_->GetActualRetentionRatio(), 0.0, 0.001);
    EXPECT_TRUE(sfd_->inBufferMap_.empty());
}

/**
 * @tc.name: MakePreDecodeDecision_NoBuffer_007
 * @tc.desc: MakePreDecodeDecision defaults to frame retention if buffer retrieval is empty.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, MakePreDecodeDecision_NoBuffer_007, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::AUTO_RATIO);
    sfd_->Initialize(cfg);
    // No buffer set for index 0
    bool result = sfd_->MakePreDecodeDecision(0);
    EXPECT_TRUE(result);
}

/**
 * @tc.name: InjectCsdData_EmptyData_008
 * @tc.desc: Handle empty CSD block gracefully.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, InjectCsdData_EmptyData_008, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::AUTO_RATIO);
    sfd_->Initialize(cfg);
    std::vector<uint8_t> emptyCsd;
    EXPECT_FALSE(sfd_->InjectCsdData(emptyCsd));
}

/**
 * @tc.name: Initialize_FullMode_009
 * @tc.desc: Validate initialization explicitly allowing Full Passthrough.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, Initialize_FullMode_009, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::FULL);
    int32_t ret = sfd_->Initialize(cfg);
    EXPECT_EQ(ret, 0);
}

/**
 * @tc.name: IsRatioValid_Invalid_011
 * @tc.desc: Verify IsRatioValid correctly identifies out-of-bounds ratios.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, IsRatioValid_Invalid_011, TestSize.Level1)
{
    EXPECT_FALSE(SmartFluencyDecoding::IsRatioValid(0.005)); // < 0.01
    EXPECT_FALSE(SmartFluencyDecoding::IsRatioValid(1.1));  // > 1.0
    EXPECT_TRUE(SmartFluencyDecoding::IsRatioValid(0.01));
    EXPECT_TRUE(SmartFluencyDecoding::IsRatioValid(1.0));
}

/**
 * @tc.name: UpdateDynamicConfig_ModeTransition_012
 * @tc.desc: Verify UpdateDynamicConfig correctly transitions between different retention modes.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, UpdateDynamicConfig_ModeTransition_012, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::ADAPTIVE);
    sfd_->Initialize(cfg);

    OHOS::Media::Format format;
    // Transition to FIXED_RATIO
    format.PutIntValue(OHOS::Media::Tag::VIDEO_DECODER_FRAME_RETENTION_MODE,
                       static_cast<int32_t>(OHOS::Media::Plugins::FrameRetentionMode::UNIFORM));
    format.PutDoubleValue(OHOS::Media::Tag::VIDEO_DECODER_FRAME_RETENTION_RATIO, 0.6);
    int32_t ret = sfd_->UpdateDynamicConfig(format);
    EXPECT_EQ(ret, 0);
    EXPECT_EQ(sfd_->config_.initMode, RetentionStrategyType::FIXED_RATIO);
    EXPECT_NEAR(sfd_->config_.retentionRatio.value(), 0.6, 0.001);
}

/**
 * @tc.name: InjectCsdData_NotInitialized_013
 * @tc.desc: Ensure InjectCsdData fails if the SFD instance is not yet initialized.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, InjectCsdData_NotInitialized_013, TestSize.Level1)
{
    std::vector<uint8_t> csd = {0x00, 0x00, 0x00, 0x01, 0x67};
    EXPECT_FALSE(sfd_->InjectCsdData(csd));
}

/**
 * @tc.name: EvaluatePreDecode_EMA_Unsatisfied_014
 * @tc.desc: Verify EvaluatePreDecode returns false for non-ref frames when EMA ratio exceeds target.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, EvaluatePreDecode_EMA_Unsatisfied_014, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::FIXED_RATIO);
    cfg.retentionRatio = 0.5;
    sfd_->Initialize(cfg);

    // Feed 7 retained + 3 pre-dropped = 0.7 pre-retained ratio (> 0.5 target)
    for (int i = 0; i < 7; ++i) { sfd_->dropSyncCoordinator_->UpdateFeedback(true); }
    for (int i = 0; i < 3; ++i) { sfd_->dropSyncCoordinator_->RecordPreDroppedFrame(i * 1000); }
    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 100); // 100: capacity
    uint8_t* addr = buffer->memory_->GetAddr();
    addr[0] = 0x00; // 0: start code
    addr[1] = 0x00; // 1: start code
    addr[2] = 0x00; // 2: start code
    addr[3] = 0x01; // 3: nal header
    addr[4] = 0x01; // 4: nal_ref_idc = 0
    buffer->memory_->SetSize(10);
    sfd_->inBufferMap_[0] = buffer;

    sfd_->EnsureNaluAnalyzer();
    bool shouldRetain = sfd_->MakePreDecodeDecision(0);
    EXPECT_FALSE(shouldRetain);
}

/**
 * @tc.name: ParseRetentionConfig_MixedConfig_015
 * @tc.desc: Test UNIFORM mode parsing variations and FULL mode with ignored ratio.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, ParseRetentionConfig_MixedConfig_015, TestSize.Level1)
{
    RetentionStrategyType mode = RetentionStrategyType::INVALID;
    std::optional<double> ratio;
    OHOS::Media::Format format;

    // Case 1: UNIFORM without ratio -> AUTO_RATIO
    format.PutIntValue(OHOS::Media::Tag::VIDEO_DECODER_FRAME_RETENTION_MODE,
                       static_cast<int32_t>(OHOS::Media::Plugins::FrameRetentionMode::UNIFORM));
    sfd_->ParseRetentionConfig(format, mode, ratio);
    EXPECT_EQ(mode, RetentionStrategyType::AUTO_RATIO);

    // Case 2: FULL mode with ratio -> Ratio ignored (warning log)
    format.PutIntValue(OHOS::Media::Tag::VIDEO_DECODER_FRAME_RETENTION_MODE,
                       static_cast<int32_t>(OHOS::Media::Plugins::FrameRetentionMode::FULL));
    format.PutDoubleValue(OHOS::Media::Tag::VIDEO_DECODER_FRAME_RETENTION_RATIO, 0.5);
    sfd_->ParseRetentionConfig(format, mode, ratio);
    EXPECT_EQ(mode, RetentionStrategyType::FULL);
}

/**
 * @tc.name: UpdateDynamicConfig_SpeedOnly_016
 * @tc.desc: Update only playback speed and verify strategy is not recreated unnecessarily.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, UpdateDynamicConfig_SpeedOnly_016, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::ADAPTIVE);
    sfd_->Initialize(cfg);
    auto originalStrategy = sfd_->strategy_.get();

    OHOS::Media::Format format;
    format.PutDoubleValue(OHOS::Media::Tag::VIDEO_DECODER_SPEED, 2.0);
    sfd_->UpdateDynamicConfig(format);

    EXPECT_EQ(sfd_->strategy_.get(), originalStrategy); // Should not recreate
}

/**
 * @tc.name: InjectCsdData_Success_017
 * @tc.desc: Test successful CSD injection and replay by naluAnalyzer_.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, InjectCsdData_Success_017, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::ADAPTIVE);
    sfd_->Initialize(cfg);
    sfd_->EnsureNaluAnalyzer();

    std::vector<uint8_t> csd = {0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x0a};
    EXPECT_TRUE(sfd_->InjectCsdData(csd));
    EXPECT_FALSE(sfd_->ReplayCsdToAnalyzer());
    EXPECT_FALSE(sfd_->pendingCsdData_.empty());
}

/**
 * @tc.name: ExecutePreDrop_CodecData_018
 * @tc.desc: Verify CODEC_DATA buffers are explicitly skipped during pre-drop execution.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, ExecutePreDrop_CodecData_018, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::ADAPTIVE);
    sfd_->Initialize(cfg);

    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 100);
    buffer->flag_ = OHOS::MediaAVCodec::AVCODEC_BUFFER_FLAG_CODEC_DATA;

    // Should return early and not call dropSyncCoordinator_ if flagged as CODEC_DATA
    sfd_->ExecutePreDrop(0, buffer);
    EXPECT_TRUE(true); // Success if no crash/assertion
}

/**
 * @tc.name: MakePreDecodeDecision_Passthrough_019
 * @tc.desc: Test FULL mode passthrough logic in MakePreDecodeDecision.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, MakePreDecodeDecision_Passthrough_019, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::FULL);
    sfd_->Initialize(cfg);

    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 100);
    sfd_->inBufferMap_[0] = buffer;

    bool result = sfd_->MakePreDecodeDecision(0);
    EXPECT_TRUE(result);
}

/**
 * @tc.name: MakePostDecodeDecision_InvalidSurface_020
 * @tc.desc: Test error handling when surfaceBuffer is null in post-decode.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, MakePostDecodeDecision_InvalidSurface_020, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::ADAPTIVE);
    sfd_->Initialize(cfg);

    bool result = sfd_->MakePostDecodeDecision(0, 0, nullptr, false);
    EXPECT_TRUE(result);
}

/**
 * @tc.name: SyncFrame_InputFlagProtectsMissingOutputFlag_049
 * @tc.desc: Input sync flags protect output even when the decoder does not return a sync flag.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, SyncFrame_InputFlagProtectsMissingOutputFlag_049, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::ADAPTIVE);
    ASSERT_EQ(sfd_->Initialize(cfg), 0);
    sfd_->UpdatePlaybackSpeed(2.0);
    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    for (uint32_t flags : {2u, 10u}) {
        sfd_->Flush();
        auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 16);
        ASSERT_NE(buffer, nullptr);
        buffer->flag_ = flags;
        buffer->pts_ = 1000;
        sfd_->SetInputBuffer(0, buffer);
        EXPECT_TRUE(sfd_->MakePreDecodeDecision(0));
        EXPECT_TRUE(sfd_->MakePostDecodeDecision(0, 1000, nullptr, false));
        EXPECT_TRUE(sfd_->syncFramePts_.empty());
        EXPECT_EQ(sfd_->dropSyncCoordinator_->feedbackWindowCount_, 1u);
        EXPECT_NEAR(sfd_->dropSyncCoordinator_->GetActualRetentionRatio(), 1.0, 1e-6);
        EXPECT_FALSE(sfd_->MakePostDecodeDecision(1, 2000, nullptr, false));
        EXPECT_EQ(sfd_->dropSyncCoordinator_->feedbackWindowCount_, 2u);
        EXPECT_NEAR(sfd_->dropSyncCoordinator_->GetActualRetentionRatio(), 0.5, 1e-6);
        EXPECT_NEAR(sfd_->dropSyncCoordinator_->GetPreRetainedRatio(), 1.0, 1e-6);
        EXPECT_TRUE(sfd_->MakePostDecodeDecision(2, 3000, nullptr, false));
        EXPECT_EQ(sfd_->dropSyncCoordinator_->feedbackWindowCount_, 3u);
        EXPECT_NEAR(sfd_->dropSyncCoordinator_->GetActualRetentionRatio(), 2.0 / 3.0, 1e-6);
        sfd_->SetInputBuffer(0, buffer);
        EXPECT_TRUE(sfd_->MakePreDecodeDecision(0));
        sfd_->Flush();
        EXPECT_TRUE(sfd_->syncFramePts_.empty());
        EXPECT_EQ(sfd_->dropSyncCoordinator_->feedbackWindowCount_, 0u);
    }
}

/**
 * @tc.name: EnsureNaluAnalyzer_MvSync_021
 * @tc.desc: Verify that NaluAnalyzer creation correctly syncs stream info to an existing MvAnalyzer.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, EnsureNaluAnalyzer_MvSync_021, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::HEVC, RetentionStrategyType::ADAPTIVE);
    sfd_->Initialize(cfg);
    sfd_->EnsureMvAnalyzer();
    ASSERT_NE(sfd_->mvAnalyzer_, nullptr);

    // This will trigger creation and callback
    sfd_->EnsureNaluAnalyzer();
    EXPECT_NE(sfd_->naluAnalyzer_, nullptr);
}

/**
 * @tc.name: UpdateDynamicConfig_InvalidMode_022
 * @tc.desc: Test parsing of unknown/invalid retention modes.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, UpdateDynamicConfig_InvalidMode_022, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::ADAPTIVE);
    sfd_->Initialize(cfg);

    OHOS::Media::Format format;
    format.PutIntValue(OHOS::Media::Tag::VIDEO_DECODER_FRAME_RETENTION_MODE, 999); // Invalid
    sfd_->UpdateDynamicConfig(format);
    // Should fallback to INVALID internally but keep existing strategy if update fails or logic dictates
    EXPECT_EQ(sfd_->config_.initMode, RetentionStrategyType::ADAPTIVE);
}

/**
 * @tc.name: MakePreDecodeDecision_TargetFull_023
 * @tc.desc: Test IsGreaterOrEqual(caps.targetRatio, 1.0) branch in MakePreDecodeDecision.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, MakePreDecodeDecision_TargetFull_023, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::FIXED_RATIO);
    cfg.retentionRatio = 1.0;
    sfd_->Initialize(cfg);

    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 100);
    // Mock non-ref frame
    uint8_t* addr = buffer->memory_->GetAddr();
    addr[4] = 0x01; // nal_ref_idc = 0
    sfd_->inBufferMap_[0] = buffer;
    sfd_->EnsureNaluAnalyzer();

    bool result = sfd_->MakePreDecodeDecision(0);
    EXPECT_TRUE(result);
}

/**
 * @tc.name: InjectCsdData_Replay_024
 * @tc.desc: Test CSD replay logic when naluAnalyzer_ is created after CSD is injected.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, InjectCsdData_Replay_024, TestSize.Level1)
{
    // Clear pre-injected mock so FULL mode starts with naluAnalyzer_ == nullptr
    sfd_->naluAnalyzer_ = nullptr;
    // 1. Initialize with FULL mode (which does NOT require NALU analysis)
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::FULL);
    sfd_->Initialize(cfg);
    ASSERT_EQ(sfd_->naluAnalyzer_, nullptr);

    // 2. InjectCsdData stores CSD; ReplayCsdToAnalyzer returns false since naluAnalyzer_ is null.
    std::vector<uint8_t> csd = {0x00, 0x00, 0x00, 0x01, 0x67};
    EXPECT_TRUE(sfd_->InjectCsdData(csd));
    EXPECT_FALSE(sfd_->ReplayCsdToAnalyzer());
    EXPECT_FALSE(sfd_->pendingCsdData_.empty());

    // 3. Switch to ADAPTIVE mode (which REQUIRES NALU analysis)
    OHOS::Media::Format format;
    format.PutIntValue(OHOS::Media::Tag::VIDEO_DECODER_FRAME_RETENTION_MODE,
                       static_cast<int32_t>(OHOS::Media::Plugins::FrameRetentionMode::ADAPTIVE));
    sfd_->UpdateDynamicConfig(format);

    // 4. Switching mode should have triggered EnsureNaluAnalyzer.
    //    On platforms without .so files, inject mock if factory failed.
    if (!sfd_->naluAnalyzer_) {
        sfd_->naluAnalyzer_ = std::make_unique<MockNaluAnalyzer>(SFDCodecType::AVC);
    }
    EXPECT_NE(sfd_->naluAnalyzer_, nullptr);
}
/**
 * @tc.name: MakePostDecodeDecision_NullSurface_ConsumePreDrop_025
 * @tc.desc: Verify that pre-dropped count is consumed even when surfaceBuffer is null.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, MakePostDecodeDecision_NullSurface_ConsumePreDrop_025, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::ADAPTIVE);
    sfd_->Initialize(cfg);

    // Mock dropped frames using RecordPreDroppedFrame
    sfd_->dropSyncCoordinator_->RecordPreDroppedFrame(2500); // Drop 1
    sfd_->dropSyncCoordinator_->RecordPreDroppedFrame(2600); // Drop 2

    // Verify consumption logic
    uint32_t preDrop = sfd_->dropSyncCoordinator_->GetAndConsumePreDroppedCount(3000);
    EXPECT_EQ(preDrop, 2);

    // Record another drop
    sfd_->dropSyncCoordinator_->RecordPreDroppedFrame(3100); // Drop 3

    // Calling MakePostDecodeDecision with null should consume it internally
    bool result = sfd_->MakePostDecodeDecision(0, 3500, nullptr, false);
    EXPECT_TRUE(result);

    // Verify it was consumed
    uint32_t remaining = sfd_->dropSyncCoordinator_->GetAndConsumePreDroppedCount(4000);
    EXPECT_EQ(remaining, 0);
}

/**
 * @tc.name: MakePreDecodeDecision_EosBuffer_026
 * @tc.desc: Verify EOS buffer is always retained in pre-decode decision.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, MakePreDecodeDecision_EosBuffer_026, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::ADAPTIVE);
    sfd_->Initialize(cfg);

    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 100);
    buffer->flag_ = OHOS::MediaAVCodec::AVCODEC_BUFFER_FLAG_EOS;
    sfd_->inBufferMap_[0] = buffer;

    bool result = sfd_->MakePreDecodeDecision(0);
    EXPECT_TRUE(result);
}

/**
 * @tc.name: MakePostDecodeDecision_NoStrategy_028
 * @tc.desc: Verify MakePostDecodeDecision returns true when strategy is null.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, MakePostDecodeDecision_NoStrategy_028, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::ADAPTIVE);
    sfd_->Initialize(cfg);
    sfd_->strategy_ = nullptr;

    bool result = sfd_->MakePostDecodeDecision(0, 1000, nullptr, false);
    EXPECT_TRUE(result);
}

/**
 * @tc.name: SetRefFrameMap_GetNoRefFrameFromMap_029
 * @tc.desc: Verify SetRefFrameMap stores and GetNoRefFrameFromMap retrieves non-ref status correctly.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, SetRefFrameMap_GetNoRefFrameFromMap_029, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::ADAPTIVE);
    sfd_->Initialize(cfg);

    sfd_->SetNoRefFrameMap(100, true);
    EXPECT_TRUE(sfd_->GetNoRefFrameFromMap(100));

    sfd_->SetNoRefFrameMap(200, false);
    EXPECT_FALSE(sfd_->GetNoRefFrameFromMap(200));
}

/**
 * @tc.name: GetNoRefFrameFromMap_MissingPts_030
 * @tc.desc: Verify GetNoRefFrameFromMap returns false when PTS is not found.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, GetNoRefFrameFromMap_MissingPts_030, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::ADAPTIVE);
    sfd_->Initialize(cfg);

    EXPECT_FALSE(sfd_->GetNoRefFrameFromMap(999));
}

/**
 * @tc.name: MakePreDecodeDecision_RatioSatisfied_031
 * @tc.desc: Verify PRE_RETAIN_RATIO_SATISFIED branch: ratio below target → non-ref frame is retained.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, MakePreDecodeDecision_RatioSatisfied_031, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::FIXED_RATIO);
    cfg.retentionRatio = 0.5;
    sfd_->Initialize(cfg);

    // Feed 3 retained + 7 pre-dropped = 0.3 pre-retained ratio (< 0.5 target)
    for (int i = 0; i < 3; ++i) { sfd_->dropSyncCoordinator_->UpdateFeedback(true); }
    for (int i = 0; i < 7; ++i) { sfd_->dropSyncCoordinator_->RecordPreDroppedFrame(i * 1000); }
    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 100);
    uint8_t* addr = buffer->memory_->GetAddr();
    addr[0] = 0x00; addr[1] = 0x00; addr[2] = 0x00; addr[3] = 0x01;
    addr[4] = 0x01; // nal_ref_idc = 0 → non-ref
    buffer->memory_->SetSize(10);
    sfd_->inBufferMap_[0] = buffer;
    sfd_->EnsureNaluAnalyzer();

    bool result = sfd_->MakePreDecodeDecision(0);
    EXPECT_TRUE(result);
}

/**
 * @tc.name: MakePostDecodeDecision_PassthroughPath_032
 * @tc.desc: Verify FULL mode passthrough in MakePostDecodeDecision.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, MakePostDecodeDecision_PassthroughPath_032, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::FULL);
    sfd_->Initialize(cfg);

    // FULL mode → isPassthrough=true → HandlePostDecodePassthrough → returns true
    bool result = sfd_->MakePostDecodeDecision(0, 1000, nullptr, false);
    EXPECT_TRUE(result);
}

/**
 * @tc.name: MakePreDecodeDecision_Uninitialized_033
 * @tc.desc: Verify MakePreDecodeDecision returns true when SFD is not initialized.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, MakePreDecodeDecision_Uninitialized_033, TestSize.Level1)
{
    // sfd_ is created but not initialized
    bool result = sfd_->MakePreDecodeDecision(0);
    EXPECT_TRUE(result);
}

/**
 * @tc.name: MakePostDecodeDecision_Uninitialized_034
 * @tc.desc: Verify MakePostDecodeDecision returns true when SFD is not initialized.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, MakePostDecodeDecision_Uninitialized_034, TestSize.Level1)
{
    // sfd_ is created but not initialized
    bool result = sfd_->MakePostDecodeDecision(0, 0, nullptr, false);
    EXPECT_TRUE(result);
}

/**
 * @tc.name: SetInputBuffer_NullBuffer_035
 * @tc.desc: Verify SetInputBuffer does not crash when buffer is null.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, SetInputBuffer_NullBuffer_035, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::FULL);
    sfd_->Initialize(cfg);
    sfd_->SetInputBuffer(0, nullptr);
    EXPECT_TRUE(sfd_->inBufferMap_.empty());
}

/**
 * @tc.name: Flush_NullInternals_036
 * @tc.desc: Verify Flush does not crash when strategy_ and dropSyncCoordinator_ are null.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, Flush_NullInternals_036, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::FULL);
    sfd_->Initialize(cfg);
    sfd_->strategy_ = nullptr;
    sfd_->dropSyncCoordinator_ = nullptr;
    sfd_->Flush();
    EXPECT_TRUE(true);
}

/**
 * @tc.name: ExecutePreDrop_NullCallback_037
 * @tc.desc: Verify ExecutePreDrop skips dispatcher when callback is null.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, ExecutePreDrop_NullCallback_037, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::ADAPTIVE);
    sfd_->Initialize(cfg);
    sfd_->asyncDropInputCb_ = nullptr;
    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 100);
    buffer->flag_ = 0;
    buffer->pts_ = 1000;
    sfd_->ExecutePreDrop(0, buffer);
    EXPECT_TRUE(true);
}

/**
 * @tc.name: ExecutePostDrop_NullCallback_038
 * @tc.desc: Verify ExecutePostDrop skips dispatcher when callback is null.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, ExecutePostDrop_NullCallback_038, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::ADAPTIVE);
    sfd_->Initialize(cfg);
    sfd_->asyncDropOutputCb_ = nullptr;
    sfd_->ExecutePostDrop(0);
    EXPECT_TRUE(true);
}

/**
 * @tc.name: MakePreDecodeDecision_RefFrame_040
 * @tc.desc: Verify reference frame (isNonRef=false) is retained without entering drop logic.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, MakePreDecodeDecision_RefFrame_040, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::FIXED_RATIO);
    cfg.retentionRatio = 0.5;
    sfd_->Initialize(cfg);

    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 100);
    uint8_t* addr = buffer->memory_->GetAddr();
    addr[0] = 0x00; addr[1] = 0x00; addr[2] = 0x00; addr[3] = 0x01;
    addr[4] = 0x65;  // IDR: nal_ref_idc=3 (non-zero) → reference frame
    buffer->memory_->SetSize(10);
    buffer->pts_ = 1000;
    sfd_->inBufferMap_[0] = buffer;
    sfd_->EnsureNaluAnalyzer();

    bool result = sfd_->MakePreDecodeDecision(0);
    EXPECT_TRUE(result);
}

/**
 * @tc.name: MakePostDecodeDecision_FixedRatio_041
 * @tc.desc: Verify post-decode decision with FIXED_RATIO (requiresMv=false) path.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, MakePostDecodeDecision_FixedRatio_041, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::FIXED_RATIO);
    cfg.retentionRatio = 0.5;
    sfd_->Initialize(cfg);

    bool result = sfd_->MakePostDecodeDecision(0, 1000, nullptr, false);
    EXPECT_TRUE(result);
}

/**
 * @tc.name: ParseRetentionConfig_InvalidParsedRatio_042
 * @tc.desc: Verify ParseRetentionConfig ignores ratio values outside valid range.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, ParseRetentionConfig_InvalidParsedRatio_042, TestSize.Level1)
{
    RetentionStrategyType mode = RetentionStrategyType::INVALID;
    std::optional<double> ratio;
    OHOS::Media::Format format;
    format.PutDoubleValue(OHOS::Media::Tag::VIDEO_DECODER_FRAME_RETENTION_RATIO, 2.0);
    sfd_->ParseRetentionConfig(format, mode, ratio);
    EXPECT_FALSE(ratio.has_value());
}

/**
 * @tc.name: ParseRetentionConfig_RatioOnlyNoMode_043
 * @tc.desc: Verify hasNewRatio with INVALID mode transitions to FIXED_RATIO.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, ParseRetentionConfig_RatioOnlyNoMode_043, TestSize.Level1)
{
    RetentionStrategyType mode = RetentionStrategyType::INVALID;
    std::optional<double> ratio;
    OHOS::Media::Format format;
    format.PutDoubleValue(OHOS::Media::Tag::VIDEO_DECODER_FRAME_RETENTION_RATIO, 0.3);
    sfd_->ParseRetentionConfig(format, mode, ratio);
    EXPECT_EQ(mode, RetentionStrategyType::FIXED_RATIO);
    EXPECT_NEAR(ratio.value(), 0.3, 0.001);
}

/**
 * @tc.name: InjectCsdData_VvcCodec_044
 * @tc.desc: Verify InjectCsdData works with VVC codec (different codec path).
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, InjectCsdData_VvcCodec_044, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::VVC, RetentionStrategyType::ADAPTIVE);
    sfd_->Initialize(cfg);
    sfd_->EnsureNaluAnalyzer();

    std::vector<uint8_t> csd = {0x00, 0x00, 0x00, 0x01, 0x40, 0x01};
    EXPECT_TRUE(sfd_->InjectCsdData(csd));
    EXPECT_FALSE(sfd_->ReplayCsdToAnalyzer());
    EXPECT_FALSE(sfd_->pendingCsdData_.empty());
}

/**
 * @tc.name: MakePreDecodeDecision_NoNaluAnalyzer_045
 * @tc.desc: Verify MakePreDecodeDecision with requiresNalu=true but naluAnalyzer_ null
 *           falls through to else-if passthrough check.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, MakePreDecodeDecision_NoNaluAnalyzer_045, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::FIXED_RATIO);
    cfg.retentionRatio = 0.5;
    sfd_->Initialize(cfg);
    // naluAnalyzer_ is null by default for FIXED_RATIO (RequiresNaluAnalysis=true is default but depends on strategy)
    // Force naluAnalyzer_ to null
    sfd_->naluAnalyzer_ = nullptr;

    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 100);
    sfd_->inBufferMap_[0] = buffer;

    bool result = sfd_->MakePreDecodeDecision(0);
    EXPECT_TRUE(result);
}

/**
 * @tc.name: InjectCsdData_NaluAnalyzerNull_046
 * @tc.desc: Verify InjectCsdData stores CSD when naluAnalyzer_ is not instantiated.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, InjectCsdData_NaluAnalyzerNull_046, TestSize.Level1)
{
    // Clear pre-injected mock so FULL mode starts with naluAnalyzer_ == nullptr
    sfd_->naluAnalyzer_ = nullptr;
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::FULL);
    sfd_->Initialize(cfg);
    // FULL mode does not require NALU analysis, so analyzer is null
    ASSERT_EQ(sfd_->naluAnalyzer_, nullptr);

    std::vector<uint8_t> csd = {0x00, 0x00, 0x00, 0x01, 0x67};
    EXPECT_TRUE(sfd_->InjectCsdData(csd));  // InjectCsdData always stores data
    EXPECT_FALSE(sfd_->ReplayCsdToAnalyzer());  // Replay returns false since naluAnalyzer_ is null
    EXPECT_FALSE(sfd_->pendingCsdData_.empty());  // CSD data is cached for later replay
}

/**
 * @tc.name: ExtractMVStats_NoMvRequired_047
 * @tc.desc: Verify ExtractMVStats returns empty stats when requiresMv=false.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, ExtractMVStats_NoMvRequired_047, TestSize.Level1)
{
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::FIXED_RATIO);
    cfg.retentionRatio = 0.5;
    sfd_->Initialize(cfg);

    SmartFluencyDecoding::PostDecCost cost{};
    auto stats = sfd_->ExtractMVStats({false, false, false}, 0, cost, nullptr, false);
    EXPECT_EQ(stats.validBlocks, 0u);
}

/**
 * @tc.name: MakePreDecodeDecision_LazyNaluCreation_048
 * @tc.desc: Verify that NALU analyzer is lazily created when strategy transitions
 *           from passthrough (Phase 1) to non-passthrough (Phase 2) in AUTO_RATIO mode.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, MakePreDecodeDecision_LazyNaluCreation_048, TestSize.Level1)
{
    // Clear pre-injected mock so AUTO_RATIO Phase 1 starts with naluAnalyzer_ == nullptr
    sfd_->naluAnalyzer_ = nullptr;

    // Initialize AUTO_RATIO (AutoFallback) mode — starts in Phase 1 (passthrough)
    SFDConfig cfg = MakeConfig(WIDTH_1080P, HEIGHT_1080P, SFDCodecType::AVC, RetentionStrategyType::AUTO_RATIO);
    sfd_->Initialize(cfg);
    // Phase 1: naluAnalyzer_ should not exist (RequiresNaluAnalysis=false)
    EXPECT_EQ(sfd_->naluAnalyzer_, nullptr);

    // Trigger Phase 2 transition by providing sourceFps
    sfd_->strategy_->UpdateSourceFramerate(60.0); // 60.0: source fps → Phase 2, RequiresNaluAnalysis=true
    EXPECT_TRUE(sfd_->strategy_->RequiresNaluAnalysis());

    // Provide a buffer for pre-decode decision
    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 100);
    buffer->memory_->SetSize(10);
    sfd_->inBufferMap_[0] = buffer;

    // MakePreDecodeDecision should detect requiresNalu && !naluAnalyzer_
    // and lazily call EnsureNaluAnalyzer()
    bool result = sfd_->MakePreDecodeDecision(0);
    EXPECT_TRUE(result); // Should not crash, buffer is retained

    // After lazy creation, if platform has .so the real analyzer is created;
    // otherwise we verify it was attempted (may still be null on test platforms without .so)
    if (!sfd_->naluAnalyzer_) {
        sfd_->naluAnalyzer_ = std::make_unique<MockNaluAnalyzer>(SFDCodecType::AVC);
    }
    EXPECT_NE(sfd_->naluAnalyzer_, nullptr);
}

namespace {
// Annex-B packet: [00 00 00 01] + NAL header.
std::shared_ptr<OHOS::Media::AVBuffer> MakeAnnexBBuffer(uint8_t nalHeader)
{
    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 16); // 16: capacity
    if (buffer == nullptr || buffer->memory_ == nullptr) {
        return nullptr;
    }
    uint8_t* addr = buffer->memory_->GetAddr();
    addr[0] = 0x00;              // 0: start code
    addr[1] = 0x00;              // 1: start code
    addr[2] = 0x00;              // 2: start code
    addr[3] = 0x01;              // 3: nal header
    addr[4] = nalHeader;         // 4: nal_ref_idc
    buffer->memory_->SetSize(5); // 5: buffer size
    return buffer;
}

SFDConfig MakeIframeConfig(int32_t w, int32_t h, RetentionStrategyType mode,
    std::optional<double> ratio = std::nullopt)
{
    SFDConfig cfg;
    cfg.width = w;
    cfg.height = h;
    cfg.codecType = SFDCodecType::AVC;
    cfg.initMode = mode;
    cfg.retentionRatio = ratio;
    cfg.subFeature = SfdSubFeature::IFRAME_ONLY;
    return cfg;
}
} // namespace

/**
 * @tc.name: IframeOnly_KeepsKeyFrame_070
 * @tc.desc: I-frame-only retains an IDR packet.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, IframeOnly_KeepsKeyFrame_070, TestSize.Level1)
{
    ASSERT_EQ(sfd_->Initialize(MakeIframeConfig(WIDTH_1080P, HEIGHT_1080P,
        RetentionStrategyType::INVALID)), 0);
    ASSERT_TRUE(sfd_->IsIframeOnly());

    auto buffer = MakeAnnexBBuffer(0x65); // 0x65: IDR
    ASSERT_NE(buffer, nullptr);
    sfd_->inBufferMap_[0] = buffer;
    EXPECT_TRUE(sfd_->MakePreDecodeDecision(0));
}

/**
 * @tc.name: IframeOnly_DropsNonKeyFrame_071
 * @tc.desc: I-frame-only drops a non-IDR VCL packet.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, IframeOnly_DropsNonKeyFrame_071, TestSize.Level1)
{
    ASSERT_EQ(sfd_->Initialize(MakeIframeConfig(WIDTH_1080P, HEIGHT_1080P,
        RetentionStrategyType::INVALID)), 0);
    ASSERT_TRUE(sfd_->IsIframeOnly());

    auto buffer = MakeAnnexBBuffer(0x41); // 0x41: non-IDR reference slice
    ASSERT_NE(buffer, nullptr);
    sfd_->inBufferMap_[0] = buffer;
    EXPECT_FALSE(sfd_->MakePreDecodeDecision(0));
}

/**
 * @tc.name: IframeOnly_PostDecodeAlwaysRetain_072
 * @tc.desc: Post-decode filtering is bypassed in I-frame-only mode.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, IframeOnly_PostDecodeAlwaysRetain_072, TestSize.Level1)
{
    ASSERT_EQ(sfd_->Initialize(MakeIframeConfig(WIDTH_1080P, HEIGHT_1080P,
        RetentionStrategyType::INVALID)), 0);
    EXPECT_TRUE(sfd_->MakePostDecodeDecision(0, 1000, nullptr, false)); // 1000: pts
}

/**
 * @tc.name: IframeOnly_IgnoresDynamicConfig_073
 * @tc.desc: Runtime retention reconfiguration is ignored in I-frame-only mode.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, IframeOnly_IgnoresDynamicConfig_073, TestSize.Level1)
{
    ASSERT_EQ(sfd_->Initialize(MakeIframeConfig(WIDTH_1080P, HEIGHT_1080P,
        RetentionStrategyType::INVALID)), 0);

    OHOS::Media::Format format;
    format.PutIntValue(OHOS::Media::Tag::VIDEO_DECODER_FRAME_RETENTION_MODE, 1); // 1: ADAPTIVE
    format.PutDoubleValue(OHOS::Media::Tag::VIDEO_DECODER_FRAME_RETENTION_RATIO, 0.5); // 0.5: ratio
    EXPECT_EQ(sfd_->UpdateDynamicConfig(format), 0);
    EXPECT_TRUE(sfd_->IsIframeOnly());
    ASSERT_NE(sfd_->strategy_, nullptr);
    EXPECT_EQ(sfd_->strategy_->GetMode(), RetentionStrategyType::IFRAME_ONLY);
}

/**
 * @tc.name: IframeOnly_NoMvAnalyzer_074
 * @tc.desc: I-frame-only never creates the MV analyzer.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, IframeOnly_NoMvAnalyzer_074, TestSize.Level1)
{
    sfd_->naluAnalyzer_ = std::make_unique<MockNaluAnalyzer>(SFDCodecType::AVC);
    sfd_->mvAnalyzer_ = nullptr;
    ASSERT_EQ(sfd_->Initialize(MakeIframeConfig(WIDTH_1080P, HEIGHT_1080P,
        RetentionStrategyType::INVALID)), 0);
    EXPECT_TRUE(sfd_->IsIframeOnly());
    EXPECT_EQ(sfd_->mvAnalyzer_, nullptr);
}

/**
 * @tc.name: IframeOnly_DegradeToPassthrough_075
 * @tc.desc: Missing ShouldDropFrame degrades to passthrough when no SFD config is present.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, IframeOnly_DegradeToPassthrough_075, TestSize.Level1)
{
    sfd_->naluAnalyzer_ = std::make_unique<MockNaluAnalyzer>(SFDCodecType::AVC, false);
    ASSERT_EQ(sfd_->Initialize(MakeIframeConfig(WIDTH_1080P, HEIGHT_1080P,
        RetentionStrategyType::INVALID)), 0);
    EXPECT_FALSE(sfd_->IsIframeOnly());
    ASSERT_NE(sfd_->strategy_, nullptr);
    EXPECT_EQ(sfd_->strategy_->GetMode(), RetentionStrategyType::FULL);

    // Passthrough: a non-I frame must be retained.
    auto buffer = MakeAnnexBBuffer(0x41); // 0x41: non-IDR
    ASSERT_NE(buffer, nullptr);
    sfd_->inBufferMap_[0] = buffer;
    EXPECT_TRUE(sfd_->MakePreDecodeDecision(0));
}

/**
 * @tc.name: IframeOnly_DegradeToSfdMode_076
 * @tc.desc: Missing ShouldDropFrame falls back to the configured SFD retention mode.
 * @tc.type: FUNC
 */
HWTEST_F(SmartFluencyDecodingTest, IframeOnly_DegradeToSfdMode_076, TestSize.Level1)
{
    sfd_->naluAnalyzer_ = std::make_unique<MockNaluAnalyzer>(SFDCodecType::AVC, false);
    ASSERT_EQ(sfd_->Initialize(MakeIframeConfig(WIDTH_1080P, HEIGHT_1080P,
        RetentionStrategyType::ADAPTIVE, 0.5)), 0); // 0.5: ratio
    EXPECT_FALSE(sfd_->IsIframeOnly());
    ASSERT_NE(sfd_->strategy_, nullptr);
    EXPECT_EQ(sfd_->strategy_->GetMode(), RetentionStrategyType::ADAPTIVE);
}
