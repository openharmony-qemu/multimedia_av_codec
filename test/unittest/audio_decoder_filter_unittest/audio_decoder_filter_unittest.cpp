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

#include "audio_decoder_filter_unittest.h"

using namespace testing;
using namespace testing::ext;
using namespace OHOS::Media;
using namespace OHOS::Media::Pipeline;
namespace OHOS::Media {
constexpr const int32_t ID_TEST = 0;
constexpr const int64_t NUM_TEST = 1;
constexpr const int64_t SAMEPLE_S24P = 1;

class TestFilterCallback : public Pipeline::FilterCallback {
public:
    TestFilterCallback() = default;
    ~TestFilterCallback() = default;
    Status OnCallback(const std::shared_ptr<Pipeline::Filter>& filter,
        Pipeline::FilterCallBackCommand cmd, Pipeline::StreamType outType)
    {
        return Status::OK;
    }
};

void AudioDecoderFilterUnitTest::SetUpTestCase(void) {}

void AudioDecoderFilterUnitTest::TearDownTestCase(void) {}

void AudioDecoderFilterUnitTest::SetUp(void)
{
    audioDecoderFilter_ = std::make_shared<AudioDecoderFilter>("test", FilterType::FILTERTYPE_AENC);
}

void AudioDecoderFilterUnitTest::TearDown(void)
{
    audioDecoderFilter_ = nullptr;
}

/**
 * @tc.name  : Test DoRelease
 * @tc.number: DoRelease_001
 * @tc.desc  : Test isReleased_.load() == true
 */
HWTEST_F(AudioDecoderFilterUnitTest, DoRelease_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    auto ret = audioDecoderFilter_->DoRelease();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name  : Test UpdateTrackInfoSampleFormat
 * @tc.number: UpdateTrackInfoSampleFormat_001
 * @tc.desc  : Test sampleRateGetRes == fasle && sampleRate < SAMPLE_RATE_48K
 *             Test sampleFormatGetRes == true
 */
HWTEST_F(AudioDecoderFilterUnitTest, UpdateTrackInfoSampleFormat_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    std::string mime = "audio/x-ape";
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    audioDecoderFilter_->UpdateTrackInfoSampleFormat(mime, meta);
    int32_t sampleRate = NUM_TEST;
    meta->GetData(Tag::AUDIO_SAMPLE_FORMAT, sampleRate);
    EXPECT_EQ(sampleRate, Plugins::SAMPLE_S16LE);

    meta->SetData(Tag::AUDIO_SAMPLE_RATE, ID_TEST);
    meta->SetData(Tag::AUDIO_SAMPLE_FORMAT, SAMEPLE_S24P);
    audioDecoderFilter_->UpdateTrackInfoSampleFormat(mime, meta);
    meta->GetData(Tag::AUDIO_SAMPLE_FORMAT, sampleRate);
    EXPECT_EQ(sampleRate, SAMEPLE_S32LE);
}

/**
 * @tc.name  : Test SetDecryptionConfig
 * @tc.number: SetDecryptionConfig_001
 * @tc.desc  : Test keySessionProxy == nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, SetDecryptionConfig_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    sptr<DrmStandard::IMediaKeySessionService> keySessionProxy = nullptr;
    bool svp = true;
    auto ret = audioDecoderFilter_->SetDecryptionConfig(keySessionProxy, svp);
    EXPECT_EQ(ret, Status::ERROR_INVALID_PARAMETER);
}

/**
 * @tc.name  : Test IsNeedProcessInput
 * @tc.number: IsNeedProcessInput_001
 * @tc.desc  : Test bufferStatus_ != BUFFER_STATUS_AVAIL_NONE
 */
HWTEST_F(AudioDecoderFilterUnitTest, IsNeedProcessInput_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->bufferStatus_ = static_cast<uint32_t>(InOutPortBufferStatus::INIT_IGNORE_RET);
    bool isOutPort = true;
    auto ret = audioDecoderFilter_->IsNeedProcessInput(isOutPort);
    EXPECT_EQ(ret, true);
}

/**
 * @tc.name  : Test ResetOutputAudioMime
 * @tc.number: ResetOutputAudioMime_001
 * @tc.desc  : Test meta_ != nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, ResetOutputAudioMime_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->meta_ = std::make_shared<Meta>();
    audioDecoderFilter_->meta_->SetData(Tag::MIME_TYPE, "audio/mp3");
    std::string mimeType = "audio/raw";
    audioDecoderFilter_->ResetOutputAudioMime(mimeType);
    EXPECT_TRUE(audioDecoderFilter_->isDecOnlyMode_);
    ASSERT_NE(audioDecoderFilter_->outputMeta_, nullptr);
    std::string outputMime;
    EXPECT_TRUE(audioDecoderFilter_->outputMeta_->GetData(Tag::MIME_TYPE, outputMime));
    EXPECT_EQ(outputMime, mimeType);
}

/**
 * @tc.name  : Test ResetOutputAudioMime
 * @tc.number: ResetOutputAudioMime_002
 * @tc.desc  : Test meta_ == nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, ResetOutputAudioMime_002, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->meta_ = nullptr;
    std::string mimeType = "audio/raw";
    audioDecoderFilter_->ResetOutputAudioMime(mimeType);
    EXPECT_FALSE(audioDecoderFilter_->isDecOnlyMode_);
    EXPECT_EQ(audioDecoderFilter_->outputMeta_, nullptr);
}

/**
 * @tc.name  : Test OnError
 * @tc.number: OnError_001
 * @tc.desc  : Test eventReceiver_ == nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, OnError_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->OnError(CodecErrorType::CODEC_DRM_DECRYTION_FAILED, 111);
    audioDecoderFilter_->OnError(CodecErrorType::CODEC_ERROR_INTERNAL, 111);
}

/**
 * @tc.name  : Test OnError
 * @tc.number: OnError_002
 * @tc.desc  : Test CODEC_DRM_DECRYTION_FAILED with meta_ == nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, OnError_002, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    auto eventReceiver = std::make_shared<MockEventReceiver>();
    audioDecoderFilter_->eventReceiver_ = eventReceiver;
    audioDecoderFilter_->meta_ = nullptr;
    EXPECT_CALL(*eventReceiver, OnEvent(_)).Times(1);
    audioDecoderFilter_->OnError(CodecErrorType::CODEC_DRM_DECRYTION_FAILED, 111);
}

/**
 * @tc.name  : Test OnError
 * @tc.number: OnError_003
 * @tc.desc  : Test CODEC_DRM_DECRYTION_FAILED with meta_ != nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, OnError_003, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    auto eventReceiver = std::make_shared<MockEventReceiver>();
    audioDecoderFilter_->eventReceiver_ = eventReceiver;
    audioDecoderFilter_->meta_ = std::make_shared<Meta>();
    audioDecoderFilter_->meta_->SetData(Tag::MIME_TYPE, "audio/mpeg");
    EXPECT_CALL(*eventReceiver, OnEvent(_)).Times(1);
    audioDecoderFilter_->OnError(CodecErrorType::CODEC_DRM_DECRYTION_FAILED, 111);
}

/**
 * @tc.name  : Test OnError
 * @tc.number: OnError_004
 * @tc.desc  : Test errorType is not CODEC_DRM_DECRYTION_FAILED
 */
HWTEST_F(AudioDecoderFilterUnitTest, OnError_004, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    auto eventReceiver = std::make_shared<MockEventReceiver>();
    audioDecoderFilter_->eventReceiver_ = eventReceiver;
    EXPECT_CALL(*eventReceiver, OnEvent(_)).Times(0);
    audioDecoderFilter_->OnError(CodecErrorType::CODEC_ERROR_INTERNAL, 111);
}

/**
 * @tc.name  : Test AudioDecoderCallback OnError
 * @tc.number: CallbackOnError_001
 * @tc.desc  : Test audioDecoderFilter_ == nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, CallbackOnError_001, TestSize.Level0)
{
    std::shared_ptr<AudioDecoderCallback> audioDecoderCallback =
        std::make_shared<AudioDecoderCallback>(nullptr);
    audioDecoderCallback->OnError(MediaAVCodec::AVCodecErrorType::AVCODEC_ERROR_DECRYTION_FAILED, 111);
    audioDecoderCallback->OnError(MediaAVCodec::AVCodecErrorType::AVCODEC_ERROR_EXTEND_START, 111);
}

/**
 * @tc.name  : Test AudioDecoderCallback OnError
 * @tc.number: CallbackOnError_002
 * @tc.desc  : Test AVCODEC_ERROR_DECRYTION_FAILED with valid filter
 */
HWTEST_F(AudioDecoderFilterUnitTest, CallbackOnError_002, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    auto eventReceiver = std::make_shared<MockEventReceiver>();
    audioDecoderFilter_->eventReceiver_ = eventReceiver;
    audioDecoderFilter_->meta_ = std::make_shared<Meta>();
    audioDecoderFilter_->meta_->SetData(Tag::MIME_TYPE, "audio/mpeg");
    std::shared_ptr<AudioDecoderCallback> audioDecoderCallback =
        std::make_shared<AudioDecoderCallback>(audioDecoderFilter_);
    EXPECT_CALL(*eventReceiver, OnEvent(_)).Times(1);
    audioDecoderCallback->OnError(MediaAVCodec::AVCodecErrorType::AVCODEC_ERROR_DECRYTION_FAILED, 111);
}

/**
 * @tc.name  : Test AudioDecoderCallback OnError
 * @tc.number: CallbackOnError_003
 * @tc.desc  : Test errorType is not AVCODEC_ERROR_DECRYTION_FAILED
 */
HWTEST_F(AudioDecoderFilterUnitTest, CallbackOnError_003, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    auto eventReceiver = std::make_shared<MockEventReceiver>();
    audioDecoderFilter_->eventReceiver_ = eventReceiver;
    std::shared_ptr<AudioDecoderCallback> audioDecoderCallback =
        std::make_shared<AudioDecoderCallback>(audioDecoderFilter_);
    EXPECT_CALL(*eventReceiver, OnEvent(_)).Times(0);
    audioDecoderCallback->OnError(MediaAVCodec::AVCodecErrorType::AVCODEC_ERROR_EXTEND_START, 111);
}

/**
 * @tc.name  : Test UpdateNext
 * @tc.number: UpdateNext_001
 * @tc.desc  : Test UpdateNext with nullptr and valid filter
 */
HWTEST_F(AudioDecoderFilterUnitTest, UpdateNext_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    EXPECT_EQ(audioDecoderFilter_->UpdateNext(nullptr, StreamType::STREAMTYPE_PACKED), Status::OK);
    auto nextFilter = std::make_shared<AudioDecoderFilter>("next", FilterType::FILTERTYPE_ADEC);
    EXPECT_EQ(audioDecoderFilter_->UpdateNext(nextFilter, StreamType::STREAMTYPE_RAW_AUDIO), Status::OK);
}

/**
 * @tc.name  : Test UnLinkNext
 * @tc.number: UnLinkNext_001
 * @tc.desc  : Test nextFilter == nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, UnLinkNext_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    EXPECT_EQ(audioDecoderFilter_->UnLinkNext(nullptr, StreamType::STREAMTYPE_PACKED),
        Status::ERROR_INVALID_OPERATION);
}

/**
 * @tc.name  : Test UnLinkNext
 * @tc.number: UnLinkNext_002
 * @tc.desc  : Test nextFilter_ == nextFilter
 */
HWTEST_F(AudioDecoderFilterUnitTest, UnLinkNext_002, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    auto nextFilter = std::make_shared<AudioDecoderFilter>("next", FilterType::FILTERTYPE_ADEC);
    audioDecoderFilter_->nextFilter_ = nextFilter;
    EXPECT_EQ(audioDecoderFilter_->UnLinkNext(nextFilter, StreamType::STREAMTYPE_RAW_AUDIO), Status::OK);
    EXPECT_EQ(audioDecoderFilter_->nextFilter_, nullptr);
}

/**
 * @tc.name  : Test UnLinkNext
 * @tc.number: UnLinkNext_003
 * @tc.desc  : Test nextFilter_ != nextFilter
 */
HWTEST_F(AudioDecoderFilterUnitTest, UnLinkNext_003, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    auto filterA = std::make_shared<AudioDecoderFilter>("filterA", FilterType::FILTERTYPE_ADEC);
    auto filterB = std::make_shared<AudioDecoderFilter>("filterB", FilterType::FILTERTYPE_ADEC);
    audioDecoderFilter_->nextFilter_ = filterA;
    EXPECT_EQ(audioDecoderFilter_->UnLinkNext(filterB, StreamType::STREAMTYPE_RAW_AUDIO), Status::OK);
    EXPECT_EQ(audioDecoderFilter_->nextFilter_, filterA);
}

/**
 * @tc.name  : Test GetFilterType
 * @tc.number: GetFilterType_001
 * @tc.desc  : Test GetFilterType with FILTERTYPE_AENC and FILTERTYPE_ADEC
 */
HWTEST_F(AudioDecoderFilterUnitTest, GetFilterType_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    EXPECT_EQ(audioDecoderFilter_->GetFilterType(), FilterType::FILTERTYPE_AENC);
    audioDecoderFilter_->filterType_ = FilterType::FILTERTYPE_ADEC;
    EXPECT_EQ(audioDecoderFilter_->GetFilterType(), FilterType::FILTERTYPE_ADEC);
}

/**
 * @tc.name  : Test GetFilterType
 * @tc.number: GetFilterType_002
 * @tc.desc  : Test GetFilterType with async/sync mode constructor
 */
HWTEST_F(AudioDecoderFilterUnitTest, GetFilterType_002, TestSize.Level0)
{
    auto asyncFilter = std::make_shared<AudioDecoderFilter>("test", FilterType::FILTERTYPE_ADEC, true);
    asyncFilter->isReleased_.store(true);
    EXPECT_EQ(asyncFilter->GetFilterType(), FilterType::FILTERTYPE_ADEC);
    auto syncFilter = std::make_shared<AudioDecoderFilter>("test", FilterType::FILTERTYPE_AENC, false);
    syncFilter->isReleased_.store(true);
    EXPECT_EQ(syncFilter->GetFilterType(), FilterType::FILTERTYPE_AENC);
}

/**
 * @tc.name  : Test OnDumpInfo
 * @tc.number: OnDumpInfo_001
 * @tc.desc  : Test decoder_ == nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, OnDumpInfo_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->OnDumpInfo(-1);
    audioDecoderFilter_->OnDumpInfo(1);
}

/**
 * @tc.name  : Test OnDumpInfo
 * @tc.number: OnDumpInfo_002
 * @tc.desc  : Test decoder_ != nullptr with invalid fd and queue
 */
HWTEST_F(AudioDecoderFilterUnitTest, OnDumpInfo_002, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->Init(nullptr, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->OnDumpInfo(-1);
    audioDecoderFilter_->OnDumpInfo(1);
}

/**
 * @tc.name  : Test DoPrepare
 * @tc.number: DoPrepare_001
 * @tc.desc  : Test DoPrepare with FILTERTYPE_AENC, FILTERTYPE_ADEC and default filter type
 */
HWTEST_F(AudioDecoderFilterUnitTest, DoPrepare_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    auto eventReceiver = std::make_shared<MockEventReceiver>();
    auto filterCallback = std::make_shared<TestFilterCallback>();
    audioDecoderFilter_->Init(eventReceiver, filterCallback);
    audioDecoderFilter_->isReleased_.store(true);
    EXPECT_EQ(audioDecoderFilter_->DoPrepare(), Status::OK);
    audioDecoderFilter_->filterType_ = FilterType::FILTERTYPE_ADEC;
    EXPECT_EQ(audioDecoderFilter_->DoPrepare(), Status::OK);
    audioDecoderFilter_->filterType_ = FilterType::FILTERTYPE_SOURCE;
    EXPECT_EQ(audioDecoderFilter_->DoPrepare(), Status::OK);
}

/**
 * @tc.name  : Test DoFreeze
 * @tc.number: DoFreeze_001
 * @tc.desc  : Test state_ != FilterState::RUNNING
 */
HWTEST_F(AudioDecoderFilterUnitTest, DoFreeze_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    EXPECT_EQ(audioDecoderFilter_->DoFreeze(), Status::OK);
}

/**
 * @tc.name  : Test DoFreeze
 * @tc.number: DoFreeze_002
 * @tc.desc  : Test state_ == FilterState::RUNNING
 */
HWTEST_F(AudioDecoderFilterUnitTest, DoFreeze_002, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->state_ = FilterState::RUNNING;
    EXPECT_EQ(audioDecoderFilter_->DoFreeze(), Status::OK);
    EXPECT_EQ(audioDecoderFilter_->state_, FilterState::FROZEN);
    EXPECT_EQ(audioDecoderFilter_->latestPausedTime_, audioDecoderFilter_->latestBufferTime_);
}

/**
 * @tc.name  : Test DoUnFreeze
 * @tc.number: DoUnFreeze_001
 * @tc.desc  : Test state_ != FilterState::FROZEN
 */
HWTEST_F(AudioDecoderFilterUnitTest, DoUnFreeze_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    EXPECT_EQ(audioDecoderFilter_->DoUnFreeze(), Status::OK);
}

/**
 * @tc.name  : Test DoUnFreeze
 * @tc.number: DoUnFreeze_002
 * @tc.desc  : Test state_ == FilterState::FROZEN and decoder_ == nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, DoUnFreeze_002, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->state_ = FilterState::FROZEN;
    EXPECT_EQ(audioDecoderFilter_->DoUnFreeze(), Status::ERROR_NULL_POINTER);
}

/**
 * @tc.name  : Test DoUnFreeze
 * @tc.number: DoUnFreeze_003
 * @tc.desc  : Test state_ == FilterState::FROZEN and decoder_ != nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, DoUnFreeze_003, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->Init(nullptr, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->state_ = FilterState::FROZEN;
    EXPECT_EQ(audioDecoderFilter_->DoUnFreeze(), Status::ERROR_INVALID_STATE);
    EXPECT_EQ(audioDecoderFilter_->state_, FilterState::ERROR);
    EXPECT_TRUE(audioDecoderFilter_->refreshTotalPauseTime_);
}

/**
 * @tc.name  : Test DoPauseAudioAlign
 * @tc.number: DoPauseAudioAlign_001
 * @tc.desc  : Test DoPauseAudioAlign normal case
 */
HWTEST_F(AudioDecoderFilterUnitTest, DoPauseAudioAlign_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    EXPECT_EQ(audioDecoderFilter_->DoPauseAudioAlign(), Status::OK);
    EXPECT_EQ(audioDecoderFilter_->state_, FilterState::PAUSED);
    EXPECT_EQ(audioDecoderFilter_->latestPausedTime_, audioDecoderFilter_->latestBufferTime_);
}

/**
 * @tc.name  : Test DoResumeAudioAlign
 * @tc.number: DoResumeAudioAlign_001
 * @tc.desc  : Test decoder_ == nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, DoResumeAudioAlign_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    EXPECT_EQ(audioDecoderFilter_->DoResumeAudioAlign(), Status::ERROR_NULL_POINTER);
    EXPECT_TRUE(audioDecoderFilter_->refreshTotalPauseTime_);
}

/**
 * @tc.name  : Test DoResumeAudioAlign
 * @tc.number: DoResumeAudioAlign_002
 * @tc.desc  : Test decoder_ != nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, DoResumeAudioAlign_002, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->Init(nullptr, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    EXPECT_EQ(audioDecoderFilter_->DoResumeAudioAlign(), Status::ERROR_INVALID_STATE);
    EXPECT_EQ(audioDecoderFilter_->state_, FilterState::ERROR);
}

/**
 * @tc.name  : Test OnInterrupted
 * @tc.number: OnInterrupted_001
 * @tc.desc  : Test decoder_ == nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, OnInterrupted_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->OnInterrupted(true);
    audioDecoderFilter_->OnInterrupted(false);
}

/**
 * @tc.name  : Test OnInterrupted
 * @tc.number: OnInterrupted_002
 * @tc.desc  : Test decoder_ != nullptr with isInterruptNeeded true and false
 */
HWTEST_F(AudioDecoderFilterUnitTest, OnInterrupted_002, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->Init(nullptr, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->OnInterrupted(true);
    audioDecoderFilter_->OnInterrupted(false);
}

/**
 * @tc.name  : Test UpdateIsAsyncMode
 * @tc.number: UpdateIsAsyncMode_001
 * @tc.desc  : Test UpdateIsAsyncMode with true and false
 */
HWTEST_F(AudioDecoderFilterUnitTest, UpdateIsAsyncMode_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->UpdateIsAsyncMode(true);
    EXPECT_TRUE(audioDecoderFilter_->IsAsyncMode());
    audioDecoderFilter_->UpdateIsAsyncMode(false);
    EXPECT_FALSE(audioDecoderFilter_->IsAsyncMode());
}

/**
 * @tc.name  : Test AudioDecoderCallback OnInputBufferAvailable
 * @tc.number: CallbackOnInputBufferAvailable_001
 * @tc.desc  : Test OnInputBufferAvailable normal case
 */
HWTEST_F(AudioDecoderFilterUnitTest, CallbackOnInputBufferAvailable_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    std::shared_ptr<AudioDecoderCallback> audioDecoderCallback =
        std::make_shared<AudioDecoderCallback>(audioDecoderFilter_);
    audioDecoderCallback->OnInputBufferAvailable(1, nullptr);
}

/**
 * @tc.name  : Test SetDecryptionConfig
 * @tc.number: SetDecryptionConfig_002
 * @tc.desc  : Test keySessionProxy != nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, SetDecryptionConfig_002, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    sptr<DrmStandard::IMediaKeySessionService> keySessionProxy =
        new DrmStandard::IMediaKeySessionService();
    bool svp = true;
    auto ret = audioDecoderFilter_->SetDecryptionConfig(keySessionProxy, svp);
    EXPECT_EQ(ret, Status::OK);
    EXPECT_TRUE(audioDecoderFilter_->isDrmProtected_);
    EXPECT_FALSE(audioDecoderFilter_->svpFlag_);
}

/**
 * @tc.name  : Test DoProcessInputBuffer
 * @tc.number: DoProcessInputBuffer_001
 * @tc.desc  : Test dropFrame == true
 */
HWTEST_F(AudioDecoderFilterUnitTest, DoProcessInputBuffer_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    EXPECT_EQ(audioDecoderFilter_->DoProcessInputBuffer(0, true), Status::OK);
}

/**
 * @tc.name  : Test DoProcessInputBuffer
 * @tc.number: DoProcessInputBuffer_002
 * @tc.desc  : Test dropFrame == false and decoder_ != nullptr
 */
HWTEST_F(AudioDecoderFilterUnitTest, DoProcessInputBuffer_002, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->Init(nullptr, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->bufferStatus_ = static_cast<uint32_t>(InOutPortBufferStatus::INIT_PROCESS_ALWAYS);
    EXPECT_EQ(audioDecoderFilter_->DoProcessInputBuffer(0, false), Status::OK);
}

/**
 * @tc.name  : Test OnLinkedResult
 * @tc.number: OnLinkedResult_001
 * @tc.desc  : Test decoder_ == nullptr, sync mode and async mode with null buffer queue
 */
HWTEST_F(AudioDecoderFilterUnitTest, OnLinkedResult_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    sptr<Media::AVBufferQueueProducer> outputBufferQueue = nullptr;
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    audioDecoderFilter_->OnLinkedResult(outputBufferQueue, meta);

    audioDecoderFilter_->Init(nullptr, nullptr);
    audioDecoderFilter_->UpdateIsAsyncMode(false);
    audioDecoderFilter_->OnLinkedResult(outputBufferQueue, meta);
    audioDecoderFilter_->UpdateIsAsyncMode(true);
    audioDecoderFilter_->OnLinkedResult(outputBufferQueue, meta);
}

/**
 * @tc.name  : Test SetDumpFlag
 * @tc.number: SetDumpFlag_001
 * @tc.desc  : Test SetDumpFlag with true and false
 */
HWTEST_F(AudioDecoderFilterUnitTest, SetDumpFlag_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->SetDumpFlag(true);
    EXPECT_TRUE(audioDecoderFilter_->isDump_);
    audioDecoderFilter_->SetDumpFlag(false);
    EXPECT_FALSE(audioDecoderFilter_->isDump_);
}

/**
 * @tc.name  : Test SetCallerInfo
 * @tc.number: SetCallerInfo_001
 * @tc.desc  : Test SetCallerInfo normal case
 */
HWTEST_F(AudioDecoderFilterUnitTest, SetCallerInfo_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->SetCallerInfo(123, "unittest");
    EXPECT_EQ(audioDecoderFilter_->instanceId_, 123ULL);
    EXPECT_EQ(audioDecoderFilter_->appName_, "unittest");
}

/**
 * @tc.name  : Test GetParameter
 * @tc.number: GetParameter_001
 * @tc.desc  : Test decoder_ == nullptr, parameter == nullptr and normal case
 */
HWTEST_F(AudioDecoderFilterUnitTest, GetParameter_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    std::shared_ptr<Meta> parameter = std::make_shared<Meta>();
    audioDecoderFilter_->GetParameter(parameter);

    audioDecoderFilter_->Init(nullptr, nullptr);
    audioDecoderFilter_->GetParameter(parameter);
    std::shared_ptr<Meta> nullParameter = nullptr;
    audioDecoderFilter_->GetParameter(nullParameter);
}

/**
 * @tc.name  : Test LinkNext
 * @tc.number: LinkNext_001
 * @tc.desc  : Test LinkNext with isDecOnlyMode_ == false
 */
HWTEST_F(AudioDecoderFilterUnitTest, LinkNext_001, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->Init(nullptr, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->meta_ = std::make_shared<Meta>();
    audioDecoderFilter_->meta_->SetData(Tag::MIME_TYPE, "audio/mpeg");
    auto nextFilter = std::make_shared<AudioDecoderFilter>("next", FilterType::FILTERTYPE_ADEC);
    EXPECT_EQ(audioDecoderFilter_->LinkNext(nextFilter, StreamType::STREAMTYPE_RAW_AUDIO),
        Status::ERROR_NULL_POINTER);
}

/**
 * @tc.name  : Test LinkNext
 * @tc.number: LinkNext_002
 * @tc.desc  : Test LinkNext with isDecOnlyMode_ == true
 */
HWTEST_F(AudioDecoderFilterUnitTest, LinkNext_002, TestSize.Level0)
{
    ASSERT_NE(audioDecoderFilter_, nullptr);
    audioDecoderFilter_->isReleased_.store(true);
    audioDecoderFilter_->meta_ = std::make_shared<Meta>();
    audioDecoderFilter_->meta_->SetData(Tag::MIME_TYPE, "audio/mpeg");
    audioDecoderFilter_->ResetOutputAudioMime("audio/raw");
    auto nextFilter = std::make_shared<AudioDecoderFilter>("next", FilterType::FILTERTYPE_ADEC);
    EXPECT_EQ(audioDecoderFilter_->LinkNext(nextFilter, StreamType::STREAMTYPE_RAW_AUDIO),
        Status::ERROR_NULL_POINTER);
}
} // namespace OHOS::Media