/*
 * Copyright (C) 2026 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "surface_encoder_filter_unit_test.h"
#include "surface_encoder_adapter_unit_test.h"
#include "meta/meta.h"
#include "buffer/avbuffer.h"
#include "common/status.h"
#include "muxer_filter.h"
#include "muxer/media_muxer.h"
#include "filter/filter.h"

using namespace OHOS;
using namespace OHOS::Media;
using namespace std;
using namespace testing::ext;

namespace OHOS {
namespace Media {
namespace Pipeline {
namespace {
class SEFTrackingFilterLinkCallback : public FilterLinkCallback {
public:
    ~SEFTrackingFilterLinkCallback() = default;
    int32_t linkedCount_ = 0;
    void OnLinkedResult(const sptr<AVBufferQueueProducer> &queue, std::shared_ptr<Meta> &meta) override
    {
        (void)queue;
        (void)meta;
        linkedCount_++;
    }
    void OnUnlinkedResult(std::shared_ptr<Meta> &meta) override
    {
        (void)meta;
    }
    void OnUpdatedResult(std::shared_ptr<Meta> &meta) override
    {
        (void)meta;
    }
};

std::shared_ptr<SurfaceEncoderAdapter> CreateSEFAdapter()
{
    auto adapter = std::make_shared<SurfaceEncoderAdapter>();
    adapter->codecServer_ = std::make_shared<MyAVCodecVideoEncoder>();
    adapter->releaseBufferTask_ = nullptr;
    return adapter;
}

// 记录型 MediaMuxer：MediaMuxer::SetUserMeta 为 virtual，可子类拦截，
// 用于验证 OnReportKeyFramePts 透传给 muxer 的 userMeta 内容。
class SEFRecordingMediaMuxer : public MediaMuxer {
public:
    SEFRecordingMediaMuxer() : MediaMuxer(0, 0) {}
    ~SEFRecordingMediaMuxer() override = default;
    Status SetUserMeta(const std::shared_ptr<Meta> &userMeta) override
    {
        userMeta_ = userMeta;
        return Status::OK;
    }

    std::shared_ptr<Meta> userMeta_;
};
}

void SurfaceEncoderFilterUnitTest::SetUpTestCase(void) {}

void SurfaceEncoderFilterUnitTest::TearDownTestCase(void) {}

void SurfaceEncoderFilterUnitTest::SetUp(void)
{
    surfaceEncoderFilter_ = std::make_shared<SurfaceEncoderFilter>("testSEF", FilterType::FILTERTYPE_VENC);
}

void SurfaceEncoderFilterUnitTest::TearDown(void)
{
    surfaceEncoderFilter_ = nullptr;
}

/**
 * @tc.name: SEF_Constructor_GetFilterType_001
 * @tc.desc: Test constructor and GetFilterType
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_Constructor_GetFilterType_001, TestSize.Level2)
{
    ASSERT_NE(surfaceEncoderFilter_, nullptr);
    EXPECT_EQ(surfaceEncoderFilter_->GetFilterType(), FilterType::FILTERTYPE_VENC);
}

/**
 * @tc.name: SEF_SetCodecFormat_NullMeta_001
 * @tc.desc: SetCodecFormat with null meta returns ERROR_INVALID_PARAMETER
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetCodecFormat_NullMeta_001, TestSize.Level2)
{
    std::shared_ptr<Meta> nullMeta = nullptr;
    Status ret = surfaceEncoderFilter_->SetCodecFormat(nullMeta);
    EXPECT_EQ(ret, Status::ERROR_INVALID_PARAMETER);
}

/**
 * @tc.name: SEF_SetCodecFormat_NoMimeType_001
 * @tc.desc: SetCodecFormat with meta missing MIME_TYPE returns ERROR_INVALID_PARAMETER
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetCodecFormat_NoMimeType_001, TestSize.Level2)
{
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    Status ret = surfaceEncoderFilter_->SetCodecFormat(meta);
    EXPECT_EQ(ret, Status::ERROR_INVALID_PARAMETER);
}

/**
 * @tc.name: SEF_SetCodecFormat_Success_001
 * @tc.desc: SetCodecFormat with valid mime returns OK and updates codecMimeType_
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetCodecFormat_Success_001, TestSize.Level2)
{
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    meta->Set<Tag::MIME_TYPE>(std::string("video/avc"));
    Status ret = surfaceEncoderFilter_->SetCodecFormat(meta);
    EXPECT_EQ(ret, Status::OK);
    EXPECT_EQ(surfaceEncoderFilter_->codecMimeType_, "video/avc");
    EXPECT_TRUE(surfaceEncoderFilter_->isUpdateCodecNeeded_.load());
}

/**
 * @tc.name: SEF_Init_001
 * @tc.desc: Init sets eventReceiver_ and filterCallback_
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_Init_001, TestSize.Level2)
{
    auto receiver = std::make_shared<SEFRecordingEventReceiver>();
    auto callback = std::make_shared<SEFFilterCallback>();
    surfaceEncoderFilter_->Init(receiver, callback);
    EXPECT_EQ(surfaceEncoderFilter_->eventReceiver_, receiver);
    EXPECT_EQ(surfaceEncoderFilter_->filterCallback_, callback);
    EXPECT_NE(surfaceEncoderFilter_->mediaCodec_, nullptr);
}

/**
 * @tc.name: SEF_Init_UpdateCodecNeeded_001
 * @tc.desc: Init with isUpdateCodecNeeded_ releases old mediaCodec_ and creates new one
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_Init_UpdateCodecNeeded_001, TestSize.Level2)
{
    auto oldAdapter = CreateSEFAdapter();
    surfaceEncoderFilter_->mediaCodec_ = oldAdapter;
    surfaceEncoderFilter_->isUpdateCodecNeeded_.store(true);
    auto receiver = std::make_shared<SEFEventReceiver>();
    auto callback = std::make_shared<SEFFilterCallback>();
    surfaceEncoderFilter_->Init(receiver, callback);
    EXPECT_NE(surfaceEncoderFilter_->mediaCodec_, nullptr);
    EXPECT_NE(surfaceEncoderFilter_->mediaCodec_, oldAdapter);
    EXPECT_FALSE(surfaceEncoderFilter_->isUpdateCodecNeeded_.load());
}

/**
 * @tc.name: SEF_Configure_NullParam_001
 * @tc.desc: Configure with null parameter returns ERROR_INVALID_PARAMETER
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_Configure_NullParam_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->Configure(nullptr);
    EXPECT_EQ(ret, Status::ERROR_INVALID_PARAMETER);
}

/**
 * @tc.name: SEF_Configure_NullMediaCodec_001
 * @tc.desc: Configure with null mediaCodec_ returns ERROR_UNKNOWN
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_Configure_NullMediaCodec_001, TestSize.Level2)
{
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    Status ret = surfaceEncoderFilter_->Configure(meta);
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
}

/**
 * @tc.name: SEF_Configure_Success_001
 * @tc.desc: Configure with valid meta and mediaCodec_ returns OK and stores configureParameter_
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_Configure_Success_001, TestSize.Level2)
{
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    meta->Set<Tag::VIDEO_WIDTH>(320);
    meta->Set<Tag::VIDEO_HEIGHT>(240);
    Status ret = surfaceEncoderFilter_->Configure(meta);
    EXPECT_EQ(ret, Status::OK);
    EXPECT_EQ(surfaceEncoderFilter_->configureParameter_, meta);
}

/**
 * @tc.name: SEF_SetWatermark_001
 * @tc.desc: SetWatermark null guard and success path
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetWatermark_001, TestSize.Level2)
{
    std::shared_ptr<AVBuffer> waterMarkBuffer = AVBuffer::CreateAVBuffer();
    Status ret = surfaceEncoderFilter_->SetWatermark(waterMarkBuffer);
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    ret = surfaceEncoderFilter_->SetWatermark(waterMarkBuffer);
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
}

/**
 * @tc.name: SEF_SetVideoEnableBFrame_001
 * @tc.desc: SetVideoEnableBFrame null guard and success path
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetVideoEnableBFrame_001, TestSize.Level2)
{
    bool enableBFrame = true;
    Status ret = surfaceEncoderFilter_->SetVideoEnableBFrame(enableBFrame);
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    ret = surfaceEncoderFilter_->SetVideoEnableBFrame(enableBFrame);
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: SEF_SetStopTime_001
 * @tc.desc: SetStopTime null guard and success path
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetStopTime_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->SetStopTime();
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    ret = surfaceEncoderFilter_->SetStopTime();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: SEF_SetInputSurface_001
 * @tc.desc: SetInputSurface null guard and success path
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetInputSurface_001, TestSize.Level2)
{
    sptr<Surface> surface = Surface::CreateSurfaceAsConsumer();
    Status ret = surfaceEncoderFilter_->SetInputSurface(surface);
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    ret = surfaceEncoderFilter_->SetInputSurface(surface);
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: SEF_SetTransCoderMode_001
 * @tc.desc: SetTransCoderMode null guard and success path
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetTransCoderMode_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->SetTransCoderMode();
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
    EXPECT_FALSE(surfaceEncoderFilter_->isTranscoderMode_.load());
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    ret = surfaceEncoderFilter_->SetTransCoderMode();
    EXPECT_EQ(ret, Status::OK);
    EXPECT_TRUE(surfaceEncoderFilter_->isTranscoderMode_.load());
}

/**
 * @tc.name: SEF_SetTimeRange_001
 * @tc.desc: SetTimeRange sets startTimeMs_
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetTimeRange_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->SetTimeRange(1000, 5000);
    EXPECT_EQ(ret, Status::OK);
    EXPECT_EQ(surfaceEncoderFilter_->startTimeMs_, 1000);
}

/**
 * @tc.name: SEF_SetClipStartRelativeUs_001
 * @tc.desc: SetClipStartRelativeUs with and without mediaCodec_
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetClipStartRelativeUs_001, TestSize.Level2)
{
    surfaceEncoderFilter_->SetClipStartRelativeUs(5000);
    EXPECT_EQ(surfaceEncoderFilter_->clipStartRelativeUs_, 5000);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    surfaceEncoderFilter_->SetClipStartRelativeUs(9000);
    EXPECT_EQ(surfaceEncoderFilter_->clipStartRelativeUs_, 9000);
    EXPECT_EQ(surfaceEncoderFilter_->mediaCodec_->clipStartRelativeUs_, 9000);
}

/**
 * @tc.name: SEF_SetWatermarkMode_001
 * @tc.desc: SetWatermarkMode null guard and success path
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetWatermarkMode_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->SetWatermarkMode();
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    ret = surfaceEncoderFilter_->SetWatermarkMode();
    EXPECT_EQ(ret, Status::OK);
    EXPECT_TRUE(surfaceEncoderFilter_->mediaCodec_->isWatermarkMode_);
}

/**
 * @tc.name: SEF_SetStabilizationMode_001
 * @tc.desc: SetStabilizationMode null guard and success path
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetStabilizationMode_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->SetStabilizationMode(true);
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    ret = surfaceEncoderFilter_->SetStabilizationMode(false);
    EXPECT_EQ(ret, Status::OK);
    EXPECT_FALSE(surfaceEncoderFilter_->mediaCodec_->enableStabilization_);
}

/**
 * @tc.name: SEF_SetTransCoderCapabilityCheckInfo_001
 * @tc.desc: SetTransCoderCapabilityCheckInfo with and without mediaCodec_
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetTransCoderCapabilityCheckInfo_001, TestSize.Level2)
{
    surfaceEncoderFilter_->SetTransCoderCapabilityCheckInfo(1920, 1080);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    surfaceEncoderFilter_->SetTransCoderCapabilityCheckInfo(1280, 720);
    EXPECT_EQ(surfaceEncoderFilter_->mediaCodec_->transCoderWidth_, 1280);
    EXPECT_EQ(surfaceEncoderFilter_->mediaCodec_->transCoderHeight_, 720);
}

/**
 * @tc.name: SEF_GetInputSurface_001
 * @tc.desc: GetInputSurface with null and valid mediaCodec_
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_GetInputSurface_001, TestSize.Level2)
{
    sptr<Surface> surface = surfaceEncoderFilter_->GetInputSurface();
    EXPECT_EQ(surface, nullptr);
    EXPECT_EQ(surfaceEncoderFilter_->surface_, nullptr);
    auto adapter = CreateSEFAdapter();
    surfaceEncoderFilter_->mediaCodec_ = adapter;
    surface = surfaceEncoderFilter_->GetInputSurface();
    EXPECT_EQ(surface, nullptr);
    EXPECT_EQ(surfaceEncoderFilter_->mediaCodec_, adapter);
}

/**
 * @tc.name: SEF_DoPrepare_001
 * @tc.desc: DoPrepare with null filterCallback_ returns ERROR_NULL_POINTER
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_DoPrepare_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->DoPrepare();
    EXPECT_EQ(ret, Status::ERROR_NULL_POINTER);
}

/**
 * @tc.name: SEF_DoPrepare_002
 * @tc.desc: DoPrepare success and transcoder mode paths
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_DoPrepare_002, TestSize.Level2)
{
    surfaceEncoderFilter_->filterCallback_ = std::make_shared<SEFFilterCallback>();
    Status ret = surfaceEncoderFilter_->DoPrepare();
    EXPECT_EQ(ret, Status::OK);
    surfaceEncoderFilter_->isTranscoderMode_.store(true);
    ret = surfaceEncoderFilter_->DoPrepare();
    EXPECT_EQ(ret, Status::OK);
    EXPECT_TRUE(surfaceEncoderFilter_->isTranscoderMode_.load());
}

/**
 * @tc.name: SEF_DoStart_001
 * @tc.desc: DoStart null guard and success path
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_DoStart_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->DoStart();
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    ret = surfaceEncoderFilter_->DoStart();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: SEF_DoPause_001
 * @tc.desc: DoPause null guard and success path
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_DoPause_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->DoPause();
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
    auto adapter = CreateSEFAdapter();
    adapter->isTransCoderMode = true;
    surfaceEncoderFilter_->mediaCodec_ = adapter;
    ret = surfaceEncoderFilter_->DoPause();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: SEF_DoResume_001
 * @tc.desc: DoResume null guard and success path
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_DoResume_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->DoResume();
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
    auto adapter = CreateSEFAdapter();
    adapter->isTransCoderMode = true;
    surfaceEncoderFilter_->mediaCodec_ = adapter;
    ret = surfaceEncoderFilter_->DoResume();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: SEF_DoStop_001
 * @tc.desc: DoStop with null and valid mediaCodec_
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_DoStop_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->DoStop();
    EXPECT_EQ(ret, Status::OK);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    ret = surfaceEncoderFilter_->DoStop();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: SEF_Reset_001
 * @tc.desc: Reset with null and valid mediaCodec_
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_Reset_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->Reset();
    EXPECT_EQ(ret, Status::OK);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    ret = surfaceEncoderFilter_->Reset();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: SEF_DoFlush_001
 * @tc.desc: DoFlush null guard and success path
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_DoFlush_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->DoFlush();
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    ret = surfaceEncoderFilter_->DoFlush();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: SEF_DoRelease_001
 * @tc.desc: DoRelease with null and valid mediaCodec_
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_DoRelease_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->DoRelease();
    EXPECT_EQ(ret, Status::OK);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    ret = surfaceEncoderFilter_->DoRelease();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: SEF_NotifyEos_001
 * @tc.desc: NotifyEos null guard and success path
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_NotifyEos_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->NotifyEos(1000);
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    ret = surfaceEncoderFilter_->NotifyEos(2000);
    EXPECT_EQ(ret, Status::OK);
    EXPECT_EQ(surfaceEncoderFilter_->mediaCodec_->eosPts_.load(), 2000);
}

/**
 * @tc.name: SEF_SetParameter_001
 * @tc.desc: SetParameter with null param, null mediaCodec, and non-eos path
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetParameter_001, TestSize.Level2)
{
    surfaceEncoderFilter_->SetParameter(nullptr);
    EXPECT_EQ(surfaceEncoderFilter_->mediaCodec_, nullptr);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    surfaceEncoderFilter_->SetParameter(meta);
    EXPECT_EQ(surfaceEncoderFilter_->mediaCodec_->eosPts_.load(),
        static_cast<int64_t>(UINT32_MAX));
}

/**
 * @tc.name: SEF_SetParameter_002
 * @tc.desc: SetParameter eos path calls NotifyEosLocked
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetParameter_002, TestSize.Level2)
{
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    meta->Set<Tag::MEDIA_END_OF_STREAM>(true);
    meta->Set<Tag::USER_FRAME_PTS>(static_cast<int64_t>(9999));
    surfaceEncoderFilter_->SetParameter(meta);
    EXPECT_EQ(surfaceEncoderFilter_->mediaCodec_->eosPts_.load(), 9999);
}

/**
 * @tc.name: SEF_LinkNext_001
 * @tc.desc: LinkNext null guard and success path
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_LinkNext_001, TestSize.Level2)
{
    Status ret = surfaceEncoderFilter_->LinkNext(nullptr, StreamType::STREAMTYPE_ENCODED_VIDEO);
    EXPECT_EQ(ret, Status::ERROR_NULL_POINTER);
    auto nextFilter = std::make_shared<SEFTestFilter>();
    ret = surfaceEncoderFilter_->LinkNext(nextFilter, StreamType::STREAMTYPE_ENCODED_VIDEO);
    EXPECT_EQ(ret, Status::OK);
    EXPECT_EQ(surfaceEncoderFilter_->nextFilter_, nextFilter);
}

/**
 * @tc.name: SEF_UpdateNext_UnLinkNext_001
 * @tc.desc: UpdateNext and UnLinkNext return OK
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_UpdateNext_UnLinkNext_001, TestSize.Level2)
{
    auto nextFilter = std::make_shared<SEFTestFilter>();
    Status ret = surfaceEncoderFilter_->UpdateNext(nextFilter, StreamType::STREAMTYPE_ENCODED_VIDEO);
    EXPECT_EQ(ret, Status::OK);
    ret = surfaceEncoderFilter_->UnLinkNext(nextFilter, StreamType::STREAMTYPE_ENCODED_VIDEO);
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: SEF_OnLinked_OnUpdated_OnUnLinked_001
 * @tc.desc: OnLinked, OnUpdated, OnUnLinked return OK
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_OnLinked_OnUpdated_OnUnLinked_001, TestSize.Level2)
{
    auto callback = std::make_shared<SEFFilterLinkCallback>();
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    Status ret = surfaceEncoderFilter_->OnLinked(StreamType::STREAMTYPE_PACKED, meta, callback);
    EXPECT_EQ(ret, Status::OK);
    EXPECT_EQ(surfaceEncoderFilter_->onLinkedResultCallback_, callback);
    ret = surfaceEncoderFilter_->OnUpdated(StreamType::STREAMTYPE_PACKED, meta, callback);
    EXPECT_EQ(ret, Status::OK);
    ret = surfaceEncoderFilter_->OnUnLinked(StreamType::STREAMTYPE_PACKED, callback);
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: SEF_OnLinkedResult_001
 * @tc.desc: OnLinkedResult with null mediaCodec_ (early return) and with mediaCodec_
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_OnLinkedResult_001, TestSize.Level2)
{
    auto trackingCallback = std::make_shared<SEFTrackingFilterLinkCallback>();
    surfaceEncoderFilter_->onLinkedResultCallback_ = trackingCallback;
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    surfaceEncoderFilter_->OnLinkedResult(nullptr, meta);
    EXPECT_EQ(trackingCallback->linkedCount_, 0);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    surfaceEncoderFilter_->OnLinkedResult(nullptr, meta);
    EXPECT_EQ(trackingCallback->linkedCount_, 1);
}

/**
 * @tc.name: SEF_SetCallingInfo_001
 * @tc.desc: SetCallingInfo without and with mediaCodec_
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetCallingInfo_001, TestSize.Level2)
{
    surfaceEncoderFilter_->SetCallingInfo(100, 200, "com.test.app", 999);
    EXPECT_EQ(surfaceEncoderFilter_->appUid_, 100);
    EXPECT_EQ(surfaceEncoderFilter_->appPid_, 200);
    EXPECT_EQ(surfaceEncoderFilter_->bundleName_, "com.test.app");
    EXPECT_EQ(surfaceEncoderFilter_->instanceId_, 999);
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    surfaceEncoderFilter_->SetCallingInfo(300, 400, "com.test.app2", 888);
    EXPECT_EQ(surfaceEncoderFilter_->mediaCodec_->appUid_, 300);
    EXPECT_EQ(surfaceEncoderFilter_->mediaCodec_->appPid_, 400);
}

/**
 * @tc.name: SEF_OnError_001
 * @tc.desc: OnError with receiver sends event, null receiver does not
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_OnError_001, TestSize.Level2)
{
    auto receiver = std::make_shared<SEFRecordingEventReceiver>();
    surfaceEncoderFilter_->eventReceiver_ = receiver;
    surfaceEncoderFilter_->OnError(MediaAVCodec::AVCODEC_ERROR_INTERNAL, 100);
    EXPECT_EQ(receiver->eventCount_, 1);
    EXPECT_EQ(receiver->lastEventType_, EventType::EVENT_ERROR);
    surfaceEncoderFilter_->eventReceiver_ = nullptr;
    surfaceEncoderFilter_->OnError(MediaAVCodec::AVCODEC_ERROR_INTERNAL, 200);
    EXPECT_EQ(receiver->eventCount_, 1);
}

/**
 * @tc.name: SEF_OnReportKeyFramePts_001
 * @tc.desc: OnReportKeyFramePts with null nextFilter does not crash; with MuxerFilter,
 *           the userMeta carrying "com.openharmony.recorder.timestamp" is forwarded to
 *           the muxer via SetUserMeta. SEFRecordingMediaMuxer records the received meta.
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_OnReportKeyFramePts_001, TestSize.Level2)
{
    surfaceEncoderFilter_->nextFilter_ = nullptr;
    surfaceEncoderFilter_->OnReportKeyFramePts("12345");
    auto muxerFilter = std::make_shared<MuxerFilter>("testMuxer", FilterType::FILTERTYPE_MUXER);
    auto recordingMuxer = std::make_shared<SEFRecordingMediaMuxer>();
    muxerFilter->mediaMuxer_ = recordingMuxer;
    surfaceEncoderFilter_->nextFilter_ = muxerFilter;
    surfaceEncoderFilter_->OnReportKeyFramePts("67890");
    ASSERT_NE(recordingMuxer->userMeta_, nullptr);
    std::string keyFramePts;
    ASSERT_TRUE(recordingMuxer->userMeta_->GetData("com.openharmony.recorder.timestamp", keyFramePts));
    EXPECT_EQ(keyFramePts, "67890");
}

/**
 * @tc.name: SEF_OnReportFirstFramePts_001
 * @tc.desc: OnReportFirstFramePts with receiver sends event, null receiver does not
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_OnReportFirstFramePts_001, TestSize.Level2)
{
    auto receiver = std::make_shared<SEFRecordingEventReceiver>();
    surfaceEncoderFilter_->eventReceiver_ = receiver;
    surfaceEncoderFilter_->OnReportFirstFramePts(5000);
    EXPECT_EQ(receiver->eventCount_, 1);
    EXPECT_EQ(receiver->lastEventType_, EventType::EVENT_VIDEO_FIRST_FRAME);
    surfaceEncoderFilter_->eventReceiver_ = nullptr;
    surfaceEncoderFilter_->OnReportFirstFramePts(6000);
    EXPECT_EQ(receiver->eventCount_, 1);
}

/**
 * @tc.name: SEF_SetCodecFormat_SameMime_001
 * @tc.desc: SetCodecFormat with same mime as codecMimeType_ — covers L161 false branch
 *           (codecMimeType == codecMimeType_ → isUpdateCodecNeeded_ NOT set to true).
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetCodecFormat_SameMime_001, TestSize.Level2)
{
    surfaceEncoderFilter_->codecMimeType_ = "video/avc";
    surfaceEncoderFilter_->isUpdateCodecNeeded_.store(false);
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    meta->Set<Tag::MIME_TYPE>(std::string("video/avc"));
    Status ret = surfaceEncoderFilter_->SetCodecFormat(meta);
    EXPECT_EQ(ret, Status::OK);
    EXPECT_FALSE(surfaceEncoderFilter_->isUpdateCodecNeeded_.load());
}

/**
 * @tc.name: SEF_Init_ExistingCodec_001
 * @tc.desc: Init with existing mediaCodec_ and isUpdateCodecNeeded_=false — covers L177 false
 *           branch (mediaCodec_ != nullptr && !isUpdateCodecNeeded_ → skip codec recreation).
 *           mediaCodec_ pointer unchanged after Init proves the if body was skipped.
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_Init_ExistingCodec_001, TestSize.Level2)
{
    auto existingAdapter = CreateSEFAdapter();
    surfaceEncoderFilter_->mediaCodec_ = existingAdapter;
    surfaceEncoderFilter_->isUpdateCodecNeeded_.store(false);
    auto receiver = std::make_shared<SEFEventReceiver>();
    auto callback = std::make_shared<SEFFilterCallback>();
    surfaceEncoderFilter_->Init(receiver, callback);
    EXPECT_EQ(surfaceEncoderFilter_->mediaCodec_, existingAdapter);
    EXPECT_EQ(surfaceEncoderFilter_->eventReceiver_, receiver);
    EXPECT_EQ(surfaceEncoderFilter_->filterCallback_, callback);
}

/**
 * @tc.name: SEF_Init_FailErrorEvent_001
 * @tc.desc: Init with invalid codecMimeType_ causes adapter Init to fail — covers L196 true
 *           branch (ret != OK && eventReceiver_ != nullptr → OnEvent error).
 *           SEFRecordingEventReceiver captures the error event.
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_Init_FailErrorEvent_001, TestSize.Level2)
{
    surfaceEncoderFilter_->codecMimeType_ = "invalid/fake_mime";
    surfaceEncoderFilter_->isUpdateCodecNeeded_.store(false);
    auto receiver = std::make_shared<SEFRecordingEventReceiver>();
    auto callback = std::make_shared<SEFFilterCallback>();
    surfaceEncoderFilter_->Init(receiver, callback);
    EXPECT_GE(receiver->eventCount_, 1);
    EXPECT_EQ(receiver->lastEventType_, EventType::EVENT_ERROR);
}

/**
 * @tc.name: SEF_GetInputSurface_ExistingSurface_001
 * @tc.desc: GetInputSurface with surface_ already set — covers L319 false branch
 *           (surface_ != nullptr → skip mediaCodec_->GetInputSurface()).
 *           Returned surface is the pre-set surface, not from mediaCodec_.
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_GetInputSurface_ExistingSurface_001, TestSize.Level2)
{
    sptr<Surface> preSetSurface = Surface::CreateSurfaceAsConsumer("PreSetSurface");
    ASSERT_NE(preSetSurface, nullptr);
    surfaceEncoderFilter_->surface_ = preSetSurface;
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    sptr<Surface> retSurface = surfaceEncoderFilter_->GetInputSurface();
    EXPECT_EQ(retSurface, preSetSurface);
}

/**
 * @tc.name: SEF_SetParameter_EosFalse_001
 * @tc.desc: SetParameter with MEDIA_END_OF_STREAM present but isEos=false — covers L436
 *           sub-condition false (isEos is false → skip NotifyEosLocked, call SetParameter).
 *           mediaCodec_->eosPts_ stays at default UINT32_MAX.
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetParameter_EosFalse_001, TestSize.Level2)
{
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    meta->Set<Tag::MEDIA_END_OF_STREAM>(false);
    meta->Set<Tag::USER_FRAME_PTS>(static_cast<int64_t>(8888));
    surfaceEncoderFilter_->SetParameter(meta);
    EXPECT_EQ(surfaceEncoderFilter_->mediaCodec_->eosPts_.load(),
        static_cast<int64_t>(UINT32_MAX));
}

/**
 * @tc.name: SEF_SetParameter_EosMissingPts_001
 * @tc.desc: SetParameter with MEDIA_END_OF_STREAM=true but USER_FRAME_PTS missing — covers
 *           L436 sub-condition false (Get<USER_FRAME_PTS> fails → skip NotifyEosLocked).
 *           mediaCodec_->eosPts_ stays at default UINT32_MAX.
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_SetParameter_EosMissingPts_001, TestSize.Level2)
{
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    meta->Set<Tag::MEDIA_END_OF_STREAM>(true);
    surfaceEncoderFilter_->SetParameter(meta);
    EXPECT_EQ(surfaceEncoderFilter_->mediaCodec_->eosPts_.load(),
        static_cast<int64_t>(UINT32_MAX));
}

/**
 * @tc.name: SEF_LinkCallback_LockFail_001
 * @tc.desc: SurfaceEncoderFilterLinkCallback weak_ptr lock behaviour — with the filter alive,
 *           OnLinkedResult forwards to onLinkedResultCallback_ (linkedCount_ becomes 1); after
 *           the filter is destroyed, the captured callback takes the lock-fail branch (L48/L57/L66)
 *           and does NOT forward (linkedCount_ stays 1, no crash). If the callback wrongly held a
 *           strong reference, the post-destroy call would forward again and linkedCount_ would be 2.
 * @tc.type: FUNC
 */
HWTEST_F(SurfaceEncoderFilterUnitTest, SEF_LinkCallback_LockFail_001, TestSize.Level2)
{
    auto trackingCallback = std::make_shared<SEFTrackingFilterLinkCallback>();
    surfaceEncoderFilter_->mediaCodec_ = CreateSEFAdapter();
    surfaceEncoderFilter_->onLinkedResultCallback_ = trackingCallback;
    auto nextFilter = std::make_shared<SEFTestFilter>();
    surfaceEncoderFilter_->LinkNext(nextFilter, StreamType::STREAMTYPE_ENCODED_VIDEO);
    ASSERT_NE(nextFilter->capturedCallback_, nullptr);
    std::shared_ptr<FilterLinkCallback> capturedCb = nextFilter->capturedCallback_;
    sptr<AVBufferQueueProducer> nullQueue = nullptr;
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    // Filter alive: lock succeeds, OnLinkedResult is forwarded to trackingCallback.
    capturedCb->OnLinkedResult(nullQueue, meta);
    EXPECT_EQ(trackingCallback->linkedCount_, 1);
    // Filter destroyed: weak_ptr expires, lock-fail branch taken (no forward, no crash).
    surfaceEncoderFilter_ = nullptr;
    capturedCb->OnLinkedResult(nullQueue, meta);
    EXPECT_EQ(trackingCallback->linkedCount_, 1);
    // OnUpdatedResult/OnUnlinkedResult also hit the lock-fail branch without dispatching.
    capturedCb->OnUpdatedResult(meta);
    capturedCb->OnUnlinkedResult(meta);
    EXPECT_EQ(trackingCallback->linkedCount_, 1);
}

}  // namespace Pipeline
}  // namespace Media
}  // namespace OHOS
