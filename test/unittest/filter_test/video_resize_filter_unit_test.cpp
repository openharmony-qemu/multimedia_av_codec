/*
 * Copyright (C) 2024-2026 Huawei Device Co., Ltd.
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

#include "video_resize_filter_unit_test.h"
#include "video_resize_filter.h"
#include "filter/filter_factory.h"
#include "common/media_core.h"
#include "osal/task/task.h"
#include "osal/task/taskInner.h"

#ifdef USE_VIDEO_PROCESSING_ENGINE
#include "detail_enhancer_video.h"
#include "detail_enhancer_video_common.h"
#endif

using namespace OHOS;
using namespace OHOS::Media;
using namespace std;
using namespace testing::ext;

namespace OHOS {
namespace Media {
#ifdef USE_VIDEO_PROCESSING_ENGINE
using namespace VideoProcessingEngine;
#endif
namespace Pipeline {
void VideoResizeFilterUnitTest::SetUpTestCase(void) {}

void VideoResizeFilterUnitTest::TearDownTestCase(void) {}

void VideoResizeFilterUnitTest::SetUp(void)
{
    videoResize_ = std::make_shared<Pipeline::VideoResizeFilter>("videoResizeFilter",
                        Pipeline::FilterType::FILTERTYPE_VIDRESIZE);
}

void VideoResizeFilterUnitTest::TearDown(void)
{
    videoResize_ = nullptr;
}

#ifdef USE_VIDEO_PROCESSING_ENGINE
/**
 * @tc.name: VideoResizeFilter_Init_001
 * @tc.desc: Init
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VideoResizeFilter_Init_001, TestSize.Level1)
{
    std::shared_ptr<TestEventReceiver> eventReceive = std::make_shared<TestEventReceiver>();
    std::shared_ptr<TestFilterCallback> filterCallback = std::make_shared<TestFilterCallback>();
    videoResize_->eventReceiver_ = std::make_shared<MyEventReceiver>();
    videoResize_->videoEnhancer_ = DetailEnhancerVideo::Create();
    videoResize_->releaseBufferTask_ = nullptr;
    videoResize_->Init(eventReceive, filterCallback);
    videoResize_->releaseBufferTask_ = std::make_shared<Task>("VideoResize");
    videoResize_->Init(eventReceive, filterCallback);
    videoResize_->videoEnhancer_ = nullptr;
    videoResize_->Init(eventReceive, filterCallback);
    ASSERT_EQ(videoResize_->appUid_, 0);
}

/**
 * @tc.name: VideoResizeFilter_Configure_001
 * @tc.desc: Configure
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VideoResizeFilter_Configure_001, TestSize.Level1)
{
    std::shared_ptr<Meta> parameter= std::make_shared<Meta>();
    videoResize_->eventReceiver_ = std::make_shared<MyEventReceiver>();
    videoResize_->videoEnhancer_ = nullptr;
    Status ret = videoResize_->Configure(parameter);
    EXPECT_EQ(ret, Status::ERROR_NULL_POINTER);
    videoResize_->videoEnhancer_ = DetailEnhancerVideo::Create();
    ret = videoResize_->Configure(parameter);
    // VPE SetParameter may fail in test environment (no real hardware VPE), in which case
    // Configure returns ERROR_VID_ENHANCER_CONFIGURE_FAILED. Both OK and that error are valid.
    EXPECT_TRUE(ret == Status::OK || ret == Status::ERROR_VID_ENHANCER_CONFIGURE_FAILED);
}

/**
 * @tc.name: VideoResizeFilter_GetInputSurface_001
 * @tc.desc: GetInputSurface
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VideoResizeFilter_GetInputSurface_001, TestSize.Level1)
{
    std::shared_ptr<Meta> parameter= std::make_shared<Meta>();
    videoResize_->eventReceiver_ = std::make_shared<MyEventReceiver>();
    videoResize_->videoEnhancer_ = nullptr;
    sptr<Surface> inputsurface = videoResize_->GetInputSurface();
    EXPECT_EQ(inputsurface, nullptr);
    videoResize_->videoEnhancer_ = DetailEnhancerVideo::Create();
    inputsurface = videoResize_->GetInputSurface();
    ASSERT_NE(inputsurface, nullptr);
    Status ret = videoResize_->SetOutputSurface(inputsurface, 0, 0);
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: VideoResizeFilter_SetOutputSurface_001
 * @tc.desc: SetOutputSurface
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VideoResizeFilter_SetOutputSurface_001, TestSize.Level1)
{
    videoResize_->eventReceiver_ = std::make_shared<MyEventReceiver>();
    sptr<Surface> surface = nullptr;
    Status ret = videoResize_->SetOutputSurface(surface, 0, 0);
    EXPECT_EQ(ret, Status::ERROR_NULL_POINTER);
    videoResize_->videoEnhancer_ = nullptr;
    ret = videoResize_->SetOutputSurface(surface, 0, 0);
    EXPECT_EQ(ret, Status::ERROR_NULL_POINTER);
    videoResize_->videoEnhancer_ = DetailEnhancerVideo::Create();
    videoResize_->eventReceiver_ = nullptr;
    surface = videoResize_->videoEnhancer_->GetInputSurface();
    ret = videoResize_->SetOutputSurface(surface, 0, 0);
    EXPECT_EQ(ret, Status::OK);
    videoResize_->videoEnhancer_ = nullptr;
    ret = videoResize_->SetOutputSurface(surface, 0, 0);
    EXPECT_EQ(ret, Status::ERROR_NULL_POINTER);
}

/**
 * @tc.name: VideoResizeFilter_DoStart_001
 * @tc.desc: DoStart
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VideoResizeFilter_DoStart_001, TestSize.Level1)
{
    videoResize_->eventReceiver_ = std::make_shared<MyEventReceiver>();
    videoResize_->releaseBufferTask_ = std::make_shared<Task>("test");
    videoResize_->videoEnhancer_ = nullptr;
    Status ret = videoResize_->DoStart();
    EXPECT_EQ(ret, Status::ERROR_NULL_POINTER);
    videoResize_->releaseBufferTask_ = nullptr;
    videoResize_->videoEnhancer_ = DetailEnhancerVideo::Create();
    videoResize_->eventReceiver_ = nullptr;
    ret = videoResize_->DoStart();
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
    videoResize_->eventReceiver_ = nullptr;
    ret = videoResize_->DoStart();
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
}

/**
 * @tc.name: VideoResizeFilter_DoStop_001
 * @tc.desc: DoStop
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VideoResizeFilter_DoStop_001, TestSize.Level1)
{
    videoResize_->eventReceiver_ = std::make_shared<MyEventReceiver>();
    videoResize_->releaseBufferTask_ = nullptr;
    videoResize_->videoEnhancer_ = nullptr;
    Status ret = videoResize_->DoStop();
    EXPECT_EQ(ret, Status::OK);
    videoResize_->releaseBufferTask_ = std::make_shared<Task>("test");
    videoResize_->videoEnhancer_ = DetailEnhancerVideo::Create();
    videoResize_->eventReceiver_ = nullptr;
    ret = videoResize_->DoStop();
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
    videoResize_->eventReceiver_ = nullptr;
    ret = videoResize_->DoStop();
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
}

/**
 * @tc.name: VideoResizeFilter_SetParameter_001
 * @tc.desc: SetParameter
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VideoResizeFilter_SetParameter_001, TestSize.Level1)
{
    std::shared_ptr<Meta> parameter = std::make_shared<Meta>();
    videoResize_->videoEnhancer_ = nullptr;
    videoResize_->SetParameter(parameter);
    videoResize_->videoEnhancer_ = DetailEnhancerVideo::Create();
    videoResize_->eventReceiver_ = std::make_shared<MyEventReceiver>();
    videoResize_->SetParameter(parameter);
    videoResize_->eventReceiver_ = nullptr;
    EXPECT_EQ(videoResize_->appPid_, 0);
}

/**
 * @tc.name: VideoResizeFilter_SetParameter_002
 * @tc.desc: SetParameter
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VideoResizeFilter_SetParameter_002, TestSize.Level1)
{
    std::shared_ptr<Meta> parameter = std::make_shared<Meta>();
    parameter->SetData(Tag::MEDIA_END_OF_STREAM, 2);
    videoResize_->videoEnhancer_ = nullptr;
    videoResize_->SetParameter(parameter);
    videoResize_->videoEnhancer_ = DetailEnhancerVideo::Create();
    videoResize_->SetParameter(parameter);
    EXPECT_EQ(videoResize_->appPid_, 0);
}

/**
 * @tc.name: VideoResizeFilter_LinkNext_001
 * @tc.desc: LinkNext
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VideoResizeFilter_LinkNext_001, TestSize.Level1)
{
    std::shared_ptr<Filter> nextFilter = std::make_shared<TestFilter>();
    videoResize_->configureParameter_ = std::make_shared<Meta>();
    videoResize_->eventReceiver_ = std::make_shared<MyEventReceiver>();
    StreamType outType = StreamType::STREAMTYPE_ENCODED_VIDEO;
    videoResize_->LinkNext(nextFilter, outType);
    videoResize_->eventReceiver_ = nullptr;
    videoResize_->LinkNext(nextFilter, outType);
    EXPECT_EQ(videoResize_->instanceId_, 0);
}

/**
 * @tc.name: VideoResizeFilter_OnLinkedResult_001
 * @tc.desc: OnLinkedResult
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VideoResizeFilter_OnLinkedResult_001, TestSize.Level1)
{
    sptr<AVBufferQueueProducer> outputBufferQueue = new OHOS::Media::Pipeline::MyAVBufferQueueProducer();
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    videoResize_->onLinkedResultCallback_ = std::make_shared<TestFilterLinkCallback>();
    videoResize_->OnLinkedResult(outputBufferQueue, meta);
    videoResize_->onLinkedResultCallback_ = nullptr;
    videoResize_->OnLinkedResult(outputBufferQueue, meta);
    EXPECT_EQ(videoResize_->instanceId_, 0);
}

/**
 * @tc.name: VideoResizeFilter_ReleaseBuffer_001
 * @tc.desc: ReleaseBuffer
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VideoResizeFilter_ReleaseBuffer_001, TestSize.Level1)
{
    videoResize_->isThreadExit_ = true;
    videoResize_->ReleaseBuffer();
    EXPECT_EQ(videoResize_->instanceId_, 0);
}

/**
 * @tc.name: VideoResizeFilter_ReleaseBufferJob_WeakExpired_001
 * @tc.desc: Init registers a task job capturing weak_from_this(). After the filter is destroyed the weak
 *           pointer expires, so weakSelf.lock() returns nullptr and the job returns 0 without
 *           dereferencing the destroyed filter (covers the new null-check branch).
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VideoResizeFilter_ReleaseBufferJob_WeakExpired_001, TestSize.Level1)
{
    std::shared_ptr<TestEventReceiver> eventReceive = std::make_shared<TestEventReceiver>();
    std::shared_ptr<TestFilterCallback> filterCallback = std::make_shared<TestFilterCallback>();
    videoResize_->releaseBufferTask_ = nullptr;
    videoResize_->Init(eventReceive, filterCallback);
    if (videoResize_->releaseBufferTask_ == nullptr) {
        // VPE unavailable in this environment: Init returns before registering the job.
        return;
    }
    std::shared_ptr<Task> task = videoResize_->releaseBufferTask_;
    // Destroy the filter; the task outlives it via the local shared_ptr, so weak_from_this() expires.
    videoResize_ = nullptr;
    ASSERT_NE(task->taskInner_, nullptr);
    EXPECT_EQ(task->taskInner_->job_(), 0);
}
#endif

class TestFilterOk : public Filter {
public:
    TestFilterOk() : Filter("TestFilterOk", FilterType::FILTERTYPE_SOURCE) {}
    ~TestFilterOk() = default;
    Status OnLinked(StreamType inType, const std::shared_ptr<Meta>& meta,
                    const std::shared_ptr<FilterLinkCallback>& callback) override
    {
        (void)inType;
        (void)meta;
        (void)callback;
        return Status::OK;
    }
};

// 记录型 Filter：捕获 NotifyNextFilterEos 下发的 EOS Meta 内容，用于真实副作用断言。
class RecordingFilter : public Filter {
public:
    RecordingFilter() : Filter("RecordingFilter", FilterType::FILTERTYPE_VENC) {}
    ~RecordingFilter() = default;
    void SetParameter(const std::shared_ptr<Meta> &parameter) override
    {
        if (parameter == nullptr) {
            return;
        }
        if (parameter->Find(Tag::MEDIA_END_OF_STREAM) != parameter->end()) {
            parameter->Get<Tag::MEDIA_END_OF_STREAM>(gotEos);
        }
        parameter->Get<Tag::USER_FRAME_PTS>(eosPts);
    }

    bool gotEos = false;
    int64_t eosPts = -1;
};

class CountingEventReceiver : public Pipeline::EventReceiver {
public:
    int eventCount = 0;
    void OnEvent(const Event& event) override { eventCount++; }
};

/**
 * @tc.name: VRF_DoPrepare_NullCallback_001
 * @tc.desc: Test DoPrepare with null filterCallback
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VRF_DoPrepare_NullCallback_001, TestSize.Level1)
{
    videoResize_->filterCallback_ = nullptr;
    Status ret = videoResize_->DoPrepare();
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
}

/**
 * @tc.name: VRF_DoPrepare_ValidCallback_001
 * @tc.desc: Test DoPrepare with valid filterCallback and VIDRESIZE type
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VRF_DoPrepare_ValidCallback_001, TestSize.Level1)
{
    videoResize_->filterCallback_ = std::make_shared<TestFilterCallback>();
    Status ret = videoResize_->DoPrepare();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: VRF_DoPrepare_DefaultFilterType_001
 * @tc.desc: Test DoPrepare with non-VIDRESIZE filterType (default branch)
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VRF_DoPrepare_DefaultFilterType_001, TestSize.Level1)
{
    videoResize_->filterType_ = FilterType::FILTERTYPE_SOURCE;
    videoResize_->filterCallback_ = std::make_shared<TestFilterCallback>();
    Status ret = videoResize_->DoPrepare();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: VRF_NotifyNextFilterEos_WithFilters_001
 * @tc.desc: NotifyNextFilterEos sends an EOS Meta (MEDIA_END_OF_STREAM=true,
 *           USER_FRAME_PTS=eosPts_) to each downstream filter. RecordingFilter
 *           captures the received Meta for real side-effect assertion.
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VRF_NotifyNextFilterEos_WithFilters_001, TestSize.Level1)
{
    auto filter = std::make_shared<RecordingFilter>();
    videoResize_->nextFiltersMap_.clear();
    videoResize_->nextFiltersMap_[StreamType::STREAMTYPE_RAW_VIDEO].push_back(filter);
    videoResize_->eosPts_ = 12345;
    Status ret = videoResize_->NotifyNextFilterEos();
    EXPECT_EQ(ret, Status::OK);
    EXPECT_TRUE(filter->gotEos);
    EXPECT_EQ(filter->eosPts, 12345);
}

/**
 * @tc.name: VRF_OnLinked_001
 * @tc.desc: Test OnLinked sets callback and returns OK
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VRF_OnLinked_001, TestSize.Level1)
{
    auto callback = std::make_shared<TestFilterLinkCallback>();
    auto meta = std::make_shared<Meta>();
    videoResize_->onLinkedResultCallback_ = nullptr;
    Status ret = videoResize_->OnLinked(StreamType::STREAMTYPE_RAW_VIDEO, meta, callback);
    EXPECT_EQ(ret, Status::OK);
    EXPECT_EQ(videoResize_->onLinkedResultCallback_, callback);
}

/**
 * @tc.name: VRF_LinkNext_SuccessPath_001
 * @tc.desc: Test LinkNext with filter returning OK (success path)
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VRF_LinkNext_SuccessPath_001, TestSize.Level1)
{
    std::shared_ptr<Filter> nextFilter = std::make_shared<TestFilterOk>();
    videoResize_->configureParameter_ = std::make_shared<Meta>();
    videoResize_->eventReceiver_ = std::make_shared<MyEventReceiver>();
    videoResize_->nextFilter_ = nullptr;
    StreamType outType = StreamType::STREAMTYPE_ENCODED_VIDEO;
    Status ret = videoResize_->LinkNext(nextFilter, outType);
    EXPECT_EQ(ret, Status::OK);
    EXPECT_EQ(videoResize_->nextFilter_, nextFilter);
}

#ifdef USE_VIDEO_PROCESSING_ENGINE
/**
 * @tc.name: VRF_OnVPEError_NullReceiver_001
 * @tc.desc: Test OnVPEError with null eventReceiver returns early
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VRF_OnVPEError_NullReceiver_001, TestSize.Level1)
{
    videoResize_->eventReceiver_ = nullptr;
    videoResize_->isVPEReportError_ = false;
    videoResize_->OnVPEError(1);
    EXPECT_FALSE(videoResize_->isVPEReportError_);
}

/**
 * @tc.name: VRF_OnVPEError_FirstReport_001
 * @tc.desc: Test OnVPEError with valid receiver and first report
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VRF_OnVPEError_FirstReport_001, TestSize.Level1)
{
    auto receiver = std::make_shared<CountingEventReceiver>();
    videoResize_->eventReceiver_ = receiver;
    videoResize_->isVPEReportError_ = false;
    videoResize_->OnVPEError(1);
    EXPECT_TRUE(videoResize_->isVPEReportError_);
    EXPECT_EQ(receiver->eventCount, 1);
}

/**
 * @tc.name: VRF_OnVPEError_AlreadyReported_001
 * @tc.desc: Test OnVPEError when error already reported
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VRF_OnVPEError_AlreadyReported_001, TestSize.Level1)
{
    auto receiver = std::make_shared<CountingEventReceiver>();
    videoResize_->eventReceiver_ = receiver;
    videoResize_->isVPEReportError_ = true;
    videoResize_->OnVPEError(1);
    EXPECT_EQ(receiver->eventCount, 0);
}

/**
 * @tc.name: VRF_OnOutputBufferAvailable_NonEos_001
 * @tc.desc: Test OnOutputBufferAvailable with non-EOS flag increments frameNum
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VRF_OnOutputBufferAvailable_NonEos_001, TestSize.Level1)
{
    videoResize_->indexs_.clear();
    videoResize_->currentFrameNum_ = 0;
    videoResize_->OnOutputBufferAvailable(5, 0);
    EXPECT_EQ(videoResize_->indexs_.size(), 1);
    EXPECT_EQ(videoResize_->indexs_[0], 5);
    EXPECT_EQ(videoResize_->currentFrameNum_.load(), 1);
}

/**
 * @tc.name: VRF_OnOutputBufferAvailable_Eos_001
 * @tc.desc: Test OnOutputBufferAvailable with EOS flag sets eosBufferIndex
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VRF_OnOutputBufferAvailable_Eos_001, TestSize.Level1)
{
    videoResize_->indexs_.clear();
    videoResize_->eosBufferIndex_ = UINT32_MAX;
    videoResize_->OnOutputBufferAvailable(10, 1);
    EXPECT_EQ(videoResize_->eosBufferIndex_, 10);
    EXPECT_EQ(videoResize_->indexs_.size(), 1);
}

/**
 * @tc.name: VRF_SetParameter_EosWithNullEnhancer_001
 * @tc.desc: Test SetParameter with EOS true and null videoEnhancer
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VRF_SetParameter_EosWithNullEnhancer_001, TestSize.Level1)
{
    std::shared_ptr<Meta> parameter = std::make_shared<Meta>();
    parameter->Set<Tag::MEDIA_END_OF_STREAM>(true);
    parameter->Set<Tag::USER_FRAME_PTS>(static_cast<int64_t>(12345));
    parameter->Set<Tag::USER_PUSH_DATA_TIME>(static_cast<int64_t>(10));
    videoResize_->videoEnhancer_ = nullptr;
    videoResize_->eosPts_ = 0;
    videoResize_->SetParameter(parameter);
    EXPECT_EQ(videoResize_->eosPts_, 12345);
}

/**
 * @tc.name: VRF_SetParameter_EosWithValidEnhancer_001
 * @tc.desc: Test SetParameter with EOS true and valid videoEnhancer
 * @tc.type: FUNC
 */
HWTEST_F(VideoResizeFilterUnitTest, VRF_SetParameter_EosWithValidEnhancer_001, TestSize.Level1)
{
    std::shared_ptr<Meta> parameter = std::make_shared<Meta>();
    parameter->Set<Tag::MEDIA_END_OF_STREAM>(true);
    parameter->Set<Tag::USER_FRAME_PTS>(static_cast<int64_t>(99999));
    parameter->Set<Tag::USER_PUSH_DATA_TIME>(static_cast<int64_t>(20));
    videoResize_->videoEnhancer_ = DetailEnhancerVideo::Create();
    videoResize_->frameNum_ = 0;
    videoResize_->SetParameter(parameter);
    EXPECT_EQ(videoResize_->frameNum_, 20);
}
#endif
}  // namespace Pipeline
}  // namespace Media
}  // namespace OHOS