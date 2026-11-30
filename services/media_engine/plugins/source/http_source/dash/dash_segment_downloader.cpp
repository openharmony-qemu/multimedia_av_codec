/*
 * Copyright (c) 2024-2024 Huawei Device Co., Ltd.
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
#define HST_LOG_TAG "DashSegmentDownloader"

#include "dash_segment_downloader.h"
#include <map>
#include <cstdint>
#include <cmath>
#include <limits>
#include <algorithm>
#include "network/network_typs.h"
#include "dash_mpd_util.h"
#include "common/log.h"
#include "utils/time_utils.h"
#include "safe_arithmetic.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {

constexpr uint32_t VID_RING_BUFFER_SIZE = 4 * 1024 * 1024;
constexpr uint32_t AUD_RING_BUFFER_SIZE = 400 * 1024;
constexpr uint32_t SUBTITLE_RING_BUFFER_SIZE = 200 * 1024;
constexpr uint32_t DEFAULT_RING_BUFFER_SIZE = 1 * 1024 * 1024;
constexpr int DEFAULT_WAIT_TIME = 2;
constexpr int32_t HTTP_TIME_OUT_MS = 10 * 1000;
constexpr uint32_t SPEED_MULTI_FACT = 1000;
constexpr uint32_t BYTE_TO_BIT = 8;
constexpr int PLAY_WATER_LINE = 5 * 1024;
constexpr uint64_t BYTES_TO_BIT = 8;
constexpr int32_t DEFAULT_VIDEO_WATER_LINE = 128 * 1024;
constexpr int32_t DEFAULT_AUDIO_WATER_LINE = 24 * 1024;
constexpr float DEFAULT_MIN_CACHE_TIME = 0.3;
constexpr float DEFAULT_MAX_CACHE_TIME = 10.0;
constexpr uint64_t DURATION_CHANGE_AMOUNT_MS = 500;
constexpr uint32_t BUFFERING_SLEEP_TIME_MS = 10;
constexpr uint32_t BUFFERING_TIME_OUT_MS = 1000;
constexpr uint32_t UPDATE_CACHE_STEP = 10;
constexpr double ZERO_THRESHOLD = 1e-9;
constexpr size_t MAX_BUFFERING_TIME_OUT = 30 * 1000;
constexpr size_t DOWNLOADER_RESUME_THRESHOLD = 2 * 1024 * 1024;
constexpr int WRITTING_DATA_LOG_FREQUENCY = 20;
constexpr uint32_t HEADER_MAX_SIZE = 100 * 1024 * 1024;
constexpr uint32_t BODY_MAX_SIZE = 100 * 1024 * 1024;
constexpr uint64_t SEGMENT_KEEP_DELTA = 100ULL * MS_2_NS; // ns
constexpr uint64_t SEGMENT_KEEP_DURATION = 1000ULL * MS_2_NS; // ns
constexpr uint64_t MIN_RETENTION_DURATION_NS = 5ULL * S_2_NS;

static const std::map<MediaAVCodec::MediaType, uint32_t> BUFFER_SIZE_MAP = {
    {MediaAVCodec::MediaType::MEDIA_TYPE_VID, VID_RING_BUFFER_SIZE},
    {MediaAVCodec::MediaType::MEDIA_TYPE_AUD, AUD_RING_BUFFER_SIZE},
    {MediaAVCodec::MediaType::MEDIA_TYPE_SUBTITLE, SUBTITLE_RING_BUFFER_SIZE}};

DashSegmentDownloader::DashSegmentDownloader(const std::shared_ptr<Callback>& callback, int streamId,
    MediaAVCodec::MediaType streamType, uint64_t expectDuration,
    std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader)
{
    callback_ = callback;
    streamId_ = streamId;
    streamType_ = streamType;
    expectDuration_ = expectDuration;
    if (expectDuration_ > 0) {
        userDefinedBufferDuration_ = true;
    }
    size_t ringBufferSize = GetRingBufferInitSize(streamType_);
    MEDIA_LOG_I("DashSegmentDownloader streamId:" PUBLIC_LOG_D32 ", ringBufferSize:"
        PUBLIC_LOG_ZU, streamId, ringBufferSize);
    ringBufferCapcity_ = ringBufferSize;
    waterLineAbove_.store(PLAY_WATER_LINE);
    buffer_ = std::make_shared<RingBuffer>(ringBufferSize);
    buffer_->Init();

    sourceLoader_ = sourceLoader;
    auto downloader = std::make_shared<Downloader>("dashSegment", sourceLoader_);
    downloader->Init();
    SetDownloader(downloader);
    SetDownloadRequest(nullptr);
    mediaSegment_ = nullptr;
    loopInterruptClock_.Reset();
    recordData_ = std::make_shared<RecordData>();
}

DashSegmentDownloader::~DashSegmentDownloader()
{
    std::lock_guard<std::mutex> lock(closeMutex_);
    if (buffer_ != nullptr) {
        buffer_->SetActive(false, true);
    }
    auto downloader = GetDownloader();
    if (downloader) {
        downloader->Stop(false);
    }
    segmentList_.clear();
}

void DashSegmentDownloader::Init()
{
    auto weakDownloader = weak_from_this();
    dataSave_ = [weakDownloader] (uint8_t*&& data, uint32_t&& len, bool&& notBlock) -> uint32_t {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_V_MSG(shareDownloader != nullptr, 0u, "downloadDoneCb, dash seg downloader already destructed.");
        return shareDownloader->SaveData(std::forward<decltype(data)>(data), std::forward<decltype(len)>(len),
            std::forward<decltype(notBlock)>(notBlock));
    };
    auto downloader = GetDownloader();
    if (downloader != nullptr && downloadCallback_ != nullptr) {
        downloader->SetDownloadCallback(downloadCallback_);
    }
    FALSE_RETURN_MSG(reportInfo_ != nullptr, "reportInfo_ is nullptr");
    FALSE_RETURN_MSG(downloader_ != nullptr, "downloader_ is nullptr");
    reportInfo_->ca_ = downloader_->GetCertIssuerNames();
}

void DashSegmentDownloader::SetDownloadCallback(const std::shared_ptr<DownloadMetricsInfo> &callback)
{
    downloadCallback_ = callback;
}

// Snapshot request params under initSegmentMutex_; called with segmentMutex_ held.
// Returns true when the init-segment request params were taken, false when the caller
// should fall back to the media segment's own params.
bool DashSegmentDownloader::PrepareRequestStartPos(int64_t &startPos, int64_t &endPos,
    uint64_t &requestDuration, std::string &url)
{
    std::lock_guard<std::mutex> initLock(initSegmentMutex_);
    std::shared_ptr<DashInitSegment> initSegment = GetDashInitSegment(streamId_.load());
    if (initSegment == nullptr || initSegment->writeState_ != INIT_SEGMENT_STATE_UNUSE) {
        return false;
    }
    MEDIA_LOG_I("Open streamId:" PUBLIC_LOG_D32 ", writeState:"
        PUBLIC_LOG_D32, streamId_.load(), initSegment->writeState_);
    initSegment->writeState_ = INIT_SEGMENT_STATE_USING;
    if (!initSegment->isDownloadFinish_) {
        requestDuration = 0;
        startPos = initSegment->rangeBegin_;
        endPos = initSegment->rangeEnd_;
        url = initSegment->url_;
    } else {
        initSegment->writeState_ = INIT_SEGMENT_STATE_USED;
    }
    return true;
}

bool DashSegmentDownloader::Open(const std::shared_ptr<DashSegment>& dashSegment)
{
    std::lock_guard<std::mutex> lock(segmentMutex_);
    steadyClock_.Reset();
    lastCheckTime_.store(0);
    downloadDuringTime_.store(0);
    totalDownloadDuringTime_.store(0);
    downloadBits_.store(0);
    totalBits_.store(0);
    lastBits_.store(0);
    mediaSegment_ = std::make_shared<DashBufferSegment>(dashSegment);
    if (mediaSegment_->byteRange_.length() > 0) {
        DashParseRange(mediaSegment_->byteRange_, mediaSegment_->startRangeValue_, mediaSegment_->endRangeValue_);
    }

    int64_t diff = mediaSegment_->endRangeValue_ - mediaSegment_->startRangeValue_;
    if (mediaSegment_->startRangeValue_ >= 0 && diff > 0 &&
        static_cast<uint64_t>(diff) < std::numeric_limits<size_t>::max()) {
        mediaSegment_->contentLength_ = static_cast<size_t>(diff + 1);
    }
    segmentList_.push_back(mediaSegment_);
    MEDIA_LOG_I("Open enter streamId:" PUBLIC_LOG_D32 " ,seqNum:" PUBLIC_LOG_D64 ", range=" PUBLIC_LOG_D64 "-"
        PUBLIC_LOG_D64, mediaSegment_->streamId_, mediaSegment_->numberSeq_,
        mediaSegment_->startRangeValue_, mediaSegment_->endRangeValue_);

    // Snapshot request params under lock; issue the network request (PutRequestIntoDownloader)
    // outside segmentMutex_/initSegmentMutex_ to narrow the critical section.
    uint64_t requestDuration = 0;
    int64_t startPos = -1;
    int64_t endPos = -1;
    std::string url;
    if (!PrepareRequestStartPos(startPos, endPos, requestDuration, url)) {
        FALSE_RETURN_V(mediaSegment_ != nullptr, false);
        requestDuration = mediaSegment_->duration_;
        startPos = mediaSegment_->startRangeValue_;
        endPos = mediaSegment_->endRangeValue_;
        url = mediaSegment_->url_;
    }
    PutRequestIntoDownloader(requestDuration, startPos, endPos, url);

    return true;
}

void DashSegmentDownloader::CloseInternal(bool isAsync, bool isClean)
{
    MEDIA_LOG_I("Close enter");
    buffer_->SetActive(false, isClean);
    auto downloader = GetDownloader();
    if (downloader) {
        downloader->Stop(isAsync);
    }
    auto request = GetDownloadRequest();
    if (CheckDownloadRequest(request)) {
        request->Close();
    }
    if (mediaSegment_ != nullptr) {
        // The request is stopped, no done-callback will arrive for it anymore.
        mediaSegment_->isDownloading_ = false;
    }
}

void DashSegmentDownloader::Close(bool isAsync, bool isClean)
{
    std::lock_guard<std::mutex> lock(closeMutex_);
    CloseInternal(isAsync, isClean);
}

void DashSegmentDownloader::Pause()
{
    MEDIA_LOG_I("Pause enter");
    buffer_->SetActive(false);
    auto downloader = GetDownloader();
    if (downloader) {
        downloader->Pause();
    }
}

void DashSegmentDownloader::Resume()
{
    MEDIA_LOG_I("Resume enter");
    buffer_->SetActive(true);
    auto downloader = GetDownloader();
    if (downloader) {
        downloader->Resume();
    }
}

DashReadRet DashSegmentDownloader::Read(uint8_t *buff, ReadDataInfo &readDataInfo,
                                        const std::atomic<bool> &isInterruptNeeded)
{
    FALSE_RETURN_V_MSG(buffer_ != nullptr, DASH_READ_FAILED, "buffer is null");
    FALSE_RETURN_V_MSG(!isInterruptNeeded.load(), DASH_READ_INTERRUPT, "isInterruptNeeded");
    int32_t streamId = readDataInfo.streamId_;
    uint32_t wantReadLength = readDataInfo.wantReadLength_;
    uint32_t &realReadLength = readDataInfo.realReadLength_;
    int32_t &realStreamId = readDataInfo.nextStreamId_;
    FALSE_RETURN_V_MSG(readDataInfo.wantReadLength_ > 0, DASH_READ_FAILED, "wantReadLength_ <= 0");

    DashReadRet readRet = DASH_READ_OK;
    if (CheckReadInterrupt(realReadLength, wantReadLength, readRet, isInterruptNeeded)) {
        return readRet;
    }

    std::shared_ptr<DashBufferSegment> currentSegment = GetCurrentSegment();
    int32_t currentStreamId = streamId;
    if (currentSegment != nullptr) {
        currentStreamId = currentSegment->streamId_;
    }
    realStreamId = currentStreamId;
    if (realStreamId != streamId) {
        MEDIA_LOG_I("Read: changed stream streamId:" PUBLIC_LOG_D32 ", realStreamId:"
            PUBLIC_LOG_D32, streamId, realStreamId);
        UpdateInitSegmentState(currentStreamId);
        return readRet;
    }

    if (ReadInitSegment(buff, wantReadLength, realReadLength, currentStreamId)) {
        return DASH_READ_OK;
    }
    bool canWriteTmp = canWrite_.load();
    uint32_t maxReadLength = GetMaxReadLength(wantReadLength, currentSegment, currentStreamId);
    realReadLength = buffer_->ReadBuffer(buff, maxReadLength, DEFAULT_WAIT_TIME);
    size_t bufferSize = buffer_->GetSize();
    auto downloader = GetDownloader();
    if (downloader && sourceLoader_ != nullptr && !canWriteTmp && realReadLength > 0
        && bufferSize < DOWNLOADER_RESUME_THRESHOLD) {
        downloader->Resume();
        MEDIA_LOG_D("Dash downloader resume.");
    }
    if (realReadLength == 0) {
        MEDIA_LOG_W("After read: streamId:" PUBLIC_LOG_D32 " ,bufferHead:" PUBLIC_LOG_ZU ", bufferTail:" PUBLIC_LOG_ZU
            ", realReadLength:" PUBLIC_LOG_U32, currentStreamId, buffer_->GetHead(), buffer_->GetTail(),
            realReadLength);
        return DASH_READ_AGAIN;
    }

    MEDIA_LOG_D("After read: streamId:" PUBLIC_LOG_D32 " ,bufferHead:" PUBLIC_LOG_ZU ", bufferTail:" PUBLIC_LOG_ZU
            ", realReadLength:" PUBLIC_LOG_U32, currentStreamId, buffer_->GetHead(), buffer_->GetTail(),
            realReadLength);
    ClearReadSegmentList();
    return readRet;
}

uint32_t DashSegmentDownloader::GetMaxReadLength(uint32_t wantReadLength,
                                                 const std::shared_ptr<DashBufferSegment> &currentSegment,
                                                 int32_t currentStreamId) const
{
    uint32_t maxReadLength = wantReadLength;
    if (currentSegment != nullptr) {
        uint32_t availableSize = currentSegment->bufferPosTail_ - buffer_->GetHead();
        if (availableSize > 0) {
            maxReadLength = availableSize;
        }
    }
    maxReadLength = maxReadLength > wantReadLength ? wantReadLength : maxReadLength;
    MEDIA_LOG_D("Read: streamId:" PUBLIC_LOG_D32 " limit, bufferHead:" PUBLIC_LOG_ZU ", bufferTail:" PUBLIC_LOG_ZU
        ", maxReadLength:" PUBLIC_LOG_U32, currentStreamId, buffer_->GetHead(), buffer_->GetTail(), maxReadLength);
    return maxReadLength;
}

bool DashSegmentDownloader::IsSegmentFinished(uint32_t &realReadLength, DashReadRet &readRet)
{
    if (isAllSegmentFinished_.load()) {
        readRet = DASH_READ_SEGMENT_DOWNLOAD_FINISH;
        if (buffer_->GetSize() == 0) {
            readRet = DASH_READ_END;
            realReadLength = 0;
            if (mediaSegment_ != nullptr) {
                MEDIA_LOG_I("Read: streamId:" PUBLIC_LOG_D32 " segment "
                    PUBLIC_LOG_D64 " read Eos", mediaSegment_->streamId_, mediaSegment_->numberSeq_);
            }
            DoBufferingEndEvent();
            return true;
        }
    }
    return false;
}

bool DashSegmentDownloader::CheckReadInterrupt(uint32_t &realReadLength, uint32_t wantReadLength, DashReadRet &readRet,
                                               const std::atomic<bool> &isInterruptNeeded)
{
    if (IsSegmentFinished(realReadLength, readRet)) {
        return true;
    }

    if (HandleBuffering(isInterruptNeeded)) {
        MEDIA_LOG_E("DashSegmentDownloader read return error again streamId: " PUBLIC_LOG_D32, streamId_.load());
        readRet = DASH_READ_AGAIN;
        return true;
    }

    bool arrivedBuffering = streamType_ != MediaAVCodec::MediaType::MEDIA_TYPE_SUBTITLE &&
        isFirstFrameArrived_.load() && buffer_->GetSize() < static_cast<size_t>(PLAY_WATER_LINE);
    if (arrivedBuffering && !isAllSegmentFinished_.load()) {
        if (HandleCache()) {
            readRet = DASH_READ_AGAIN;
            return true;
        }
    }

    if (isInterruptNeeded.load()) {
        realReadLength = 0;
        readRet = DASH_READ_INTERRUPT;
        MEDIA_LOG_I("DashSegmentDownloader interruptNeeded streamId: " PUBLIC_LOG_D32, streamId_.load());
        return true;
    }
    return false;
}

bool DashSegmentDownloader::HandleBuffering(const std::atomic<bool> &isInterruptNeeded)
{
    if (!isBuffering_.load()) {
        return false;
    }

    MEDIA_LOG_I("HandleBuffering begin streamId: " PUBLIC_LOG_D32, streamId_.load());
    int32_t sleepTime = 0;
    while (!isInterruptNeeded.load()) {
        if (!isBuffering_.load()) {
            break;
        }

        if (isAllSegmentFinished_.load()) {
            DoBufferingEndEvent();
            break;
        }
        OSAL::SleepFor(BUFFERING_SLEEP_TIME_MS);
        sleepTime += BUFFERING_SLEEP_TIME_MS;
        if (sleepTime > BUFFERING_TIME_OUT_MS) {
            break;
        }
    }
    MEDIA_LOG_I("HandleBuffering end streamId: " PUBLIC_LOG_D32 " isBuffering: "
        PUBLIC_LOG_D32, streamId_.load(), isBuffering_.load());
    return isBuffering_.load();
}

void DashSegmentDownloader::SaveDataHandleBuffering()
{
    if (IsNeedBufferForPlaying() || !isBuffering_.load()) {
        return;
    }
    UpdateCachedPercent(BufferingInfoType::BUFFERING_PERCENT);
    if (buffer_->GetSize() >= waterLineAbove_.load() || isAllSegmentFinished_.load()) {
        DoBufferingEndEvent();
    }
}

void DashSegmentDownloader::DoBufferingEndEvent()
{
    if (isBuffering_.exchange(false)) {
        MEDIA_LOG_I("DoBufferingEndEvent OnEvent streamId: " PUBLIC_LOG_D32 " cacheData buffering end",
            streamId_.load());
        UpdateCachedPercent(BufferingInfoType::BUFFERING_END);
    }
}

bool DashSegmentDownloader::HandleCache()
{
    waterLineAbove_.store(static_cast<uint32_t>(GetWaterLineAbove()));
    if (!isBuffering_.exchange(true)) {
        MEDIA_LOG_I("HandleCache OnEvent streamId: " PUBLIC_LOG_D32 " start buffering, waterLineAbove:"
            PUBLIC_LOG_U32, streamId_.load(), waterLineAbove_.load());
        UpdateCachedPercent(BufferingInfoType::BUFFERING_START);
        return true;
    }
    return false;
}

int32_t DashSegmentDownloader::GetWaterLineAbove()
{
    int32_t waterLineAbove = streamType_ == MediaAVCodec::MediaType::MEDIA_TYPE_VID ? DEFAULT_VIDEO_WATER_LINE :
        DEFAULT_AUDIO_WATER_LINE;
    auto request = GetDownloadRequest();
    if (CheckDownloadRequest(request) && realTimeBitRate_ > 0) {
        MEDIA_LOG_I("GetWaterLineAbove streamId: " PUBLIC_LOG_D32 " realTimeBitBate: "
            PUBLIC_LOG_D64 " downloadBiteRate: " PUBLIC_LOG_U32,
            streamId_.load(), realTimeBitRate_.load(), downloadBitRate_.load());
        if (downloadBitRate_.load() == 0) {
            MEDIA_LOG_I("GetWaterLineAbove streamId: " PUBLIC_LOG_D32 " use default waterLineAbove: "
                PUBLIC_LOG_D32, streamId_.load(), waterLineAbove);
            return waterLineAbove;
        }

        if (realTimeBitRate_.load() > static_cast<int64_t>(downloadBitRate_.load())) {
            int64_t calc = static_cast<int64_t>(DEFAULT_MAX_CACHE_TIME * realTimeBitRate_.load()) / BYTES_TO_BIT;
            calc = std::min<int64_t>(calc, std::numeric_limits<int32_t>::max());
            calc = std::max<int64_t>(calc, 0);
            waterLineAbove = static_cast<int32_t>(calc);
        } else {
            int64_t calc = static_cast<int64_t>(DEFAULT_MIN_CACHE_TIME * realTimeBitRate_.load()) / BYTES_TO_BIT;
            calc = std::min<int64_t>(calc, std::numeric_limits<int32_t>::max());
            calc = std::max<int64_t>(calc, 0);
            waterLineAbove = static_cast<int32_t>(calc);
        }
        int32_t maxWaterLineAbove = static_cast<int32_t>(ringBufferCapcity_ / 2);
        waterLineAbove = waterLineAbove > maxWaterLineAbove ? maxWaterLineAbove : waterLineAbove;
        int32_t minWaterLineAbove = 2 * PLAY_WATER_LINE;
        waterLineAbove = waterLineAbove < minWaterLineAbove ? minWaterLineAbove : waterLineAbove;
    }
    MEDIA_LOG_I("GetWaterLineAbove streamId: " PUBLIC_LOG_D32 " waterLineAbove: "
        PUBLIC_LOG_D32, streamId_.load(), waterLineAbove);
    return waterLineAbove;
}

void DashSegmentDownloader::CalculateBitRate(size_t fragmentSize, uint64_t duration)
{
    if (fragmentSize == 0 || duration == 0) {
        return;
    }
    int64_t bitRate = static_cast<int64_t>(static_cast<double>(fragmentSize)
        * BYTES_TO_BIT * S_2_NS / static_cast<double>(duration));
    realTimeBitRate_.store(bitRate);
    MEDIA_LOG_I("CalculateBitRate streamId: " PUBLIC_LOG_D32 " realTimeBitBate: "
        PUBLIC_LOG_D64, streamId_.load(), realTimeBitRate_.load());
}

void DashSegmentDownloader::HandleCachedDuration()
{
    auto tmpBitRate = realTimeBitRate_.load();
    if (tmpBitRate <= 0) {
        return;
    }

    uint64_t mulRes = 0;
    if (!SafeMul(static_cast<uint64_t>(buffer_->GetSize()), BYTES_TO_BIT * S_2_MS, mulRes)) {
        MEDIA_LOG_W("HandleCachedDuration SafeMul overflow, skip");
        return;
    }
    uint64_t cachedDuration = mulRes / static_cast<uint64_t>(tmpBitRate);
    uint64_t lastRecord = lastDurationRecord_.load();
    if (std::max(cachedDuration, lastRecord) - std::min(cachedDuration, lastRecord) > DURATION_CHANGE_AMOUNT_MS) {
        if (callback_.lock() != nullptr) {
            MEDIA_LOG_D("HandleCachedDuration OnEvent streamId: " PUBLIC_LOG_D32 " cachedDuration: "
                PUBLIC_LOG_U64, streamId_.load(), cachedDuration);
        }
        lastDurationRecord_.store(cachedDuration);
    }
}

uint32_t DashSegmentDownloader::GetCachedPercent()
{
    if (waterLineAbove_.load() == 0) {
        return 0;
    }

    uint32_t bufferSize = static_cast<uint32_t>(buffer_->GetSize());
    if (bufferSize >= waterLineAbove_.load()) {
        return BUFFERING_PERCENT_FULL;
    }
    uint64_t mulRes = 0;
    if (!SafeMul(static_cast<uint64_t>(bufferSize), static_cast<uint64_t>(BUFFERING_PERCENT_FULL), mulRes)) {
        return 0;
    }
    return static_cast<uint32_t>(mulRes / waterLineAbove_.load());
}

void DashSegmentDownloader::UpdateCachedPercent(BufferingInfoType infoType)
{
    if (waterLineAbove_.load() == 0 || bufferingCbFunc_ == nullptr) {
        MEDIA_LOG_W("OnEvent streamId: " PUBLIC_LOG_D32 " UpdateCachedPercent error", streamId_.load());
        return;
    }

    if (infoType == BufferingInfoType::BUFFERING_START || infoType == BufferingInfoType::BUFFERING_END) {
        lastCachedSize_.store(0);
        bufferingCbFunc_(streamId_.load(), infoType);
        return;
    }
    if (infoType != BufferingInfoType::BUFFERING_PERCENT) {
        return;
    }

    uint32_t bufferSize = static_cast<uint32_t>(buffer_->GetSize());
    if (bufferSize < lastCachedSize_.load()) {
        return;
    }
    uint32_t deltaSize = bufferSize - lastCachedSize_.load();
    uint64_t mulRes = 0;
    if (!SafeMul(static_cast<uint64_t>(deltaSize), static_cast<uint64_t>(BUFFERING_PERCENT_FULL), mulRes)) {
        return;
    }
    if ((mulRes / waterLineAbove_.load()) >= UPDATE_CACHE_STEP) {
        bufferingCbFunc_(streamId_.load(), infoType);
        lastCachedSize_.store(bufferSize);
    }
}

std::shared_ptr<DashBufferSegment> DashSegmentDownloader::GetCurrentSegment()
{
    std::shared_ptr<DashBufferSegment> currentSegment;
    {
        std::lock_guard<std::mutex> lock(segmentMutex_);
        auto it = std::find_if(segmentList_.begin(), segmentList_.end(),
            [this](const std::shared_ptr<DashBufferSegment> &item) -> bool {
                return buffer_->GetHead() >= item->bufferPosHead_ && buffer_->GetHead() < item->bufferPosTail_;
            });
        if (it != segmentList_.end()) {
            currentSegment = *it;
        }
    }
    return currentSegment;
}

void DashSegmentDownloader::UpdateInitSegmentState(int32_t currentStreamId)
{
    std::lock_guard<std::mutex> lock(initSegmentMutex_);
    for (auto it = initSegments_.begin(); it != initSegments_.end(); ++it) {
        if ((*it)->streamId_ == currentStreamId) {
            MEDIA_LOG_I("UpdateInitSegmentState: init streamId:" PUBLIC_LOG_D32 ", contentLen:"
                PUBLIC_LOG_ZU ", readIndex:" PUBLIC_LOG_D32 ", flag:" PUBLIC_LOG_D32 ", readState:"
                PUBLIC_LOG_D32, currentStreamId, (*it)->content_.length(), (*it)->readIndex_,
                (*it)->isDownloadFinish_, (*it)->readState_);
        }
        (*it)->readIndex_ = 0;
        (*it)->readState_ = INIT_SEGMENT_STATE_UNUSE;
    }
}

bool DashSegmentDownloader::ReadInitSegment(uint8_t *buff, uint32_t wantReadLength, uint32_t &realReadLength,
                                            int32_t currentStreamId)
{
    std::lock_guard<std::mutex> lock(initSegmentMutex_);
    std::shared_ptr<DashInitSegment> initSegment = GetDashInitSegment(currentStreamId);
    if (initSegment != nullptr && initSegment->readState_ != INIT_SEGMENT_STATE_USED) {
        unsigned int contentLen = initSegment->content_.length();
        MEDIA_LOG_I("Read: init streamId:" PUBLIC_LOG_D32 ", contentLen:" PUBLIC_LOG_U32 ", readIndex:"
            PUBLIC_LOG_D32 ", flag:" PUBLIC_LOG_D32 ", readState:"
            PUBLIC_LOG_D32, currentStreamId, contentLen, initSegment->readIndex_,
        initSegment->isDownloadFinish_, initSegment->readState_);
        if (initSegment->readIndex_ == contentLen && initSegment->isDownloadFinish_) {
            // init segment read finish
            initSegment->readState_ = INIT_SEGMENT_STATE_USED;
            initSegment->readIndex_ = 0;
            return true;
        }

        unsigned int unReadSize = contentLen - initSegment->readIndex_;
        if (unReadSize > 0) {
            realReadLength = unReadSize > wantReadLength ? wantReadLength : unReadSize;
            std::string readStr = initSegment->content_.substr(initSegment->readIndex_);
            CHECK_AND_RETURN_RET_LOG(wantReadLength <= VID_RING_BUFFER_SIZE, 1, "too large");
            CHECK_AND_RETURN_RET_LOG(realReadLength <= VID_RING_BUFFER_SIZE, 1, "too large");
            errno_t memRet = memcpy_s(buff, wantReadLength, readStr.c_str(), realReadLength);
            if (memRet != EOK) {
                MEDIA_LOG_E("ReadInitSegment memcpy_s failed, ret " PUBLIC_LOG_D32, memRet);
                realReadLength = 0;
                return false;
            }
            initSegment->readIndex_ += realReadLength;
            if (initSegment->readIndex_ == contentLen && initSegment->isDownloadFinish_) {
                // init segment read finish
                initSegment->readState_ = INIT_SEGMENT_STATE_USED;
                initSegment->readIndex_ = 0;
            }
        }

        MEDIA_LOG_I("after Read: init streamId:" PUBLIC_LOG_D32 ", contentLen:" PUBLIC_LOG_U32 ", readIndex_:"
            PUBLIC_LOG_D32 ", flag:" PUBLIC_LOG_D32, currentStreamId, contentLen, initSegment->readIndex_,
            initSegment->isDownloadFinish_);
        return true;
    }
    return false;
}

void DashSegmentDownloader::ClearReadSegmentList()
{
    std::lock_guard<std::mutex> lock(segmentMutex_);
    for (auto it = segmentList_.begin(); it != segmentList_.end();) {
        if (buffer_->GetHead() != 0 && (*it)->isEos_ && buffer_->GetHead() >= (*it)->bufferPosTail_) {
            MEDIA_LOG_D("Read:streamId:" PUBLIC_LOG_D32 ", erase numberSeq:"
                PUBLIC_LOG_D64, (*it)->streamId_, (*it)->numberSeq_);
            it = segmentList_.erase(it);
        } else {
            break;
        }
    }
}

void DashSegmentDownloader::SetStatusCallback(StatusCallbackFunc statusCallbackFunc)
{
    statusCallback_ = statusCallbackFunc;
}

void DashSegmentDownloader::SetDownloadDoneCallback(SegmentDownloadDoneCbFunc doneCbFunc)
{
    downloadDoneCbFunc_ = doneCbFunc;
}

void DashSegmentDownloader::SetSegmentBufferingCallback(SegmentBufferingCbFunc bufferingCbFunc)
{
    bufferingCbFunc_ = bufferingCbFunc;
}

size_t DashSegmentDownloader::GetRingBufferInitSize(MediaAVCodec::MediaType streamType) const
{
    size_t ringBufferFixSize = DEFAULT_RING_BUFFER_SIZE;
    auto ringBufferSizeItem = BUFFER_SIZE_MAP.find(streamType);
    if (ringBufferSizeItem != BUFFER_SIZE_MAP.end()) {
        ringBufferFixSize = ringBufferSizeItem->second;
    }

    if (streamType == MediaAVCodec::MediaType::MEDIA_TYPE_VID && userDefinedBufferDuration_) {
        size_t ringBufferSize = expectDuration_ * currentBitrate_;
        if (ringBufferSize < DEFAULT_RING_BUFFER_SIZE) {
            MEDIA_LOG_I("Setting buffer size: " PUBLIC_LOG_ZU ", already lower than the min buffer size: "
                PUBLIC_LOG_U32 ", setting buffer size: "
                PUBLIC_LOG_U32, ringBufferSize, DEFAULT_RING_BUFFER_SIZE, DEFAULT_RING_BUFFER_SIZE);
            ringBufferSize = DEFAULT_RING_BUFFER_SIZE;
        } else if (ringBufferSize > ringBufferFixSize) {
            MEDIA_LOG_I("Setting buffer size: " PUBLIC_LOG_ZU ", already exceed the max buffer size: "
                PUBLIC_LOG_ZU ", setting buffer size: "
                PUBLIC_LOG_ZU, ringBufferSize, ringBufferFixSize, ringBufferFixSize);
            ringBufferSize = ringBufferFixSize;
        }
        return ringBufferSize;
    } else {
        return ringBufferFixSize;
    }
}

void DashSegmentDownloader::SetInitSegment(std::shared_ptr<DashInitSegment> initSegment, bool needUpdateState)
{
    if (initSegment == nullptr) {
        return;
    }

    std::lock_guard<std::mutex> lock(initSegmentMutex_);
    int streamId = initSegment->streamId_;
    std::shared_ptr<DashInitSegment> dashInitSegment = GetDashInitSegment(streamId);
    if (dashInitSegment == nullptr) {
        initSegments_.push_back(initSegment);
        dashInitSegment = initSegment;
        needUpdateState = true;
    }

    if (!dashInitSegment->isDownloadFinish_) {
        dashInitSegment->writeState_ = INIT_SEGMENT_STATE_UNUSE;
    }

    // seek or first time to set stream init segment should update to UNUSE
    // read will update state to UNUSE when stream id is changed
    if (needUpdateState) {
        dashInitSegment->readState_ = INIT_SEGMENT_STATE_UNUSE;
    }
    MEDIA_LOG_I("SetInitSegment:streamId:" PUBLIC_LOG_D32 ", isDownloadFinish_="
        PUBLIC_LOG_D32 ", readIndex=" PUBLIC_LOG_U32 ", readState_=" PUBLIC_LOG_D32 ", update="
        PUBLIC_LOG_D32 ", writeState_=" PUBLIC_LOG_D32, streamId, dashInitSegment->isDownloadFinish_,
        dashInitSegment->readIndex_, dashInitSegment->readState_, needUpdateState, dashInitSegment->writeState_);
}

void DashSegmentDownloader::UpdateStreamId(int streamId)
{
    streamId_ = streamId;
}

void DashSegmentDownloader::SetCurrentBitRate(int32_t bitRate)
{
    if (bitRate <= 0) {
        realTimeBitRate_.store(-1);
    } else {
        realTimeBitRate_.store(static_cast<int64_t>(bitRate));
    }
}

void DashSegmentDownloader::SetDemuxerState()
{
    isFirstFrameArrived_.store(true);
}

void DashSegmentDownloader::SetAllSegmentFinished()
{
    MEDIA_LOG_I("SetAllSegmentFinished streamId: " PUBLIC_LOG_D32 " download complete", streamId_.load());
    isAllSegmentFinished_.store(true);
}

int DashSegmentDownloader::GetStreamId() const
{
    return streamId_.load();
}

MediaAVCodec::MediaType DashSegmentDownloader::GetStreamType() const
{
    return streamType_.load();
}

size_t DashSegmentDownloader::GetContentLength()
{
    auto request = GetDownloadRequest();
    if (CheckDownloadRequest(request)) {
        return request->GetFileContentLength();
    }
    return 0; // 0
}

bool DashSegmentDownloader::GetStartedStatus() const
{
    return startedPlayStatus_.load();
}

bool DashSegmentDownloader::IsSegmentFinish() const
{
    std::lock_guard<std::mutex> lock(segmentMutex_);
    if (mediaSegment_ != nullptr && mediaSegment_->isEos_) {
        return true;
    }

    return false;
}

bool DashSegmentDownloader::CleanAllSegmentBuffer(bool isCleanAll, int64_t& remainLastNumberSeq)
{
    FALSE_RETURN_V_MSG(isCleanAll, false, "segmentBuffer is clean all");
    MEDIA_LOG_I("CleanAllSegmentBuffer clean all");
    isCleaningBuffer_.store(true);
    // Build the new Downloader outside segmentMutex_: construction + callback setup + Init()
    // do not depend on shared state protected by the lock.
    auto downloader = std::make_shared<Downloader>("dashSegment", sourceLoader_);
    if (downloadCallback_ != nullptr) {
        downloader->SetDownloadCallback(downloadCallback_);
    }
    downloader->Init();
    std::lock_guard<std::mutex> closeLock(closeMutex_);
    CloseInternal(false, true);
    {
        std::lock_guard<std::mutex> segLock(segmentMutex_);
        isAllSegmentFinished_.store(false);
        for (const auto &it: segmentList_) {
            if (it == nullptr || buffer_->GetHead() > it->bufferPosTail_) {
                continue;
            }

            remainLastNumberSeq = it->numberSeq_;
            break;
        }
        buffer_->Clear();
        segmentList_.clear();
    }
    // Downloader 已在函数入口（segmentMutex_/closeMutex_ 临界区外）构造完成，
    // 避免旧 Downloader 在持锁时析构与数据回调路径形成 ABBA 死锁，此处仅替换
    SetDownloader(downloader);
    buffer_->SetActive(true);
    return true;
}

bool DashSegmentDownloader::CleanSegmentBuffer(bool isCleanAll, int64_t& remainLastNumberSeq)
{
    if (CleanAllSegmentBuffer(isCleanAll, remainLastNumberSeq)) {
        return true;
    }

    size_t clearTail = 0;
    {
        std::lock_guard<std::mutex> lock(segmentMutex_);
        clearTail = CalcRetentionClearTail(remainLastNumberSeq);
    }
    FALSE_RETURN_V_MSG(clearTail > 0, false, "clearTail <= 0");
    isCleaningBuffer_.store(true);
    RestartDownloaderAfterClean(remainLastNumberSeq, clearTail);
    return true;
}

size_t DashSegmentDownloader::CalcRetentionClearTail(int64_t& remainLastNumberSeq)
{
    size_t clearTail = 0;
    remainLastNumberSeq = -1;
    uint64_t remainDuration = 0;
    for (const auto &it: segmentList_) {
        if (it == nullptr || (buffer_->GetHead() > it->bufferPosTail_ && it->bufferPosTail_ > 0)) {
            continue;
        }

        remainLastNumberSeq = it->numberSeq_;

        if (!it->isEos_) {
            break;
        }

        remainDuration += GetSegmentRemainDuration(it);
        if (remainDuration >= MIN_RETENTION_DURATION_NS) {
            clearTail = it->bufferPosTail_;
            break;
        }
    }

    MEDIA_LOG_I("CleanSegmentBuffer:streamId:" PUBLIC_LOG_D32 ", remain numberSeq:"
        PUBLIC_LOG_D64, streamId_.load(), remainLastNumberSeq);
    return clearTail;
}

void DashSegmentDownloader::RestartDownloaderAfterClean(int64_t remainLastNumberSeq, size_t clearTail)
{
    std::lock_guard<std::mutex> closeLock(closeMutex_);
    CloseInternal(false, false);
    {
        std::lock_guard<std::mutex> segLock(segmentMutex_);
        isAllSegmentFinished_.store(false);
        segmentList_.remove_if([&remainLastNumberSeq](std::shared_ptr<DashBufferSegment> bufferSegment) {
            return (bufferSegment->numberSeq_ > remainLastNumberSeq);
        });
        buffer_->SetTail(clearTail);
    }
    // 替换 Downloader 在 segmentMutex_ 临界区外执行，避免旧 Downloader 析构等待
    // clientMutex_ 时持有 segmentMutex_，与数据回调路径形成 ABBA 死锁
    auto downloader = std::make_shared<Downloader>("dashSegment", sourceLoader_);
    if (downloadCallback_ != nullptr) {
        downloader->SetDownloadCallback(downloadCallback_);
    }
    downloader->Init();
    SetDownloader(downloader);
    MEDIA_LOG_I("CleanSegmentBuffer bufferHead:" PUBLIC_LOG_ZU " ,bufferTail:" PUBLIC_LOG_ZU " ,clearTail:"
        PUBLIC_LOG_ZU, buffer_->GetHead(), buffer_->GetTail(), clearTail);
    buffer_->SetActive(true);
}

void DashSegmentDownloader::CalcClearPositionInSegment(const std::shared_ptr<DashBufferSegment> &segment,
    uint64_t segmentKeepDuration, size_t &clearTail, bool &isEnd)
{
    if (segment->contentLength_ == 0 || segment->duration_ == 0) {
        MEDIA_LOG_I("CalcClearPositionInSegment: contentLength:" PUBLIC_LOG_ZU
            ", duration:" PUBLIC_LOG_U64, segment->contentLength_, segment->duration_);
        clearTail = segment->bufferPosTail_;
        return;
    }

    if (segmentKeepDuration > 0 &&
        segment->contentLength_ > std::numeric_limits<uint64_t>::max() / segmentKeepDuration) {
        clearTail = segment->bufferPosTail_;
        return;
    }
    uint64_t segmentSize =
        (static_cast<uint64_t>(segmentKeepDuration) * segment->contentLength_) / segment->duration_;
    if (segmentSize > std::numeric_limits<size_t>::max()) {
        clearTail = segment->bufferPosTail_;
        return;
    }
    size_t segSize = static_cast<size_t>(segmentSize);
    if (clearTail > 0) {
        if (clearTail > std::numeric_limits<size_t>::max() - segSize) {
            clearTail = segment->bufferPosTail_;
            return;
        }
        clearTail += segSize;
    } else {
        size_t head = buffer_->GetHead();
        if (head > std::numeric_limits<size_t>::max() - segSize) {
            clearTail = segment->bufferPosTail_;
            return;
        }
        clearTail = head + segSize;
    }
    segment->bufferPosTail_ = clearTail;
    segment->isEos_ = true;
    isEnd = false;
}

void DashSegmentDownloader::CleanByTimeInternal(int64_t& remainLastNumberSeq,
    size_t& clearTail, bool& isEnd)
{
    uint64_t segmentKeepDuration = SEGMENT_KEEP_DURATION;
    for (const auto &it: segmentList_) {
        if (it == nullptr || buffer_->GetHead() > it->bufferPosTail_ || it->bufferPosHead_ >= it->bufferPosTail_) {
            continue;
        }

        remainLastNumberSeq = it->numberSeq_;
        isEnd = it->isEos_;
        if (it->contentLength_ == 0 || it->duration_ == 0) {
            MEDIA_LOG_I("CleanByTimeInternal: contentLength:" PUBLIC_LOG_ZU
                ", duration:" PUBLIC_LOG_U64, it->contentLength_, it->duration_);
            clearTail = it->bufferPosTail_;
            break;
        }

        double remainRatio = it->contentLength_ == 0 ? 0.0 :
            static_cast<double>(it->bufferPosTail_ - buffer_->GetHead()) / static_cast<double>(it->contentLength_);
        uint64_t remainDuration = static_cast<uint64_t>(remainRatio * static_cast<double>(it->duration_));
        if (remainDuration < segmentKeepDuration + SEGMENT_KEEP_DELTA &&
            remainDuration + SEGMENT_KEEP_DELTA >= segmentKeepDuration) {
            clearTail = it->bufferPosTail_;
        } else if (remainDuration < segmentKeepDuration) {
            clearTail = it->bufferPosTail_;
            segmentKeepDuration -= remainDuration;
            continue;
        } else {
            CalcClearPositionInSegment(it, segmentKeepDuration, clearTail, isEnd);
        }
        break;
    }
}

void DashSegmentDownloader::SetSourceStatisticsDfx(
    std::shared_ptr<OHOS::MediaAVCodec::SourceStatisticsReportInfo> rpInfoPtr)
{
    reportInfo_ = rpInfoPtr;
}

bool DashSegmentDownloader::CleanBufferByTime(int64_t& remainLastNumberSeq, bool& isEnd)
{
    // Build the new Downloader outside all locks: construction + callback setup + Init()
    // do not depend on shared state protected by the locks.
    auto downloader = std::make_shared<Downloader>("dashSegment", sourceLoader_);
    if (downloadCallback_ != nullptr) {
        downloader->SetDownloadCallback(downloadCallback_);
    }
    downloader->Init();
    std::lock_guard<std::mutex> closeLock(closeMutex_);
    CloseInternal(false, false);
    size_t clearTail = 0;
    {
        std::lock_guard<std::mutex> segLock(segmentMutex_);
        remainLastNumberSeq = -1;
        CleanByTimeInternal(remainLastNumberSeq, clearTail, isEnd);

        if (remainLastNumberSeq == -1 && mediaSegment_ != nullptr) {
            isEnd = false;
        }

        MEDIA_LOG_I("CleanBufferByTime:streamId:" PUBLIC_LOG_D32 ", remain numberSeq:"
            PUBLIC_LOG_D64 ", isEnd:" PUBLIC_LOG_D32 ", size:" PUBLIC_LOG_ZU, streamId_.load(),
            remainLastNumberSeq, isEnd, segmentList_.size());

        FALSE_RETURN_V_MSG(clearTail > 0, false, "clearTail <= 0");
        isCleaningBuffer_.store(true);
        segmentList_.remove_if([&remainLastNumberSeq](std::shared_ptr<DashBufferSegment> bufferSegment) {
            return (bufferSegment->numberSeq_ > remainLastNumberSeq);
        });
        buffer_->SetTail(clearTail);
    }
    // Downloader 已在函数入口（所有锁外）构造完成，此处仅发布，
    // 避免旧 Downloader 持 segmentMutex_ 析构等待 clientMutex_ 造成 ABBA 死锁
    SetDownloader(downloader);
    MEDIA_LOG_I("CleanBufferByTime bufferHead:" PUBLIC_LOG_ZU " ,bufferTail:" PUBLIC_LOG_ZU " ,clearTail:"
        PUBLIC_LOG_ZU " ,seq:" PUBLIC_LOG_D64 ",size:" PUBLIC_LOG_ZU, buffer_->GetHead(), buffer_->GetTail(),
        clearTail, remainLastNumberSeq, segmentList_.size());
    buffer_->SetActive(true);
    return true;
}

bool DashSegmentDownloader::SeekToTime(const std::shared_ptr<DashSegment> &segment, int32_t& streamId)
{
    std::lock_guard<std::mutex> lock(segmentMutex_);
    std::shared_ptr<DashBufferSegment> desSegment;
    auto it = std::find_if(segmentList_.begin(), segmentList_.end(),
        [&segment](const std::shared_ptr<DashBufferSegment> &item) -> bool {
            return (item->numberSeq_ - item->startNumberSeq_) == (segment->numberSeq_ - segment->startNumberSeq_);
        });
    if (it != segmentList_.end()) {
        desSegment = *it;
    }

    if (desSegment != nullptr && desSegment->bufferPosTail_ > 0) {
        if (buffer_->SetHead(desSegment->bufferPosHead_)) {
            // set init segment when seek on buffered, before read first segment demuxer plugin need reboot
            UpdateInitSegmentState(desSegment->streamId_);
            streamId = desSegment->streamId_;
            return true;
        }
    }
    return false;
}

uint32_t DashSegmentDownloader::SaveData(uint8_t* data, uint32_t len, bool notBlock)
{
    MEDIA_LOG_D("SaveData:streamId:" PUBLIC_LOG_D32 ", len:" PUBLIC_LOG_D32, streamId_.load(), len);
    size_t freeSize = buffer_->GetFreeSize();
    startedPlayStatus_.store(true);
    if (notBlock && len >= freeSize) {
        MEDIA_LOG_D("SaveData buffer not enough, freeSize " PUBLIC_LOG_ZU ", len:" PUBLIC_LOG_U32, freeSize, len);
        canWrite_.store(false);
        if (freeSize == 0) {
            return 0;
        }
        len = freeSize;
    }
    if (notBlock && len < freeSize) {
        canWrite_.store(true);
    }
    if (streamType_ == MediaAVCodec::MediaType::MEDIA_TYPE_VID) {
        OnWriteRingBuffer(len);
    }
    {
        std::lock_guard<std::mutex> lock(initSegmentMutex_);
        std::shared_ptr<DashInitSegment> initSegment = GetDashInitSegment(streamId_.load());
        if (initSegment != nullptr && initSegment->writeState_ == INIT_SEGMENT_STATE_USING) {
            MEDIA_LOG_I("SaveData:streamId:" PUBLIC_LOG_D32 ", writeState:" PUBLIC_LOG_D32, streamId_.load(),
                initSegment->writeState_);
            FALSE_RETURN_V_MSG(data != nullptr && len <= HEADER_MAX_SIZE, 0,
                "SaveData, failed, dash seg header too large, streamId:" PUBLIC_LOG_D32, streamId_.load());
            if (initSegment->content_.size() + len > HEADER_MAX_SIZE) {
                MEDIA_LOG_W("initSegment content exceeds max size, reject to prevent OOM, streamId:"
                    PUBLIC_LOG_D32, streamId_.load());
                return 0;
            }
            initSegment->content_.append(reinterpret_cast<const char*>(data), len);
            return len;
        }
    }
    FALSE_RETURN_V_MSG(data != nullptr && len <= BODY_MAX_SIZE, 0,
        "SaveData failed, dash seg data too large, streamId:" PUBLIC_LOG_D32, streamId_.load());

    size_t bufferTail = buffer_->GetTail();
    bool writeRet = buffer_->WriteBuffer(data, len);
    HandleCachedDuration();
    SaveDataHandleBuffering();
    if (!writeRet) {
        MEDIA_LOG_E("SaveData:error streamId:" PUBLIC_LOG_D32 ", len:" PUBLIC_LOG_D32, streamId_.load(), len);
        return 0;
    }
    UpdateMediaSegments(bufferTail, len);
    return len;
}

void DashSegmentDownloader::UpdateMediaSegments(size_t bufferTail, uint32_t len)
{
    std::lock_guard<std::mutex> lock(segmentMutex_);
    int64_t loopStartTime = loopInterruptClock_.ElapsedSeconds();
    for (const auto &mediaSegment: segmentList_) {
        CheckLoopTimeout(loopStartTime);
        if (mediaSegment == nullptr || mediaSegment->isEos_) {
            continue;
        }

        if (mediaSegment->bufferPosTail_ == 0) {
            mediaSegment->bufferPosHead_ = bufferTail;
        }
        mediaSegment->bufferPosTail_ = buffer_->GetTail();
        UpdateBufferSegment(mediaSegment, len);
        break;
    }
}

void DashSegmentDownloader::UpdateBufferSegment(const std::shared_ptr<DashBufferSegment> &mediaSegment, uint32_t len)
{
    auto request = GetDownloadRequest();
    if (mediaSegment->contentLength_ == 0 && CheckDownloadRequest(request)) {
        mediaSegment->contentLength_ = static_cast<size_t>(request->GetFileContentLength());
    }

    // last packet len is 0 of chunk
    if (len == 0 || (mediaSegment->contentLength_ > 0 &&
                     mediaSegment->bufferPosTail_ >= (mediaSegment->bufferPosHead_ + mediaSegment->contentLength_))) {
        mediaSegment->isEos_ = true;
        if (mediaSegment->isLast_) {
            MEDIA_LOG_I("AllSegmentFinish streamId: " PUBLIC_LOG_D32 " download complete", streamId_.load());
            isAllSegmentFinished_.store(true);
        }
        if (mediaSegment->contentLength_ == 0) {
            mediaSegment->contentLength_ = mediaSegment->bufferPosTail_ - mediaSegment->bufferPosHead_;
        }
        MEDIA_LOG_I("SaveData eos:streamId:" PUBLIC_LOG_D32 ", segmentNum:" PUBLIC_LOG_D64 ", contentLength:"
            PUBLIC_LOG_ZU ", bufferPosHead:" PUBLIC_LOG_ZU  " ,bufferPosEnd:" PUBLIC_LOG_ZU,
            mediaSegment->streamId_, mediaSegment->numberSeq_, mediaSegment->contentLength_,
            mediaSegment->bufferPosHead_.load(), mediaSegment->bufferPosTail_.load());
    }
}

void DashSegmentDownloader::OnWriteRingBuffer(uint32_t len)
{
    uint32_t writeBits = len * BYTE_TO_BIT;
    totalBits_.fetch_add(writeBits);
    uint64_t now = static_cast<uint64_t>(steadyClock_.ElapsedMilliseconds());
    if (now <= lastCheckTime_.load()) {
        return;
    }
    uint64_t curDownloadBits = totalBits_.load() - lastBits_.load();
    downloadDuringTime_.store(now - lastCheckTime_.load());
    downloadBits_.fetch_add(curDownloadBits);
    totalDownloadDuringTime_.fetch_add(downloadDuringTime_.load());
    double downloadRate = 0;
    double tmpNumerator = static_cast<double>(curDownloadBits);
    double tmpDenominator = static_cast<double>(downloadDuringTime_.load()) / S_2_MS;
    if (tmpDenominator > ZERO_THRESHOLD) {
        downloadRate = tmpNumerator / tmpDenominator;
    }
    size_t remainingBuffer = 0;
    if (buffer_ != nullptr) {
        remainingBuffer = buffer_->GetSize();
    }
    MEDIA_LOGD_LIMIT(WRITTING_DATA_LOG_FREQUENCY, "Current download speed : " PUBLIC_LOG_D32
        " Kbit/s, Current buffer size : " PUBLIC_LOG_U64 " KByte", static_cast<int32_t>(downloadRate / 1024),
        static_cast<uint64_t>(remainingBuffer / 1024));
    // Remaining playable time: s
    uint64_t bufferDuration = 0;
    if (realTimeBitRate_.load() > 0) {
        uint64_t mulRes = 0;
        if (SafeMul(static_cast<uint64_t>(remainingBuffer), BYTES_TO_BIT, mulRes)) {
            bufferDuration = mulRes / static_cast<uint64_t>(realTimeBitRate_.load());
        }
    } else if (currentBitrate_ > 0) {
        uint64_t mulRes = 0;
        if (SafeMul(static_cast<uint64_t>(remainingBuffer), BYTES_TO_BIT, mulRes)) {
            bufferDuration = mulRes / currentBitrate_;
        }
    }
    if (recordData_ != nullptr) {
        recordData_->downloadRate = downloadRate;
        recordData_->bufferDuring = bufferDuration;
    }
    lastBits_.store(totalBits_.load());
    lastCheckTime_.store(now);
}

uint64_t DashSegmentDownloader::GetDownloadSpeed() const
{
    return static_cast<uint64_t>(downloadSpeed_.load());
}

void DashSegmentDownloader::GetIp(std::string& ip)
{
    auto downloader = GetDownloader();
    if (downloader) {
        downloader->GetIp(ip);
    }
}

bool DashSegmentDownloader::GetDownloadFinishState()
{
    std::lock_guard<std::mutex> lock(initSegmentMutex_);
    std::shared_ptr<DashInitSegment> finishState = GetDashInitSegment(streamId_.load());
    if (finishState) {
        return finishState->isDownloadFinish_;
    } else {
        return true;
    }
}

std::pair<int64_t, int64_t> DashSegmentDownloader::GetDownloadRecordData()
{
    std::pair<int64_t, int64_t> recordData;
    if (recordData_ != nullptr) {
        recordData.first = static_cast<int64_t>(recordData_->downloadRate);
        recordData.second = static_cast<int64_t>(recordData_->bufferDuring);
    } else {
        recordData.first = 0;
        recordData.second = 0;
    }
    return recordData;
}

uint64_t DashSegmentDownloader::GetBufferSize() const
{
    if (buffer_ != nullptr) {
        return buffer_->GetSize();
    }
    return 0;
}

uint32_t DashSegmentDownloader::GetRingBufferCapacity() const
{
    return ringBufferCapcity_;
}

std::shared_ptr<DownloadRequest> DashSegmentDownloader::CreateSegmentRequest(uint64_t duration, int64_t startPos,
                                                                             int64_t endPos, const std::string &url)
{
    auto weakDownloader = weak_from_this();
    auto segment = mediaSegment_;
    auto realStatusCallback = [weakDownloader, segment](DownloadStatus &&status,
        std::shared_ptr<Downloader> &downloader, std::shared_ptr<DownloadRequest> &request) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "realStatusCb, dash seg downloader already destructed.");
        // Any status callback here means the request failed or was aborted, so the segment is no longer
        // downloading. Otherwise a stale "downloading" state would block the download chain forever.
        if (segment != nullptr) {
            segment->isDownloading_ = false;
        }
        auto downloaderPtr = shareDownloader->GetDownloader();
        FALSE_RETURN_MSG(downloaderPtr != nullptr, "downloaderPtr is nullptr");
        if (!shareDownloader->statusCallback_) {
            MEDIA_LOG_W("statusCallback_ is empty, skip");
            return;
        }
        shareDownloader->statusCallback_(status, downloaderPtr, std::forward<decltype(request)>(request));
    };
    auto downloadDoneCallback = [weakDownloader](const std::string &url, const std::string &location) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "downloadDoneCb, dash seg downloader already destructed.");
        shareDownloader->UpdateDownloadFinished(url, location);
    };

    bool requestWholeFile = !(startPos >= 0 && endPos > 0);
    RequestInfo requestInfo;
    requestInfo.url = url;
    requestInfo.timeoutMs = HTTP_TIME_OUT_MS;
    auto request = std::make_shared<DownloadRequest>(duration, dataSave_,
        realStatusCallback, requestInfo, requestWholeFile);
    request->SetDownloadDoneCb(downloadDoneCallback);
    request->SetRequestProtocolType(RequestProtocolType::DASH);
    request->SetRequestType(RequestType::DASH_MEDIA_DATA);
    if (!requestWholeFile && (endPos > startPos)) {
        request->SetRangePos(startPos, endPos);
    }
    return request;
}

void DashSegmentDownloader::PutRequestIntoDownloader(uint64_t duration, int64_t startPos, int64_t endPos,
                                                     const std::string &url)
{
    auto request = CreateSegmentRequest(duration, startPos, endPos, url);
    MEDIA_LOG_I("PutRequestIntoDownloader:range=" PUBLIC_LOG_D64 "-" PUBLIC_LOG_D64 ", url=" PUBLIC_LOG_S,
        startPos, endPos, url.c_str());
    if (url.empty()) {
        MEDIA_LOG_W("PutRequestIntoDownloader: url is empty, request will fail. range=" PUBLIC_LOG_D64 "-"
            PUBLIC_LOG_D64, startPos, endPos);
    }

    isCleaningBuffer_.store(false);
    auto downloader = GetDownloader();
    if (downloader) {
        if (mediaSegment_ != nullptr) {
            mediaSegment_->isDownloading_ = true;
        }
        downloader->Download(request, -1); // -1
        downloader->Start();
    }
    SetDownloadRequest(request);
}

void DashSegmentDownloader::UpdateDownloadFinished(const std::string& url, const std::string& location)
{
    MEDIA_LOG_I("UpdateDownloadFinished streamId: " PUBLIC_LOG_D32 ", download bits: " PUBLIC_LOG_U64
        ", download time: " PUBLIC_LOG_U64, streamId_.load(), downloadBits_.load(), totalDownloadDuringTime_.load());
    if (totalDownloadDuringTime_.load() > 0) {
        double tmpNumerator = static_cast<double>(downloadBits_.load());
        double tmpDenominator = static_cast<double>(totalDownloadDuringTime_.load());
        double downloadRate = tmpNumerator / tmpDenominator;
        downloadSpeed_.store(downloadRate * SPEED_MULTI_FACT);
    } else {
        downloadSpeed_.store(0);
    }

    bool issueMediaRequest = false;
    uint64_t duration = 0;
    int64_t startPos = -1;
    int64_t endPos = -1;
    std::string mediaUrl;
    {
        std::lock_guard<std::mutex> lock(segmentMutex_);
        std::shared_ptr<DashBufferSegment> mediaSegment = mediaSegment_;

        if (UpdateInitSegmentFinish()) {
            if (mediaSegment != nullptr) {
                // Snapshot request params under lock; issue the request outside segmentMutex_.
                issueMediaRequest = true;
                duration = mediaSegment->duration_;
                startPos = mediaSegment->startRangeValue_;
                endPos = mediaSegment->endRangeValue_;
                mediaUrl = mediaSegment->url_;
            }
        } else {
            UpdateMediaSegmentState(mediaSegment);
        }
    }

    if (issueMediaRequest) {
        PutRequestIntoDownloader(duration, startPos, endPos, mediaUrl);
        return;
    }

    SaveDataHandleBuffering();
    if (downloadDoneCbFunc_ && !isCleaningBuffer_.load()) {
        downloadDoneCbFunc_(streamId_.load());
    }
}

void DashSegmentDownloader::UpdateMediaSegmentState(const std::shared_ptr<DashBufferSegment>& mediaSegment)
{
    if (mediaSegment == nullptr) {
        return;
    }
    auto request = GetDownloadRequest();
    if (CheckDownloadRequest(request)) {
        if (mediaSegment->contentLength_ == 0) {
            mediaSegment->contentLength_ = static_cast<size_t>(request->GetFileContentLength());
        }
        size_t fragmentSize = mediaSegment->contentLength_;
        double duration = request->GetDuration();
        CalculateBitRate(fragmentSize, duration);
        downloadBitRate_.store(request->GetBitRate());
    }
    mediaSegment->isEos_ = true;
    mediaSegment->isDownloading_ = false;
    if (mediaSegment->isLast_) {
        MEDIA_LOG_I("AllSegmentFinish streamId: " PUBLIC_LOG_D32 " download complete", streamId_.load());
        isAllSegmentFinished_.store(true);
    }
    MEDIA_LOG_I("UpdateDownloadFinished: segmentNum:" PUBLIC_LOG_D64 ", contentLength:" PUBLIC_LOG_ZU
        ", isCleaningBuffer:" PUBLIC_LOG_D32 " isLast: " PUBLIC_LOG_D32, mediaSegment->numberSeq_,
        mediaSegment->contentLength_, isCleaningBuffer_.load(), mediaSegment->isLast_);
}

bool DashSegmentDownloader::UpdateInitSegmentFinish()
{
    std::lock_guard<std::mutex> lock(initSegmentMutex_);
    std::shared_ptr<DashInitSegment> initSegment = GetDashInitSegment(streamId_.load());
    if (initSegment != nullptr && initSegment->writeState_ == INIT_SEGMENT_STATE_USING) {
        MEDIA_LOG_I("UpdateInitSegmentFinish:streamId:" PUBLIC_LOG_D32 ", writeState:"
            PUBLIC_LOG_D32, streamId_.load(), initSegment->writeState_);
        initSegment->writeState_ = INIT_SEGMENT_STATE_USED;
        initSegment->isDownloadFinish_ = true;
        return true;
    }

    return false;
}

uint64_t DashSegmentDownloader::GetSegmentRemainDuration(const std::shared_ptr<DashBufferSegment>& currentSegment)
{
    if (buffer_->GetHead() <= currentSegment->bufferPosHead_) {
        return currentSegment->duration_;
    }
    if (buffer_->GetHead() >= currentSegment->bufferPosTail_) {
        return 0;
    }
    double remainBytes = static_cast<double>(currentSegment->bufferPosTail_ - buffer_->GetHead());
    double totalBytes = static_cast<double>(currentSegment->bufferPosTail_ - currentSegment->bufferPosHead_);
    if (totalBytes == 0.0) {
        return 0;
    }
    return static_cast<uint64_t>((remainBytes / totalBytes) * static_cast<double>(currentSegment->duration_));
}

std::shared_ptr<DashInitSegment> DashSegmentDownloader::GetDashInitSegment(int32_t streamId)
{
    std::shared_ptr<DashInitSegment> segment = nullptr;
    auto it = std::find_if(initSegments_.begin(), initSegments_.end(),
        [&streamId](const std::shared_ptr<DashInitSegment> &initSegment) -> bool {
            return initSegment != nullptr && initSegment->streamId_ == streamId;
        });
    if (it != initSegments_.end()) {
        segment = *it;
    }
    return segment;
}

void DashSegmentDownloader::SetInterruptState(bool isInterruptNeeded)
{
    auto downloader = GetDownloader();
    FALSE_RETURN(downloader != nullptr && buffer_ != nullptr);
    downloader->SetInterruptState(isInterruptNeeded);
    if (isInterruptNeeded) {
        buffer_->SetActive(false);
    }
}

void DashSegmentDownloader::SetAppUid(int32_t appUid)
{
    auto downloader = GetDownloader();
    if (downloader) {
        downloader->SetAppUid(appUid);
    }
}

bool DashSegmentDownloader::GetBufferringStatus() const
{
    return isBuffering_.load();
}

bool DashSegmentDownloader::IsAllSegmentFinished() const
{
    return isAllSegmentFinished_.load();
}

DashSegmentCacheState DashSegmentDownloader::GetSegmentCacheState(int64_t streamId, int64_t numberSeq)
{
    std::lock_guard<std::mutex> lock(segmentMutex_);
    auto it = std::find_if(segmentList_.begin(), segmentList_.end(),
        [streamId, numberSeq](const std::shared_ptr<DashBufferSegment> &item) -> bool {
            return item->streamId_ == streamId && item->numberSeq_ == numberSeq;
        });
    if (it == segmentList_.end()) {
        return DASH_SEGMENT_NOT_CACHED;
    }
    if ((*it)->isEos_ && (*it)->bufferPosTail_ > (*it)->bufferPosHead_) {
        return DASH_SEGMENT_CACHED;
    }
    // Only a segment with an outstanding request is really downloading. A stale entry left by a
    // failed or aborted request must be treated as not cached so that it can be re-opened.
    if ((*it)->isDownloading_) {
        return DASH_SEGMENT_DOWNLOADING;
    }
    return DASH_SEGMENT_NOT_CACHED;
}

void DashSegmentDownloader::SetDurationForPlaying(double duration)
{
    if (duration > 0 && streamType_ == MediaAVCodec::MediaType::MEDIA_TYPE_VID) {
        bufferDurationForPlaying_.store(duration);
        MEDIA_LOG_I("Dash buffer duration for playing : " PUBLIC_LOG ".3f", bufferDurationForPlaying_.load());
    }
}

bool DashSegmentDownloader::IsNeedBufferForPlaying()
{
    if (bufferDurationForPlaying_.load() <= 0 || !isDemuxerInitSuccess_.load() || !isBuffering_.load()) {
        return false;
    }
    auto callback = callback_.lock();
    if (GetBufferingTimeOut() && callback != nullptr) {
        callback->OnEvent({PluginEventType::CLIENT_ERROR, {NetworkClientErrorCode::ERROR_TIME_OUT},
            "errorMessage:dash buffer timeout due to request error"});
        isBuffering_.store(false);
        isDemuxerInitSuccess_.store(false);
        bufferingTime_.store(0);
        UpdateCachedPercent(BufferingInfoType::BUFFERING_END);
        return false;
    }
    if (GetBufferSize() >= waterlineForPlaying_ || isAllSegmentFinished_.load()) {
        MEDIA_LOG_I("Dash buffer duration for playing is enough, buffersize: " PUBLIC_LOG_U64 " waterLineAbove: "
                    PUBLIC_LOG_U64, GetBufferSize(), waterlineForPlaying_);
        isBuffering_.store(false);
        isDemuxerInitSuccess_.store(false);
        bufferingTime_.store(0);
        UpdateCachedPercent(BufferingInfoType::BUFFERING_END);
        return false;
    }
    return true;
}

void DashSegmentDownloader::NotifyInitSuccess()
{
    if (streamType_ != MediaAVCodec::MediaType::MEDIA_TYPE_VID) {
        return;
    }
    MEDIA_LOG_I("Dash NotifyInitSuccess in");
    isDemuxerInitSuccess_.store(true);
    if (bufferDurationForPlaying_.load() <= 0 || realTimeBitRate_.load() <= 0) {
        return;
    }
    waterlineForPlaying_ = static_cast<uint64_t>(static_cast<double>(realTimeBitRate_.load()) /
        static_cast<double>(BYTES_TO_BIT) * bufferDurationForPlaying_.load());
    HandleCache();
    bufferingTime_.store(static_cast<size_t>(steadyClock_.ElapsedMilliseconds()));
}

bool DashSegmentDownloader::GetBufferingTimeOut()
{
    if (bufferingTime_.load() == 0) {
        return false;
    } else {
        size_t now = static_cast<size_t>(steadyClock_.ElapsedMilliseconds());
        return now >= bufferingTime_.load() ? now - bufferingTime_.load() >= MAX_BUFFERING_TIME_OUT : false;
    }
}

bool DashSegmentDownloader::CheckLoopTimeout(int64_t startLoopTime)
{
    int64_t now = loopInterruptClock_.ElapsedSeconds();
    int64_t loopDuration = now > startLoopTime ? now - startLoopTime : 0;
    bool isLoopTimeOut = loopDuration > LOOP_TIMEOUT ? true : false;
    if (isLoopTimeOut) {
        MEDIA_LOG_E("loop timeout");
    }
    return isLoopTimeOut;
}

Status DashSegmentDownloader::StopBufferring(bool isAppBackground)
{
    MEDIA_LOG_I("DashSegmentDownloader:StopBufferring enter");
    auto downloader = GetDownloader();
    FALSE_RETURN_V(buffer_ != nullptr && downloader != nullptr, Status::ERROR_NULL_POINTER);
    downloader->SetAppState(isAppBackground);
    if (isAppBackground) {
        buffer_->SetActive(false, false);
    } else {
        buffer_->SetActive(true, false);
    }
    downloader->StopBufferring();
    return Status::OK;
}

void DashSegmentDownloader::SetDownloadRequest(std::shared_ptr<DownloadRequest> downloadRequest)
{
    std::unique_lock<std::shared_mutex> lock(downloadRequestMutex_);
    downloadRequest_ = std::move(downloadRequest);
}

std::shared_ptr<DownloadRequest> DashSegmentDownloader::GetDownloadRequest() const
{
    std::shared_lock<std::shared_mutex> lock(downloadRequestMutex_);
    return downloadRequest_;
}

bool DashSegmentDownloader::CheckDownloadRequest(const std::shared_ptr<DownloadRequest>& downloadRequest)
{
    return downloadRequest != nullptr && !downloadRequest->IsClosed();
}

std::shared_ptr<Downloader> DashSegmentDownloader::GetDownloader() const
{
    std::shared_lock<std::shared_mutex> lock(downloaderMutex_);
    return downloader_;
}

void DashSegmentDownloader::SetDownloader(std::shared_ptr<Downloader> downloader)
{
    std::shared_ptr<Downloader> oldDownloader;
    {
        std::unique_lock<std::shared_mutex> lock(downloaderMutex_);
        oldDownloader = std::move(downloader_);
        downloader_ = std::move(downloader);
    }
    // oldDownloader 在 downloaderMutex_ 释放后析构，避免析构链(~Downloader -> Close -> clientMutex_)
    // 与数据回调链(clientMutex_ -> SaveData -> downloaderMutex_)形成反向等待
}
}
}
}
}
