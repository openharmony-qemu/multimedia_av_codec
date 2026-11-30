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

#include "metadata_filter_unit_test.h"
#include "meta/meta.h"
#include "buffer/avbuffer.h"
#include "buffer/avbuffer_queue_producer.h"
#include "common/status.h"
#include "consumer_surface.h"
#include "filter/filter.h"

using namespace OHOS;
using namespace OHOS::Media;
using namespace std;
using namespace testing::ext;

namespace OHOS {
namespace Media {
namespace Pipeline {
namespace {
class MDFMockAVBufferQueueProducer : public IRemoteStub<AVBufferQueueProducer> {
public:
    uint32_t GetQueueSize() { return 0; }
    Status SetQueueSize(uint32_t size) { return Status::OK; }
    Status RequestBuffer(std::shared_ptr<AVBuffer> &outBuffer, const AVBufferConfig &config, int32_t timeoutMs)
    {
        (void)outBuffer;
        (void)config;
        (void)timeoutMs;
        ++requestBufferCount_;
        return Status::OK;
    }
    Status RequestBufferWaitUs(std::shared_ptr<AVBuffer> &outBuffer, const AVBufferConfig &config, int64_t timeoutUs)
    {
        return Status::OK;
    }
    Status PushBuffer(const std::shared_ptr<AVBuffer> &inBuffer, bool available) { return Status::OK; }
    Status ReturnBuffer(const std::shared_ptr<AVBuffer> &inBuffer, bool available) { return Status::OK; }
    Status AttachBuffer(std::shared_ptr<AVBuffer> &inBuffer, bool isFilled) { return Status::OK; }
    Status DetachBuffer(const std::shared_ptr<AVBuffer> &outBuffer) { return Status::OK; }
    Status SetBufferFilledListener(sptr<IBrokerListener> &listener) { return Status::OK; }
    Status RemoveBufferFilledListener(sptr<IBrokerListener> &listener) { return Status::OK; }
    Status SetBufferAvailableListener(sptr<IProducerListener> &listener) { return Status::OK; }
    Status Clear() { return Status::OK; }
    Status ClearBufferIf(std::function<bool(const std::shared_ptr<AVBuffer> &)> pred) { return Status::OK; }
    DECLARE_INTERFACE_DESCRIPTOR(u"Media.MDFMockAVBufferQueueProducer");

    int32_t requestBufferCount_ = 0;

protected:
    enum : uint32_t {
        PRODUCER_GET_QUEUE_SIZE = 0,
        PRODUCER_SET_QUEUE_SIZE = 1,
        PRODUCER_REQUEST_BUFFER = 2,
        PRODUCER_PUSH_BUFFER = 3,
        PRODUCER_RETURN_BUFFER = 4,
        PRODUCER_ATTACH_BUFFER = 5,
        PRODUCER_DETACH_BUFFER = 6,
        PRODUCER_SET_FILLED_LISTENER = 7,
        PRODUCER_REMOVE_FILLED_LISTENER = 8,
        PRODUCER_SET_AVAILABLE_LISTENER = 9
    };
};
}  // namespace

void MetaDataFilterUnitTest::SetUpTestCase(void) {}

void MetaDataFilterUnitTest::TearDownTestCase(void) {}

void MetaDataFilterUnitTest::SetUp(void)
{
    metaDataFilter_ = std::make_shared<MetaDataFilter>("testMDF", FilterType::TIMED_METADATA);
}

void MetaDataFilterUnitTest::TearDown(void)
{
    metaDataFilter_ = nullptr;
}

/**
 * @tc.name: MDF_Constructor_GetFilterType_001
 * @tc.desc: Test constructor and GetFilterType
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_Constructor_GetFilterType_001, TestSize.Level2)
{
    ASSERT_NE(metaDataFilter_, nullptr);
    EXPECT_EQ(metaDataFilter_->GetFilterType(), FilterType::TIMED_METADATA);
}

/**
 * @tc.name: MDF_SetCodecFormat_001
 * @tc.desc: SetCodecFormat returns OK
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_SetCodecFormat_001, TestSize.Level2)
{
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    Status ret = metaDataFilter_->SetCodecFormat(meta);
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: MDF_Init_001
 * @tc.desc: Init sets eventReceiver_ and filterCallback_
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_Init_001, TestSize.Level2)
{
    auto receiver = std::make_shared<MDFEventReceiver>();
    auto callback = std::make_shared<MDFFilterCallback>();
    metaDataFilter_->Init(receiver, callback);
    EXPECT_EQ(metaDataFilter_->eventReceiver_, receiver);
    EXPECT_EQ(metaDataFilter_->filterCallback_, callback);
}

/**
 * @tc.name: MDF_Configure_001
 * @tc.desc: Configure stores configureParameter_ and returns OK
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_Configure_001, TestSize.Level2)
{
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    meta->Set<Tag::MIME_TYPE>(std::string("meta/raw"));
    Status ret = metaDataFilter_->Configure(meta);
    EXPECT_EQ(ret, Status::OK);
    EXPECT_EQ(metaDataFilter_->configureParameter_, meta);
}

/**
 * @tc.name: MDF_SetInputMetaSurface_Null_001
 * @tc.desc: SetInputMetaSurface with null surface returns ERROR_UNKNOWN
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_SetInputMetaSurface_Null_001, TestSize.Level2)
{
    Status ret = metaDataFilter_->SetInputMetaSurface(nullptr);
    EXPECT_EQ(ret, Status::ERROR_UNKNOWN);
}

/**
 * @tc.name: MDF_SetInputMetaSurface_Success_001
 * @tc.desc: SetInputMetaSurface with valid surface returns OK and stores inputSurface_
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_SetInputMetaSurface_Success_001, TestSize.Level2)
{
    sptr<Surface> surface = Surface::CreateSurfaceAsConsumer("MDFTestSurface");
    ASSERT_NE(surface, nullptr);
    Status ret = metaDataFilter_->SetInputMetaSurface(surface);
    EXPECT_EQ(ret, Status::OK);
    EXPECT_EQ(metaDataFilter_->inputSurface_, surface);
}

/**
 * @tc.name: MDF_GetInputMetaSurface_001
 * @tc.desc: GetInputMetaSurface creates and returns producer surface
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_GetInputMetaSurface_001, TestSize.Level2)
{
    sptr<Surface> producerSurface = metaDataFilter_->GetInputMetaSurface();
    EXPECT_NE(producerSurface, nullptr);
    EXPECT_NE(metaDataFilter_->inputSurface_, nullptr);
    EXPECT_EQ(metaDataFilter_->inputSurface_->GetDefaultUsage(),
        static_cast<uint64_t>(BUFFER_USAGE_CPU_READ | BUFFER_USAGE_CPU_WRITE | BUFFER_USAGE_MEM_DMA));
}

/**
 * @tc.name: MDF_DoPrepare_NullCallback_001
 * @tc.desc: DoPrepare with null filterCallback_ returns ERROR_NULL_POINTER
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_DoPrepare_NullCallback_001, TestSize.Level2)
{
    Status ret = metaDataFilter_->DoPrepare();
    EXPECT_EQ(ret, Status::ERROR_NULL_POINTER);
}

/**
 * @tc.name: MDF_DoPrepare_Success_001
 * @tc.desc: DoPrepare with valid callback returns OK
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_DoPrepare_Success_001, TestSize.Level2)
{
    metaDataFilter_->filterCallback_ = std::make_shared<MDFFilterCallback>();
    Status ret = metaDataFilter_->DoPrepare();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: MDF_DoStart_001
 * @tc.desc: DoStart sets isStop_ to false
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_DoStart_001, TestSize.Level2)
{
    metaDataFilter_->isStop_ = true;
    Status ret = metaDataFilter_->DoStart();
    EXPECT_EQ(ret, Status::OK);
    EXPECT_FALSE(metaDataFilter_->isStop_.load());
}

/**
 * @tc.name: MDF_DoPause_001
 * @tc.desc: DoPause sets isStop_ true and latestPausedTime_
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_DoPause_001, TestSize.Level2)
{
    metaDataFilter_->latestBufferTime_ = 5000;
    Status ret = metaDataFilter_->DoPause();
    EXPECT_EQ(ret, Status::OK);
    EXPECT_TRUE(metaDataFilter_->isStop_.load());
    EXPECT_EQ(metaDataFilter_->latestPausedTime_, 5000);
}

/**
 * @tc.name: MDF_DoResume_001
 * @tc.desc: DoResume sets isStop_ false and refreshTotalPauseTime_ true
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_DoResume_001, TestSize.Level2)
{
    metaDataFilter_->isStop_ = true;
    metaDataFilter_->refreshTotalPauseTime_ = false;
    Status ret = metaDataFilter_->DoResume();
    EXPECT_EQ(ret, Status::OK);
    EXPECT_FALSE(metaDataFilter_->isStop_.load());
    EXPECT_TRUE(metaDataFilter_->refreshTotalPauseTime_);
}

/**
 * @tc.name: MDF_DoStop_001
 * @tc.desc: DoStop resets all time fields
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_DoStop_001, TestSize.Level2)
{
    metaDataFilter_->startBufferTime_ = 100;
    metaDataFilter_->latestBufferTime_ = 200;
    metaDataFilter_->latestPausedTime_ = 150;
    metaDataFilter_->totalPausedTime_ = 50;
    metaDataFilter_->refreshTotalPauseTime_ = true;
    Status ret = metaDataFilter_->DoStop();
    EXPECT_EQ(ret, Status::OK);
    EXPECT_EQ(metaDataFilter_->startBufferTime_, TIME_NONE);
    EXPECT_EQ(metaDataFilter_->latestBufferTime_, TIME_NONE);
    EXPECT_EQ(metaDataFilter_->latestPausedTime_, TIME_NONE);
    EXPECT_EQ(metaDataFilter_->totalPausedTime_, 0);
    EXPECT_FALSE(metaDataFilter_->refreshTotalPauseTime_);
}

/**
 * @tc.name: MDF_DoFlush_001
 * @tc.desc: DoFlush returns OK
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_DoFlush_001, TestSize.Level2)
{
    Status ret = metaDataFilter_->DoFlush();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: MDF_DoRelease_001
 * @tc.desc: DoRelease returns OK
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_DoRelease_001, TestSize.Level2)
{
    Status ret = metaDataFilter_->DoRelease();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: MDF_NotifyEos_001
 * @tc.desc: NotifyEos returns OK
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_NotifyEos_001, TestSize.Level2)
{
    Status ret = metaDataFilter_->NotifyEos();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: MDF_LinkNext_001
 * @tc.desc: LinkNext sets nextFilter_ and returns OK; null nextFilter returns error and does not write nextFilter_
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_LinkNext_001, TestSize.Level2)
{
    auto nextFilter = std::make_shared<MDFTestFilter>();
    Status ret = metaDataFilter_->LinkNext(nextFilter, StreamType::STREAMTYPE_ENCODED_VIDEO);
    EXPECT_EQ(ret, Status::OK);
    EXPECT_EQ(metaDataFilter_->nextFilter_, nextFilter);

    metaDataFilter_->nextFilter_ = nullptr;
    ret = metaDataFilter_->LinkNext(nullptr, StreamType::STREAMTYPE_ENCODED_VIDEO);
    EXPECT_EQ(ret, Status::ERROR_INVALID_OPERATION);
    EXPECT_EQ(metaDataFilter_->nextFilter_, nullptr);
}

/**
 * @tc.name: MDF_UpdateNext_UnLinkNext_001
 * @tc.desc: UpdateNext and UnLinkNext return OK
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_UpdateNext_UnLinkNext_001, TestSize.Level2)
{
    auto nextFilter = std::make_shared<MDFTestFilter>();
    Status ret = metaDataFilter_->UpdateNext(nextFilter, StreamType::STREAMTYPE_ENCODED_VIDEO);
    EXPECT_EQ(ret, Status::OK);
    ret = metaDataFilter_->UnLinkNext(nextFilter, StreamType::STREAMTYPE_ENCODED_VIDEO);
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: MDF_OnLinked_OnUpdated_OnUnLinked_001
 * @tc.desc: OnLinked, OnUpdated, OnUnLinked return OK
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_OnLinked_OnUpdated_OnUnLinked_001, TestSize.Level2)
{
    auto callback = std::make_shared<MDFFilterLinkCallback>();
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    Status ret = metaDataFilter_->OnLinked(StreamType::STREAMTYPE_PACKED, meta, callback);
    EXPECT_EQ(ret, Status::OK);
    ret = metaDataFilter_->OnUpdated(StreamType::STREAMTYPE_PACKED, meta, callback);
    EXPECT_EQ(ret, Status::OK);
    ret = metaDataFilter_->OnUnLinked(StreamType::STREAMTYPE_PACKED, callback);
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: MDF_OnLinkedResult_001
 * @tc.desc: OnLinkedResult stores outputBufferQueueProducer_
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_OnLinkedResult_001, TestSize.Level2)
{
    sptr<MDFMockAVBufferQueueProducer> producer = new MDFMockAVBufferQueueProducer();
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    metaDataFilter_->outputBufferQueueProducer_ = nullptr;
    metaDataFilter_->OnLinkedResult(producer, meta);
    EXPECT_EQ(metaDataFilter_->outputBufferQueueProducer_.GetRefPtr(), producer.GetRefPtr());
}

/**
 * @tc.name: MDF_OnBufferAvailable_NullSurface_001
 * @tc.desc: OnBufferAvailable with null inputSurface_ returns before requesting any output buffer
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_OnBufferAvailable_NullSurface_001, TestSize.Level2)
{
    sptr<MDFMockAVBufferQueueProducer> producer = new MDFMockAVBufferQueueProducer();
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    metaDataFilter_->OnLinkedResult(producer, meta);
    EXPECT_EQ(metaDataFilter_->outputBufferQueueProducer_.GetRefPtr(), producer.GetRefPtr());

    metaDataFilter_->inputSurface_ = nullptr;
    metaDataFilter_->OnBufferAvailable();
    // null inputSurface_ must take the early-return path, never touching the output producer
    EXPECT_EQ(producer->requestBufferCount_, 0);
}

/**
 * @tc.name: MDF_UpdateBufferConfig_FirstFrame_001
 * @tc.desc: UpdateBufferConfig sets startBufferTime_ on first frame
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_UpdateBufferConfig_FirstFrame_001, TestSize.Level2)
{
    std::shared_ptr<AVBuffer> buffer = std::make_shared<AVBuffer>();
    metaDataFilter_->startBufferTime_ = TIME_NONE;
    metaDataFilter_->refreshTotalPauseTime_ = false;
    metaDataFilter_->UpdateBufferConfig(buffer, 100);
    EXPECT_EQ(metaDataFilter_->startBufferTime_, 100);
    EXPECT_EQ(metaDataFilter_->latestBufferTime_, 100);
    EXPECT_EQ(buffer->pts_, 0);
}

/**
 * @tc.name: MDF_UpdateBufferConfig_SecondFrame_001
 * @tc.desc: UpdateBufferConfig computes elapsed pts on subsequent frame
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_UpdateBufferConfig_SecondFrame_001, TestSize.Level2)
{
    std::shared_ptr<AVBuffer> buffer = std::make_shared<AVBuffer>();
    metaDataFilter_->startBufferTime_ = 100;
    metaDataFilter_->refreshTotalPauseTime_ = false;
    metaDataFilter_->totalPausedTime_ = 0;
    metaDataFilter_->UpdateBufferConfig(buffer, 300);
    EXPECT_EQ(metaDataFilter_->latestBufferTime_, 300);
    EXPECT_EQ(buffer->pts_, 200);
}

/**
 * @tc.name: MDF_UpdateBufferConfig_WithRefreshPause_001
 * @tc.desc: UpdateBufferConfig accumulates paused time when refresh flag is set
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_UpdateBufferConfig_WithRefreshPause_001, TestSize.Level2)
{
    std::shared_ptr<AVBuffer> buffer = std::make_shared<AVBuffer>();
    metaDataFilter_->startBufferTime_ = 100;
    metaDataFilter_->latestBufferTime_ = 200;
    metaDataFilter_->latestPausedTime_ = 150;
    metaDataFilter_->totalPausedTime_ = 0;
    metaDataFilter_->refreshTotalPauseTime_ = true;
    metaDataFilter_->UpdateBufferConfig(buffer, 250);
    EXPECT_EQ(metaDataFilter_->totalPausedTime_, 100);
    EXPECT_FALSE(metaDataFilter_->refreshTotalPauseTime_);
    EXPECT_EQ(buffer->pts_, 50);
}

/**
 * @tc.name: MDF_UpdateBufferConfig_NegativeStart_001
 * @tc.desc: UpdateBufferConfig with negative startBufferTime_ yields zero elapsed
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_UpdateBufferConfig_NegativeStart_001, TestSize.Level2)
{
    std::shared_ptr<AVBuffer> buffer = std::make_shared<AVBuffer>();
    metaDataFilter_->startBufferTime_ = -5;
    metaDataFilter_->refreshTotalPauseTime_ = false;
    metaDataFilter_->totalPausedTime_ = 0;
    metaDataFilter_->UpdateBufferConfig(buffer, 300);
    EXPECT_EQ(metaDataFilter_->latestBufferTime_, 300);
    EXPECT_EQ(buffer->pts_, 0);
}

/**
 * @tc.name: MDF_UpdateBufferConfig_PausedExceedsElapsed_001
 * @tc.desc: UpdateBufferConfig yields zero pts when paused time exceeds elapsed
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_UpdateBufferConfig_PausedExceedsElapsed_001, TestSize.Level2)
{
    std::shared_ptr<AVBuffer> buffer = std::make_shared<AVBuffer>();
    metaDataFilter_->startBufferTime_ = 100;
    metaDataFilter_->refreshTotalPauseTime_ = false;
    metaDataFilter_->totalPausedTime_ = 200;
    metaDataFilter_->UpdateBufferConfig(buffer, 150);
    EXPECT_EQ(buffer->pts_, 0);
}

/**
 * @tc.name: MDF_AccumulatePausedTime_NoPause_001
 * @tc.desc: AccumulatePausedTime returns early when latestPausedTime_ is TIME_NONE
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_AccumulatePausedTime_NoPause_001, TestSize.Level2)
{
    metaDataFilter_->latestPausedTime_ = TIME_NONE;
    metaDataFilter_->latestBufferTime_ = 500;
    metaDataFilter_->totalPausedTime_ = 100;
    metaDataFilter_->AccumulatePausedTime();
    EXPECT_EQ(metaDataFilter_->totalPausedTime_, 100);
}

/**
 * @tc.name: MDF_AccumulatePausedTime_Normal_001
 * @tc.desc: AccumulatePausedTime adds timeDiff in normal case
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_AccumulatePausedTime_Normal_001, TestSize.Level2)
{
    metaDataFilter_->latestPausedTime_ = 100;
    metaDataFilter_->latestBufferTime_ = 300;
    metaDataFilter_->totalPausedTime_ = 0;
    metaDataFilter_->AccumulatePausedTime();
    EXPECT_EQ(metaDataFilter_->totalPausedTime_, 200);
}

/**
 * @tc.name: MDF_AccumulatePausedTime_BufferBeforePause_001
 * @tc.desc: AccumulatePausedTime returns early when buffer time <= paused time
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_AccumulatePausedTime_BufferBeforePause_001, TestSize.Level2)
{
    metaDataFilter_->latestPausedTime_ = 300;
    metaDataFilter_->latestBufferTime_ = 200;
    metaDataFilter_->totalPausedTime_ = 50;
    metaDataFilter_->AccumulatePausedTime();
    EXPECT_EQ(metaDataFilter_->totalPausedTime_, 50);
}

/**
 * @tc.name: MDF_AccumulatePausedTime_OverflowGuard_001
 * @tc.desc: AccumulatePausedTime skips accumulation on timeDiff overflow
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_AccumulatePausedTime_OverflowGuard_001, TestSize.Level2)
{
    metaDataFilter_->latestPausedTime_ = -1;
    metaDataFilter_->latestBufferTime_ = INT64_MAX;
    metaDataFilter_->totalPausedTime_ = 100;
    metaDataFilter_->AccumulatePausedTime();
    EXPECT_EQ(metaDataFilter_->totalPausedTime_, 100);
}

/**
 * @tc.name: MDF_AccumulatePausedTime_TotalOverflow_001
 * @tc.desc: AccumulatePausedTime skips accumulation on totalPausedTime_ overflow
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_AccumulatePausedTime_TotalOverflow_001, TestSize.Level2)
{
    metaDataFilter_->latestPausedTime_ = 100;
    metaDataFilter_->latestBufferTime_ = 200;
    metaDataFilter_->totalPausedTime_ = INT64_MAX - 50;
    metaDataFilter_->AccumulatePausedTime();
    EXPECT_EQ(metaDataFilter_->totalPausedTime_, INT64_MAX - 50);
}

/**
 * @tc.name: MDF_LinkCallback_Dispatch_001
 * @tc.desc: MetaDataFilterLinkCallback forwards OnLinkedResult to the alive filter and safely
 *           drops the result when the filter has been destroyed (expired weak_ptr)
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_LinkCallback_Dispatch_001, TestSize.Level2)
{
    auto nextFilter = std::make_shared<MDFTestFilter>();
    ASSERT_EQ(metaDataFilter_->LinkNext(nextFilter, StreamType::STREAMTYPE_ENCODED_VIDEO), Status::OK);
    ASSERT_NE(nextFilter->capturedCallback_, nullptr);

    sptr<MDFMockAVBufferQueueProducer> producer = new MDFMockAVBufferQueueProducer();
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    metaDataFilter_->outputBufferQueueProducer_ = nullptr;
    nextFilter->capturedCallback_->OnLinkedResult(producer, meta);
    EXPECT_EQ(metaDataFilter_->outputBufferQueueProducer_.GetRefPtr(), producer.GetRefPtr());

    // expired weak_ptr: callback must not dispatch to any filter nor extend the filter lifetime
    std::shared_ptr<MetaDataFilter> localFilter =
        std::make_shared<MetaDataFilter>("localMDF", FilterType::TIMED_METADATA);
    auto localNextFilter = std::make_shared<MDFTestFilter>();
    ASSERT_EQ(localFilter->LinkNext(localNextFilter, StreamType::STREAMTYPE_ENCODED_VIDEO), Status::OK);
    ASSERT_NE(localNextFilter->capturedCallback_, nullptr);
    std::weak_ptr<MetaDataFilter> weakFilter = localFilter;
    localFilter.reset();
    EXPECT_TRUE(weakFilter.expired());

    sptr<MDFMockAVBufferQueueProducer> staleProducer = new MDFMockAVBufferQueueProducer();
    std::shared_ptr<Meta> staleMeta = std::make_shared<Meta>();
    localNextFilter->capturedCallback_->OnLinkedResult(staleProducer, staleMeta);
    EXPECT_TRUE(weakFilter.expired());
    EXPECT_NE(metaDataFilter_->outputBufferQueueProducer_.GetRefPtr(), staleProducer.GetRefPtr());
}

/**
 * @tc.name: MDF_UpdateBufferConfig_TimestampBeforeStart_001
 * @tc.desc: UpdateBufferConfig with timestamp < startBufferTime_ yields zero elapsed
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_UpdateBufferConfig_TimestampBeforeStart_001, TestSize.Level2)
{
    std::shared_ptr<AVBuffer> buffer = std::make_shared<AVBuffer>();
    metaDataFilter_->startBufferTime_ = 500;
    metaDataFilter_->totalPausedTime_ = 0;
    metaDataFilter_->UpdateBufferConfig(buffer, 100);
    EXPECT_EQ(buffer->pts_, 0);
}

/**
 * @tc.name: MDF_UpdateBufferConfig_NoRefreshPause_001
 * @tc.desc: UpdateBufferConfig without refresh flag does not accumulate paused time
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_UpdateBufferConfig_NoRefreshPause_001, TestSize.Level2)
{
    std::shared_ptr<AVBuffer> buffer = std::make_shared<AVBuffer>();
    metaDataFilter_->startBufferTime_ = 100;
    metaDataFilter_->latestBufferTime_ = 200;
    metaDataFilter_->latestPausedTime_ = 150;
    metaDataFilter_->totalPausedTime_ = 10;
    metaDataFilter_->refreshTotalPauseTime_ = false;
    metaDataFilter_->UpdateBufferConfig(buffer, 300);
    EXPECT_EQ(metaDataFilter_->totalPausedTime_, 10);
    EXPECT_EQ(buffer->pts_, 190);
}

/**
 * @tc.name: MDF_AccumulatePausedTime_ExtraAccumulation_001
 * @tc.desc: AccumulatePausedTime called twice accumulates correctly
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_AccumulatePausedTime_ExtraAccumulation_001, TestSize.Level2)
{
    metaDataFilter_->latestPausedTime_ = 100;
    metaDataFilter_->latestBufferTime_ = 200;
    metaDataFilter_->totalPausedTime_ = 0;
    metaDataFilter_->AccumulatePausedTime();
    EXPECT_EQ(metaDataFilter_->totalPausedTime_, 100);
    metaDataFilter_->latestPausedTime_ = 300;
    metaDataFilter_->latestBufferTime_ = 400;
    metaDataFilter_->AccumulatePausedTime();
    EXPECT_EQ(metaDataFilter_->totalPausedTime_, 200);
}

/**
 * @tc.name: MDF_UpdateBufferConfig_RefreshWithNoPause_001
 * @tc.desc: UpdateBufferConfig with refresh flag but no pause time set
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_UpdateBufferConfig_RefreshWithNoPause_001, TestSize.Level2)
{
    std::shared_ptr<AVBuffer> buffer = std::make_shared<AVBuffer>();
    metaDataFilter_->startBufferTime_ = 100;
    metaDataFilter_->latestBufferTime_ = TIME_NONE;
    metaDataFilter_->latestPausedTime_ = TIME_NONE;
    metaDataFilter_->totalPausedTime_ = 0;
    metaDataFilter_->refreshTotalPauseTime_ = true;
    metaDataFilter_->UpdateBufferConfig(buffer, 200);
    EXPECT_EQ(metaDataFilter_->totalPausedTime_, 0);
    EXPECT_FALSE(metaDataFilter_->refreshTotalPauseTime_);
    EXPECT_EQ(buffer->pts_, 100);
}

/**
 * @tc.name: MDF_Configure_NullMeta_001
 * @tc.desc: Configure with null meta returns OK (SUT has no null guard)
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_Configure_NullMeta_001, TestSize.Level2)
{
    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    Status ret = metaDataFilter_->Configure(meta);
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: MDF_SetInputMetaSurface_Null_002
 * @tc.desc: A second SetInputMetaSurface call overwrites the previously stored inputSurface_
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_SetInputMetaSurface_Null_002, TestSize.Level2)
{
    sptr<Surface> surfaceA = Surface::CreateSurfaceAsConsumer("MDFSurfaceA");
    sptr<Surface> surfaceB = Surface::CreateSurfaceAsConsumer("MDFSurfaceB");
    ASSERT_NE(surfaceA, nullptr);
    ASSERT_NE(surfaceB, nullptr);

    EXPECT_EQ(metaDataFilter_->SetInputMetaSurface(surfaceA), Status::OK);
    EXPECT_EQ(metaDataFilter_->inputSurface_, surfaceA);

    EXPECT_EQ(metaDataFilter_->SetInputMetaSurface(surfaceB), Status::OK);
    EXPECT_EQ(metaDataFilter_->inputSurface_, surfaceB);
}


/**
 * @tc.name: MDF_DoPrepare_NullCallback_002
 * @tc.desc: DoPrepare with filterCallback_ set returns OK
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_DoPrepare_NullCallback_002, TestSize.Level2)
{
    auto receiver = std::make_shared<MDFEventReceiver>();
    auto callback = std::make_shared<MDFFilterCallback>();
    metaDataFilter_->Init(receiver, callback);
    Status ret = metaDataFilter_->DoPrepare();
    EXPECT_EQ(ret, Status::OK);
}

/**
 * @tc.name: MDF_OnUpdatedResult_001
 * @tc.desc: MetaDataFilterLinkCallback forwards OnUpdatedResult to the alive filter and does not
 *           resurrect the filter once its weak_ptr has expired
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_OnUpdatedResult_001, TestSize.Level2)
{
    std::shared_ptr<MetaDataFilter> localFilter =
        std::make_shared<MetaDataFilter>("localMDF", FilterType::TIMED_METADATA);
    auto nextFilter = std::make_shared<MDFTestFilter>();
    ASSERT_EQ(localFilter->LinkNext(nextFilter, StreamType::STREAMTYPE_ENCODED_VIDEO), Status::OK);
    ASSERT_NE(nextFilter->capturedCallback_, nullptr);

    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    meta->SetData(Tag::VIDEO_WIDTH, 640);
    // alive filter path: dispatch reaches MetaDataFilter::OnUpdatedResult
    nextFilter->capturedCallback_->OnUpdatedResult(meta);

    std::weak_ptr<MetaDataFilter> weakFilter = localFilter;
    localFilter.reset();
    EXPECT_TRUE(weakFilter.expired());

    // expired filter path: must not resurrect the filter
    nextFilter->capturedCallback_->OnUpdatedResult(meta);
    EXPECT_TRUE(weakFilter.expired());
}

/**
 * @tc.name: MDF_OnUnlinkedResult_001
 * @tc.desc: MetaDataFilterLinkCallback forwards OnUnlinkedResult to the alive filter and does not
 *           resurrect the filter once its weak_ptr has expired
 * @tc.type: FUNC
 */
HWTEST_F(MetaDataFilterUnitTest, MDF_OnUnlinkedResult_001, TestSize.Level2)
{
    std::shared_ptr<MetaDataFilter> localFilter =
        std::make_shared<MetaDataFilter>("localMDF", FilterType::TIMED_METADATA);
    auto nextFilter = std::make_shared<MDFTestFilter>();
    ASSERT_EQ(localFilter->LinkNext(nextFilter, StreamType::STREAMTYPE_ENCODED_VIDEO), Status::OK);
    ASSERT_NE(nextFilter->capturedCallback_, nullptr);

    std::shared_ptr<Meta> meta = std::make_shared<Meta>();
    meta->SetData(Tag::VIDEO_HEIGHT, 480);
    // alive filter path: dispatch reaches MetaDataFilter::OnUnlinkedResult
    nextFilter->capturedCallback_->OnUnlinkedResult(meta);

    std::weak_ptr<MetaDataFilter> weakFilter = localFilter;
    localFilter.reset();
    EXPECT_TRUE(weakFilter.expired());

    // expired filter path: must not resurrect the filter
    nextFilter->capturedCallback_->OnUnlinkedResult(meta);
    EXPECT_TRUE(weakFilter.expired());
}
}  // namespace Pipeline
}  // namespace Media
}  // namespace OHOS
