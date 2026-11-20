/*
 * Copyright (c) 2025 Huawei Device Co., Ltd.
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

#include "dash_segment_downloader_unittest.h"
#include "http_server_demo.h"
#include "test_http_port.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {
namespace {
static const std::string AUDIO_SEGMENT_URL = "http://127.0.0.1:" AVCODEC_TEST_HTTP_PORT_STR "/test_dash/segment_base/media-audio-und-mp4a.mp4";

constexpr uint32_t DEFAULT_RING_BUFFER_SIZE = 1 * 1024 * 1024;
constexpr uint32_t AUD_RING_BUFFER_SIZE = 400 * 1024;
constexpr uint32_t RECORD_TIME_INTERVAL = 1000;
constexpr uint32_t SPEED_MULTI_FACT = 1000;
constexpr uint32_t BYTE_TO_BIT = 8;
constexpr uint32_t ID_STREAM = 1;
constexpr uint32_t NUM_TEST = 10;
}
using namespace testing::ext;

std::unique_ptr<MediaAVCodec::HttpServerDemo> g_server = nullptr;
void DashSegmentDownloaderUnitTest::SetUpTestCase(void)
{
    g_server = std::make_unique<MediaAVCodec::HttpServerDemo>();
    g_server->StartServer();
    std::cout << "start" << std::endl;
}

void DashSegmentDownloaderUnitTest::TearDownTestCase(void)
{
    g_server->StopServer();
    g_server = nullptr;
}

void DashSegmentDownloaderUnitTest::SetUp(void)
{
    if (g_server == nullptr) {
        g_server = std::make_unique<MediaAVCodec::HttpServerDemo>();
        g_server->StartServer();
        std::cout << "start server" << std::endl;
    }
    segmentDownloader_ = std::make_shared<DashSegmentDownloader>(nullptr, ID_STREAM,
            MediaAVCodec::MediaType::MEDIA_TYPE_AUD, NUM_TEST, nullptr);
    segmentDownloader_->Init();
}

void DashSegmentDownloaderUnitTest::TearDown(void)
{
    segmentDownloader_ = nullptr;
}

/**
 * @tc.name  : Test Open
 * @tc.number: Open_001
 * @tc.desc  : Test Open mediaSegment_->byteRange_.length() > 0
 *             Test Open mediaSegment_->startRangeValue_ >= 0
 *             && mediaSegment_->endRangeValue_ < mediaSegment_->startRangeValue_
 */
HWTEST_F(DashSegmentDownloaderUnitTest, Open_001, TestSize.Level1)
{
    std::shared_ptr<DashSegment> segmentSp = std::make_shared<DashSegment>();
    segmentSp->url_ = AUDIO_SEGMENT_URL;
    segmentSp->streamId_ = 1;
    segmentSp->duration_ = 5;
    segmentSp->bandwidth_ = 1024;
    segmentSp->startNumberSeq_ = 1;
    segmentSp->numberSeq_ = 1;
    segmentSp->byteRange_ = "1024-0";
    segmentDownloader_->Open(segmentSp);
    segmentDownloader_->Close(true, true);
    // DashParseRange now rejects ranges where end < start, so "1024-0" leaves both values at 0
    EXPECT_EQ(segmentDownloader_->mediaSegment_->startRangeValue_, 0);
    EXPECT_EQ(segmentDownloader_->mediaSegment_->endRangeValue_, 0);
}

/**
 * @tc.name  : Test Open
 * @tc.number: Open_002
 * @tc.desc  : Test Open initSegment->isDownloadFinish_ == true
 *             Test ~DashSegmentDownloader buffer_ == nullptr
 *             Test ~DashSegmentDownloader downloader_ == nullptr
 */
HWTEST_F(DashSegmentDownloaderUnitTest, Open_002, TestSize.Level1)
{
    // Test Open initSegment->isDownloadFinish_ == true
    std::shared_ptr<DashSegment> segmentSp = std::make_shared<DashSegment>();
    segmentSp->url_ = AUDIO_SEGMENT_URL;
    segmentSp->streamId_ = ID_STREAM;
    segmentSp->duration_ = 5;
    segmentSp->bandwidth_ = 1024;
    segmentSp->startNumberSeq_ = 1;
    segmentSp->numberSeq_ = 1;
    std::shared_ptr<DashInitSegment> initSegment = std::make_shared<DashInitSegment>();
    initSegment->streamId_ = ID_STREAM;
    segmentDownloader_->SetInitSegment(initSegment);
    initSegment->writeState_ = INIT_SEGMENT_STATE_UNUSE;
    initSegment->isDownloadFinish_ = true;
    segmentDownloader_->Open(segmentSp);
    segmentDownloader_->Close(true, true);

    // Test ~DashSegmentDownloader buffer_ == nullptr
    segmentDownloader_->buffer_->SetActive(false, true);
    segmentDownloader_->buffer_.reset();

    // Test ~DashSegmentDownloader downloader_ == nullptr
    segmentDownloader_->downloader_->Stop(false);
    segmentDownloader_->downloader_.reset();

    EXPECT_EQ(initSegment->writeState_, INIT_SEGMENT_STATE_USED);
}

/**
 * @tc.name  : Test Read
 * @tc.number: Read_001
 * @tc.desc  : Test Read currentSegment == nullptr
 */
HWTEST_F(DashSegmentDownloaderUnitTest, Read_001, TestSize.Level1)
{
    ReadDataInfo readDataInfo;
    readDataInfo.streamId_ = 1;
    readDataInfo.nextStreamId_ = 1;
    readDataInfo.wantReadLength_ = 1024;
    readDataInfo.realReadLength_ = 0;
    uint8_t buffer[1024];
    std::atomic<bool> isInterruptNeeded = false;

    std::shared_ptr<DashInitSegment> initSegment = std::make_shared<DashInitSegment>();
    initSegment->streamId_ = 1;
    initSegment->isDownloadFinish_ = true;
    initSegment->readState_ = INIT_SEGMENT_STATE_UNUSE;
    segmentDownloader_->initSegments_.push_back(initSegment);

    DashReadRet result = segmentDownloader_->Read(buffer, readDataInfo, isInterruptNeeded);
    segmentDownloader_->Close(true, true);
    EXPECT_EQ(result, DASH_READ_OK);
}

/**
 * @tc.name  : Test GetMaxReadLength
 * @tc.number: GetMaxReadLength_001
 * @tc.desc  : Test GetMaxReadLength currentSegment == nullptr
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetMaxReadLength_001, TestSize.Level1)
{
    uint32_t wantReadLength = 1024;
    int32_t currentStreamId = 1;
    uint32_t len = segmentDownloader_->GetMaxReadLength(wantReadLength, nullptr, currentStreamId);
    EXPECT_EQ(len, wantReadLength);
}

/**
 * @tc.name  : Test GetMaxReadLength
 * @tc.number: GetMaxReadLength_002
 * @tc.desc  : Test GetMaxReadLength availableSize <= 0
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetMaxReadLength_002, TestSize.Level1)
{
    uint32_t wantReadLength = 1024;
    int32_t currentStreamId = 1;
    std::shared_ptr<DashBufferSegment> currentSegment = std::make_shared<DashBufferSegment>();
    currentSegment->bufferPosTail_ = 0;
    uint32_t len = segmentDownloader_->GetMaxReadLength(wantReadLength, currentSegment, currentStreamId);
    EXPECT_EQ(len, wantReadLength);
}

/**
 * @tc.name  : Test IsSegmentFinished
 * @tc.number: IsSegmentFinished_001
 * @tc.desc  : Test IsSegmentFinished buffer_->GetSize() != 0
 */
HWTEST_F(DashSegmentDownloaderUnitTest, IsSegmentFinished_001, TestSize.Level1)
{
    segmentDownloader_->isAllSegmentFinished_ = true;
    segmentDownloader_->buffer_->head_ = 0;
    segmentDownloader_->buffer_->tail_ = 1024;
    uint32_t realReadLength = 0;
    DashReadRet readRet = DASH_READ_OK;
    bool ret = segmentDownloader_->IsSegmentFinished(realReadLength, readRet);
    EXPECT_TRUE(!ret);
}

/**
 * @tc.name  : Test IsSegmentFinished
 * @tc.number: IsSegmentFinished_002
 * @tc.desc  : Test IsSegmentFinished mediaSegment_ == nullptr
 */
HWTEST_F(DashSegmentDownloaderUnitTest, IsSegmentFinished_002, TestSize.Level1)
{
    segmentDownloader_->isAllSegmentFinished_ = true;
    segmentDownloader_->buffer_->head_ = 0;
    segmentDownloader_->buffer_->tail_ = 0;
    segmentDownloader_->mediaSegment_ = nullptr;
    uint32_t realReadLength = 0;
    DashReadRet readRet = DASH_READ_OK;
    segmentDownloader_->IsSegmentFinished(realReadLength, readRet);
    EXPECT_EQ(readRet, DASH_READ_END);
}

/**
 * @tc.name  : Test GetCurrentSegment
 * @tc.number: GetCurrentSegment_001
 * @tc.desc  : Test GetCurrentSegment it == segmentList_.end()
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetCurrentSegment_001, TestSize.Level1)
{
    segmentDownloader_->segmentList_.clear();
    std::shared_ptr<DashBufferSegment> item = std::make_shared<DashBufferSegment>();
    item->bufferPosHead_ = 1;
    item->bufferPosTail_ = 1024;
    segmentDownloader_->segmentList_.emplace_back(item);
    segmentDownloader_->buffer_->head_ = 0;
    EXPECT_EQ(segmentDownloader_->GetCurrentSegment(), nullptr);
}

/**
 * @tc.name  : Test UpdateInitSegmentState
 * @tc.number: UpdateInitSegmentState_001
 * @tc.desc  : Test UpdateInitSegmentState (*it)->streamId_ != currentStreamId
 */
HWTEST_F(DashSegmentDownloaderUnitTest, UpdateInitSegmentState_001, TestSize.Level1)
{
    std::shared_ptr<DashInitSegment> item = std::make_shared<DashInitSegment>();
    segmentDownloader_->initSegments_.emplace_back(item);
    int32_t currentStreamId = 1;
    segmentDownloader_->UpdateInitSegmentState(currentStreamId);
    EXPECT_EQ(item->readState_, INIT_SEGMENT_STATE_UNUSE);
}

/**
 * @tc.name  : Test ReadInitSegment
 * @tc.number: ReadInitSegment_001
 * @tc.desc  : Test ReadInitSegment initSegment->readIndex_ == contentLen && initSegment->isDownloadFinish_
 */
HWTEST_F(DashSegmentDownloaderUnitTest, ReadInitSegment_001, TestSize.Level1)
{
    std::shared_ptr<DashInitSegment> item = std::make_shared<DashInitSegment>();
    item->streamId_ = 1;
    item->readState_ = INIT_SEGMENT_STATE_UNUSE;
    item->isDownloadFinish_ = true;
    segmentDownloader_->initSegments_.emplace_back(item);

    uint8_t buff[100] = {0};
    uint32_t wantReadLength = 100;
    uint32_t realReadLength = 1;
    int32_t currentStreamId = 1;
    segmentDownloader_->ReadInitSegment(buff, wantReadLength, realReadLength, currentStreamId);
    EXPECT_EQ(item->readState_, INIT_SEGMENT_STATE_USED);
}

/**
 * @tc.name  : Test ReadInitSegment
 * @tc.number: ReadInitSegment_002
 * @tc.desc  : Test ReadInitSegment initSegment->readIndex_ == contentLen && initSegment->isDownloadFinish_
 *             when unReadSize > 0
 */
HWTEST_F(DashSegmentDownloaderUnitTest, ReadInitSegment_002, TestSize.Level1)
{
    std::shared_ptr<DashInitSegment> item = std::make_shared<DashInitSegment>();
    item->streamId_ = 1;
    item->readState_ = INIT_SEGMENT_STATE_UNUSE;
    item->isDownloadFinish_ = true;
    item->content_ = "test_content";
    segmentDownloader_->initSegments_.emplace_back(item);

    uint8_t buff[100] = {0};
    uint32_t wantReadLength = 100;
    uint32_t realReadLength = 1;
    int32_t currentStreamId = 1;
    segmentDownloader_->ReadInitSegment(buff, wantReadLength, realReadLength, currentStreamId);
    EXPECT_EQ(item->readState_, INIT_SEGMENT_STATE_USED);

    item->isDownloadFinish_ = false;
    item->readState_ = INIT_SEGMENT_STATE_UNUSE;
    segmentDownloader_->ReadInitSegment(buff, wantReadLength, realReadLength, currentStreamId);
    EXPECT_EQ(item->readState_, INIT_SEGMENT_STATE_UNUSE);

    item->readIndex_ = 12;
    segmentDownloader_->ReadInitSegment(buff, wantReadLength, realReadLength, currentStreamId);
    EXPECT_EQ(item->readState_, INIT_SEGMENT_STATE_UNUSE);
}

/**
 * @tc.name  : Test GetRingBufferInitSize
 * @tc.number: GetRingBufferInitSize_001
 * @tc.desc  : Test GetRingBufferInitSize ringBufferSizeItem == BUFFER_SIZE_MAP.end()
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetRingBufferInitSize_001, TestSize.Level1)
{
    MediaAVCodec::MediaType streamType = MediaAVCodec::MediaType::MEDIA_TYPE_TIMED_METADATA;
    size_t bufferSize = segmentDownloader_->GetRingBufferInitSize(streamType);
    EXPECT_EQ(bufferSize, DEFAULT_RING_BUFFER_SIZE);
}

/**
 * @tc.name  : Test GetRingBufferInitSize
 * @tc.number: GetRingBufferInitSize_002
 * @tc.desc  : Test GetRingBufferInitSize ringBufferSize < DEFAULT_RING_BUFFER_SIZE
 *             Test SetInitSegment initSegment == nullptr
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetRingBufferInitSize_002, TestSize.Level1)
{
    // Test SetInitSegment initSegment == nullptr
    std::shared_ptr<DashInitSegment> initSegment = nullptr;
    bool needUpdateState = true;
    segmentDownloader_->SetInitSegment(initSegment, needUpdateState);

    // Test GetRingBufferInitSize ringBufferSize < DEFAULT_RING_BUFFER_SIZE
    MediaAVCodec::MediaType streamType = MediaAVCodec::MediaType::MEDIA_TYPE_VID;
    segmentDownloader_->userDefinedBufferDuration_ = true;
    segmentDownloader_->expectDuration_ = 1;
    segmentDownloader_->currentBitrate_ = 1 * 1024 * 1024;
    size_t bufferSize = segmentDownloader_->GetRingBufferInitSize(streamType);
    EXPECT_EQ(bufferSize, DEFAULT_RING_BUFFER_SIZE);
}

/**
 * @tc.name  : Test GetContentLength
 * @tc.number: GetContentLength_001
 * @tc.desc  : Test GetContentLength (downloadRequest_ == nullptr || downloadRequest_->IsClosed()) == false
 */
HWTEST_F(DashSegmentDownloaderUnitTest, SetInitSegment_001, TestSize.Level1)
{
    segmentDownloader_->downloadRequest_ = std::make_shared<DownloadRequest>("test_request", nullptr, nullptr);
    segmentDownloader_->downloadRequest_->headerInfo_.isClosed = false;
    segmentDownloader_->downloadRequest_->headerInfo_.isChunked = true;
    segmentDownloader_->downloadRequest_->isHeaderUpdated_ = true;
    size_t fileContentLen = segmentDownloader_->GetContentLength();
    EXPECT_EQ(fileContentLen, 0);
}

/**
 * @tc.name  : Test IsSegmentFinish
 * @tc.number: IsSegmentFinish_001
 * @tc.desc  : Test IsSegmentFinish (mediaSegment_ != nullptr && mediaSegment_->isEos_) == true
 */
HWTEST_F(DashSegmentDownloaderUnitTest, IsSegmentFinish_001, TestSize.Level1)
{
    std::shared_ptr<DashBufferSegment> mediaSegment = std::make_shared<DashBufferSegment>();
    mediaSegment->isEos_ = true;
    segmentDownloader_->mediaSegment_ = mediaSegment;
    EXPECT_TRUE(segmentDownloader_->IsSegmentFinish());
}

/**
 * @tc.name  : Test CleanAllSegmentBuffer
 * @tc.number: CleanAllSegmentBuffer_001
 * @tc.desc  : Test CleanAllSegmentBuffer buffer_->GetHead() > it->bufferPosTail_
 */
HWTEST_F(DashSegmentDownloaderUnitTest, CleanAllSegmentBuffer_001, TestSize.Level1)
{
    bool isCleanAll = true;
    int64_t remainLastNumberSeq = 1;
    segmentDownloader_->buffer_->head_ = 1;
    std::shared_ptr<DashBufferSegment> segment = std::make_shared<DashBufferSegment>();
    segment->bufferPosTail_ = 0;
    segmentDownloader_->segmentList_.emplace_back(segment);
    segmentDownloader_->CleanAllSegmentBuffer(isCleanAll, remainLastNumberSeq);
    EXPECT_EQ(remainLastNumberSeq, 1);
}

/**
 * @tc.name  : Test CleanSegmentBuffer
 * @tc.number: CleanSegmentBuffer_001
 * @tc.desc  : Test CleanSegmentBuffer buffer_->GetHead() > it->bufferPosTail_ && it->bufferPosTail_ > 0
 */
HWTEST_F(DashSegmentDownloaderUnitTest, CleanSegmentBuffer_001, TestSize.Level1)
{
    bool isCleanAll = false;
    int64_t remainLastNumberSeq = 0;
    segmentDownloader_->buffer_->head_ = 10;
    std::shared_ptr<DashBufferSegment> segment = std::make_shared<DashBufferSegment>();
    segment->bufferPosTail_ = 1;
    segment->numberSeq_ = 1;
    segmentDownloader_->segmentList_.emplace_back(segment);
    segmentDownloader_->CleanSegmentBuffer(isCleanAll, remainLastNumberSeq);
    EXPECT_EQ(remainLastNumberSeq, -1);
}

/**
 * @tc.name  : Test CleanByTimeInternal
 * @tc.number: CleanByTimeInternal_001
 * @tc.desc  : Test CleanByTimeInternal buffer_->GetHead() > it->bufferPosTail_
 *             Test CleanByTimeInternal it->bufferPosHead_ >= it->bufferPosTail_
 */
HWTEST_F(DashSegmentDownloaderUnitTest, CleanByTimeInternal_001, TestSize.Level1)
{
    // Test CleanByTimeInternal buffer_->GetHead() > it->bufferPosTail_
    segmentDownloader_->buffer_->head_ = 1;
    auto segment1 = std::make_shared<DashBufferSegment>();
    segment1->numberSeq_ = 1;
    segmentDownloader_->segmentList_.emplace_back(segment1);

    // Test CleanByTimeInternal it->bufferPosHead_ >= it->bufferPosTail_
    std::shared_ptr<DashBufferSegment> segment2 = std::make_shared<DashBufferSegment>();
    segment2->bufferPosHead_ = 1;
    segment2->numberSeq_ = 1;
    segmentDownloader_->segmentList_.emplace_back(segment2);

    int64_t remainLastNumberSeq = 0;
    size_t clearTail = 0;
    bool isEnd = false;
    segmentDownloader_->CleanByTimeInternal(remainLastNumberSeq, clearTail, isEnd);
    EXPECT_EQ(remainLastNumberSeq, 0);
}

/**
 * @tc.name  : Test CleanByTimeInternal
 * @tc.number: CleanByTimeInternal_002
 * @tc.desc  : Test CleanByTimeInternal it->contentLength_ == 0
 *             Test CleanByTimeInternal it->duration_ == 0
 */
HWTEST_F(DashSegmentDownloaderUnitTest, CleanByTimeInternal_002, TestSize.Level1)
{
    int64_t remainLastNumberSeq = 0;
    size_t clearTail = 0;
    bool isEnd = false;

    // Test CleanByTimeInternal it->contentLength_ == 0
    segmentDownloader_->buffer_->head_ = 0;
    std::shared_ptr<DashBufferSegment> segment1 = std::make_shared<DashBufferSegment>();
    segment1->bufferPosTail_ = 1;
    segment1->numberSeq_ = 1;
    segment1->duration_ = 1;
    segmentDownloader_->segmentList_.emplace_back(segment1);
    segmentDownloader_->CleanByTimeInternal(remainLastNumberSeq, clearTail, isEnd);
    EXPECT_EQ(clearTail, segment1->bufferPosTail_);

    // Test CleanByTimeInternal it->duration_ == 0
    std::shared_ptr<DashBufferSegment> segment2 = std::make_shared<DashBufferSegment>();
    segment2->bufferPosTail_ = 2;
    segment2->numberSeq_ = 1;
    segment2->contentLength_ = 1;
    segmentDownloader_->segmentList_.clear();
    segmentDownloader_->segmentList_.emplace_back(segment2);
    segmentDownloader_->CleanByTimeInternal(remainLastNumberSeq, clearTail, isEnd);
    EXPECT_EQ(clearTail, segment2->bufferPosTail_);
}

/**
 * @tc.name  : Test CleanByTimeInternal
 * @tc.number: CleanByTimeInternal_003
 * @tc.desc  : Test remainDuration < segmentKeepDuration + segmentKeepDelta &&
               remainDuration + segmentKeepDelta >= segmentKeepDuration
 */
HWTEST_F(DashSegmentDownloaderUnitTest, CleanByTimeInternal_003, TestSize.Level1)
{
    int64_t remainLastNumberSeq = 0;
    size_t clearTail = 0;
    bool isEnd = false;
    segmentDownloader_->buffer_->head_ = 0;
    std::shared_ptr<DashBufferSegment> segment = std::make_shared<DashBufferSegment>();
    segment->bufferPosTail_ = 1000;
    segment->numberSeq_ = 1;
    segment->contentLength_ = 1;
    segment->duration_ = 1;
    segmentDownloader_->segmentList_.emplace_back(segment);
    segmentDownloader_->CleanByTimeInternal(remainLastNumberSeq, clearTail, isEnd);
    EXPECT_EQ(clearTail, segment->bufferPosTail_);
}

/**
 * @tc.name  : Test CleanByTimeInternal
 * @tc.number: CleanByTimeInternal_004
 * @tc.desc  : Test CleanByTimeInternal remainDuration < segmentKeepDuration
 */
HWTEST_F(DashSegmentDownloaderUnitTest, CleanByTimeInternal_004, TestSize.Level1)
{
    int64_t remainLastNumberSeq = 0;
    size_t clearTail = 0;
    bool isEnd = false;
    segmentDownloader_->buffer_->head_ = 0;
    std::shared_ptr<DashBufferSegment> segment = std::make_shared<DashBufferSegment>();
    segment->bufferPosTail_ = 800;
    segment->numberSeq_ = 1;
    segment->contentLength_ = 1;
    segment->duration_ = 1;
    segmentDownloader_->segmentList_.emplace_back(segment);
    segmentDownloader_->CleanByTimeInternal(remainLastNumberSeq, clearTail, isEnd);
    EXPECT_EQ(clearTail, segment->bufferPosTail_);
}

/**
 * @tc.name  : Test CleanByTimeInternal
 * @tc.number: CleanByTimeInternal_005
 * @tc.desc  : Test CleanByTimeInternal clearTail > 0
 */
HWTEST_F(DashSegmentDownloaderUnitTest, CleanByTimeInternal_005, TestSize.Level1)
{
    int64_t remainLastNumberSeq = 0;
    size_t clearTail = 1;
    bool isEnd = false;
    segmentDownloader_->buffer_->head_ = 0;
    std::shared_ptr<DashBufferSegment> segment = std::make_shared<DashBufferSegment>();
    segment->bufferPosTail_ = 1100;
    segment->numberSeq_ = 1;
    segment->contentLength_ = 1;
    segment->duration_ = 1000000; // 1ms in ns (was 1 ms, now 1000000 ns after unit migration)
    segmentDownloader_->segmentList_.emplace_back(segment);
    segmentDownloader_->CleanByTimeInternal(remainLastNumberSeq, clearTail, isEnd);
    EXPECT_EQ(clearTail, 1001);
}

/**
 * @tc.name  : Test SaveData
 * @tc.number: SaveData_001
 * @tc.desc  : Test SaveData freeSize == 0
 *             Test SaveData freeSize != 0
 */
HWTEST_F(DashSegmentDownloaderUnitTest, SaveData_001, TestSize.Level1)
{
    // Test SaveData freeSize == 0
    segmentDownloader_->buffer_->tail_ = AUD_RING_BUFFER_SIZE;
    segmentDownloader_->buffer_->head_ = 0;
    uint8_t data[400 * 1024] = {0};
    uint32_t len = AUD_RING_BUFFER_SIZE;
    bool notBlock = true;
    uint32_t dataSize = segmentDownloader_->SaveData(data, len, notBlock);
    EXPECT_EQ(dataSize, 0);

    // Test SaveData freeSize != 0
    segmentDownloader_->buffer_->tail_ = 0;
    dataSize = segmentDownloader_->SaveData(data, len, notBlock);
    EXPECT_EQ(dataSize, AUD_RING_BUFFER_SIZE);
}

/**
 * @tc.name  : Test SaveData
 * @tc.number: SaveData_002
 * @tc.desc  : Test SaveData (notBlock && len < freeSize) == true
 *             Test SaveData (notBlock && len < freeSize) == false
 */
HWTEST_F(DashSegmentDownloaderUnitTest, SaveData_002, TestSize.Level1)
{
    // Test SaveData (notBlock && len < freeSize) == true
    segmentDownloader_->buffer_->tail_ = 0;
    segmentDownloader_->buffer_->head_ = 0;
    uint8_t data[2 * 1024 * 1024] = {0};
    uint32_t len = 0;
    bool notBlock = true;
    segmentDownloader_->SaveData(data, len, notBlock);
    EXPECT_TRUE(segmentDownloader_->canWrite_);

    // Test SaveData (notBlock && len < freeSize) == false
    notBlock = false;
    segmentDownloader_->canWrite_ = false;
    segmentDownloader_->SaveData(data, len, notBlock);
    EXPECT_TRUE(!segmentDownloader_->canWrite_);

    len = AUD_RING_BUFFER_SIZE;
    segmentDownloader_->SaveData(data, len, notBlock);
    EXPECT_TRUE(!segmentDownloader_->canWrite_);

    notBlock = true;
    segmentDownloader_->SaveData(data, len, notBlock);
    EXPECT_TRUE(!segmentDownloader_->canWrite_);
}

/**
 * @tc.name  : Test UpdateBufferSegment
 * @tc.number: UpdateBufferSegment_001
 * @tc.desc  : Test UpdateBufferSegment mediaSegment->contentLength_ == 0
 */
HWTEST_F(DashSegmentDownloaderUnitTest, UpdateBufferSegment_001, TestSize.Level1)
{
    std::shared_ptr<DashBufferSegment> mediaSegment = std::make_shared<DashBufferSegment>();
    mediaSegment->bufferPosTail_ = 1024;
    uint32_t len = 0;
    segmentDownloader_->UpdateBufferSegment(mediaSegment, len);
    EXPECT_EQ(mediaSegment->contentLength_, 1024);
}

/**
 * @tc.name  : Test OnWriteRingBuffer
 * @tc.number: OnWriteRingBuffer_001
 * @tc.desc  : Test OnWriteRingBuffer now > lastCheckTime_ && now - lastCheckTime_ > RECORD_TIME_INTERVAL
 *             Test OnWriteRingBuffer curDownloadBits < RECORD_DOWNLOAD_MIN_BIT
 */
HWTEST_F(DashSegmentDownloaderUnitTest, OnWriteRingBuffer_001, TestSize.Level1)
{
    segmentDownloader_->steadyClock_.Reset();
    std::this_thread::sleep_for(std::chrono::milliseconds(RECORD_TIME_INTERVAL + 100));
    uint32_t len = 1;
    segmentDownloader_->OnWriteRingBuffer(len);
    EXPECT_EQ(segmentDownloader_->lastBits_, BYTE_TO_BIT);
}

/**
 * @tc.name  : Test OnWriteRingBuffer
 * @tc.number: OnWriteRingBuffer_002
 * @tc.desc  : Test OnWriteRingBuffer curDownloadBits >= RECORD_DOWNLOAD_MIN_BIT
 *             Test OnWriteRingBuffer recordData_ == nullptr
 */
HWTEST_F(DashSegmentDownloaderUnitTest, OnWriteRingBuffer_002, TestSize.Level1)
{
    segmentDownloader_->steadyClock_.Reset();
    std::this_thread::sleep_for(std::chrono::milliseconds(RECORD_TIME_INTERVAL + 100));
    segmentDownloader_->buffer_.reset();
    uint32_t len = 1000;
    segmentDownloader_->OnWriteRingBuffer(len);
    EXPECT_EQ(segmentDownloader_->downloadBits_, len * BYTE_TO_BIT);
}

/**
 * @tc.name  : Test OnWriteRingBuffer
 * @tc.number: OnWriteRingBuffer_003
 * @tc.desc  : Test OnWriteRingBuffer recordData_ != nullptr
 */
HWTEST_F(DashSegmentDownloaderUnitTest, OnWriteRingBuffer_003, TestSize.Level1)
{
    segmentDownloader_->steadyClock_.Reset();
    std::this_thread::sleep_for(std::chrono::milliseconds(RECORD_TIME_INTERVAL + 100));
    segmentDownloader_->realTimeBitRate_ = 8;
    segmentDownloader_->recordData_ = std::make_shared<DashSegmentDownloader::RecordData>();
    segmentDownloader_->buffer_->tail_ = 1;
    uint32_t len = 1000;
    segmentDownloader_->OnWriteRingBuffer(len);
    EXPECT_EQ(segmentDownloader_->recordData_->bufferDuring, 1);
}

/**
 * @tc.name  : Test GetIp
 * @tc.number: GetIp_001
 * @tc.desc  : Test GetIp downloader_ = nullptr
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetIp_001, TestSize.Level1)
{
    segmentDownloader_->downloader_.reset();
    std::string ip = "";
    segmentDownloader_->GetIp(ip);
    EXPECT_EQ(ip, "");
}

/**
 * @tc.name  : Test GetDownloadFinishState
 * @tc.number: GetDownloadFinishState_001
 * @tc.desc  : Test GetDownloadFinishState finishState == false
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetDownloadFinishState_001, TestSize.Level1)
{
    segmentDownloader_->initSegments_.clear();
    bool retResult = segmentDownloader_->GetDownloadFinishState();
    EXPECT_TRUE(retResult);
}

/**
 * @tc.name  : Test GetDownloadRecordData
 * @tc.number: GetDownloadRecordData_001
 * @tc.desc  : Test GetDownloadRecordData recordData_ == nullptr
 *             Test GetDownloadRecordData recordData_ != nullptr
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetDownloadRecordData_001, TestSize.Level1)
{
    // Test GetDownloadRecordData recordData_ == nullptr
    segmentDownloader_->recordData_ = nullptr;
    std::pair<int64_t, int64_t> pair = segmentDownloader_->GetDownloadRecordData();
    EXPECT_EQ(pair.first, 0);

    // Test GetDownloadRecordData recordData_ != nullptr
    auto recordData = std::make_shared<DashSegmentDownloader::RecordData>();
    recordData->downloadRate = 8;
    segmentDownloader_->recordData_ = recordData;
    pair = segmentDownloader_->GetDownloadRecordData();
    EXPECT_EQ(pair.first, 8);
}

/**
 * @tc.name  : Test GetBufferSize
 * @tc.number: GetBufferSize_001
 * @tc.desc  : Test GetBufferSize buffer_ == nullptr
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetBufferSize_001, TestSize.Level1)
{
    segmentDownloader_->buffer_.reset();
    uint64_t size = segmentDownloader_->GetBufferSize();
    EXPECT_EQ(size, 0);
}

/**
 * @tc.name  : Test PutRequestIntoDownloader
 * @tc.number: PutRequestIntoDownloader_001
 * @tc.desc  : Test PutRequestIntoDownloader downloader_ == nullptr
 */
HWTEST_F(DashSegmentDownloaderUnitTest, PutRequestIntoDownloader_001, TestSize.Level1)
{
    uint64_t duration = 10;
    int64_t startPos = 0;
    int64_t endPos = 0;
    std::string url = "";
    segmentDownloader_->downloader_.reset();
    segmentDownloader_->PutRequestIntoDownloader(duration, startPos, endPos, url);
    EXPECT_TRUE(!segmentDownloader_->isCleaningBuffer_);
}

/**
 * @tc.name  : Test UpdateDownloadFinished
 * @tc.number: UpdateDownloadFinished_001
 * @tc.desc  : Test UpdateDownloadFinished totalDownloadDuringTime_ > 0
 *             Test UpdateDownloadFinished mediaSegment_ == nullptr
 */
HWTEST_F(DashSegmentDownloaderUnitTest, UpdateDownloadFinished_001, TestSize.Level1)
{
    // Test totalDownloadDuringTime_ > 0
    segmentDownloader_->totalDownloadDuringTime_ = 1;
    segmentDownloader_->downloadBits_ = 1;

    // Test mediaSegment_ == nullptr
    segmentDownloader_->mediaSegment_.reset();

    segmentDownloader_->UpdateDownloadFinished("", "");
    EXPECT_EQ(segmentDownloader_->downloadSpeed_, SPEED_MULTI_FACT);
}

/**
 * @tc.name  : Test UpdateDownloadFinished
 * @tc.number: UpdateDownloadFinished_002
 * @tc.desc  : Test UpdateDownloadFinished mediaSegment_->contentLength_ == 0 && downloadRequest_ != nullptr
 */
HWTEST_F(DashSegmentDownloaderUnitTest, UpdateDownloadFinished_002, TestSize.Level1)
{
    segmentDownloader_->mediaSegment_ = std::make_shared<DashBufferSegment>();
    segmentDownloader_->downloadRequest_ = std::make_shared<DownloadRequest>("test_request", nullptr, nullptr);
    segmentDownloader_->downloadRequest_->headerInfo_.isChunked = true;
    segmentDownloader_->downloadRequest_->headerInfo_.fileContentLen = 1;
    segmentDownloader_->downloadRequest_->isHeaderUpdated_ = true;

    segmentDownloader_->UpdateDownloadFinished("", "");
    EXPECT_EQ(segmentDownloader_->mediaSegment_->contentLength_, 1);
}

// 0627
/**
 * @tc.name  : Test GetSegmentRemainDuration
 * @tc.number: GetSegmentRemainDuration_001
 * @tc.desc  : Test GetSegmentRemainDuration
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetSegmentRemainDuration_001, TestSize.Level1)
{
    // Test SetAppUid downloader_ != nullptr
    int32_t appUid = 1;
    segmentDownloader_->SetAppUid(appUid);

    // Test SetAppUid downloader_ == nullptr
    segmentDownloader_->downloader_.reset();
    segmentDownloader_->SetAppUid(appUid);

    // Test SetInterruptState isInterruptNeeded == false
    segmentDownloader_->SetInterruptState(false);

    // Test GetSegmentRemainDuration buffer_->GetHead() > currentSegment->bufferPosHead_
    segmentDownloader_->buffer_->head_ = 1;
    std::shared_ptr<DashBufferSegment> currentSegment = std::make_shared<DashBufferSegment>();
    currentSegment->bufferPosTail_ = 2;
    currentSegment->duration_ = 2;
    currentSegment->bufferPosHead_ = 0;
    uint64_t duration = segmentDownloader_->GetSegmentRemainDuration(currentSegment);
    EXPECT_EQ(duration, 1);
}

/**
 * @tc.name  : Test SetCurrentBitRate
 * @tc.number: SetCurrentBitRate_001
 * @tc.desc  : Test SetCurrentBitRate with positive and negative values
 */
HWTEST_F(DashSegmentDownloaderUnitTest, SetCurrentBitRate_001, TestSize.Level1)
{
    segmentDownloader_->SetCurrentBitRate(500);
    EXPECT_EQ(segmentDownloader_->realTimeBitRate_.load(), 500);
    segmentDownloader_->SetCurrentBitRate(-1);
    EXPECT_EQ(segmentDownloader_->realTimeBitRate_.load(), -1);
    segmentDownloader_->SetCurrentBitRate(0);
    EXPECT_EQ(segmentDownloader_->realTimeBitRate_.load(), -1);
}

/**
 * @tc.name  : Test GetSegmentCacheState
 * @tc.number: GetSegmentCacheState_001
 * @tc.desc  : Empty segmentList_ means the segment is not cached.
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetSegmentCacheState_001, TestSize.Level1)
{
    segmentDownloader_->segmentList_.clear();
    EXPECT_EQ(segmentDownloader_->GetSegmentCacheState(1, 5), DASH_SEGMENT_NOT_CACHED);
}

/**
 * @tc.name  : Test GetSegmentCacheState
 * @tc.number: GetSegmentCacheState_002
 * @tc.desc  : Segment is EOS and buffer holds data -> CACHED.
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetSegmentCacheState_002, TestSize.Level1)
{
    auto segment = std::make_shared<DashBufferSegment>();
    segment->streamId_ = 1;
    segment->numberSeq_ = 5;
    segment->isEos_ = true;
    segment->bufferPosHead_ = 0;
    segment->bufferPosTail_ = 100;
    segment->isDownloading_ = false;
    segmentDownloader_->segmentList_.clear();
    segmentDownloader_->segmentList_.emplace_back(segment);

    EXPECT_EQ(segmentDownloader_->GetSegmentCacheState(1, 5), DASH_SEGMENT_CACHED);
}

/**
 * @tc.name  : Test GetSegmentCacheState
 * @tc.number: GetSegmentCacheState_003
 * @tc.desc  : Segment has an outstanding request -> DOWNLOADING.
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetSegmentCacheState_003, TestSize.Level1)
{
    auto segment = std::make_shared<DashBufferSegment>();
    segment->streamId_ = 2;
    segment->numberSeq_ = 7;
    segment->isEos_ = false;
    segment->isDownloading_ = true;
    segmentDownloader_->segmentList_.clear();
    segmentDownloader_->segmentList_.emplace_back(segment);

    EXPECT_EQ(segmentDownloader_->GetSegmentCacheState(2, 7), DASH_SEGMENT_DOWNLOADING);
}

/**
 * @name  : Test GetSegmentCacheState
 * @tc.number: GetSegmentCacheState_004
 * @tc.desc  : Stale entry (not EOS, not downloading) is treated as NOT_CACHED so it can be re-opened.
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetSegmentCacheState_004, TestSize.Level1)
{
    auto segment = std::make_shared<DashBufferSegment>();
    segment->streamId_ = 3;
    segment->numberSeq_ = 9;
    segment->isEos_ = false;
    segment->isDownloading_ = false;
    segmentDownloader_->segmentList_.clear();
    segmentDownloader_->segmentList_.emplace_back(segment);

    EXPECT_EQ(segmentDownloader_->GetSegmentCacheState(3, 9), DASH_SEGMENT_NOT_CACHED);
}

/**
 * @name  : Test GetSegmentCacheState
 * @tc.number: GetSegmentCacheState_005
 * @tc.desc  : EOS but empty buffer (tail == head) is NOT_CACHED.
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetSegmentCacheState_005, TestSize.Level1)
{
    auto segment = std::make_shared<DashBufferSegment>();
    segment->streamId_ = 1;
    segment->numberSeq_ = 6;
    segment->isEos_ = true;
    segment->bufferPosHead_ = 50;
    segment->bufferPosTail_ = 50;
    segment->isDownloading_ = false;
    segmentDownloader_->segmentList_.clear();
    segmentDownloader_->segmentList_.emplace_back(segment);

    EXPECT_EQ(segmentDownloader_->GetSegmentCacheState(1, 6), DASH_SEGMENT_NOT_CACHED);
}

/**
 * @name  : Test GetSegmentCacheState
 * @tc.number: GetSegmentCacheState_006
 * @tc.desc  : Lookup is keyed by streamId + numberSeq; mismatched keys must not match.
 */
HWTEST_F(DashSegmentDownloaderUnitTest, GetSegmentCacheState_006, TestSize.Level1)
{
    auto segment = std::make_shared<DashBufferSegment>();
    segment->streamId_ = 1;
    segment->numberSeq_ = 5;
    segment->isEos_ = true;
    segment->bufferPosHead_ = 0;
    segment->bufferPosTail_ = 100;
    segmentDownloader_->segmentList_.clear();
    segmentDownloader_->segmentList_.emplace_back(segment);

    EXPECT_EQ(segmentDownloader_->GetSegmentCacheState(2, 5), DASH_SEGMENT_NOT_CACHED);
    EXPECT_EQ(segmentDownloader_->GetSegmentCacheState(1, 6), DASH_SEGMENT_NOT_CACHED);
}

/**
 * @name  : Test DashBufferSegment default state
 * @tc.number: DashBufferSegmentConstructorAndCopy_001
 * @tc.desc  : A freshly built DashBufferSegment is not downloading and not cached.
 */
HWTEST_F(DashSegmentDownloaderUnitTest, DashBufferSegmentConstructorAndCopy_001, TestSize.Level1)
{
    DashBufferSegment segment;
    EXPECT_FALSE(segment.isDownloading_);
    EXPECT_FALSE(segment.isEos_);
    DashBufferSegment copied(segment);
    EXPECT_FALSE(copied.isDownloading_);
}

} // namespace HttpPlugin
} // namespace Plugins
} // namespace Media
} // namespace OHOS