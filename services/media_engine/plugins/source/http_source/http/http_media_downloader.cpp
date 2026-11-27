/*
 * Copyright (c) 2024-2025 Huawei Device Co., Ltd.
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
#define HST_LOG_TAG "HttpMediaDownloader"

#include <arpa/inet.h>
#include <netdb.h>
#include <regex>
#include <climits>
#include <cmath>
#include <limits>
#include "http_media_downloader.h"
#include "utils/initial_stream_selection.h"
#include "network/network_typs.h"
#include "common/media_core.h"
#include "avcodec_trace.h"
#include "common/log.h"
#include "safe_arithmetic.h"
#include "utils/time_utils.h"
#include "plugin/plugin_time.h"
#include "http/dual_buffer_controller.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {
namespace {

// Safe upper bound for double-to-int64 conversion: 2^53 ≈ 9.0e15.
// double has 53-bit mantissa; beyond this value precision is lost.
constexpr double DOUBLE_TO_INT64_SAFE_MAX = 9.0e15;

#ifdef OHOS_LITE
constexpr size_t MIN_BUFFER_SIZE = 5 * 48 * 1024;
constexpr int WATER_LINE = MIN_BUFFER_SIZE / 30; // 30 WATER_LINE:8192
#else
constexpr size_t MIN_BUFFER_SIZE = 1 * 1024 * 1024;
constexpr int WATER_LINE = 8192; //  WATER_LINE:8192
#endif
constexpr size_t MAX_BUFFER_SIZE = 4 * 1024 * 1024;
constexpr uint64_t CURRENT_BIT_RATE = 1 * 1024 * 1024;
constexpr uint32_t SAMPLE_INTERVAL = 1000; // Sample time interval, ms
constexpr int START_PLAY_WATER_LINE = 128 * 1024;
constexpr int DATA_USAGE_INTERVAL = 300 * 1000;
constexpr double ZERO_THRESHOLD = 1e-9;
constexpr size_t PLAY_WATER_LINE = 5 * 1024;
constexpr size_t FLV_PLAY_WATER_LINE = 5 * 1024;
constexpr size_t DEFAULT_WATER_LINE_ABOVE = 12 * 10 * 1024;
constexpr int FIVE_MICROSECOND = 5;
constexpr int32_t ONE_HUNDRED_MILLISECOND = 100;
constexpr int32_t SAVE_DATA_LOG_FREQUENCY = 50;
constexpr int IS_DOWNLOAD_MIN_BIT = 100; // Determine whether it is downloading
constexpr uint32_t DURATION_CHANGE_AMOUNT_MILLISECOND = 500;
constexpr int32_t DEFAULT_BIT_RATE = 1638400;
constexpr int UPDATE_CACHE_STEP = 5 * 1024;
constexpr size_t MIN_WATER_LINE_ABOVE = 20 * 1024;
constexpr int32_t ONE_SECONDS = 1000; // ms
constexpr int32_t TWO_SECONDS = 2000; // ms
constexpr int32_t TEN_MILLISECONDS = 10;
constexpr float WATER_LINE_ABOVE_LIMIT_RATIO = 0.6;
constexpr float CACHE_LEVEL_1 = 0.5;
constexpr float DEFAULT_CACHE_TIME = 1;
constexpr size_t MAX_BUFFERING_TIME_OUT = 30 * 1000;
constexpr size_t MAX_BUFFERING_TIME_OUT_DELAY = 60 * 1000;
constexpr size_t MAX_WATER_LINE_ABOVE = 2 * 1024 * 1024;
constexpr uint32_t OFFSET_NOT_UPDATE_THRESHOLD = 8;
constexpr float DOWNLOAD_WATER_LINE_RATIO = 0.90;
constexpr uint64_t ALLOW_CLEAR_MIDDLE_DATA_MIN_SIZE = 400 * 1024;
constexpr size_t AUDIO_WATER_LINE_ABOVE = 16 * 1024;
constexpr uint32_t CLEAR_SAVE_DATA_SIZE = 200 * 1024;
constexpr size_t LARGE_OFFSET_SPAN_THRESHOLD = 2 * 1024 * 1024;
constexpr int32_t STATE_CHANGE_THRESHOLD = 2;
constexpr size_t LARGE_VIDEO_THRESHOLD = 3 * 1024 * 1024;
constexpr size_t BUFFER_REDUNDANCY = 1 * 1024 * 1024;
constexpr size_t IGNORE_BUFFERING_WITH_START_TIME_MS = 5000;
constexpr size_t IGNORE_BUFFERING_EXTRA_CACHE_BEYOND_MS = 300;
constexpr float FLV_AUTO_SELECT_SMOOTH_FACTOR = 0.8;
constexpr size_t FLV_AUTO_SELECT_TIME_GAP = 3;
constexpr uint32_t CHUNK_SIZE = 16 * 1024;
constexpr uint32_t BODY_MAX_SIZE = 100 * 1024 * 1024;
} // namespace

void HttpMediaDownloader::InitRingBuffer(size_t duration)
{
    uint64_t mulRes = 0;
    if (!SafeMul(static_cast<uint64_t>(CURRENT_BIT_RATE), static_cast<uint64_t>(duration), mulRes)) {
        mulRes = static_cast<uint64_t>(MAX_BUFFER_SIZE);
    }
    totalBufferSize_ = std::max(std::min(static_cast<size_t>(mulRes), MAX_BUFFER_SIZE), MIN_BUFFER_SIZE);
    MEDIA_LOG_I("HTTP InitRingBuffer, duration: %{public}zu, size: %{public}zu", duration, totalBufferSize_);
    ringBuffer_ = std::make_shared<RingBuffer>(totalBufferSize_);
    ringBuffer_->Init();
}

void HttpMediaDownloader::InitCacheBuffer(size_t duration)
{
    uint64_t mulRes = 0;
    if (!SafeMul(static_cast<uint64_t>(CURRENT_BIT_RATE), static_cast<uint64_t>(duration), mulRes)) {
        mulRes = static_cast<uint64_t>(MAX_BUFFER_SIZE);
    }
    totalBufferSize_ = std::max(std::min(static_cast<size_t>(mulRes), MAX_BUFFER_SIZE), MIN_BUFFER_SIZE);
    MEDIA_LOG_I("HTTP InitCacheBuffer, duration: %{public}zu, size: %{public}zu", duration, totalBufferSize_);
    cacheMediaBuffer_ = std::make_shared<CacheMediaChunkBufferImpl>();
    isCacheBufferInited_.store(cacheMediaBuffer_->Init(totalBufferSize_, CHUNK_SIZE));
    FALSE_RETURN_MSG(isCacheBufferInited_.load(), "HTTP CacheBufferInit error");
}

HttpMediaDownloader::HttpMediaDownloader(std::string url, uint32_t expectBufferDuration,
    std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader, std::optional<bool> isFlv)
{
    isFlvContent_ = isFlv.value_or(url.find(".flv") != std::string::npos);
    if (isFlvContent_) {
        isLive_.store(!isFlv.has_value());
        MEDIA_LOG_I("HTTP isflv.");
        isRingBuffer_ = true;
        if (sourceLoader != nullptr && sourceLoader->GetenableOfflineCache()) {
            sourceLoader->Close(-1);
        }
    }
    if (isRingBuffer_) {
        InitRingBuffer(expectBufferDuration);
    } else {
        InitCacheBuffer(expectBufferDuration);
    }
    isBuffering_.store(true);
    auto downloader = std::make_shared<Downloader>("http");
    if (sourceLoader != nullptr) {
        sourceLoader_ = sourceLoader;
        isLargeOffsetSpan_.store(true);
        downloader = std::make_shared<Downloader>("http", sourceLoader);
        MEDIA_LOG_I("HTTP app download.");
    }
    downloader->Init();
    SetDownloader(downloader);
    MEDIA_LOG_I("media=%{public}" PRIu64 " event=http_downloader_created downloader=%{public}" PRIu64,
        avcodecUniqueId_, downloader->GetUniqueId());

    timeoutInterval_ = MAX_BUFFERING_TIME_OUT;
    writeBitrateCaculator_ = std::make_shared<WriteBitrateCaculator>();
    steadyClock_.Reset();
    loopInterruptClock_.Reset();
    waterLineAbove_.store(PLAY_WATER_LINE);
    recordData_ = std::make_shared<RecordData>();
    dualBuffer_ = std::make_unique<DualBufferController>(this);
}

HttpMediaDownloader::~HttpMediaDownloader()
{
    MEDIA_LOG_I("%{public}" PRIu64 " ~HttpMediaDownloader dtor", avcodecUniqueId_);
    Close(false);
    FALSE_RETURN_MSG(reportInfo_ != nullptr, "reportInfo_ is nullptr");
    if (isLive_.load()) {
        reportInfo_->sourceType_ = static_cast<int8_t>(MediaAVCodec::DfxSourceType::HTTPLIVE);
    } else {
        reportInfo_->sourceType_ = static_cast<int8_t>(MediaAVCodec::DfxSourceType::HTTPVOD);
    }
    FALSE_RETURN_MSG(downloader_ != nullptr, "downloader_ is nullptr");
    reportInfo_->ca_ = downloader_->GetCertIssuerNames();
}

void HttpMediaDownloader::Init()
{
    MEDIA_LOG_D("%{public}" PRIu64 " Init", avcodecUniqueId_);
    downloadMetricsInfo_ = std::make_shared<DownloadMetricsInfo>();
    auto downloader = GetDownloader();
    if (downloader != nullptr) {
        downloader->SetDownloadCallback(downloadMetricsInfo_);
    }
}

void HttpMediaDownloader::SetSourceStatisticsDfx(
    std::shared_ptr<OHOS::MediaAVCodec::SourceStatisticsReportInfo> rpInfoPtr)
{
    reportInfo_ = rpInfoPtr;
}

std::string HttpMediaDownloader::GetContentType()
{
    auto downloader = GetDownloader();
    FALSE_RETURN_V(downloader != nullptr, "");
    MEDIA_LOG_I("In");
    return downloader->GetContentType();
}

void HttpMediaDownloader::SetDefaultStreamId(int32_t &videoStreamId, int32_t &audioStreamId, int32_t &subTitleStreamId)
{
    if (defaultStream_ == nullptr) {
        MEDIA_LOG_W("defaultStream_ is nullptr");
        return;
    }
    (void)audioStreamId;
    (void)subTitleStreamId;
    if (playMediaStreams_.empty()) {
        return;
    }
    if (videoStreamId != -1) {
        if (videoStreamId >= 0 && videoStreamId < static_cast<int32_t>(playMediaStreams_.size())) {
            defaultStream_ = playMediaStreams_[videoStreamId];
        }
        return;
    }
    for (size_t index = 0; index < playMediaStreams_.size(); index++) {
        if (playMediaStreams_[index] == nullptr) {
            MEDIA_LOG_W("playMediaStreams_ index: [%{public}u] is nullptr.", static_cast<uint32_t>(index));
            continue;
        }
        if (defaultStream_ != nullptr &&
            (playMediaStreams_[index]->url == defaultStream_->url &&
             playMediaStreams_[index]->width == defaultStream_->width &&
             playMediaStreams_[index]->height == defaultStream_->height &&
             playMediaStreams_[index]->bitrate == defaultStream_->bitrate)) {
            videoStreamId = static_cast<int32_t>(index);
        }
    }
}

std::shared_ptr<DownloadRequest> HttpMediaDownloader::CreateMediaDataRequest(const std::string& url,
    const std::map<std::string, std::string>& httpHeader)
{
    auto weakDownloader = weak_from_this();
    auto saveData = [weakDownloader] (uint8_t*&& data, uint32_t&& len, bool&& notBlock) -> uint32_t {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_V_MSG(shareDownloader != nullptr, 0u, "saveData, Http Media Downloader already destructed.");
        return shareDownloader->SaveData(std::forward<decltype(data)>(data), std::forward<decltype(len)>(len),
            std::forward<decltype(notBlock)>(notBlock));
    };
    auto downloadDoneCallback = [weakDownloader] (const std::string &url, const std::string& location) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "downloadDoneCb, Http Media Downloader already destructed.");
        shareDownloader->UpdateDownloadFinished(url, location);
    };
    auto realStatusCallback = BuildRealStatusCallback(weakDownloader);
    RequestInfo requestInfo;
    requestInfo.url = defaultStream_ != nullptr ? defaultStream_->url : url;
    requestInfo.httpHeader = httpHeader;
    auto downloadRequest = std::make_shared<DownloadRequest>(saveData, realStatusCallback, requestInfo);
    downloadRequest->SetDownloadDoneCb(downloadDoneCallback);
    downloadRequest->SetRequestType(RequestType::HTTP_MEDIA_DATA);
    downloadRequest->SetIsFlv(isFlvContent_);
    return downloadRequest;
}

bool HttpMediaDownloader::Open(const std::string& url, const std::map<std::string, std::string>& httpHeader)
{
    MEDIA_LOG_I("HTTP Open download in");
    url_ = url;
    httpHeader_ = httpHeader;
    dualBuffer_->SetUrlAndHeader(url_, httpHeader_);
    isDownloadFinish_.store(false);
    openTime_.store(steadyClock_.ElapsedMilliseconds());
    FALSE_RETURN_V(statusCallback_ != nullptr, false);
    auto downloadRequest = CreateMediaDataRequest(url, httpHeader);
    if (hasInheritedHeader_)
    {
        // Stash the probe session's header snapshot on the formal request. It is applied only
        // when body data proves this session is headerless (legacy MediaSourceLoader demo:
        // RespondData without RespondHeader); a session that receives its own header keeps the
        // stash dormant, so real headers are never blocked or distorted.
        downloadRequest->PreSeedHeaderInfo(inheritedHeaderSnapshot_);
    }
    auto downloader = GetDownloader();
    if (downloader)
    {
        downloader->Download(downloadRequest, -1); // -1
    }
    SetDownloadRequest(downloadRequest);
    if (isRingBuffer_)
    {
        ringBuffer_->SetMediaOffset(0);
    }

    writeBitrateCaculator_->StartClock();
    if (downloader)
    {
        downloader->Start();
    }
    return true;
}

StatusCallbackFunc HttpMediaDownloader::BuildRealStatusCallback(
    const std::weak_ptr<HttpMediaDownloader>& weakDownloader)
{
    return [weakDownloader] (DownloadStatus&& status, std::shared_ptr<Downloader>& downloader,
        std::shared_ptr<DownloadRequest>& request) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "realStatusCb, Http Media Downloader already destructed.");
        auto localDownloader = shareDownloader->GetDownloader();
        FALSE_RETURN_MSG(localDownloader != nullptr, "localDownloader already destructed.");
        shareDownloader->statusCallback_(status, localDownloader, std::forward<decltype(request)>(request));
    };
}

void HttpMediaDownloader::Close(bool isAsync)
{
    if (isRingBuffer_) {
        ringBuffer_->SetActive(false);
    }
    isInterrupt_.store(true);
    dualBuffer_->Close(isAsync);
    auto downloader = GetDownloader();
    if (downloader) {
        downloader->Stop(isAsync);
    }
    cvReadWrite_.NotifyOne();
    if (!isDownloadFinish_.load()) {
        int64_t nowTime = steadyClock_.ElapsedMilliseconds();
        double downloadTime = (static_cast<double>(nowTime) - static_cast<double>(startDownloadTime_.load())) / S_2_MS;
        if (downloadTime > ZERO_THRESHOLD) {
            avgDownloadSpeed_ = totalBits_.load() / downloadTime;
        }
        MEDIA_LOG_D("HTTP Download close, average download speed: " PUBLIC_LOG_D32 " bit/s",
            static_cast<int32_t>(avgDownloadSpeed_));
        MEDIA_LOG_D("HTTP Download close, data usage: " PUBLIC_LOG_U64 " bits in " PUBLIC_LOG_D64 "ms",
            totalBits_.load(), static_cast<int64_t>(downloadTime * S_2_MS));
    }
}

void HttpMediaDownloader::Pause()
{
    if (isRingBuffer_) {
        bool cleanData = GetSeekable() != Seekable::SEEKABLE;
        ringBuffer_->SetActive(false, cleanData);
    }
    isInterrupt_.store(true);
    auto downloader = GetDownloader();
    if (downloader) {
        downloader->Pause();
    }
    cvReadWrite_.NotifyOne();
}

void HttpMediaDownloader::Resume()
{
    if (isRingBuffer_) {
        ringBuffer_->SetActive(true);
    }
    isInterrupt_.store(false);
    auto downloader = GetDownloader();
    if (downloader) {
        downloader->Resume();
    }
    cvReadWrite_.NotifyOne();
}

void HttpMediaDownloader::UpdateDownloadFinished(const std::string &url, const std::string& location)
{
    (void) url;
    (void) location;
    auto downloadRequest = GetDownloadRequest();
    if (downloadRequest != nullptr && downloadRequest->IsEos()) {
        int64_t mulRes = 0;
        if (SafeMul(downloadRequest->GetFileContentLengthNoWait(), static_cast<int64_t>(BYTES_TO_BIT), mulRes) &&
            totalBits_.load() >= static_cast<uint64_t>(mulRes)) {
            isDownloadFinish_.store(true);
        }
    }
    int64_t nowTime = steadyClock_.ElapsedMilliseconds();
    double downloadTime = (nowTime - startDownloadTime_.load()) * 1.0 / S_2_MS;
    if (downloadTime > ZERO_THRESHOLD) {
        avgDownloadSpeed_ = totalBits_.load() / downloadTime;
    }
    MEDIA_LOG_I("HTTP Download done, data usage: " PUBLIC_LOG_U64 " bits in %{public}.0lfms, "
        "average download speed: %{public}.0lf bits/s", totalBits_.load(),
        downloadTime * S_2_MS, avgDownloadSpeed_);
    HandleBuffering();
}

void HttpMediaDownloader::OnClientErrorEvent()
{
    auto callback = callback_.lock();
    if (callback != nullptr) {
        MEDIA_LOG_I("HTTP Read time out, OnEvent");
        callback->OnEvent({PluginEventType::CLIENT_ERROR, {NetworkClientErrorCode::ERROR_TIME_OUT}, "read"});
        isTimeoutErrorNotified_.store(true);
    }
}

bool HttpMediaDownloader::HandleBuffering()
{
    auto callback = callback_.lock();
    if (IsNeedBufferForPlaying()) {
        return false;
    }
    auto downloadRequest = GetDownloadRequest();
    if (!isBuffering_.load() || downloadRequest == nullptr || downloadRequest->IsChunkedVod()) {
        return false;
    }
    size_t fileContentLen = static_cast<size_t>(downloadRequest->GetFileContentLength());
    if (fileContentLen > readOffset_) {
        size_t fileRemain = fileContentLen - readOffset_;
        waterLineAbove_.store(std::min(fileRemain, waterLineAbove_.load()));
    }

    UpdateWaterLineAbove();
    UpdateCachedPercent(BufferingInfoType::BUFFERING_PERCENT);
    HandleWaterline();
    if (!isBuffering_.load() && isFirstFrameArrived_.load() && callback != nullptr) {
        MEDIA_LOG_I("HTTP CacheData onEvent BUFFERING_END, bufferSize: " PUBLIC_LOG_U64 ", waterLineAbove_: "
            PUBLIC_LOG_ZU ", isBuffering: " PUBLIC_LOG_D32 ", canWrite: " PUBLIC_LOG_D32 " readOffset: "
            PUBLIC_LOG_ZU " writeOffset: " PUBLIC_LOG_ZU, GetCurrentBufferSize(), waterLineAbove_.load(),
            isBuffering_.load(), canWrite_.load(), readOffset_.load(), writeOffset_.load());
        UpdateCachedPercent(BufferingInfoType::BUFFERING_END);
    }
    return isBuffering_.load();
}

void HttpMediaDownloader::HandleWaterline()
{
    AutoLock lk(bufferingEndMutex_);
    if (!canWrite_.load()) {
        MEDIA_LOG_I("HTTP canWrite_ false");
        isBuffering_.store(false);
    }
    size_t currentWaterLine = waterLineAbove_.load();
    size_t currentOffset = readOffset_;
    bool bufferEnough = false;
    {
        AutoLock lock(initCacheMutex_);
        if (initCacheSize_.load() != -1) {
            currentWaterLine = static_cast<size_t>(initCacheSize_.load());
            currentOffset = static_cast<size_t>(expectOffset_.load());
            MEDIA_LOG_I("currentOffset:" PUBLIC_LOG_ZU, currentOffset);
        }
        if (GetCurrentBufferSize() >= currentWaterLine || HandleBreak()) {
            MEDIA_LOG_I("HTTP Buffer is enough, bufferSize:" PUBLIC_LOG_U64 " waterLineAbove: " PUBLIC_LOG_ZU
                " avgDownloadSpeed: " PUBLIC_LOG_F, GetCurrentBufferSize(), currentWaterLine, avgDownloadSpeed_);
            MEDIA_LOG_I("initCacheSize_: " PUBLIC_LOG_D32, static_cast<int32_t>(initCacheSize_.load()));
            isBuffering_.store(false);
            bufferEnough = true;
        }
    }
    // Send event outside both initCacheMutex_ and bufferingEndMutex_ critical sections.
    if (bufferEnough && initCacheSize_.load() != -1) {
        auto callback = callback_.lock();
        if (callback) {
            callback->OnEvent({PluginEventType::INITIAL_BUFFER_SUCCESS,
                                    {BufferingInfoType::BUFFERING_END}, "end"});
            MEDIA_LOG_I("initCacheSize_: " PUBLIC_LOG_D32, static_cast<int32_t>(initCacheSize_.load()));
            initCacheSize_.store(-1);
            expectOffset_.store(-1);
        }
    }
    if (!isBuffering_.load()) {
        MEDIA_LOG_I("HandleBuffering bufferingEndCond NotifyAll.");
        bufferingEndCond_.NotifyAll();
    }
}

bool HttpMediaDownloader::IsStartDurationOfFlvMultiStream()
{
    return isRingBuffer_ && playMediaStreams_.size() > 0 &&
        (steadyClock_.ElapsedMilliseconds() - openTime_.load()) < IGNORE_BUFFERING_WITH_START_TIME_MS;
}

bool HttpMediaDownloader::CheckFirstFrameBuffering(unsigned int& wantReadLength)
{
    wantReadLength = std::min(static_cast<uint32_t>(totalBufferSize_ * WATER_LINE_ABOVE_LIMIT_RATIO), wantReadLength);
    if (GetCurrentBufferSize() >= wantReadLength || HandleBreak()) {
        return false;
    }
    waterLineAbove_.store(wantReadLength);
    MEDIA_LOG_I("HTTP StartBufferingCheck, set waterline: " PUBLIC_LOG_U32, wantReadLength);
    return true;
}

size_t HttpMediaDownloader::CalcCacheWaterLine(unsigned int wantReadLength)
{
    size_t cacheWaterLine = std::max(static_cast<size_t>(wantReadLength), PLAY_WATER_LINE);
    if (isRingBuffer_) {
        cacheWaterLine = std::max(static_cast<size_t>(wantReadLength), FLV_PLAY_WATER_LINE);
    }
    auto downloadRequest = GetDownloadRequest();
    int64_t fileContentLen = downloadRequest ? downloadRequest->GetFileContentLength() : 0;
    if (fileContentLen > 0) {
        uint64_t uContentLen = static_cast<uint64_t>(fileContentLen);
        if (uContentLen > readOffset_) {
            uint64_t uRemain = uContentLen - readOffset_;
            if (uRemain < cacheWaterLine) {
                cacheWaterLine = static_cast<size_t>(uRemain);
            }
        }
    }
    return cacheWaterLine;
}

bool HttpMediaDownloader::StartBufferingCheck(unsigned int& wantReadLength)
{
    // Read-only atomics + request snapshot; tolerate slightly stale value to keep
    // CalcCacheWaterLine (which may block on header cv) outside the lock.
    size_t cacheWaterLine = CalcCacheWaterLine(wantReadLength);
    AutoLock lk(savedataMutex_);
    if (!isFirstFrameArrived_.load() || IsStartDurationOfFlvMultiStream()) {
        return CheckFirstFrameBuffering(wantReadLength);
    }
    if (HandleBreak() || isBuffering_.load()) {
        return false;
    }
    if (!isRingBuffer_ && cacheMediaBuffer_ != nullptr && !isLargeOffsetSpan_.load() &&
        cacheMediaBuffer_->IsReadSplit(readOffset_.load()) && isNeedClearHasRead_.load()) {
        MEDIA_LOG_I("HTTP IsReadSplit, StartBuffering return, readOffset_.load() " PUBLIC_LOG_ZU, readOffset_.load());
        wantReadLength = std::min(static_cast<uint64_t>(wantReadLength), GetCurrentBufferSize());
        return false;
    }
    if (isRingBuffer_ && extraCache_ >= IGNORE_BUFFERING_EXTRA_CACHE_BEYOND_MS) {
        return false;
    }
    auto currentBufferSize = GetCurrentBufferSize();
    return !(currentBufferSize >= cacheWaterLine || currentBufferSize >= wantReadLength);
}

bool HttpMediaDownloader::StartBuffering(unsigned int& wantReadLength)
{
    MEDIA_LOG_D("HTTP StartBuffering in.");
    if (!StartBufferingCheck(wantReadLength)) {
        return false;
    }

    if (isNeedResume_.load()) {
        isNeedResume_.store(false);
        totalConsumeSize_ = 0;
        auto downloader = GetDownloader();
        if (downloader) {
            downloader->Resume();
        }
        if (!StartBufferingCheck(wantReadLength)) {
            return false;
        }
    }

    if (!canWrite_.load()) { // Clear cacheBuffer when we can neither read nor write.
        MEDIA_LOG_I("HTTP ClearCacheBuffer.");
        ClearCacheBuffer();
        canWrite_.store(true);
    }
    if (IsStartDurationOfFlvMultiStream()) {
        return false;
    }
    isBuffering_.store(true);
    if (!isFirstFrameArrived_.load()) {
        return true;
    }
    if (callback_.lock() != nullptr) {
        MEDIA_LOG_I("HTTP CacheData OnEvent BUFFERING_START, waterLineAbove: " PUBLIC_LOG_ZU " bufferSize "
            PUBLIC_LOG_U64 " readOffset: " PUBLIC_LOG_ZU " writeOffset: " PUBLIC_LOG_ZU, waterLineAbove_.load(),
            GetCurrentBufferSize(), readOffset_.load(), writeOffset_.load());
    }
    UpdateCachedPercent(BufferingInfoType::BUFFERING_START);
    return true;
}

Status HttpMediaDownloader::ReadRingBuffer(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    auto downloadRequest = GetDownloadRequest();
    FALSE_RETURN_V(downloadRequest != nullptr, Status::ERROR_UNKNOWN);
    size_t fileContentLength = static_cast<size_t>(downloadRequest->GetFileContentLength());
    uint64_t mediaOffset = ringBuffer_->GetMediaOffset();
    if (fileContentLength > mediaOffset) {
        uint64_t remain = fileContentLength - mediaOffset;
        readDataInfo.wantReadLength_ = remain < readDataInfo.wantReadLength_ ? remain :
            readDataInfo.wantReadLength_;
    }
    readDataInfo.realReadLength_ = 0;
    wantedReadLength_.store(static_cast<size_t>(readDataInfo.wantReadLength_));
    while (ringBuffer_->GetSize() < readDataInfo.wantReadLength_ && !isInterruptNeeded_.load()) {
        readDataInfo.isEos_ = downloadRequest->IsEos();
        if (readDataInfo.isEos_) {
            return CheckIsEosRingBuffer(buff, readDataInfo);
        }
        bool isClosed = downloadRequest->IsClosed();
        if (isClosed && ringBuffer_->GetSize() == 0) {
            MEDIA_LOG_I("HttpMediaDownloader read return, isClosed: " PUBLIC_LOG_D32, isClosed);
            readDataInfo.realReadLength_ = 0;
            return Status::END_OF_STREAM;
        }
        Task::SleepInTask(FIVE_MICROSECOND);
    }
    if (isInterruptNeeded_.load()) {
        readDataInfo.realReadLength_ = 0;
        return Status::END_OF_STREAM;
    }
    readDataInfo.realReadLength_ = ringBuffer_->ReadBuffer(buff, readDataInfo.wantReadLength_, 2);  // wait 2 times
    MEDIA_LOG_D("HTTP ReadRingBuffer: wantReadLength " PUBLIC_LOG_D32 ", realReadLength " PUBLIC_LOG_D32 ", isEos "
                 PUBLIC_LOG_D32, readDataInfo.wantReadLength_, readDataInfo.realReadLength_, readDataInfo.isEos_);
    return Status::OK;
}

Status HttpMediaDownloader::ReadCacheBufferLoop(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    auto downloadRequest = GetDownloadRequest();
    FALSE_RETURN_V(downloadRequest != nullptr, Status::ERROR_UNKNOWN);
    readDataInfo.isEos_ = downloadRequest->IsEos();
    if (readDataInfo.isEos_ || GetDownloadErrorState()) {
        return CheckIsEosCacheBuffer(buff, readDataInfo);
    }
    bool isClosed = downloadRequest->IsClosed();
    if (isClosed && cacheMediaBuffer_->GetBufferSize(readOffset_.load()) == 0) {
        MEDIA_LOG_I("Http read return, isClosed: " PUBLIC_LOG_D32, isClosed);
        readDataInfo.realReadLength_ = 0;
        return Status::END_OF_STREAM;
    }
    return Status::ERROR_UNKNOWN;
}

Status HttpMediaDownloader::ReadCacheBuffer(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    size_t remain = cacheMediaBuffer_->GetBufferSize(readOffset_.load());
    MediaAVCodec::AVCodecTrace trace("HttpMediaDownloader::Read, readOffset: " + std::to_string(readOffset_.load()) +
        ", expectedLen: " + std::to_string(readDataInfo.wantReadLength_) + ", bufferSize: " + std::to_string(remain));
    MEDIA_LOG_D("HTTP Read in: wantReadLength " PUBLIC_LOG_D32 " readOffset_ " PUBLIC_LOG_ZU " bufferSize: "
        PUBLIC_LOG_ZU, readDataInfo.wantReadLength_, readOffset_.load(), remain);
    size_t hasReadSize = 0;
    wantedReadLength_.store(static_cast<size_t>(readDataInfo.wantReadLength_));
    int64_t loopStartTime = loopInterruptClock_.ElapsedSeconds();
    while (hasReadSize < readDataInfo.wantReadLength_ && !isInterruptNeeded_.load()) {
        if (CheckLoopTimeout(loopStartTime)) {
            break;
        }
        Status tempStatus = ReadCacheBufferLoop(buff, readDataInfo);
        if (tempStatus != Status::ERROR_UNKNOWN) {
            return tempStatus;
        }
        auto size = cacheMediaBuffer_->Read(buff + hasReadSize, readOffset_.load() + hasReadSize,
                                            readDataInfo.wantReadLength_ - hasReadSize);
        if (size == 0) {
            Task::SleepInTask(FIVE_MICROSECOND); // 5
        } else {
            hasReadSize += size;
        }
    }
    if (hasReadSize > 0 || (!isLargeOffsetSpan_.load() && !isNeedClearHasRead_.load())) {
        canWrite_.store(true);
    }
    if (isInterruptNeeded_.load()) {
        readDataInfo.realReadLength_ = hasReadSize;
        return Status::END_OF_STREAM;
    }
    readDataInfo.realReadLength_ = hasReadSize;
    readOffset_.fetch_add(hasReadSize);
    isMinAndMaxOffsetUpdate_.store(false);
    isSeekWait_.store(false);
    timeoutInterval_ = MAX_BUFFERING_TIME_OUT;
    MEDIA_LOG_D("HTTP Read Success: wantReadLength " PUBLIC_LOG_D32 ", realReadLength " PUBLIC_LOG_D32 ", isEos "
        PUBLIC_LOG_D32 " readOffset_ " PUBLIC_LOG_ZU, readDataInfo.wantReadLength_,
        readDataInfo.realReadLength_, readDataInfo.isEos_, readOffset_.load());
    return Status::OK;
}

void HttpMediaDownloader::HandleDownloadWaterLine()
{
    auto downloader = GetDownloader();
    if (downloader == nullptr || !isFirstFrameArrived_.load() || isBuffering_.load() || isLargeOffsetSpan_.load()) {
        MEDIA_LOG_D("HTTP trace waterLine skipped: downloader=%{public}d firstFrame=%{public}d "
            "isBuffering=%{public}d largeSpan=%{public}d canWrite=%{public}d",
            static_cast<int32_t>(downloader != nullptr), static_cast<int32_t>(isFirstFrameArrived_.load()),
            static_cast<int32_t>(isBuffering_.load()), static_cast<int32_t>(isLargeOffsetSpan_.load()),
            static_cast<int32_t>(canWrite_.load()));
        return;
    }
    if (!isNeedClearHasRead_.load() || sourceLoader_ != nullptr) {
        MEDIA_LOG_D("HTTP trace waterLine skipped: needClearHasRead=%{public}d sourceLoader=%{public}d "
            "canWrite=%{public}d", static_cast<int32_t>(isNeedClearHasRead_.load()),
            static_cast<int32_t>(sourceLoader_ != nullptr), static_cast<int32_t>(canWrite_.load()));
        return;
    }
    uint64_t freeSize = cacheMediaBuffer_->GetFreeSize();
    size_t cachedDataSize = static_cast<size_t>(totalBufferSize_) > freeSize ?
                                static_cast<size_t>(totalBufferSize_) - freeSize : 0;
    size_t downloadWaterLine = static_cast<size_t>(DOWNLOAD_WATER_LINE_RATIO *
        static_cast<float>(totalBufferSize_));
    if (canWrite_.load()) {
        if (cachedDataSize >= downloadWaterLine) {
            canWrite_.store(false);
            MEDIA_LOG_I("HTTP downloadWaterLine above, stop write, downloadWaterLine: " PUBLIC_LOG_ZU
                " cachedDataSize: " PUBLIC_LOG_ZU, downloadWaterLine, cachedDataSize);
        }
    } else {
        if (cachedDataSize < downloadWaterLine) {
            canWrite_.store(true);
            MEDIA_LOG_I("HTTP downloadWaterLine below, resume write, downloadWaterLine: " PUBLIC_LOG_ZU
                " cachedDataSize: " PUBLIC_LOG_ZU, downloadWaterLine, cachedDataSize);
        }
    }
}

void HttpMediaDownloader::CheckDownloadPos(unsigned int wantReadLength)
{
    size_t writeOffsetTmp = writeOffset_.load();
    uint64_t remain = GetCurrentBufferSize();
    bool guardA =
        !isLargeOffsetSpan_.load() && cacheMediaBuffer_->IsReadSplit(readOffset_.load()) && isNeedClearHasRead_.load();
    bool guardB = isSeekWait_.load() && canWrite_.load();
    MEDIA_LOG_D("HTTP trace CheckDownloadPos: readOffset=%{public}zu writeOffset=%{public}zu remain="
        PUBLIC_LOG_U64 " want=%{public}u guardA=%{public}d guardB=%{public}d largeSpan=%{public}d "
        "seekWait=%{public}d canWrite=%{public}d acceptRange=%{public}d", readOffset_.load(), writeOffsetTmp, remain,
        wantReadLength, static_cast<int32_t>(guardA), static_cast<int32_t>(guardB),
        static_cast<int32_t>(isLargeOffsetSpan_.load()), static_cast<int32_t>(isSeekWait_.load()),
        static_cast<int32_t>(canWrite_.load()), static_cast<int32_t>(isServerAcceptRange_.load()));
    if (guardA || guardB) {
        MEDIA_LOG_I("HTTP CheckDownloadPos return, IsReadSplit.");
        return;
    }
    if (remain < wantReadLength && isServerAcceptRange_.load() &&
        (writeOffsetTmp < readOffset_.load() || writeOffsetTmp > readOffset_.load() + remain)) {
        MEDIA_LOG_I("HTTP CheckDownloadPos, change download pos.");
        ChangeDownloadPos(remain > 0);
    }
}

Status HttpMediaDownloader::HandleRingBuffer(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    bool isNeedErrorAgain = GetCurrentBufferSize() <= 0;
    auto downloadRequest = GetDownloadRequest();
    FALSE_RETURN_V_MSG(downloadRequest != nullptr, Status::ERROR_AGAIN, "downloadRequest is nullptr");
    if (isBuffering_.load() && CheckBufferingOneSeconds() && !downloadRequest->IsChunkedVod() && isNeedErrorAgain) {
        MEDIA_LOG_I("HTTP Return error again.");
        return Status::ERROR_AGAIN;
    }
    if (StartBuffering(readDataInfo.wantReadLength_) && isNeedErrorAgain) {
        MEDIA_LOG_I("HTTP Return error again.");
        return Status::ERROR_AGAIN;
    }
    return ReadRingBuffer(buff, readDataInfo);
}

Status HttpMediaDownloader::HandleCacheBuffer(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    auto downloadRequest = GetDownloadRequest();
    FALSE_RETURN_V_MSG(downloadRequest != nullptr, Status::ERROR_AGAIN, "downloadRequest is nullptr");
    MEDIA_LOG_D("HTTP trace HandleCacheBuffer: readOffset=%{public}zu writeOffset=%{public}zu buffer="
        PUBLIC_LOG_U64 " want=%{public}u canWrite=%{public}d isBuffering=%{public}d seekWait=%{public}d "
        "largeSpan=%{public}d "
        "minMaxUpdated=%{public}d maxCnt=%{public}d minCnt=%{public}d stateChange=%{public}d chunkedVod=%{public}d",
        readOffset_.load(), writeOffset_.load(), GetCurrentBufferSize(), readDataInfo.wantReadLength_,
        static_cast<int32_t>(canWrite_.load()), static_cast<int32_t>(isBuffering_.load()),
        static_cast<int32_t>(isSeekWait_.load()), static_cast<int32_t>(isLargeOffsetSpan_.load()),
        static_cast<int32_t>(isMinAndMaxOffsetUpdate_.load()), maxOffsetNotUpdateCount_,
        minOffsetNotUpdateCount_, stateChangeCount_, static_cast<int32_t>(downloadRequest->IsChunkedVod()));
    bool bufferingWait = isBuffering_.load() && canWrite_.load();
    bool stillBuffering = bufferingWait ? CheckBufferingOneSeconds() : false;
    if (bufferingWait) {
        MEDIA_LOG_D("HTTP trace fast-branch: isBuffering=%{public}d canWrite=%{public}d stillBuffering=%{public}d"
            " chunkedVod=%{public}d", static_cast<int32_t>(isBuffering_.load()),
            static_cast<int32_t>(canWrite_.load()), static_cast<int32_t>(stillBuffering),
            static_cast<int32_t>(downloadRequest->IsChunkedVod()));
    }
    if (bufferingWait && stillBuffering && !downloadRequest->IsChunkedVod()) {
        MEDIA_LOG_I("HTTP Return error again.");
        return Status::ERROR_AGAIN;
    }
    UpdateMinAndMaxReadOffset();
    CheckDownloadPos(readDataInfo.wantReadLength_);
    ClearHasReadBuffer();
    if (StartBuffering(readDataInfo.wantReadLength_)) {
        MEDIA_LOG_I("HTTP Return error again.");
        return Status::ERROR_AGAIN;
    }
    Status res = ReadCacheBuffer(buff, readDataInfo);

    if (isNeedResume_.load() && readDataInfo.realReadLength_ > 0) {
        totalConsumeSize_ += readDataInfo.realReadLength_;
        if (totalConsumeSize_ > DEFAULT_WATER_LINE_ABOVE) {
            isNeedResume_.store(false);
            totalConsumeSize_ = 0;
            auto downloader = GetDownloader();
            if (downloader) {
                downloader->Resume();
            }
            MEDIA_LOG_D("HTTP downloader resume.");
        }
    }

    HandleDownloadWaterLine();
    return res;
}

void HttpMediaDownloader::WaitCacheBufferInit()
{
    if (cacheMediaBuffer_ == nullptr || !isCacheBufferInited_.load()) {
        AutoLock lock(sleepMutex_);
        if (cacheMediaBuffer_ == nullptr || !isCacheBufferInited_.load()) {
            MEDIA_LOG_I("HTTP wait for CacheBufferInit begin " PUBLIC_LOG_D32, isCacheBufferInited_.load());
            sleepCond_.WaitFor(lock, MAX_BUFFERING_TIME_OUT, [this]() {
                return isInterruptNeeded_.load() || isCacheBufferInited_.load();
            });
            MEDIA_LOG_I("HTTP wait for CacheBufferInit end " PUBLIC_LOG_D32, isCacheBufferInited_.load());
        }
    }
}

Status HttpMediaDownloader::ReadDelegate(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    if (isRingBuffer_) {
        FALSE_RETURN_V_MSG(ringBuffer_ != nullptr, Status::END_OF_STREAM, "ringBuffer_ = nullptr");
        FALSE_RETURN_V_MSG(!isInterruptNeeded_.load(), Status::END_OF_STREAM, "isInterruptNeeded");
        FALSE_RETURN_V_MSG(readDataInfo.wantReadLength_ > 0, Status::END_OF_STREAM, "wantReadLength_ <= 0");
        return HandleRingBuffer(buff, readDataInfo);
    } else {
        WaitCacheBufferInit();
        FALSE_RETURN_V_MSG(!isInterruptNeeded_.load(), Status::END_OF_STREAM, "isInterruptNeeded");
        FALSE_RETURN_V_MSG(isCacheBufferInited_.load(), Status::END_OF_STREAM, "CacheBufferInit fail");
        FALSE_RETURN_V_MSG(readDataInfo.wantReadLength_ > 0, Status::END_OF_STREAM, "wantReadLength_ <= 0");
        if (dualBuffer_->IsActive()) {
            return dualBuffer_->Read(buff, readDataInfo);
        }
        return HandleCacheBuffer(buff, readDataInfo);
    }
}

Status HttpMediaDownloader::Read(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    uint64_t now = static_cast<uint64_t>(steadyClock_.ElapsedMilliseconds());
    readTime_.store(now);
    auto ret = ReadDelegate(buff, readDataInfo);
    readTotalBytes_ += readDataInfo.realReadLength_;
    if (now > lastReadCheckTime_ && now - lastReadCheckTime_ > SAMPLE_INTERVAL) {
        readRecordDuringTime_ = now - lastReadCheckTime_;   // ms
        float readDuration = static_cast<float>(readRecordDuringTime_) / S_2_MS; // s
        if (readDuration > ZERO_THRESHOLD) {
            uint64_t mulRes = 0;
            if (!SafeMul(static_cast<uint64_t>(readTotalBytes_), BYTES_TO_BIT, mulRes)) {
                mulRes = 0;
            }
            float readSpeed = static_cast<float>(mulRes) / readDuration;
            readBitrate_.store(readSpeed > 0 ? static_cast<uint64_t>(readSpeed) : 0);     // bps
            currentBitRate_.store(readSpeed > 0 ? static_cast<int32_t>(readSpeed) : currentBitRate_.load());     // bps
            uint64_t curBufferSize = GetCurrentBufferSize();
            MEDIA_LOG_D("HTTP Current read speed: " PUBLIC_LOG_D32 " Kbit/s,Current buffer size: " PUBLIC_LOG_U64
            " KByte", static_cast<int32_t>(readSpeed / 1024), curBufferSize / 1024);
            MediaAVCodec::AVCodecTrace trace("HttpMediaDownloader::Read, read speed: " +
                std::to_string(readSpeed) + " bit/s, bufferSize: " + std::to_string(curBufferSize) + " Byte");
            readTotalBytes_ = 0;
        }
        lastReadCheckTime_ = now;
        readRecordDuringTime_ = 0;
    }
    return ret;
}

Status HttpMediaDownloader::CheckIsEosRingBuffer(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    if (ringBuffer_->GetSize() == 0) {
        MEDIA_LOG_I("HTTP read return, isEos: " PUBLIC_LOG_D32, readDataInfo.isEos_);
        return readDataInfo.realReadLength_ == 0 ? Status::END_OF_STREAM : Status::OK;
    } else {
        readDataInfo.realReadLength_ = ringBuffer_->ReadBuffer(buff, readDataInfo.wantReadLength_, 2); // 2
        return Status::OK;
    }
}

Status HttpMediaDownloader::CheckIsEosCacheBuffer(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    if (cacheMediaBuffer_->GetBufferSize(readOffset_.load()) == 0) {
        MEDIA_LOG_I("HTTP read return, isEos: " PUBLIC_LOG_D32, readDataInfo.isEos_);
        if (readDataInfo.realReadLength_ > 0 && isLargeOffsetSpan_.load()) {
            canWrite_.store(true);
        }
        return readDataInfo.realReadLength_ == 0 ? Status::END_OF_STREAM : Status::OK;
    } else {
        readDataInfo.realReadLength_ = cacheMediaBuffer_->Read(buff, readOffset_.load(), readDataInfo.wantReadLength_);
        readOffset_.fetch_add(static_cast<size_t>(readDataInfo.realReadLength_));
        if (isLargeOffsetSpan_.load()) {
            canWrite_.store(true);
        }
        isMinAndMaxOffsetUpdate_.store(false);
        isSeekWait_.store(false);
        MEDIA_LOG_D("HTTP read return, isEos: " PUBLIC_LOG_D32, readDataInfo.isEos_);
        return Status::OK;
    }
}

bool HttpMediaDownloader::SeekRingBuffer(int64_t offset)
{
    FALSE_RETURN_V(ringBuffer_ != nullptr, false);
    MEDIA_LOG_I("HTTP Seek in, buffer size " PUBLIC_LOG_ZU ", offset " PUBLIC_LOG_D64, ringBuffer_->GetSize(), offset);
    if (ringBuffer_->Seek(offset)) {
        MEDIA_LOG_I("HTTP ringBuffer_ seek success.");
        return true;
    }
    ringBuffer_->SetActive(false); // First clear buffer, avoid no available buffer then task pause never exit.
    auto downloader = GetDownloader();
    FALSE_RETURN_V(downloader != nullptr, false);
    downloader->Pause();
    ringBuffer_->Clear();
    ringBuffer_->SetActive(true);
    bool result = downloader->Seek(offset);
    if (result) {
        ringBuffer_->SetMediaOffset(offset);
    } else {
        MEDIA_LOG_D("HTTP Seek failed");
    }
    downloader->Resume();
    return result;
}

void HttpMediaDownloader::UpdateOffsetThresholds(uint64_t readOffsetTmp)
{
    if (maxReadOffset_ < readOffsetTmp) {
        maxReadOffset_ = readOffsetTmp;
        maxOffsetNotUpdateCount_ = 0;
    } else {
        maxOffsetNotUpdateCount_++;
    }
    if (maxOffsetNotUpdateCount_ > OFFSET_NOT_UPDATE_THRESHOLD) {
        maxReadOffset_ = readOffsetTmp;
        minReadOffset_ = readOffsetTmp;
        maxOffsetNotUpdateCount_ = 0;
    }
    if (readOffsetTmp < maxReadOffset_ && readOffsetTmp > minReadOffset_) {
        minReadOffset_ = readOffsetTmp;
        minOffsetNotUpdateCount_ = 0;
    } else {
        minOffsetNotUpdateCount_++;
    }
    if (minOffsetNotUpdateCount_ > OFFSET_NOT_UPDATE_THRESHOLD) {
        minReadOffset_ = readOffsetTmp;
        minOffsetNotUpdateCount_ = 0;
    }
    minReadOffset_ = std::min(minReadOffset_, readOffsetTmp);
    minReadOffset_ = std::min(minReadOffset_, maxReadOffset_);
    isMinAndMaxOffsetUpdate_.store(true);
    uint64_t span = maxReadOffset_ > minReadOffset_ ? maxReadOffset_ - minReadOffset_ : 0;
    if (span > LARGE_OFFSET_SPAN_THRESHOLD) {
        isLargeOffsetSpan_.store(true);
        cacheMediaBuffer_->SetIsLargeOffsetSpan(true);
        canWrite_.store(true);
    } else if (stateChangeCount_ <= STATE_CHANGE_THRESHOLD) {
        isLargeOffsetSpan_.store(false);
        cacheMediaBuffer_->SetIsLargeOffsetSpan(false);
        stateChangeCount_++;
    }
    MEDIA_LOG_D("HTTP trace UpdateOffsetThresholds: readOffset=" PUBLIC_LOG_U64 " min=" PUBLIC_LOG_U64
        " max=" PUBLIC_LOG_U64 " span=" PUBLIC_LOG_U64 " maxCnt=%{public}d minCnt=%{public}d "
        "largeSpan=%{public}d stateChange=%{public}d canWrite=%{public}d", readOffsetTmp, minReadOffset_,
        maxReadOffset_, span, maxOffsetNotUpdateCount_, minOffsetNotUpdateCount_,
        isLargeOffsetSpan_.load(), stateChangeCount_, canWrite_.load());
}

void HttpMediaDownloader::UpdateMinAndMaxReadOffset()
{
    bool needClear = false;
    {
        std::lock_guard<std::mutex> lock(offsetMutex_);
        if ((!isLargeOffsetSpan_.load() && isMinAndMaxOffsetUpdate_) ||
            !isNeedClearHasRead_.load() || sourceLoader_ != nullptr) {
            MEDIA_LOG_D("HTTP trace UpdateMinAndMaxReadOffset early-return: largeSpan=%{public}d "
                "minMaxUpdated=%{public}d needClearHasRead=%{public}d sourceLoader=%{public}d "
                "readOffset=%{public}zu",
                static_cast<int32_t>(isLargeOffsetSpan_.load()),
                static_cast<int32_t>(isMinAndMaxOffsetUpdate_.load()),
                static_cast<int32_t>(isNeedClearHasRead_.load()),
                static_cast<int32_t>(sourceLoader_ != nullptr), readOffset_.load());
            return;
        }
        uint64_t readOffsetTmp = static_cast<uint64_t>(readOffset_.load());
        if (GetCurrentBufferSize() == 0 && readOffsetTmp < minReadOffset_) {
            maxReadOffset_ = readOffsetTmp;
            minReadOffset_ = readOffsetTmp;
            maxOffsetNotUpdateCount_ = 0;
            minOffsetNotUpdateCount_ = 0;
            needClear = true;
        } else {
            UpdateOffsetThresholds(readOffsetTmp);
        }
        MEDIA_LOG_D("HTTP UpdateMinAndMaxReadOffset, readOffset: " PUBLIC_LOG_U64 " minReadOffset_: "
            PUBLIC_LOG_U64 " maxReadOffset_: " PUBLIC_LOG_U64, readOffsetTmp, minReadOffset_, maxReadOffset_);
    }
    if (needClear) {
        ClearCacheBuffer();
    }
}

bool HttpMediaDownloader::ChangeDownloadPos(bool isSeekHit)
{
    MEDIA_LOG_I("HTTP ChangeDownloadPos in, readOffset: " PUBLIC_LOG_ZU " isSeekHit: " PUBLIC_LOG_D32
        " isDualBuffer: " PUBLIC_LOG_D32, readOffset_.load(), static_cast<int32_t>(isSeekHit),
        static_cast<int32_t>(dualBuffer_->IsActive()));

    uint64_t seekOffset = readOffset_.load();
    auto downloader = GetDownloader();
    FALSE_RETURN_V(downloader != nullptr, false);
    if (isSeekHit) {
        isNeedDropData_.store(true);
        OSAL::SleepFor(TEN_MILLISECONDS);
        downloader->Pause();
        seekOffset += GetCurrentBufferSize();
        MEDIA_LOG_I("HTTP ChangeDownloadPos seekHit, readOffset=" PUBLIC_LOG_ZU " bufferSize=" PUBLIC_LOG_U64
            " seekOffset=" PUBLIC_LOG_U64, readOffset_.load(), GetCurrentBufferSize(), seekOffset);
        auto downloadRequest = GetDownloadRequest();
        size_t fileContentLength = downloadRequest ? static_cast<size_t>(downloadRequest->GetFileContentLength()) : 0;
        if (seekOffset >= static_cast<uint64_t>(fileContentLength)) {
            MEDIA_LOG_W("HTTP seekOffset invalid, readOffset " PUBLIC_LOG_ZU " seekOffset " PUBLIC_LOG_U64
                " fileContentLength " PUBLIC_LOG_ZU, readOffset_.load(), seekOffset, fileContentLength);
            isNeedDropData_.store(false);
            return true;
        }
    } else {
        isNeedClean_.store(true);
        OSAL::SleepFor(TEN_MILLISECONDS);
        downloader->Pause();
        if (cacheMediaBuffer_ != nullptr) {
            cacheMediaBuffer_->Clear();
            MEDIA_LOG_I("HTTP seek miss, clear cache buffer to free space");
        }
    }

    isHitSeeking_.store(true);
    bool result = downloader->Seek(seekOffset);
    if (result) {
        writeOffset_.store(static_cast<size_t>(seekOffset));
    } else {
        MEDIA_LOG_E("HTTP Downloader seek fail.");
    }
    isHitSeeking_.store(false);
    isNeedDropData_.store(false);
    isNeedClean_.store(false);
    downloader->Resume();
    MEDIA_LOG_D("HTTP trace ChangeDownloadPos out: seekOffset=" PUBLIC_LOG_U64 " result=%{public}d "
        "isSeekHit=%{public}d readOffset=%{public}zu", seekOffset, static_cast<int32_t>(result),
        static_cast<int32_t>(isSeekHit), readOffset_.load());
    return result;
}

bool HttpMediaDownloader::HandleSeekHit(int64_t offset)
{
    MEDIA_LOG_D("HTTP Seek hit.");
    if (!isLargeOffsetSpan_.load() && cacheMediaBuffer_->IsReadSplit(offset) && isNeedClearHasRead_.load()) {
        MEDIA_LOG_D("HTTP seek hit return, because IsReadSplit.");
        return true;
    }
    auto downloadRequest = GetDownloadRequest();
    size_t fileContentLength = downloadRequest ? static_cast<size_t>(downloadRequest->GetFileContentLength()) : 0;
    size_t downloadOffset = static_cast<size_t>(offset) + cacheMediaBuffer_->GetBufferSize(offset);
    if (downloadOffset >= fileContentLength) {
        MEDIA_LOG_W("HTTP downloadOffset invalid, offset " PUBLIC_LOG_D64 " downloadOffset " PUBLIC_LOG_ZU
            " fileContentLength " PUBLIC_LOG_ZU, offset, downloadOffset, fileContentLength);
        return true;
    }

    size_t changeDownloadPosThreshold = DEFAULT_WATER_LINE_ABOVE;
    {
        std::lock_guard<std::mutex> lock(offsetMutex_);
        if (!isLargeOffsetSpan_.load() && static_cast<size_t>(offset) < maxReadOffset_) {
            changeDownloadPosThreshold = AUDIO_WATER_LINE_ABOVE;
        }
    }

    if (writeOffset_.load() != downloadOffset &&
        cacheMediaBuffer_->GetBufferSize(offset) < changeDownloadPosThreshold) {
        MEDIA_LOG_I("HTTP HandleSeekHit ChangeDownloadPos, writeOffset_: " PUBLIC_LOG_ZU " downloadOffset: "
            PUBLIC_LOG_ZU " bufferSize: " PUBLIC_LOG_U64, writeOffset_.load(), downloadOffset,
            cacheMediaBuffer_->GetBufferSize(offset));
        return ChangeDownloadPos(true);
    } else {
        MEDIA_LOG_D("HTTP Seek hit, continue download.");
    }
    return true;
}

bool HttpMediaDownloader::SeekCacheBuffer(int64_t offset, bool& isSeekHit)
{
    readOffset_.store(static_cast<size_t>(offset));
    if (cacheMediaBuffer_->GetBufferSize(offset) == 0 && offset < 500) { // 500
        NotifyInitSuccess();
    }
    cacheMediaBuffer_->Seek(offset); // Notify the cacheBuffer where to read.
    UpdateMinAndMaxReadOffset();

    if (!isServerAcceptRange_.load()) {
        MEDIA_LOG_D("HTTP Don't support range, return true.");
        return true;
    }

    size_t remain = cacheMediaBuffer_->GetBufferSize(offset);
    MEDIA_LOG_I("HTTP Seek: buffer size " PUBLIC_LOG_ZU ", offset " PUBLIC_LOG_D64, remain, offset);
    if (remain > 0) {
        isSeekHit = true;
        return HandleSeekHit(offset);
    }
    isSeekHit = false;
    MEDIA_LOG_I("HTTP Seek miss.");

    auto downloadRequest = GetDownloadRequest();
    size_t fileContentLength = downloadRequest ? static_cast<size_t>(downloadRequest->GetFileContentLength()) : 0;
    isNeedClearHasRead_.store(fileContentLength > LARGE_VIDEO_THRESHOLD);

    uint64_t diff = static_cast<size_t>(offset) > writeOffset_.load() ?
        static_cast<size_t>(offset) - writeOffset_.load() : 0;
    MEDIA_LOG_D("HTTP trace SeekCacheBuffer miss: offset=%{public}" PRId64 " readOffset=%{public}zu "
        "writeOffset=%{public}zu diff=" PUBLIC_LOG_U64 " bufferSize=%{public}zu fileContentLen=%{public}zu "
        "needClearHasRead=%{public}d", offset, readOffset_.load(), writeOffset_.load(), diff, totalBufferSize_,
        fileContentLength, static_cast<int32_t>(isNeedClearHasRead_.load()));
    if (diff > 0 && diff < totalBufferSize_ && sourceLoader_ == nullptr) {
        isSeekWait_.store(true);
        MEDIA_LOG_I("HTTP Seek miss, forward diff=%{public}" PRIu64 " < bufferSize=%{public}zu, wait for download.",
            diff, totalBufferSize_);
        return true;
    }
    return ChangeDownloadPos(false);
}

bool HttpMediaDownloader::SeekToPos(int64_t offset, bool& isSeekHit, bool isManualSeek)
{
    if (isRingBuffer_) {
        return SeekRingBuffer(offset);
    }
    if (isManualSeek) {
        MEDIA_LOG_I("HTTP SeekToPos manual seek, offset=%{public}" PRId64, offset);
        bool wasDualBuffer = dualBuffer_->ResetForManualSeek(offset);
        if (wasDualBuffer) {
            // 双缓冲区模式下主缓冲区可能有旧区域数据残留，清空主缓冲区避免死锁：
            // 手动 seek 后 readOffset 跳到新位置，若旧数据不清除，主缓冲区填满后
            // 无人读取（demuxer 可能已跳到另一区域），主下载器永久阻塞。
            readOffset_ = static_cast<size_t>(offset);
            ClearCacheBuffer();
        }
        return SeekCacheBuffer(offset, isSeekHit);
    }
    // 双缓冲区模式：全部路由到 DualBufferController，避免 SeekCacheBuffer 中的
    // HandleSeekHit/ChangeDownloadPos 重定位主下载器，破坏双区域分工
    if (dualBuffer_->IsActive()) {
        return dualBuffer_->Seek(offset, isSeekHit);
    }
    // 单缓冲区模式：先检查主缓冲区是否命中
    if (cacheMediaBuffer_ != nullptr &&
        cacheMediaBuffer_->GetBufferSize(static_cast<uint64_t>(offset)) > 0) {
        return SeekCacheBuffer(offset, isSeekHit);
    }
    // 主缓冲区 miss：启用副缓冲区
    dualBuffer_->OnInternalSeekMiss(offset);
    if (dualBuffer_->IsActive()) {
        return dualBuffer_->Seek(offset, isSeekHit);
    }
    return SeekCacheBuffer(offset, isSeekHit);
}

size_t HttpMediaDownloader::GetContentLength() const
{
    auto downloadRequest = GetDownloadRequest();
    if (!downloadRequest || downloadRequest->IsClosed()) {
        return 0;
    }
    return static_cast<size_t>(downloadRequest->GetFileContentLength());
}

int64_t HttpMediaDownloader::GetDuration() const
{
    return mediaDuration_.load();
}

Seekable HttpMediaDownloader::GetSeekable() const
{
    auto downloadRequest = GetDownloadRequest();
    return downloadRequest ? downloadRequest->IsChunked(isInterruptNeeded_) : Seekable::UNSEEKABLE;
}

std::vector<SeekRange> HttpMediaDownloader::GetSeekableRanges() const
{
    auto req = GetDownloadRequest();
    FALSE_RETURN_V(req != nullptr, {});
    size_t fileLength = static_cast<size_t>(req->GetFileContentLength());
    bool isFullyDownloaded = isDownloadFinish_.load() && req->IsEos();
    bool canSeek = req->IsServerAcceptRange() || isFullyDownloaded;
    int64_t durationNs = GetDuration();
    if (isRingBuffer_ && fileLength == 0 && durationNs <= 0) {
        return {};
    }
    FALSE_RETURN_V(durationNs > 0, {});
    if (canSeek && GetSeekable() == Seekable::SEEKABLE) {
        return {{0, durationNs}};
    }
    bool isOfflineCacheEnabled = sourceLoader_ != nullptr && sourceLoader_->GetenableOfflineCache();
    FALSE_RETURN_V(isOfflineCacheEnabled && fileLength != 0, {});

    uint64_t maxCachedOffset = std::max<uint64_t>(static_cast<uint64_t>(writeOffset_.load()),
        static_cast<uint64_t>(readOffset_.load()) + GetCurrentBufferSize());
    size_t cachedEndOffset = static_cast<size_t>(
        std::min<uint64_t>(static_cast<uint64_t>(fileLength), maxCachedOffset));

    FALSE_RETURN_V(cachedEndOffset != 0, {});

    double cachedEndD = static_cast<double>(durationNs) *
        static_cast<double>(cachedEndOffset) / static_cast<double>(fileLength);
    int64_t cachedEnd = (cachedEndD <= DOUBLE_TO_INT64_SAFE_MAX) ? static_cast<int64_t>(cachedEndD) : durationNs;
    cachedEnd = std::max<int64_t>(0, std::min<int64_t>(cachedEnd, durationNs));
    FALSE_RETURN_V(cachedEnd > 0, {});
    return {{0, cachedEnd}};
}

void HttpMediaDownloader::SetMediaDuration(int64_t duration)
{
    // Demuxer passes microseconds (via HstTime2Us). Convert to nanoseconds for internal ns convention.
    if (duration <= 0) {
        mediaDuration_.store(duration);
        return;
    }
    int64_t ns = 0;
    if (!Plugins::Us2HstTime(duration, ns)) {
        mediaDuration_.store(duration);
        return;
    }
    mediaDuration_.store(ns);
}

void HttpMediaDownloader::SetCallback(const std::shared_ptr<Callback>& cb)
{
    callback_ = cb;
}

void HttpMediaDownloader::SetStatusCallback(StatusCallbackFunc cb)
{
    statusCallback_ = cb;
}

bool HttpMediaDownloader::GetStartedStatus()
{
    return startedPlayStatus_.load();
}

void HttpMediaDownloader::SetReadBlockingFlag(bool isReadBlockingAllowed)
{
    if (isRingBuffer_) {
        FALSE_RETURN(ringBuffer_ != nullptr);
        ringBuffer_->SetReadBlocking(isReadBlockingAllowed);
    }
}

uint32_t HttpMediaDownloader::SaveRingBufferData(uint8_t* data, uint32_t len)
{
    FALSE_RETURN_V(ringBuffer_->WriteBuffer(data, len), 0);
    cvReadWrite_.NotifyOne();
    size_t bufferSize = ringBuffer_->GetSize();
    double ratio = (static_cast<double>(bufferSize)) / MIN_BUFFER_SIZE;
    auto downloadRequest = GetDownloadRequest();
    size_t fileContentLength = downloadRequest ? static_cast<size_t>(downloadRequest->GetFileContentLength()) : 0;
    if ((bufferSize >= WATER_LINE || bufferSize >= fileContentLength / 2) && !aboveWaterline_.load()) { // 2
        aboveWaterline_.store(true);
        MEDIA_LOG_D("HTTP Send http aboveWaterline event, ringbuffer ratio " PUBLIC_LOG_F, ratio);
        auto callback = callback_.lock();
        if (callback != nullptr) {
            callback->OnEvent({PluginEventType::ABOVE_LOW_WATERLINE, {ratio}, "http"});
        }
        startedPlayStatus_.store(true);
    } else if (bufferSize < WATER_LINE && aboveWaterline_.load()) {
        aboveWaterline_.store(false);
        MEDIA_LOG_D("HTTP Send http belowWaterline event, ringbuffer ratio " PUBLIC_LOG_F, ratio);
        auto callback = callback_.lock();
        if (callback != nullptr) {
            callback->OnEvent({PluginEventType::BELOW_LOW_WATERLINE, {ratio}, "http"});
        }
    }
    if (writeBitrateCaculator_ != nullptr) {
        writeBitrateCaculator_->UpdateWriteBytes(len);
        writeBitrateCaculator_->StartClock();
        uint64_t writeBitrate = writeBitrateCaculator_->GetWriteBitrate();
        uint64_t writeTime = writeBitrateCaculator_->GetWriteTime();
        if (writeTime > ONE_SECONDS) {
            MEDIA_LOG_I("waterLineAbove: " PUBLIC_LOG_ZU " writeBitrate: " PUBLIC_LOG_U64 " readBitrate: "
                PUBLIC_LOG_D32, waterLineAbove_.load(), writeBitrate, currentBitRate_.load());
            writeBitrateCaculator_->ResetClock();
            {
                std::lock_guard<std::mutex> lock(downloadSpeedsMutex_);
                if (downloadSpeeds_.size() >= FLV_AUTO_SELECT_TIME_GAP) { // 3s
                    downloadSpeeds_.pop_front();
                    downloadSpeeds_.push_back(writeBitrate);
                } else {
                    downloadSpeeds_.push_back(writeBitrate);
                }
            }
            ReportBitRate();
        }
    }
    HandleCachedDuration();
    return len;
}

uint32_t HttpMediaDownloader::SaveData(uint8_t* data, uint32_t len, bool notBlock)
{
    FALSE_RETURN_V_MSG(data != nullptr && len <= BODY_MAX_SIZE, 0, "SaveData failed, http data too large.");
    if (!isRingBuffer_ && (cacheMediaBuffer_ == nullptr || !isCacheBufferInited_.load())) {
        if (!EnsureCacheBufferInited()) {
            return 0;
        }
    }

    if (cacheMediaBuffer_ == nullptr && ringBuffer_ == nullptr) {
        return 0;
    }
    if (!isRingBuffer_ && totalBufferSize_ > 0 && static_cast<size_t>(len) > totalBufferSize_) {
        MEDIA_LOG_E("SaveData failed, single write len " PUBLIC_LOG_U32 " exceeds totalBufferSize_ "
            PUBLIC_LOG_ZU, len, totalBufferSize_);
        return 0;
    }
    if (isFlvContent_) {
        auto request = GetDownloadRequest();
        isLive_.store(request != nullptr && request->GetFileContentLengthNoWait() == 0);
    }
    OnWriteBuffer(len);
    uint32_t ret = 0;
    if (isRingBuffer_) {
        ret = SaveRingBufferData(data, len);
    } else {
        ret = SaveCacheBufferData(data, len, notBlock);
        HandleDownloadWaterLine();
    }
    HandleBuffering();
    return ret;
}

bool HttpMediaDownloader::EnsureCacheBufferInited()
{
    auto downloadRequest = GetDownloadRequest();
    FALSE_RETURN_V_MSG(downloadRequest != nullptr, false, "downloadRequest nullptr");
    if (cacheMediaBuffer_ == nullptr) {
        cacheMediaBuffer_ = std::make_shared<CacheMediaChunkBufferImpl>();
    }
    if (cacheMediaBuffer_ == nullptr) {
        {
            AutoLock lock(sleepMutex_);
            isCacheBufferInited_.store(false);
        }
        sleepCond_.NotifyAll();
        MEDIA_LOG_I("HTTP CacheBuffer create failed.");
        return false;
    }
    size_t fileContentLen = static_cast<size_t>(downloadRequest->GetFileContentLength());
    if (fileContentLen > MAX_BUFFER_SIZE - BUFFER_REDUNDANCY) {
        MEDIA_LOG_W("HTTP fileContentLen " PUBLIC_LOG_ZU " exceeds buffer cap, clamp to MAX_BUFFER_SIZE",
            fileContentLen);
        totalBufferSize_ = MAX_BUFFER_SIZE;
    } else {
        totalBufferSize_ =  fileContentLen == 0 ? MAX_BUFFER_SIZE : fileContentLen + BUFFER_REDUNDANCY;
    }
    MEDIA_LOG_I("HTTP setting buffer size: " PUBLIC_LOG_ZU " fileContentLen: " PUBLIC_LOG_ZU,
        totalBufferSize_, fileContentLen);
    {
        AutoLock lock(sleepMutex_);
        isCacheBufferInited_.store(cacheMediaBuffer_->Init(totalBufferSize_, CHUNK_SIZE));
    }
    sleepCond_.NotifyAll();
    FALSE_RETURN_V_MSG(isCacheBufferInited_.load(), false, "HTTP CacheBufferInit failed");
    return true;
}

bool HttpMediaDownloader::CacheBufferFullLoop()
{
    bool needNotify = false;
    {
        AutoLock lock(initCacheMutex_);
        if (initCacheSize_.load() != -1 &&
            GetBufferSize() >= static_cast<size_t>(initCacheSize_.load())) {
            needNotify = true;
            initCacheSize_.store(-1);
            expectOffset_.store(-1);
        }
    }
    if (needNotify) {
        auto callback = callback_.lock();
        if (callback) {
            callback->OnEvent({PluginEventType::INITIAL_BUFFER_SUCCESS,
                {BufferingInfoType::BUFFERING_END}, "end"});
        }
    }
    MEDIA_LOGI_LIMIT(SAVE_DATA_LOG_FREQUENCY, "HTTP CacheMediaBuffer full, waiting seek or read.");
    if (isHitSeeking_.load() || isNeedDropData_.load()) {
        canWrite_.store(true);
        return true;
    }

    OSAL::SleepFor(ONE_HUNDRED_MILLISECOND);
    return false;
}

uint32_t HttpMediaDownloader::SaveCacheBufferDataNotblock(uint8_t* data, uint32_t len)
{
    AutoLock lk(savedataMutex_);
    if (ShouldDropDataDuringSeek()) {
        MEDIA_LOGI_LIMIT(SAVE_DATA_LOG_FREQUENCY, "SaveCacheBufferDataNotblock drop data during seek, len "
            PUBLIC_LOG_U32, len);
        return len;
    }
    auto downloadRequest = GetDownloadRequest();
    isServerAcceptRange_.store(downloadRequest ? downloadRequest->IsServerAcceptRange() : false);

    size_t currentOffset = writeOffset_.load();
    size_t res = cacheMediaBuffer_->Write(data, currentOffset, len);
    writeOffset_.store(currentOffset + res);

    MEDIA_LOGI_LIMIT(SAVE_DATA_LOG_FREQUENCY, "SaveCacheBufferDataNotblock writeOffset " PUBLIC_LOG_ZU " res "
        PUBLIC_LOG_ZU, writeOffset_.load(), res);

    writeBitrateCaculator_->UpdateWriteBytes(res);
    uint64_t freeSize = cacheMediaBuffer_->GetFreeSize();
    MEDIA_LOGI_LIMIT(SAVE_DATA_LOG_FREQUENCY, "SaveCacheBufferDataNotblock, freeSize: " PUBLIC_LOG_U64, freeSize);
    HandleCachedDuration();
    writeBitrateCaculator_->StartClock();
    uint64_t writeTime = writeBitrateCaculator_->GetWriteTime(); // ms
    if (writeTime > ONE_SECONDS) {
        writeBitrateCaculator_->ResetClock();
    }

    if (res < len) {
        cacheMediaBuffer_->Dump(0);
        isNeedResume_.store(true);
        canWrite_.store(false);
    }

    return res;
}

bool HttpMediaDownloader::ShouldDropDataDuringSeek() const
{
    return isNeedClean_.load() || isNeedDropData_.load() || isHitSeeking_.load();
}

uint32_t HttpMediaDownloader::SaveCacheBufferData(uint8_t* data, uint32_t len, bool notBlock)
{
    if (notBlock) {
        return SaveCacheBufferDataNotblock(data, len);
    }

    if (ShouldDropDataDuringSeek()) {
        return len;
    }

    auto downloadRequest = GetDownloadRequest();
    isServerAcceptRange_.store(downloadRequest ? downloadRequest->IsServerAcceptRange() : false);

    size_t hasWriteSize = 0;
    while (hasWriteSize < len && !isInterruptNeeded_.load() && !isInterrupt_.load()) {
        if (ShouldDropDataDuringSeek()) {
            MEDIA_LOGI_LIMIT(SAVE_DATA_LOG_FREQUENCY, "drop data during seek, isNeedClean %{public}d "
                "isNeedDropData %{public}d isHitSeeking %{public}d",
                isNeedClean_.load(), isNeedDropData_.load(), isHitSeeking_.load());
            return len;
        }
        size_t currentOffset = writeOffset_.load();
        size_t res = cacheMediaBuffer_->Write(data + hasWriteSize, currentOffset, len - hasWriteSize);
        writeOffset_.store(currentOffset + res);
        hasWriteSize += res;
        writeBitrateCaculator_->UpdateWriteBytes(res);
        MEDIA_LOGI_LIMIT(SAVE_DATA_LOG_FREQUENCY, "HTTP writeOffset " PUBLIC_LOG_ZU " res "
            PUBLIC_LOG_ZU, writeOffset_.load(), res);
        if ((isLargeOffsetSpan_.load() || canWrite_.load()) && (res > 0 || hasWriteSize == len)) {
            HandleCachedDuration();
            writeBitrateCaculator_->StartClock();
            uint64_t writeTime = writeBitrateCaculator_->GetWriteTime();
            if (writeTime > ONE_SECONDS) {
                writeBitrateCaculator_->ResetClock();
            }
            continue;
        }
        if (WaitForCacheBufferWritable()) {
            return len;
        }
    }
    if (isInterruptNeeded_.load() || isInterrupt_.load()) {
        MEDIA_LOG_I("HTTP isInterruptNeeded true, return false.");
        return 0;
    }
    return len;
}

bool HttpMediaDownloader::WaitForCacheBufferWritable()
{
    MEDIA_LOG_W("HTTP CacheMediaBuffer full.");
    writeBitrateCaculator_->StopClock();
    canWrite_.store(false);
    HandleBuffering();
    while (!isInterrupt_.load() && !isNeedClean_.load() && !canWrite_.load() && !isInterruptNeeded_.load()) {
        if (CacheBufferFullLoop()) {
            return true;
        }
    }
    canWrite_.store(true);
    return false;
}

void HttpMediaDownloader::OnWriteBuffer(uint32_t len)
{
    bool needNotify = false;
    {
        AutoLock lock(initCacheMutex_);
        if (initCacheSize_.load() != -1 && GetCurrentBufferSize() >= static_cast<uint64_t>(initCacheSize_.load())) {
            needNotify = true;
            initCacheSize_.store(-1);
            expectOffset_.store(-1);
        }
    }
    if (needNotify) {
        auto callback = callback_.lock();
        if (callback) {
            callback->OnEvent({ PluginEventType::INITIAL_BUFFER_SUCCESS,
                {BufferingInfoType::BUFFERING_END}, "end"});
        }
    }
    if (startDownloadTime_.load() == 0) {
        int64_t nowTime = steadyClock_.ElapsedMilliseconds();
        startDownloadTime_.store(nowTime);
        lastReportUsageTime_.store(nowTime);
    }
    uint64_t writeBits = static_cast<uint64_t>(len) * BYTES_TO_BIT;
    totalBits_.fetch_add(writeBits);
    dataUsage_.fetch_add(writeBits);
    if ((totalBits_.load() > START_PLAY_WATER_LINE) && (playDelayTime_.load() == 0)) {
        auto startPlayTime = steadyClock_.ElapsedMilliseconds();
        playDelayTime_.store(startPlayTime - openTime_.load());
        MEDIA_LOG_D("HTTP Start play delay time: " PUBLIC_LOG_D64, playDelayTime_.load());
    }
    DownloadReport();
}

double HttpMediaDownloader::CalculateCurrentDownloadSpeed()
{
    double downloadRate = 0;
    double tmpNumerator = static_cast<double>(downloadBits_.load());
    double tmpDenominator = static_cast<double>(downloadDuringTime_) / S_2_MS;
    totalDownloadDuringTime_ += downloadDuringTime_;
    if (tmpDenominator > ZERO_THRESHOLD) {
        downloadRate = tmpNumerator / tmpDenominator;
        avgDownloadSpeed_ = downloadRate;
        downloadDuringTime_ = 0;
        downloadBits_.store(0);
    }
    return downloadRate;
}

void HttpMediaDownloader::DownloadReport()
{
    uint64_t now = static_cast<uint64_t>(steadyClock_.ElapsedMilliseconds());
    if ((static_cast<int64_t>(now) - lastCheckTime_.load()) > static_cast<int64_t>(SAMPLE_INTERVAL)) {
        uint64_t curDownloadBits = totalBits_.load() - lastBits_.load();
        if (curDownloadBits >= IS_DOWNLOAD_MIN_BIT) {
            downloadDuringTime_ = now - static_cast<uint64_t>(lastCheckTime_.load());
            downloadBits_.store(curDownloadBits);
            double downloadRate = CalculateCurrentDownloadSpeed();
            // remaining buffer size
            uint64_t remainingBuffer = GetCurrentBufferSize();    // Byte
            MEDIA_LOG_D("Current download speed : " PUBLIC_LOG_D32 " Kbit/s,Current buffer size : " PUBLIC_LOG_U64
                " KByte", static_cast<int32_t>(downloadRate / 1024), remainingBuffer / 1024);
            MediaAVCodec::AVCodecTrace trace("HttpMediaDownloader::DownloadReport, download speed: " +
                std::to_string(downloadRate) + " bit/s, bufferSize: " + std::to_string(remainingBuffer) + " Byte");
            auto callback = callback_.lock();
            if (callback != nullptr) {
                callback->OnEvent({PluginEventType::LOADING_RATE_CHANGED, {static_cast<uint32_t>(downloadRate)},
                    "loading rate change"});
            }
            // Remaining playable time: s
            uint64_t bufferDuration = 0;
            uint64_t mulRes = 0;
            if (!SafeMul(remainingBuffer, BYTES_TO_BIT, mulRes)) {
                mulRes = 0;
            }
            uint64_t readBitrate = readBitrate_.load();
            if (readBitrate > 0) {
                bufferDuration = mulRes / readBitrate;
            } else {
                bufferDuration = mulRes / CURRENT_BIT_RATE;
            }
            if (recordData_ != nullptr) {
                recordData_->downloadRate = downloadRate;
                recordData_->bufferDuring = bufferDuration;
            }
        }
        lastBits_.store(totalBits_.load());
        lastCheckTime_.store(static_cast<int64_t>(now));
    }

    if (!isDownloadFinish_.load() && (static_cast<int64_t>(now) - lastReportUsageTime_.load()) > DATA_USAGE_INTERVAL) {
        MEDIA_LOG_D("Data usage: " PUBLIC_LOG_U64 " bits in "
            PUBLIC_LOG_D32 "ms", dataUsage_.load(), DATA_USAGE_INTERVAL);
        dataUsage_.store(0);
        lastReportUsageTime_.store(static_cast<int64_t>(now));
    }
}

void HttpMediaDownloader::SetDemuxerState(int32_t streamId)
{
    MEDIA_LOG_I("HTTP SetDemuxerState, " PUBLIC_LOG_D32, streamId);
    isFirstFrameArrived_.store(true);
}

void HttpMediaDownloader::SetDownloadErrorState()
{
    MEDIA_LOG_I("HTTP SetDownloadErrorState");
    downloadErrorState_.store(true);
    auto callback = callback_.lock();
    if (callback != nullptr && !isReportedErrorCode_.load()) {
        callback->OnEvent({PluginEventType::CLIENT_ERROR, {NetworkClientErrorCode::ERROR_NOT_RETRY},
            "errorMessage:HTTP download pause due to request failed"});
        isTimeoutErrorNotified_.store(true);
    }
    Close(true);
}

void HttpMediaDownloader::SetInterruptState(bool isInterruptNeeded)
{
    MEDIA_LOG_I("SetInterruptState: " PUBLIC_LOG_D32, isInterruptNeeded);
    {
        AutoLock lk(bufferingEndMutex_);
        isInterruptNeeded_.store(isInterruptNeeded);
        if (isInterruptNeeded_.load()) {
            MEDIA_LOG_I("SetInterruptState, bufferingEndCond NotifyAll.");
            bufferingEndCond_.NotifyAll();
            sleepCond_.NotifyAll();
        }
    }
    if (ringBuffer_ != nullptr && isInterruptNeeded) {
        ringBuffer_->SetActive(false);
    }
    auto downloader = GetDownloader();
    if (downloader != nullptr) {
        downloader->SetInterruptState(isInterruptNeeded);
    }
    dualBuffer_->SetInterruptState(isInterruptNeeded);
}

uint64_t HttpMediaDownloader::GetBufferSize() const
{
    uint64_t bufferSize = GetCurrentBufferSize();
    bufferSize += dualBuffer_->GetSecondaryBufferSize();
    return bufferSize;
}

RingBuffer& HttpMediaDownloader::GetBuffer()
{
    return *ringBuffer_;
}

bool HttpMediaDownloader::GetReadFrame()
{
    return isFirstFrameArrived_.load();
}

bool HttpMediaDownloader::GetDownloadErrorState()
{
    return downloadErrorState_.load();
}

StatusCallbackFunc HttpMediaDownloader::GetStatusCallbackFunc()
{
    return statusCallback_;
}

void HttpMediaDownloader::GetDownloadInfo(DownloadInfo& downloadInfo)
{
    if (recordSpeedCount_ == 0) {
        MEDIA_LOG_E("HttpMediaDownloader is 0, can't get avgDownloadRate");
        downloadInfo.avgDownloadRate = 0;
    } else {
        downloadInfo.avgDownloadRate = avgSpeedSum_ / recordSpeedCount_;
    }
    downloadInfo.avgDownloadSpeed = avgDownloadSpeed_;
    downloadInfo.totalDownLoadBits = totalBits_.load();
    downloadInfo.isTimeOut = isTimeOut_.load();
    if (downloadMetricsInfo_ != nullptr) {
        downloadInfo.totalDownLoadBytes = downloadMetricsInfo_->GetTotalTotalDownLoadBytes();
        downloadInfo.totalLoadingTime = downloadMetricsInfo_->GetTotalTotalDownloadTime();
        downloadInfo.loadingCount = downloadMetricsInfo_->GetTotalDownloadCount();
        downloadInfo.firstDownloadTime = downloadMetricsInfo_->GetTotalFirstDownloadTime();
        downloadInfo.firstFrameDecapsulationTime = downloadMetricsInfo_->GetTotalFirstDownloadTimestamp();
    }
}

std::pair<int32_t, int32_t> HttpMediaDownloader::GetDownloadInfo()
{
    MEDIA_LOG_I("HttpMediaDownloader::GetDownloadInfo.");
    if (recordSpeedCount_ == 0) {
        MEDIA_LOG_E("recordSpeedCount is 0, can't get avgDownloadRate");
        return std::make_pair(0, static_cast<int32_t>(avgDownloadSpeed_));
    }
    auto rateAndSpeed = std::make_pair(avgSpeedSum_ / recordSpeedCount_, static_cast<int32_t>(avgDownloadSpeed_));
    return rateAndSpeed;
}

std::pair<int32_t, int32_t> HttpMediaDownloader::GetDownloadRateAndSpeed()
{
    MEDIA_LOG_I("HttpMediaDownloader::GetDownloadRateAndSpeed.");
    if (recordSpeedCount_ == 0) {
        MEDIA_LOG_E("recordSpeedCount is 0, can't get avgDownloadRate");
        return std::make_pair(0, static_cast<int32_t>(avgDownloadSpeed_));
    }
    auto rateAndSpeed = std::make_pair(avgSpeedSum_ / recordSpeedCount_, static_cast<int32_t>(avgDownloadSpeed_));
    return rateAndSpeed;
}

void HttpMediaDownloader::GetPlaybackInfo(PlaybackInfo& playbackInfo)
{
    auto downloader = GetDownloader();
    if (downloader != nullptr) {
        downloader->GetIp(playbackInfo.serverIpAddress);
    }
    double tmpDownloadTime = static_cast<double>(totalDownloadDuringTime_) / S_2_MS;
    if (tmpDownloadTime > ZERO_THRESHOLD) {
        playbackInfo.averageDownloadRate = static_cast<int64_t>(totalBits_.load() / tmpDownloadTime);
    } else {
        playbackInfo.averageDownloadRate = 0;
    }
    playbackInfo.isDownloading = isDownloadFinish_.load() ? false : true;
    if (recordData_ != nullptr) {
        playbackInfo.downloadRate = static_cast<int64_t>(recordData_->downloadRate);
        uint64_t remainingBuffer = GetCurrentBufferSize();
        uint64_t bufferDuration = 0;
        uint64_t mulRes = 0;
        if (!SafeMul(remainingBuffer, BYTES_TO_BIT, mulRes)) {
            mulRes = 0;
        }
        uint64_t readBitrate = readBitrate_.load();
        if (readBitrate > 0) {
            bufferDuration = mulRes / readBitrate;
        } else {
            bufferDuration = mulRes / CURRENT_BIT_RATE;
        }
        playbackInfo.bufferDuration = static_cast<int64_t>(bufferDuration);
    } else {
        playbackInfo.downloadRate = 0;
        playbackInfo.bufferDuration = 0;
    }
}

bool HttpMediaDownloader::HandleBreak()
{
    MEDIA_LOG_D("HTTP HandleBreak");
    if (downloadErrorState_.load()) {
        MEDIA_LOG_I("downloadErrorState true.");
        return true;
    }
    auto downloadRequest = GetDownloadRequest();
    if (downloadRequest == nullptr) {
        MEDIA_LOG_I("downloadRequest is nullptr.");
        return true;
    }
    if (downloadRequest->IsEos()) {
        MEDIA_LOG_I("isEos true");
        return true;
    }
    if (downloadRequest->IsClosed()) {
        MEDIA_LOG_I("IsClosed true");
        return true;
    }
    if (downloadRequest->IsChunkedVod()) {
        MEDIA_LOG_I("IsChunkedVod true");
        return true;
    }
    return false;
}

uint64_t HttpMediaDownloader::GetCurrentBufferSize() const
{
    uint64_t bufferSize = 0;
    if (isRingBuffer_) {
        if (ringBuffer_ != nullptr) {
            bufferSize = ringBuffer_->GetSize();
        }
    } else {
        if (cacheMediaBuffer_ != nullptr) {
            bufferSize = cacheMediaBuffer_->GetBufferSize(readOffset_.load());
        }
    }
    return bufferSize;
}

Status HttpMediaDownloader::SetCurrentBitRate(int32_t bitRate, int32_t streamID)
{
    MEDIA_LOG_I("HTTP SetCurrentBitRate: " PUBLIC_LOG_D32 ", streamID: " PUBLIC_LOG_D32, bitRate, streamID);
    if (bitRate <= 0) {
        videoBitrate_ = std::max(videoBitrate_, static_cast<uint32_t>(DEFAULT_BIT_RATE));
    } else {
        videoBitrate_ = std::max(videoBitrate_, static_cast<uint32_t>(bitRate));
    }
    currentBitRate_.store(static_cast<int32_t>(videoBitrate_));
    auto downloadRequest = GetDownloadRequest();
    if (downloadRequest) {
        downloadRequest->SetBitRateToRequestSize(currentBitRate_.load());
    }
    return Status::OK;
}

void HttpMediaDownloader::HandleCachedDuration()
{
    int32_t tmpBitRate = currentBitRate_.load();
    if (tmpBitRate <= 0 || callback_.lock() == nullptr) {
        return;
    }
    uint64_t mulRes = 0;
    if (!SafeMul(GetCurrentBufferSize(), BYTES_TO_BIT * S_2_MS, mulRes)) {
        mulRes = 0;
    }
    cachedDuration_ = mulRes / static_cast<uint64_t>(tmpBitRate);
    // Subtraction of unsigned integers requires size comparison first.
    if ((cachedDuration_ > lastDurationRecord_ &&
        cachedDuration_ - lastDurationRecord_ > DURATION_CHANGE_AMOUNT_MILLISECOND) ||
        (lastDurationRecord_ > cachedDuration_ &&
        lastDurationRecord_ - cachedDuration_ > DURATION_CHANGE_AMOUNT_MILLISECOND)) {
        MEDIA_LOG_D("HTTP OnEvent cachedDuration: " PUBLIC_LOG_U64, cachedDuration_);
        lastDurationRecord_ = cachedDuration_;
    }
}

void HttpMediaDownloader::UpdateCachedPercent(BufferingInfoType infoType)
{
    if (waterLineAbove_.load() == 0 || callback_.lock() == nullptr) {
        MEDIA_LOG_E("UpdateCachedPercent: ERROR");
        return;
    }
    if (infoType == BufferingInfoType::BUFFERING_START) {
        lastCachedSize_ = 0;
        isBufferingStart_.store(true);
        return;
    }
    if (infoType == BufferingInfoType::BUFFERING_END) {
        lastCachedSize_ = 0;
        isBufferingStart_.store(false);
        return;
    }
    if (infoType != BufferingInfoType::BUFFERING_PERCENT || !isBufferingStart_.load()) {
        return;
    }
    uint64_t bufferSize = GetCurrentBufferSize();
    if (bufferSize < lastCachedSize_) {
        return;
    }
    uint64_t deltaSize = bufferSize - lastCachedSize_;
    if (deltaSize >= UPDATE_CACHE_STEP) {
        lastCachedSize_ = bufferSize;
    }
}

bool HttpMediaDownloader::CheckBufferingOneSeconds()
{
    MEDIA_LOG_I("HTTP CheckBufferingOneSeconds in");
    int32_t sleepTime = 0;
    // return error again 1 time 1s, avoid ffmpeg error
    while (sleepTime < (isFirstFrameArrived_.load() ? TWO_SECONDS : ONE_HUNDRED_MILLISECOND) &&
           !isInterruptNeeded_.load()) {
        if (!isBuffering_.load()) {
            break;
        }
        if (HandleBreak()) {
            isBuffering_.store(false);
            break;
        }
        OSAL::SleepFor(TEN_MILLISECONDS);
        sleepTime += TEN_MILLISECONDS;
    }
    MEDIA_LOG_I("HTTP CheckBufferingOneSeconds out");
    return isBuffering_.load();
}

void HttpMediaDownloader::SetAppUid(int32_t appUid)
{
    auto downloader = GetDownloader();
    if (downloader) {
        downloader->SetAppUid(appUid);
    }
}

float HttpMediaDownloader::GetCacheDuration(float ratio)
{
    if (ratio >= 1) {
        return CACHE_LEVEL_1;
    }
    return DEFAULT_CACHE_TIME;
}

size_t HttpMediaDownloader::CalcWaterLineAbove()
{
    size_t waterLineAbove = DEFAULT_WATER_LINE_ABOVE;
    int32_t curBitRate = currentBitRate_.load();
    curBitRate = std::max(curBitRate, static_cast<int32_t>(videoBitrate_));
    currentBitRate_.store(curBitRate);
    if (curBitRate > 0) {
        float cacheTime = 0;
        uint64_t writeBitrate = writeBitrateCaculator_->GetWriteBitrate();
        if (writeBitrate > 0) {
            float ratio = static_cast<float>(writeBitrate) / curBitRate;
            cacheTime = GetCacheDuration(ratio);
        } else {
            cacheTime = DEFAULT_CACHE_TIME;
        }
        if (isRingBuffer_) {
            cacheTime -= static_cast<float>(static_cast<double>(extraCache_) / static_cast<double>(ONE_SECONDS));
            cacheTime = std::max(cacheTime, 0.0f);
        }
        float waterLineVal = cacheTime * static_cast<float>(curBitRate) / static_cast<float>(BYTES_TO_BIT);
        waterLineAbove = (waterLineVal >= 0) ? static_cast<size_t>(waterLineVal) : 0;
        if (!isRingBuffer_) {
            waterLineAbove = std::max(MIN_WATER_LINE_ABOVE, waterLineAbove);
        }
    } else {
        MEDIA_LOG_D("UpdateWaterLineAbove default: " PUBLIC_LOG_ZU, waterLineAbove);
    }
    return waterLineAbove;
}

void HttpMediaDownloader::ClampWaterLineAbove()
{
    {
        // maxReadOffset_ 为普通 uint64_t，写入方(UpdateOffsetThresholds，由 UpdateMinAndMaxReadOffset
        // 在 offsetMutex_ 内调用)持锁写，此处读取需加同一把锁取快照，避免撕裂读(Bug95)
        std::lock_guard<std::mutex> lock(offsetMutex_);
        if (readOffset_ < maxReadOffset_) {
            waterLineAbove_.store(DEFAULT_WATER_LINE_ABOVE);
        }
    }

    auto downloadRequest = GetDownloadRequest();
    if (downloadRequest != nullptr) {
        size_t fileContentLen = static_cast<size_t>(downloadRequest->GetFileContentLength());
        if (fileContentLen > readOffset_) {
            waterLineAbove_.store(std::min(fileContentLen - readOffset_, waterLineAbove_.load()));
        }
    }

    waterLineAbove_.store(std::min(waterLineAbove_.load(), static_cast<size_t>(MAX_BUFFER_SIZE *
        WATER_LINE_ABOVE_LIMIT_RATIO)));
    waterLineAbove_.store(std::min(waterLineAbove_.load(), MAX_WATER_LINE_ABOVE));
}

void HttpMediaDownloader::UpdateWaterLineAbove()
{
    if (!isFirstFrameArrived_.load()) {
        return;
    }
    waterLineAbove_.store(CalcWaterLineAbove());
    ClampWaterLineAbove();
    MEDIA_LOG_D("UpdateWaterLineAbove: " PUBLIC_LOG_ZU " writeBitrate: " PUBLIC_LOG_U64 " readBitrate: "
        PUBLIC_LOG_D32, waterLineAbove_.load(), writeBitrateCaculator_->GetWriteBitrate(), currentBitRate_.load());
}

bool HttpMediaDownloader::GetPlayable()
{
    if (isBuffering_.load()) {
        return false;
    }
    if (!isFirstFrameArrived_.load()) {
        return false;
    }
    size_t wantedLength = wantedReadLength_.load();
    size_t waterLine = wantedLength > 0 ? std::max(PLAY_WATER_LINE, wantedLength) : 0;
    return waterLine == 0 ? GetBufferSize() > waterLine : GetBufferSize() >= waterLine;
}

bool HttpMediaDownloader::GetBufferingTimeOut()
{
    if (bufferingTime_.load() == 0) {
        return false;
    } else {
        size_t now = static_cast<size_t>(steadyClock_.ElapsedMilliseconds());
        return now >= bufferingTime_.load() ? now - bufferingTime_.load() >= timeoutInterval_ : false;
    }
}

bool HttpMediaDownloader::GetReadTimeOut(bool isDelay)
{
    size_t now = static_cast<size_t>(steadyClock_.ElapsedMilliseconds());
    if (isDelay) {
        timeoutInterval_ = MAX_BUFFERING_TIME_OUT_DELAY;
    }
    return (now >= readTime_.load()) ? (now - readTime_.load() >= timeoutInterval_) : false;
}

Status HttpMediaDownloader::StopBufferring(bool isAppBackground)
{
    MEDIA_LOG_I("HttpMediaDownloader:StopBufferring enter");
    auto downloader = GetDownloader();
    FALSE_RETURN_V_MSG(downloader != nullptr, Status::ERROR_NULL_POINTER, "StopBufferring error.");
    isAppBackground_.store(isAppBackground);
    downloader->SetAppState(isAppBackground);
    if (isAppBackground) {
        if (ringBuffer_ != nullptr) {
            //flv will relink, unactive buffer to interupt download and clean data.
            ringBuffer_->SetActive(false, true);
        }
        if (cacheMediaBuffer_ != nullptr) {
            isInterrupt_.store(true);
        }
    } else {
        if (ringBuffer_ != nullptr) {
            ringBuffer_->SetActive(true, true);
        }
        if (cacheMediaBuffer_ != nullptr) {
            isInterrupt_.store(false);
        }
    }
    downloader->StopBufferring();
    MEDIA_LOG_I("HttpMediaDownloader:StopBufferring out");
    return Status::OK;
}

void HttpMediaDownloader::WaitForBufferingEnd()
{
    AutoLock lk(bufferingEndMutex_);
    FALSE_RETURN_MSG(isBuffering_.load(), "isBuffering false.");
    MEDIA_LOG_I("WaitForBufferingEnd");
    bufferingEndCond_.Wait(lk, [this]() {
        MEDIA_LOG_I("Wait in, isBuffering: " PUBLIC_LOG_D32 " isInterruptNeeded: " PUBLIC_LOG_D32,
            isBuffering_.load(), isInterruptNeeded_.load());
        return !isBuffering_.load() || isInterruptNeeded_.load();
    });
}

bool HttpMediaDownloader::ClearHasReadBuffer()
{
    if (!isFirstFrameArrived_.load() || cacheMediaBuffer_ == nullptr || isLargeOffsetSpan_.load()) {
        return false;
    }
    if (!isNeedClearHasRead_.load()) {
        return false;
    }
    uint64_t clearOffset;
    uint64_t minClearOffset;
    uint64_t maxClearOffset;
    bool needClearMiddle = false;
    {
        std::lock_guard<std::mutex> lock(offsetMutex_);
        uint64_t minOffset = std::min(minReadOffset_, static_cast<uint64_t>(writeOffset_.load()));
        clearOffset = minOffset > CLEAR_SAVE_DATA_SIZE ? minOffset - CLEAR_SAVE_DATA_SIZE : 0;
        minClearOffset = minOffset + CLEAR_SAVE_DATA_SIZE;
        maxClearOffset = maxReadOffset_ > CLEAR_SAVE_DATA_SIZE ? maxReadOffset_ - CLEAR_SAVE_DATA_SIZE : 0;
        uint64_t diff = maxClearOffset > minClearOffset ? maxClearOffset - minClearOffset : 0;
        needClearMiddle = diff > ALLOW_CLEAR_MIDDLE_DATA_MIN_SIZE;
    }
    bool res = false;
    res = cacheMediaBuffer_->ClearFragmentBeforeOffset(clearOffset);
    res = cacheMediaBuffer_->ClearChunksOfFragment(clearOffset) || res;
    if (needClearMiddle) {
        res = cacheMediaBuffer_->ClearMiddleReadFragment(minClearOffset, maxClearOffset) || res;
    }
    MEDIA_LOG_D("HTTP ClearHasReadBuffer, res: " PUBLIC_LOG_D32 " clearOffset: " PUBLIC_LOG_U64 " minClearOffset: "
        PUBLIC_LOG_U64 " maxClearOffset: " PUBLIC_LOG_U64, res, clearOffset, minClearOffset, maxClearOffset);
    return res;
}

void HttpMediaDownloader::ClearCacheBuffer()
{
    auto downloader = GetDownloader();
    if (cacheMediaBuffer_ == nullptr || downloader == nullptr) {
        return;
    }
    MEDIA_LOG_I("HTTP ClearCacheBuffer begin.");
    isNeedDropData_.store(true);
    downloader->Pause();

    cacheMediaBuffer_->Clear();
    isNeedDropData_.store(false);
    downloader->Seek(readOffset_.load());
    writeOffset_.store(readOffset_.load());
    downloader->Resume();
    uint64_t freeSize = cacheMediaBuffer_->GetFreeSize();
    MEDIA_LOG_I("HTTP ClearCacheBuffer end, freeSize: " PUBLIC_LOG_U64, freeSize);
}

void HttpMediaDownloader::SetIsReportedErrorCode()
{
    isReportedErrorCode_.store(true);
}

bool HttpMediaDownloader::SetInitialBufferSize(int32_t offset, int32_t size)
{
    AutoLock lock(initCacheMutex_);
    bool isInitBufferSizeOk = GetCurrentBufferSize() >= static_cast<uint64_t>(size) || HandleBreak();
    auto downloader = GetDownloader();
    auto downloadRequest = GetDownloadRequest();
    if (isInitBufferSizeOk || !downloader || !downloadRequest || isTimeoutErrorNotified_.load()) {
        MEDIA_LOG_I("HTTP SetInitialBufferSize initCacheSize ok.");
        return false;
    }
    if (downloadRequest->IsChunkedVod()) {
        MEDIA_LOG_I("ChunkedVod, fail to SetInitBufferSize.");
        return false;
    }
    MEDIA_LOG_I("HTTP SetInitialBufferSize initCacheSize " PUBLIC_LOG_U32, size);
    if (!isBuffering_.load()) {
        isBuffering_.store(true);
    }
    expectOffset_.store(offset);
    initCacheSize_.store(size);
    return true;
}

void HttpMediaDownloader::SetPlayStrategy(const std::shared_ptr<PlayStrategy>& playStrategy)
{
    if (playStrategy == nullptr) {
        MEDIA_LOG_E("HTTP SetPlayStrategy error.");
        return;
    }
    if (playStrategy->bufferDurationForPlaying > 0) {
        bufferDurationForPlaying_ = playStrategy->bufferDurationForPlaying;
        waterlineForPlaying_ = static_cast<uint64_t>(static_cast<double>(CURRENT_BIT_RATE) /
            static_cast<double>(BYTES_TO_BIT) * bufferDurationForPlaying_);
        MEDIA_LOG_I("HTTP buffer duration for playing : " PUBLIC_LOG ".3f", bufferDurationForPlaying_);
    }
    if (playStrategy->width > 0 && playStrategy->width < std::numeric_limits<unsigned short>::max()
        && playStrategy->height > 0 && playStrategy->height < std::numeric_limits<unsigned short>::max()) {
        uint64_t res = 0;
        if (!SafeMul<uint64_t>(playStrategy->width, playStrategy->height, res)) {
            res = 0;
        }
        initResolution_ = static_cast<uint32_t>(res);
        ChooseStreamByResolution();
    }
}

bool HttpMediaDownloader::IsNeedBufferForPlaying()
{
    if (bufferDurationForPlaying_ <= 0 || !isDemuxerInitSuccess_.load() || !isBuffering_.load()) {
        return false;
    }
    if (GetCurrentBufferSize() >= waterlineForPlaying_ || HandleBreak()) {
        MEDIA_LOG_I("HTTP buffer duration for playing is enough, buffersize: " PUBLIC_LOG_U64 " waterLineAbove: "
                    PUBLIC_LOG_U64, GetCurrentBufferSize(), waterlineForPlaying_);
        AutoLock lk(bufferingEndMutex_);
        isBuffering_.store(false);
        bufferingEndCond_.NotifyAll();
        isDemuxerInitSuccess_.store(false);
        if (isRingBuffer_ && callback_.lock()) {
            MEDIA_LOG_I("HTTP ringbuffer BUFFERING_END");
        }
        return false;
    }
    return true;
}

void HttpMediaDownloader::NotifyInitSuccess()
{
    MEDIA_LOG_I("HTTP NotifyInitSuccess in");
    isDemuxerInitSuccess_.store(true);
    if (bufferDurationForPlaying_ <= 0 || currentBitRate_.load() <= 0) {
        return;
    }
    isBuffering_.store(true);
}

uint64_t HttpMediaDownloader::GetCachedDuration()
{
    MEDIA_LOG_I("HTTP GetCachedDuration: " PUBLIC_LOG_U64, cachedDuration_);
    return cachedDuration_;
}

void HttpMediaDownloader::RestartAndClearBuffer()
{
    auto downloader = GetDownloader();
    FALSE_RETURN_MSG(downloader != nullptr, "downloader is nullptr");
    FALSE_RETURN_MSG(ringBuffer_ != nullptr || cacheMediaBuffer_ != nullptr, "buffer is nullptr");
    MEDIA_LOG_I("HTTP RestartAndClearBuffer in.");
    {
        AutoLock lk(bufferingEndMutex_);
        isBuffering_.store(false);
        bufferingEndCond_.NotifyAll();
    }
    isAllowResume_.store(true);
    if (isRingBuffer_) {
        ringBuffer_->SetActive(false);
        downloader->Pause();
        ringBuffer_->SetActive(true);
        MEDIA_LOG_I("HTTP clear ringbuffer done.");
    } else {
        downloader->Pause();
        cacheMediaBuffer_->Clear();
        MEDIA_LOG_I("HTTP clear cachebuffer done.");
    }
    downloader->Resume();
    isAllowResume_.store(true);
    MEDIA_LOG_I("HTTP RestartAndClearBuffer out.");
}

bool HttpMediaDownloader::IsFlvLive()
{
    auto downloader = GetDownloader();
    FALSE_RETURN_V_MSG_E(downloader != nullptr, false, "downloader is nullptr");
    auto downloadRequest = GetDownloadRequest();
    FALSE_RETURN_V_MSG_E(downloadRequest != nullptr, false, "downloadRequest is nullptr");
    size_t fileContentLen = static_cast<size_t>(downloadRequest->GetFileContentLength());
    return fileContentLen == 0 && isRingBuffer_;
}

void HttpMediaDownloader::SetStartPts(int64_t startPts)
{
    flvStartPts_ = startPts;
}

void HttpMediaDownloader::SetExtraCache(uint64_t cacheDuration)
{
    extraCache_ = cacheDuration;
    MEDIA_LOG_D("SetExtraCache extraCache_=" PUBLIC_LOG_U64, extraCache_);
}

std::shared_ptr<PlayMediaStream> HttpMediaDownloader::FindStreamByBitRate(uint32_t bitRate)
{
    auto defaultStream = playMediaStreams_.front();
    uint32_t preBitrate = 0;
    for (const auto &stream : playMediaStreams_) {
        if (preBitrate == 0 && bitRate <= stream->bitrate) {
            break;
        } else if (bitRate > preBitrate && bitRate <= stream->bitrate) {
            uint32_t deltaA = bitRate - preBitrate;
            uint32_t deltaB = stream->bitrate - bitRate;
            if (deltaB < deltaA) {
                defaultStream = stream;
            }
            break;
        } else if (preBitrate == stream->bitrate) {
            continue;
        } else {
            defaultStream = stream;
            preBitrate = stream->bitrate;
        }
    }
    return defaultStream;
}

bool HttpMediaDownloader::SelectBitRate(uint32_t bitRate)
{
    if (playMediaStreams_.size() <= 1 || !isRingBuffer_) {
        MEDIA_LOG_E("HTTP SelectBitRate error.");
        return true;
    }
    auto downloader = GetDownloader();
    auto downloadRequest = GetDownloadRequest();
    if (ringBuffer_ == nullptr || downloader == nullptr || downloadRequest == nullptr) {
        return true;
    }
    MEDIA_LOG_I("HTTP SelectBitRate " PUBLIC_LOG_U32, bitRate);
    defaultStream_ = FindStreamByBitRate(bitRate);
    openTime_.store(steadyClock_.ElapsedMilliseconds());
    isSelectingBitrate_.store(true);
    ringBuffer_->SetActive(false, true);
    {
        std::lock_guard<std::mutex> lock(downloadSpeedsMutex_);
        downloadSpeeds_.clear();
    }
    downloader->Pause(false);
    ringBuffer_->SetActive(true, true);
    isSelectingBitrate_.store(false);
    std::string url = defaultStream_->url;
    AddParamForUrl(url, "startPts", std::to_string(flvStartPts_));
    MEDIA_LOG_I("flvStartPts_ " PUBLIC_LOG_D64, flvStartPts_);
    currentBitRate_.store(static_cast<int32_t>(defaultStream_->bitrate));
    downloadRequest->SetUrl(url);
    downloadRequest->SetRangePos(0, -1);
    downloader->Resume();
    return true;
}

void HttpMediaDownloader::AddParamForUrl(std::string& url, const std::string& key, const std::string& value)
{
    std::string param;
    if (url.find("?") == std::string::npos) {
        param = "?" + key + "=" + value;
    } else {
        param = "&" + key + "=" + value;
    }
    url += param;
}

void HttpMediaDownloader::SetMediaStreams(const MediaStreamList& mediaStreams)
{
    MEDIA_LOG_I("HTTP MediaStreams size is " PUBLIC_LOG_ZU, static_cast<size_t>(mediaStreams.size()));
    playMediaStreams_ = mediaStreams;
    defaultStream_ = playMediaStreams_.empty() ? nullptr : playMediaStreams_.front();
    ChooseStreamByResolution();
    auto callback = callback_.lock();
    if (!playMediaStreams_.empty() && callback != nullptr) {
        std::string type = "http";
        callback->OnEvent({PluginEventType::STREAM_UPDATE, {type}, "Stream update."});
    }
}

void HttpMediaDownloader::ChooseStreamByResolution()
{
    if (initResolution_ == 0) {
        return;
    }
    auto selected = ChooseInitialStream(playMediaStreams_, initResolution_);
    if (selected != nullptr) {
        defaultStream_ = selected;
    }
}

bool HttpMediaDownloader::CheckLoopTimeout(int64_t startLoopTime)
{
    int64_t now = loopInterruptClock_.ElapsedSeconds();
    int64_t loopDuration = now > startLoopTime ? now - startLoopTime : 0;
    bool isLoopTimeout = loopDuration > LOOP_TIMEOUT ? true : false;
    if (isLoopTimeout) {
        SetDownloadErrorState();
        MEDIA_LOG_E("loop timeout");
    }
    return isLoopTimeout;
}

void HttpMediaDownloader::SetIsTriggerAutoMode(bool isAuto)
{
    isAutoSelectBitrate_.store(isAuto);
}

bool HttpMediaDownloader::AutoSelectBitRate(uint32_t bitRate)
{
    SelectBitRate(bitRate);
    return true;
}

uint64_t HttpMediaDownloader::CalcAverageSpeed()
{
    uint64_t sumSpeed = 0;
    size_t speedsSize = 0;
    std::lock_guard<std::mutex> lock(downloadSpeedsMutex_);
    for (const auto &speed : downloadSpeeds_) {
        sumSpeed += speed;
    }
    speedsSize = downloadSpeeds_.size();
    return speedsSize != 0 ? sumSpeed / speedsSize : 0;
}

uint32_t HttpMediaDownloader::CalcDesiredBitRate(uint64_t aveSpeed)
{
    uint32_t desBitRate = 0;
    for (const auto &item : playMediaStreams_) {
        if (defaultStream_->bitrate == item->bitrate) {
            continue;
        }
        if (item->bitrate > 0 && item->bitrate == desBitRate) {
            break;
        }
        uint32_t smoothSpeed = static_cast<uint32_t>(aveSpeed * FLV_AUTO_SELECT_SMOOTH_FACTOR);
        if (defaultStream_->bitrate < item->bitrate && item->bitrate <= smoothSpeed) {
            desBitRate = item->bitrate;
        }
        if (defaultStream_->bitrate > item->bitrate && aveSpeed < defaultStream_->bitrate &&
            item->bitrate <= smoothSpeed) {
            desBitRate = item->bitrate;
        }
    }
    return desBitRate;
}

bool HttpMediaDownloader::CheckAutoSelectBitrate()
{
    if (!IsAutoSelectConditionOk()) {
        return false;
    }
    uint64_t aveSpeed = CalcAverageSpeed();
    uint32_t desBitRate = CalcDesiredBitRate(aveSpeed);
    if (desBitRate <= 0 || desBitRate == defaultStream_->bitrate) {
        return false;
    }
    MEDIA_LOG_I("HTTP CheckAutoSelectBitrate aveRate" PUBLIC_LOG_U64 " desRate " PUBLIC_LOG_U32, aveSpeed, desBitRate);
    auto callback = callback_.lock();
    if (isAutoSelectBitrate_.load() && callback) {
        callback->OnEvent({PluginEventType::FLV_AUTO_SELECT_BITRATE, {desBitRate},
            "auto select bitrate"});
    }
    return true;
}

void HttpMediaDownloader::ReportBitRate()
{
    if (!IsAutoSelectConditionOk()) {
        return;
    }
    uint64_t sumSpeed = 0;
    size_t speedsSize = 0;
    {
        std::lock_guard<std::mutex> lock(downloadSpeedsMutex_);
        for (const auto &speed : downloadSpeeds_) {
            sumSpeed += speed;
        }
        speedsSize = downloadSpeeds_.size();
    }
    auto aveSpeed = speedsSize != 0 ? sumSpeed / speedsSize : 0;
    auto callback = callback_.lock();
    if (callback != nullptr) {
        callback->OnEvent({PluginEventType::NETWORK_BITRATE_CHANGED, {static_cast<uint32_t>(aveSpeed)},
            "network bitrate change"});
    }
}

bool HttpMediaDownloader::IsAutoSelectConditionOk()
{
    if (!isAutoSelectBitrate_.load()) {
        return false;
    }
    if (!isRingBuffer_) {
        return false;
    }
    if (playMediaStreams_.size() <= 1) {
        return false;
    }
    if (defaultStream_ == nullptr) {
        return false;
    }
    if (isSelectingBitrate_.load()) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(downloadSpeedsMutex_);
        if (downloadSpeeds_.empty()) {
            return false;
        }
    }
    return true;
}

void HttpMediaDownloader::ClearBuffer()
{
    auto downloader = GetDownloader();
    FALSE_RETURN_MSG(downloader != nullptr, "downloader is nullptr, fail to ClearBuffer");
    FALSE_RETURN_MSG(ringBuffer_ != nullptr || cacheMediaBuffer_ != nullptr, "buffer is nullptr.");
    if (isRingBuffer_) {
        size_t sizeBefore = ringBuffer_->GetFreeSize();
        ringBuffer_->SetActive(false);
        ringBuffer_->SetActive(true);
        size_t sizeAfter = ringBuffer_->GetFreeSize();
        MEDIA_LOG_I("HTTP ClearBuffer done, sizeBefore: " PUBLIC_LOG_ZU " sizeAfter: " PUBLIC_LOG_ZU,
            sizeBefore, sizeAfter);
    } else {
        size_t sizeBefore = cacheMediaBuffer_->GetFreeSize();
        cacheMediaBuffer_->Clear();
        size_t sizeAfter = cacheMediaBuffer_->GetFreeSize();
        MEDIA_LOG_I("HTTP ClearBuffer done, sizeBefore: " PUBLIC_LOG_ZU " sizeAfter: " PUBLIC_LOG_ZU,
            sizeBefore, sizeAfter);
    }
}

uint64_t HttpMediaDownloader::GetMemorySize()
{
    if (totalBufferSize_ <= 0) {
        return 0;
    }
    return static_cast<uint64_t>(totalBufferSize_);
}

std::string HttpMediaDownloader::GetCurUrl()
{
    auto downloadRequest = GetDownloadRequest();
    FALSE_RETURN_V_MSG_E(downloadRequest != nullptr, "", "currentRequest_ is nullptr");
    GetContentLength();
    if (!downloadRequest->haveRedirectRetry_.load()) {
        return "";
    }
    return downloadRequest->GetUrl();
}

void HttpMediaDownloader::SetDownloader(std::shared_ptr<Downloader> downloader)
{
    std::unique_lock<std::shared_mutex> lock(downloaderMutex_);
    downloader_ = std::move(downloader);
}

void HttpMediaDownloader::InjectDownloader(std::shared_ptr<Downloader> downloader)
{
    if (downloader == nullptr) {
        // Fallback: restore the self-built downloader saved during the prior inject.
        if (selfDownloader_ != nullptr) {
            SetDownloader(selfDownloader_);
            if (downloadMetricsInfo_ != nullptr) {
                selfDownloader_->SetDownloadCallback(downloadMetricsInfo_);
            }
            MEDIA_LOG_I("media=%{public}" PRIu64 " event=downloader_inject_reverted", avcodecUniqueId_);
        }
        return;
    }
    // Save self-built downloader for potential fallback before replacing it.
    selfDownloader_ = GetDownloader();
    SetDownloader(downloader);
    // The injected downloader was already Init'd during sniffing; rebind the metrics callback
    // so download statistics continue to flow through downloadMetricsInfo_.
    if (downloadMetricsInfo_ != nullptr) {
        downloader->SetDownloadCallback(downloadMetricsInfo_);
    }
    MEDIA_LOG_I("media=%{public}" PRIu64 " event=downloader_injected", avcodecUniqueId_);
}

std::shared_ptr<Downloader> HttpMediaDownloader::GetDownloader() const
{
    std::shared_lock<std::shared_mutex> lock(downloaderMutex_);
    return downloader_;
}

void HttpMediaDownloader::InheritHeaderInfo(const HeaderInfoSnapshot& snapshot)
{
    if (hasInheritedHeader_ || snapshot.fileContentLen <= 0) {
        return;
    }
    inheritedHeaderSnapshot_ = snapshot;
    hasInheritedHeader_ = true;
    MEDIA_LOG_I("media=%{public}" PRIu64 " event=header_snapshot_inherited fileContentLen=" PUBLIC_LOG_D64,
        avcodecUniqueId_, snapshot.fileContentLen);
}

void HttpMediaDownloader::SetDownloadRequest(std::shared_ptr<DownloadRequest> downloadRequest)
{
    std::unique_lock<std::shared_mutex> lock(downloadRequestMutex_);
    downloadRequest_ = std::move(downloadRequest);
}

std::shared_ptr<DownloadRequest> HttpMediaDownloader::GetDownloadRequest() const
{
    std::shared_lock<std::shared_mutex> lock(downloadRequestMutex_);
    return downloadRequest_;
}

Status HttpMediaDownloader::GetStreamInfo(std::vector<StreamInfo>& streams, bool isUpdate)
{
    for (size_t index = 0; index < playMediaStreams_.size(); index++) {
        if (playMediaStreams_[index] == nullptr) {
            MEDIA_LOG_W("playMediaStreams_ index: [%{public}u] is nullptr.", static_cast<uint32_t>(index));
            continue;
        }
        StreamInfo info;
        info.streamId = static_cast<int32_t>(index);
        info.type = StreamType::MIXED;
        info.bitRate = playMediaStreams_[index]->bitrate;
        info.videoWidth = static_cast<int32_t>(playMediaStreams_[index]->width);
        info.videoHeight = static_cast<int32_t>(playMediaStreams_[index]->height);
        if (defaultStream_ != nullptr &&
          (playMediaStreams_[index]->url == defaultStream_->url &&
           playMediaStreams_[index]->width == defaultStream_->width &&
           playMediaStreams_[index]->height == defaultStream_->height &&
           playMediaStreams_[index]->bitrate == defaultStream_->bitrate)) {
            streams.insert(streams.begin(), info);
        } else {
            streams.push_back(info);
        }
    }
    return Status::OK;
}
}
}
}
}
