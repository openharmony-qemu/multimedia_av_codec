/*
 * Copyright (c) 2024-2026 Huawei Device Co., Ltd.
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
#define HST_LOG_TAG "HlsSegmentManager"

#include <arpa/inet.h>
#include <netdb.h>
#include <regex>
#include <algorithm>
#include <chrono>
#include <utility>
#include <cstdint>
#include <unordered_map>
#include "hls_segment_manager.h"
#include "media_downloader.h"
#include "hls_playlist_downloader.h"
#include "securec.h"
#include "plugin/plugin_time.h"
#include "openssl/aes.h"
#include "network/network_typs.h"
#include "common/media_core.h"
#include "avcodec_trace.h"
#include "safe_arithmetic.h"
#include "utils/time_utils.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {
namespace {
constexpr int MIN_WIDTH = 480;
constexpr int SECOND_WIDTH = 720;
constexpr int THIRD_WIDTH = 1080;
constexpr uint32_t SAMPLE_INTERVAL = 1000; // Sampling time interval: ms
constexpr int START_PLAY_WATER_LINE = 128 * 1024;
constexpr int DATA_USAGE_INTERVAL = 300 * 1000;
constexpr double ZERO_THRESHOLD = 1e-9;
constexpr size_t PLAY_WATER_LINE = 5 * 1024;
constexpr int IS_DOWNLOAD_MIN_BIT = 100; // Determine whether it is downloading
constexpr uint32_t DURATION_CHANGE_AMOUT_MILLISECONDS = 500;
constexpr int SEEK_STATUS_RETRY_TIMES = 100;
constexpr int SEEK_STATUS_SLEEP_TIME = 50;
constexpr uint64_t CURRENT_BIT_RATE = 200 * 1024; // bps
constexpr int32_t ONE_SECONDS = static_cast<int32_t>(S_2_MS);
constexpr float CACHE_LEVEL_1 = 0.5;
constexpr float DEFAULT_CACHE_TIME = 1;
constexpr int TRANSFER_SIZE_RATE_2 = 2;
constexpr int TRANSFER_SIZE_RATE_3 = 3;
constexpr int TRANSFER_SIZE_RATE_4 = 4;
constexpr int CACHE_BUFFER_FULL_LOOP_INTERVAL = 100;
constexpr size_t MAX_BUFFERING_TIME_OUT = 30 * 1000;
constexpr size_t MAX_BUFFERING_TIME_OUT_DELAY = 60 * 1000;
constexpr int32_t HALF_DIVIDE = 2;
constexpr uint64_t READ_BACK_SAVE_SIZE = 200 * 1024;
constexpr int32_t SAVE_DATA_LOG_FREQUENCY = 50;
constexpr uint32_t KILO = 1024;
constexpr float DOWNLOAD_RESUME_THRESHOLD_RATIO = 0.5;
constexpr float DOWNLOAD_THROTTLE_THRESHOLD_RATIO = 0.25;
constexpr float SOURCE_LOADER_CLEAR_THRESHOLD_RATIO = 0.3;
constexpr int MAX_RETRY = 10;
constexpr uint32_t MAX_LOOP_TIMES = 100;
constexpr uint64_t MAX_EXPECT_DURATION = 19;
constexpr uint32_t POP_TIME_OUT_MS = 1;
constexpr size_t ADJUST_SIZE = 200 * 1024;
constexpr int64_t SEEK_WAIT_TIME = 5;
constexpr int BITS_PER_BYTE = 8;
constexpr size_t SEQ_IV_OFFSET = HlsSegmentManager::AES_BLOCK_LEN / 2;
constexpr size_t MAX_FRAGMENT_TRACKING = 100000;

uint64_t SpliceOffset(uint32_t tsIndex, uint32_t offset32)
{
    uint64_t offset64 = 0;
    offset64 = tsIndex;
    offset64 = (offset64 << 32); // 32
    offset64 |= offset32;
    return offset64;
}
} // namespace

const std::map<HlsSegmentType, size_t> HlsSegmentManager::MIN_BUFFER_SIZE = {
    { HlsSegmentType::SEG_VIDEO, VIDEO_MIN_BUFFER_SIZE},
    { HlsSegmentType::SEG_AUDIO, 400 * 1024},
    { HlsSegmentType::SEG_SUBTITLE, 200 * 1024},
};

const std::map<HlsSegmentType, size_t> HlsSegmentManager::MAX_CACHE_BUFFER_SIZE = {
    {HlsSegmentType::SEG_VIDEO, VIDEO_MAX_CACHE_BUFFER_SIZE},
    {HlsSegmentType::SEG_AUDIO, 1 * 1024 * 1024},
    {HlsSegmentType::SEG_SUBTITLE, 500 * 1024},
};

//   hls manifest, m3u8 --- content get from m3u8 url, we get play list from the content
//   fragment --- one item in play list, download media data according to the fragment address.
HlsSegmentManager::HlsSegmentManager(int expectBufferDuration, bool userDefinedDuration,
    const std::map<std::string, std::string>& httpHeader, HlsSegmentType type,
    std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader)
{
    SetType(type);
    if (userDefinedDuration) {
        userDefinedBufferDuration_ = userDefinedDuration;
        expectDuration_ = static_cast<uint64_t>(expectBufferDuration);
        expectDuration_ = std::min(expectDuration_, MAX_EXPECT_DURATION);
        totalBufferSize_ = expectDuration_ * CURRENT_BIT_RATE;
    } else {
        cacheMediaBuffer_ = std::make_shared<CacheMediaChunkBufferHlsImpl>();
        cacheMediaBuffer_->Init(maxCacheBufferSize_, CHUNK_SIZE);
        bufferingTime_.store(static_cast<size_t>(steadyClock_.ElapsedMilliseconds()));
        totalBufferSize_ = maxCacheBufferSize_;
        memorySize_ = maxCacheBufferSize_;
    }
    httpHeader_ = httpHeader;
    timeoutInterval_ = MAX_BUFFERING_TIME_OUT;
    if (sourceLoader != nullptr) {
        sourceLoader_ = sourceLoader;
        MEDIA_LOG_I("HLS app download, type: %{public}d", type_);
    }
    MEDIA_LOG_I("HLS constructor size: " PUBLIC_LOG_ZU " userDefinedDuration:" PUBLIC_LOG_D32 ", type: %{public}d",
        totalBufferSize_, userDefinedDuration, type_);
}

HlsSegmentManager::HlsSegmentManager(std::string mimeType, HlsSegmentType type,
    const std::map<std::string, std::string>& httpHeader)
{
    SetType(type);
    mimeType_ = mimeType;
    cacheMediaBuffer_ = std::make_shared<CacheMediaChunkBufferHlsImpl>();
    httpHeader_ = httpHeader;
    timeoutInterval_ = MAX_BUFFERING_TIME_OUT;
    cacheMediaBuffer_->Init(maxCacheBufferSize_, CHUNK_SIZE);
    totalBufferSize_ = maxCacheBufferSize_;
    memorySize_ = maxCacheBufferSize_;
    MEDIA_LOG_I("HLS constructor size: " PUBLIC_LOG_ZU ", type: %{public}d", totalBufferSize_, type_);
}

HlsSegmentManager::HlsSegmentManager(const std::shared_ptr<HlsSegmentManager> &other,
    HlsSegmentType type)
{
    SetType(type);
    FALSE_RETURN_MSG(other != nullptr, "other is nullptr");
    userDefinedBufferDuration_ = other->userDefinedBufferDuration_;
    if (userDefinedBufferDuration_) {
        expectDuration_ = other->expectDuration_;
        totalBufferSize_ = other->totalBufferSize_;
    } else {
        cacheMediaBuffer_ = std::make_shared<CacheMediaChunkBufferHlsImpl>();
        cacheMediaBuffer_->Init(maxCacheBufferSize_, CHUNK_SIZE);
        bufferingTime_.store(static_cast<size_t>(steadyClock_.ElapsedMilliseconds()));
        totalBufferSize_ = maxCacheBufferSize_;
        memorySize_ = maxCacheBufferSize_;
    }
    sourceLoader_ = other->sourceLoader_;
    mimeType_ = other->mimeType_;
    // Bug32: other 为可能存活的共享对象，经锁内快照读其 httpHeader_，避免读撕裂
    httpHeader_ = other->GetHttpHeaderSnapshot();
    timeoutInterval_ = MAX_BUFFERING_TIME_OUT;
    MEDIA_LOG_I("HLS copy constructor size: " PUBLIC_LOG_ZU ", type: %{public}d", totalBufferSize_, type_);
}

void HlsSegmentManager::SetType(HlsSegmentType type)
{
    type_ = type;
    auto minBufferSizeIt = MIN_BUFFER_SIZE.find(type_);
    if (minBufferSizeIt != MIN_BUFFER_SIZE.end()) {
        minBufferSize_ = minBufferSizeIt->second;
    } else {
        minBufferSize_ = VIDEO_MIN_BUFFER_SIZE;
    }
    auto maxCacheBufferSizeIt = MAX_CACHE_BUFFER_SIZE.find(type_);
    if (maxCacheBufferSizeIt != MAX_CACHE_BUFFER_SIZE.end()) {
        maxCacheBufferSize_ = maxCacheBufferSizeIt->second;
    } else {
        maxCacheBufferSize_ = VIDEO_MAX_CACHE_BUFFER_SIZE;
    }
}

void HlsSegmentManager::SetSourceStatisticsDfx(
    std::shared_ptr<OHOS::MediaAVCodec::SourceStatisticsReportInfo> rpInfoPtr)
{
    reportInfo_ = rpInfoPtr;
}

void HlsSegmentManager::Init()
{
    if (sourceLoader_ != nullptr) {
        downloader_ = std::make_shared<Downloader>("hlsMedia", sourceLoader_);
        MEDIA_LOG_I("HLS app download, type: %{public}d", type_);
    } else {
        downloader_ = std::make_shared<Downloader>("hlsMedia");
    }
    if (downloader_ != nullptr && downloadCallback_ != nullptr) {
        downloader_->SetDownloadCallback(downloadCallback_);
    }
    downloader_->Init();
    playList_ = std::make_shared<BlockingQueue<PlayInfo>>("PlayList");
    auto weakDownloader = weak_from_this();
    dataSave_ = [weakDownloader] (uint8_t*&& data, uint32_t&& len, bool&& notBlock) -> uint32_t {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_V_MSG(shareDownloader != nullptr, 0u, "dataSave_, Hls Media Downloader already destructed.");
        return shareDownloader->SaveData(std::forward<decltype(data)>(data), std::forward<decltype(len)>(len),
            std::forward<decltype(notBlock)>(notBlock));
    };
    // Bug32: Init 可能与 SaveHttpHeader 并发，锁内快照 httpHeader_ 后使用
    auto httpHeaderSnapshot = GetHttpHeaderSnapshot();
    if (sourceLoader_ != nullptr) {
        playlistDownloader_ = std::make_shared<HlsPlayListDownloader>(httpHeaderSnapshot, sourceLoader_);
    } else {
        playlistDownloader_ = std::make_shared<HlsPlayListDownloader>(httpHeaderSnapshot, nullptr);
    }
    if (playlistDownloader_ != nullptr && downloadCallback_ != nullptr) {
        playlistDownloader_->SetDownloadCallback(downloadCallback_);
    }
    FALSE_RETURN_MSG(playlistDownloader_ != nullptr, "init playlistDownloader_ is nullptr");
    playlistDownloader_->Init();
    playlistDownloader_->SetSourceStatisticsDfx(reportInfo_, IsHlsFmp4());
    writeBitrateCaculator_ = std::make_shared<WriteBitrateCaculator>();
    waterLineAbove_ = PLAY_WATER_LINE;
    steadyClock_.Reset();
    loopInterruptClock_.Reset();
}

void HlsSegmentManager::SetDownloadCallback(const std::shared_ptr<DownloadMetricsInfo> &callback)
{
    downloadCallback_ = callback;
}

void HlsSegmentManager::InjectDownloader(std::shared_ptr<Downloader> downloader)
{
    // Forward to the playlist downloader: the m3u8 request is what benefits from reusing the
    // sniffer's session. The media-segment downloader_ ("hlsMedia") stays self-built since
    // segments are independent requests.
    if (playlistDownloader_ != nullptr) {
        playlistDownloader_->SetDownloader(downloader);
    }
}

void HlsSegmentManager::SetDefaultStreamId(int32_t &videoStreamId, int32_t &audioStreamId, int32_t &subTitleStreamId)
{
    if (playlistDownloader_ != nullptr) {
        playlistDownloader_->SetDefaultStreamId(videoStreamId, audioStreamId, subTitleStreamId);
    }
}

HlsSegmentManager::~HlsSegmentManager()
{
    MEDIA_LOG_I("%{public}" PRIu64 " ~HlsSegmentManager dtor in, type: %{public}d", avcodecUniqueId_, type_);
    if (downloader_ != nullptr) {
        downloader_->Stop(false);
    }
    // Bug12(#176): dataSave_ 回调经 weak_from_this 持有本对象 shared_ptr，Stop(false) 后仍可能有
    // 在飞的 SaveData 正在访问 cacheMediaBuffer_；此处置空须持 cacheBufferMutex_，
    // 与写路径快照（GetCacheMediaBufferSnapshot）互斥，消除判空与使用之间的 TOCTOU 窗口
    {
        AutoLock lock(cacheBufferMutex_);
        cacheMediaBuffer_ = nullptr;
    }
    if (playlistDownloader_ != nullptr) {
        playlistDownloader_ = nullptr;
    }
    SetAesDecryptor(nullptr);
    MEDIA_LOG_I("%{public}" PRIu64 " ~HlsSegmentManager dtor out, type: %{public}d, "
        "writeTsIndex: " PUBLIC_LOG_U32 " writeOffset: " PUBLIC_LOG_U64, avcodecUniqueId_, type_,
        writeTsIndex_.load(), writeOffset_.load());
    FALSE_RETURN_MSG(reportInfo_ != nullptr, "reportInfo_ is nullptr");
    FALSE_RETURN_MSG(downloader_ != nullptr, "downloader_ is nullptr");
    reportInfo_->ca_ = downloader_->GetCertIssuerNames();
}

std::string HlsSegmentManager::GetContentType()
{
    FALSE_RETURN_V(downloader_ != nullptr, "");
    MEDIA_LOG_I("GetContentType type: %{public}d", type_);
    return downloader_->GetContentType();
}

void HlsSegmentManager::SetDownloaderRequestCb(
    StatusCallbackFunc& statusCallback, DownloadDoneCbFunc& downloadDoneCallback)
{
    auto weakDownloader = weak_from_this();
    statusCallback = [weakDownloader] (DownloadStatus&& status, std::shared_ptr<Downloader>& downloader,
                                        std::shared_ptr<DownloadRequest>& request) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "statusCallback, Hls Media Downloader already destructed.");
        shareDownloader->statusCallback_(status, shareDownloader->downloader_,
            std::forward<decltype(request)>(request));
    };
    downloadDoneCallback = [weakDownloader] (const std::string &url, const std::string& location) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "downloadDoneCb, Hls Media Downloader already destructed.");
        shareDownloader->UpdateDownloadFinished(url, location);
    };
}

void HlsSegmentManager::EvictFragmentMapIfNeeded(std::map<std::string, bool>& fragmentMap, const std::string& tag)
{
    if (fragmentMap.size() >= MAX_FRAGMENT_TRACKING) {
        MEDIA_LOG_W("%{public}s size " PUBLIC_LOG_ZU " exceeds max " PUBLIC_LOG_ZU
            ", evict oldest, type: %{public}d", tag.c_str(), fragmentMap.size(), MAX_FRAGMENT_TRACKING, type_);
        fragmentMap.erase(fragmentMap.begin());
    }
}

void HlsSegmentManager::PutRequestIntoDownloader(const PlayInfo& playInfo)
{
    if (IsFragmentRepeatRequest(playInfo.url_)) {
        return;
    }
    StatusCallbackFunc realStatusCallback = nullptr;
    DownloadDoneCbFunc downloadDoneCallback = nullptr;
    SetDownloaderRequestCb(realStatusCallback, downloadDoneCallback);
    RequestInfo requestInfo;
    requestInfo.url = playInfo.rangeUrl_.empty() ? playInfo.url_ : playInfo.rangeUrl_;
    // Bug32: 锁内快照 httpHeader_，与 SaveHttpHeader 写入互斥，避免 map 读撕裂
    requestInfo.httpHeader = GetHttpHeaderSnapshot();
    bool isRequestWholeFile = playInfo.rangeUrl_.empty() ? true : playInfo.length_ <= 0;
    currentSequence_ = playInfo.sequence_;
    SetDownloadRequest(std::make_shared<DownloadRequest>(playInfo.duration_, dataSave_,
                                                         realStatusCallback, requestInfo, isRequestWholeFile));
    MarkFragmentDownloadStart(playInfo.url_);
    int64_t startTimePos = playInfo.startTimePos_;
    curUrl_ = playInfo.rangeUrl_.empty() ? playInfo.url_ : playInfo.rangeUrl_;
    InitReadIndexOnFirstRequest();
    writeOffset_ = SpliceOffset(writeTsIndex_, 0);
    MEDIA_LOG_I("HLS PutRequestIntoDownloader update writeOffset_: " PUBLIC_LOG_U64 " writeTsIndex_: " PUBLIC_LOG_U32
        ", streamId: " PUBLIC_LOG_U32 ", type: %{public}d", writeOffset_.load(), writeTsIndex_.load(),
        playInfo.streamId_, type_);
    UpdateTsStorageAndIndexMap(playInfo.url_);
    UpdateAesDecryptor(playInfo);
    ConfigureAndDownload(playInfo, isRequestWholeFile, startTimePos, downloadDoneCallback);
}

bool HlsSegmentManager::IsFragmentRepeatRequest(const std::string& url)
{
    std::lock_guard<std::mutex> lock(fragmentMapMutex_);
    auto it = fragmentDownloadStart.find(url);
    if (it != fragmentDownloadStart.end() && it->second) {
        MEDIA_LOG_I("PutRequestIntoDownloader playinfo is repeat");
        writeTsIndex_ > 0 ? writeTsIndex_-- : 0;
        return true;
    }
    return false;
}

void HlsSegmentManager::MarkFragmentDownloadStart(const std::string& url)
{
    std::lock_guard<std::mutex> lock(fragmentMapMutex_);
    EvictFragmentMapIfNeeded(fragmentDownloadStart, "fragmentDownloadStart");
    fragmentDownloadStart[url] = true;
}

void HlsSegmentManager::InitReadIndexOnFirstRequest()
{
    if (writeTsIndex_ != 0) {
        return;
    }
    readOffset_ = SpliceOffset(writeTsIndex_, 0);
    MEDIA_LOG_I("HLS PutRequest init readOffset." PUBLIC_LOG_U64 ", type: %{public}d", readOffset_.load(), type_);
    readTsIndex_.store(writeTsIndex_.load());
    MEDIA_LOG_I("readTsIndex_, PutRequestIntoDownloader init readTsIndex_." PUBLIC_LOG_U32 ", type: %{public}d",
        readTsIndex_.load(), type_);
}

void HlsSegmentManager::UpdateTsStorageAndIndexMap(const std::string& url)
{
    {
        AutoLock lock(tsInfoMutex_);
        if (tsStorageInfo_.find(writeTsIndex_) == tsStorageInfo_.end()) {
            tsStorageInfo_[writeTsIndex_] = std::make_pair(0, false);
        }
    }
    {
        std::lock_guard<std::mutex> lock(infoIndexMapMutex_);
        InfoIndexMap_.writeMap[writeTsIndex_] = url;
    }
}

void HlsSegmentManager::ConfigureAndDownload(const PlayInfo& playInfo, bool isRequestWholeFile,
    int64_t startTimePos, DownloadDoneCbFunc downloadDoneCallback)
{
    auto downloadRequest = GetDownloadRequest();
    {
        AutoLock lock(tsInfoMutex_);
        tsStreamIdInfo_[writeTsIndex_] = playInfo.streamId_;
    }
    if (!playInfo.rangeUrl_.empty() && !isRequestWholeFile) {
        int64_t endPos = 0;
        if (playInfo.length_ > 0) {
            if (!SafeAdd(playInfo.offset_, playInfo.length_ - 1, endPos)) {
                MEDIA_LOG_E("range pos overflow, offset " PUBLIC_LOG_D64 " length " PUBLIC_LOG_D64,
                    playInfo.offset_, playInfo.length_);
                return;
            }
        }
        downloadRequest->SetRangePos(playInfo.offset_, endPos);
    }
    downloadRequest->SetRequestProtocolType(RequestProtocolType::HLS);
    downloadRequest->SetDownloadDoneCb(downloadDoneCallback);
    downloadRequest->SetStartTimePos(startTimePos);
    downloadRequest->SetRequestType(RequestType::HLS_MEDIA_DATA);
    downloader_->Download(downloadRequest, -1); // -1
    downloader_->Start();
}

void HlsSegmentManager::UpdateAesDecryptor(const PlayInfo& playInfo)
{
    FALSE_RETURN(playlistDownloader_ != nullptr);
    auto decryptor = playlistDownloader_->GetAesDecryptor(playInfo.keyIndex_);
    if (decryptor == nullptr && playInfo.keyIndex_ > 0) {
        constexpr uint32_t KEY_WAIT_TIMEOUT_MS = 5000;
        bool ready = playlistDownloader_->WaitForKeyReady(playInfo.keyIndex_, KEY_WAIT_TIMEOUT_MS);
        if (ready) {
            decryptor = playlistDownloader_->GetAesDecryptor(playInfo.keyIndex_);
        } else {
            MEDIA_LOG_E("Key not ready for keyIndex" PUBLIC_LOG_U64, playInfo.keyIndex_);
        }
    }
    SetAesDecryptor(decryptor);
    if (decryptor && !playlistDownloader_->HasExplicitIv(playInfo.keyIndex_)) {
        uint8_t fragmentIv[AES_BLOCK_LEN] = {0};
        uint64_t seq = static_cast<uint64_t>(playInfo.sequence_);
        for (size_t i = 0; i < SEQ_IV_OFFSET; i++) {
            fragmentIv[SEQ_IV_OFFSET + i] = static_cast<uint8_t>(seq >> ((SEQ_IV_OFFSET - 1 - i) * BITS_PER_BYTE));
        }
        decryptor->SetIv(fragmentIv, sizeof(fragmentIv));
    }
}

void HlsSegmentManager::SetAesDecryptor(std::shared_ptr<AesDecryptor> aesDecryptor)
{
    std::unique_lock<std::shared_mutex> lock(aesDecryptorMutex_);
    aesDecryptor_ = aesDecryptor;
}

std::shared_ptr<AesDecryptor> HlsSegmentManager::GetAesDecryptor()
{
    std::shared_lock<std::shared_mutex> lock(aesDecryptorMutex_);
    return aesDecryptor_;
}

void HlsSegmentManager::SaveHttpHeader(const std::map<std::string, std::string>& httpHeader)
{
    // Bug32: 与 PutRequestIntoDownloader/Init 等读点互斥，保护 std::map 赋值不撕裂
    std::lock_guard<std::mutex> lock(httpHeaderMutex_);
    httpHeader_ = httpHeader;
}

bool HlsSegmentManager::Open(const std::string& url, const std::map<std::string, std::string>& httpHeader)
{
    FALSE_RETURN_V_MSG(playlistDownloader_ != nullptr, false, "Open no playlistDownloader_");
    isDownloadFinish_ = false;
    SaveHttpHeader(httpHeader);
    writeBitrateCaculator_->StartClock();
    playlistDownloader_->SetPlayListCallback(std::weak_ptr<PlayListChangeCallback>(weak_from_this()));
    playlistDownloader_->SetMimeType(mimeType_);
    playlistDownloader_->Open(url, httpHeader);
    steadyClock_.Reset();
    openTime_ = steadyClock_.ElapsedMilliseconds();
    InitCacheWithDuration();
    return true;
}

void HlsSegmentManager::InitCacheWithDuration()
{
    if (!userDefinedBufferDuration_) {
        return;
    }
    MEDIA_LOG_I("HLS setting buffer size: %{public}zu, min: %{public}zu, max: %{public}zu, type: %{public}d",
        totalBufferSize_, minBufferSize_, maxCacheBufferSize_, type_);
    auto expectBufferSize = static_cast<size_t>(expectDuration_ * CURRENT_BIT_RATE);
    totalBufferSize_ = std::max(std::min(expectBufferSize, maxCacheBufferSize_), minBufferSize_);
    // 持 cacheBufferMutex_ 置换，与 SaveData 写路径快照互斥，避免置换期间的撕裂读/UAF (#176)
    {
        AutoLock lock(cacheBufferMutex_);
        cacheMediaBuffer_ = std::make_shared<CacheMediaChunkBufferHlsImpl>();
        cacheMediaBuffer_->Init(totalBufferSize_, CHUNK_SIZE);
    }
    memorySize_ = totalBufferSize_;
}

void HlsSegmentManager::Close(bool isAsync)
{
    MEDIA_LOG_I("%{public}" PRIu64 " HLS Close enter, type: %{public}d", avcodecUniqueId_, type_);
    isInterrupt_.store(true);
    if (playList_) {
        playList_->SetActive(false);
    }
    if (playlistDownloader_) {
        playlistDownloader_->Close();
    }
    if (downloader_) {
        downloader_->Stop(isAsync);
    }
    {
        std::lock_guard<std::mutex> fragmentLock(fragmentMapMutex_);
        fragmentDownloadStart.clear();
        fragmentPushed.clear();
    }
    isStopped = true;
    if (!isDownloadFinish_) {
        MEDIA_LOG_D("HLS Download close, average download speed: " PUBLIC_LOG_D32 " bit/s, type: %{public}d",
            avgDownloadSpeed_, type_);
        int64_t nowTime = steadyClock_.ElapsedMilliseconds();
        auto downloadTime = std::abs(nowTime - startDownloadTime_);
        MEDIA_LOG_D("HLS Download close, Data usage: " PUBLIC_LOG_U64 " bits in " PUBLIC_LOG_D64 "ms, type: %{public}d",
            totalBits_, downloadTime, type_);
    }
}

void HlsSegmentManager::Pause()
{
    FALSE_RETURN_MSG(playlistDownloader_ != nullptr, "Pause no playlistDownloader_");
    MEDIA_LOG_I("HLS Pause enter, type: %{public}d", type_);
    playlistDownloader_->Pause();
}

void HlsSegmentManager::Resume()
{
    FALSE_RETURN_MSG(playlistDownloader_ != nullptr, "Resume no playlistDownloader_");
    MEDIA_LOG_I("HLS Resume enter, type: %{public}d", type_);
    playlistDownloader_->Resume();
}

bool HlsSegmentManager::CheckReadStatus()
{
    // eos:palylist is empty, request is finished, hls is vod, do not select bitrate
    FALSE_RETURN_V(playlistDownloader_ != nullptr, false);
    auto downloadRequest = GetDownloadRequest();
    FALSE_RETURN_V(downloadRequest != nullptr, false);
    FALSE_RETURN_V(playList_ != nullptr, false);
    isEos_ = playList_->Empty() && (downloadRequest != nullptr) && downloadRequest->IsEos() &&
        playlistDownloader_ != nullptr && (playlistDownloader_->GetDuration() > 0) &&
        playlistDownloader_->IsParseAndNotifyFinished();
    if (isEos_) {
        return true;
    }
    if (playlistDownloader_->GetDuration() > 0 && playlistDownloader_->IsParseAndNotifyFinished() &&
        seekTime_ >= static_cast<uint64_t>(playlistDownloader_->GetDuration())) {
        MEDIA_LOG_I("HLS seek to tail, type: %{public}d", type_);
        return true;
    }
    return false;
}

bool HlsSegmentManager::CheckBreakCondition()
{
    if (downloadErrorState_) {
        MEDIA_LOG_I("HLS downloadErrorState break, type: %{public}d", type_);
        return true;
    }
    if (CheckReadStatus()) {
        MEDIA_LOG_I("HLS download complete break, type: %{public}d", type_);
        return true;
    }
    return false;
}

void HlsSegmentManager::HandleFfmpegReadback(uint64_t ffmpegOffset)
{
    if (notNeedReadBack_.load()) {
        ffmpegOffset_ = ffmpegOffset;
        return;
    }
    if (curStreamId_ > 0 && isNeedResetOffset_.load()) {
        ffmpegOffset_ = ffmpegOffset;
        return;
    }
    if (ffmpegOffset_ <= ffmpegOffset) {
        return;
    }
    MEDIA_LOG_D("HLS Read back, ffmpegOffset: " PUBLIC_LOG_U64 " ffmpegOffset: " PUBLIC_LOG_U64 ", type: %{public}d",
        ffmpegOffset_, ffmpegOffset, type_);
    uint64_t readBack = ffmpegOffset_ - ffmpegOffset;
    uint64_t curTsHaveRead = readOffset_ > SpliceOffset(readTsIndex_.load(), 0) ?
        readOffset_ - SpliceOffset(readTsIndex_.load(), 0) : 0;
    AutoLock lock(tsInfoMutex_);
    if (curTsHaveRead >= readBack) {
        readOffset_ -= readBack;
        MEDIA_LOG_D("HLS Read back, current ts, update readOffset: " PUBLIC_LOG_U64 ", type: %{public}d",
            readOffset_.load(), type_);
    } else {
        if (readTsIndex_.load() == 0) {
            readOffset_ = 0; // Cross ts readback, but this is the first ts, so reset readOffset.
            MEDIA_LOG_W("HLS Read back, this is the first ts: " PUBLIC_LOG_U64 ", type: %{public}d", readOffset_.load(),
                type_);
            return;
        }
        if (tsStorageInfo_.find(readTsIndex_.load() - 1) == tsStorageInfo_.end()) {
            readOffset_ = readOffset_ > curTsHaveRead ? readOffset_ - curTsHaveRead : 0;
            MEDIA_LOG_W("HLS Read back, last ts is not ready, update readOffset to readTsIndex head: "
                PUBLIC_LOG_U64 ", type: %{public}d", readOffset_.load(), type_);
            return;
        }
        readTsIndex_.fetch_sub(1);
        uint64_t lastTsReadBack = readBack - curTsHaveRead;
        uint32_t readTsIndexTempValue = readTsIndex_.load();
        uint32_t offset32 = 0;
        if (tsStorageInfo_.find(readTsIndex_.load()) != tsStorageInfo_.end()) {
            offset32 = tsStorageInfo_[readTsIndex_.load()].first >= lastTsReadBack ?
                tsStorageInfo_[readTsIndex_.load()].first - lastTsReadBack : 0;
            readOffset_ = SpliceOffset(readTsIndex_.load(), offset32);
            MEDIA_LOG_I("HLS Read back, last ts, update readTsIndex: " PUBLIC_LOG_U32
                " update readOffset: " PUBLIC_LOG_U64 ", type: %{public}d",
                readTsIndexTempValue, readOffset_.load(), type_);
        }
    }
}

bool HlsSegmentManager::CheckDataIntegrity()
{
    AutoLock lock(tsInfoMutex_);
    if (tsStorageInfo_.find(readTsIndex_.load()) != tsStorageInfo_.end() &&
        !tsStorageInfo_[readTsIndex_.load()].second) {
        return readTsIndex_.load() == writeTsIndex_;
    } else {
        uint64_t head = SpliceOffset(readTsIndex_.load(), 0);
        uint64_t hasRead = readOffset_ >= head ? readOffset_ - head : 0;
        uint64_t bufferSize = tsStorageInfo_[readTsIndex_.load()].first >= hasRead ?
            tsStorageInfo_[readTsIndex_.load()].first - hasRead : 0;
        return bufferSize == GetBufferSize();
    }
}

bool HlsSegmentManager::CheckLiveLastSegment()
{
    if (playList_ == nullptr) {
        return false;
    }
    return lastPlaychanged_.load() && playList_->Size() == 0 &&
        readTsIndex_.load() == writeTsIndex_ && GetBufferSize() > 0;
}
 
bool HlsSegmentManager::CheckVodEnd()
{
    AutoLock lock(tsInfoMutex_);
    if (playlistDownloader_ != nullptr && playlistDownloader_->IsLiveEnd()) {
        return false;
    }
    bool isFinishedPlay = CheckReadStatus() || isStopped;
    return isFinishedPlay &&
        GetBufferSize() == 0 && GetSeekable() == Seekable::SEEKABLE &&
        tsStorageInfo_.find(writeTsIndex_) != tsStorageInfo_.end() &&
        tsStorageInfo_[writeTsIndex_].second;
}

Status HlsSegmentManager::CheckPlaylist(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    if (playlistDownloader_ != nullptr && playlistDownloader_->IsLiveEnd()) {
        if (!CheckLiveLastSegment()) {
            return Status::ERROR_UNKNOWN;
        }
    }
    bool isFinishedPlay = CheckReadStatus() || isStopped;
    auto downloadRequest = GetDownloadRequest();
    if (downloadRequest != nullptr) {
        readDataInfo.isEos_ = downloadRequest->IsEos();
    }
    // Bug14: 锁内读 size，与 push_back/clear 互斥
    if (isFinishedPlay && readTsIndex_.load() + 1 < GetBackPlayListSize()) {
        return Status::ERROR_UNKNOWN;
    }
    if (isFinishedPlay && GetBufferSize() > 0) {
        if (ReadHeaderData(buff, readDataInfo)) {
            return Status::OK;
        }
        size_t readLen = std::min(GetBufferSize(), static_cast<uint64_t>(readDataInfo.wantReadLength_));
        // Bug12(#176): 锁内快照后读取，与控制线程置换点互斥，避免撕裂读/TOCTOU
        auto cacheBuffer = GetCacheMediaBufferSnapshot();
        readDataInfo.realReadLength_ = cacheBuffer != nullptr ? cacheBuffer->Read(buff, readOffset_, readLen) : 0;
        readOffset_ += readDataInfo.realReadLength_;
        ffmpegOffset_ = readDataInfo.ffmpegOffset + readDataInfo.realReadLength_;
        canWrite_ = true;
        OnReadBuffer(readDataInfo.realReadLength_);
        uint32_t readTsIndexTempValue = readTsIndex_.load();
        timeoutInterval_ = MAX_BUFFERING_TIME_OUT;
        MEDIA_LOG_D("HLS Read Success: wantReadLength " PUBLIC_LOG_D32 ", realReadLength " PUBLIC_LOG_D32 ", isEos "
            PUBLIC_LOG_D32 " readOffset_ " PUBLIC_LOG_U64 " readTsIndex_ " PUBLIC_LOG_U32 ", type: %{public}d",
            readDataInfo.wantReadLength_, readDataInfo.realReadLength_, readDataInfo.isEos_, readOffset_.load(),
            readTsIndexTempValue, type_);
        return Status::OK;
    }
    bool liveEnd = playlistDownloader_ != nullptr && playlistDownloader_->IsLiveEnd() && CheckLiveToVodEnd();
    if (liveEnd || CheckVodEnd()) {
        readDataInfo.realReadLength_ = 0;
        MEDIA_LOG_I("HLS CheckPlaylist, eos, type: %{public}d", type_);
        return Status::END_OF_STREAM;
    }
    return Status::ERROR_UNKNOWN;
}

bool IsChangeStream(const ReadDataInfo& readDataInfo)
{
    return readDataInfo.realReadLength_ == 0 && readDataInfo.streamId_ != readDataInfo.nextStreamId_;
}

Status HlsSegmentManager::ReadDelegate(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    // Bug12(#176): 锁内快照判空，避免判空后控制线程置换 buffer 导致后续读路径撕裂读
    FALSE_RETURN_V_MSG(GetCacheMediaBufferSnapshot() != nullptr, Status::END_OF_STREAM,
        "eos, cacheMediaBuffer_ is nullptr");
    FALSE_RETURN_V_MSG(!isInterruptNeeded_.load(), Status::END_OF_STREAM, "eos, isInterruptNeeded");
    MediaAVCodec::AVCodecTrace trace("HLS ReadDelegate, expectedLen: " +
        std::to_string(readDataInfo.wantReadLength_) + ", bufferSize: " + std::to_string(GetBufferSize()));
    MEDIA_LOG_D("HLS Read in: wantReadLength " PUBLIC_LOG_D32 ", readOffset: " PUBLIC_LOG_U64 " readTsIndex: "
        PUBLIC_LOG_U32 " bufferSize: " PUBLIC_LOG_U64 ", type: %{public}d", readDataInfo.wantReadLength_,
        readOffset_.load(), readTsIndex_.load(), GetCrossTsBuffersize(), type_);
    if (CheckTsEndOrEos(readDataInfo)) {
        MEDIA_LOG_D("HLS CheckTsEndOrEos return END_OF_STREAM, type: %{public}d", type_);
        return Status::END_OF_STREAM;
    }
    auto canRead = CheckCanReadOneSeconds(readDataInfo.wantReadLength_);
    if (!canRead) {
        if (downloadErrorState_) {
            MEDIA_LOG_E("HLS read failed, download error state, type: %{public}d", type_);
            return Status::ERROR_UNKNOWN;
        }
        MEDIA_LOG_W("HLS read cannot read, pls again, read len: %{public}u, type: %{public}d",
            readDataInfo.wantReadLength_, type_);
        return Status::ERROR_AGAIN;
    }
    wantedReadLength_.store(static_cast<size_t>(readDataInfo.wantReadLength_));
    Status tmpRes = CheckPlaylist(buff, readDataInfo);
    if (tmpRes != Status::ERROR_UNKNOWN) {
        MEDIA_LOG_D("HLS read return tmpRes, type: %{public}d", type_);
        return tmpRes;
    }
    FALSE_RETURN_V_MSG(readDataInfo.wantReadLength_ > 0, Status::END_OF_STREAM, "eos, wantReadLength_ <= 0");
    ReadCacheBuffer(buff, readDataInfo);
    // Bug12(#176): 日志处 GetFreeSize 经锁内快照读取，与置换点互斥
    auto logBuffer = GetCacheMediaBufferSnapshot();
    MEDIA_LOG_D("HLS Read success: wantReadLength " PUBLIC_LOG_U32 " realReadLen: " PUBLIC_LOG_U32 " readOffset: "
        PUBLIC_LOG_U64 " readTsIndex: " PUBLIC_LOG_U32 " bufferSize: " PUBLIC_LOG_U64 ", free size: " PUBLIC_LOG_U64
        ", streamId: " PUBLIC_LOG_D32 ", next id: " PUBLIC_LOG_D32 ", type: %{public}d",
        readDataInfo.wantReadLength_, readDataInfo.realReadLength_, readOffset_.load(), readTsIndex_.load(),
        GetCrossTsBuffersize(), logBuffer != nullptr ? logBuffer->GetFreeSize() : 0,
        readDataInfo.streamId_, readDataInfo.nextStreamId_, type_);
    if (readDataInfo.realReadLength_ == 0 && playlistDownloader_ != nullptr &&
        playlistDownloader_->IsLive() && !IsChangeStream(readDataInfo)) {
        return Status::ERROR_AGAIN;
    }
    return Status::OK;
}

bool HlsSegmentManager::CheckLiveToVodEnd()
{
    AutoLock lock(tsInfoMutex_);
    if (playList_ == nullptr) {
        return false;
    }
    return lastPlaychanged_.load() && playList_->Size() == 0 && readTsIndex_.load() == writeTsIndex_ &&
        tsStorageInfo_[readTsIndex_.load()].second && GetBufferSize() == 0;
}

bool HlsSegmentManager::CheckTsEndOrEos(ReadDataInfo& readDataInfo)
{
    if (playlistDownloader_ != nullptr && playlistDownloader_->IsLiveEnd()) {
        return CheckLiveToVodEnd();
    }
    if (isTsEnd_.load()) {
        MEDIA_LOG_I("HLS READ TS END, type: %{public}d", type_);
        isTsEnd_.store(false);
        return true;
    }
    readDataInfo.isEos_ = CheckReadStatus();
    bool curTsFinished;
    {
        AutoLock lock(tsInfoMutex_);
        curTsFinished = tsStorageInfo_.find(readTsIndex_.load()) != tsStorageInfo_.end() &&
            tsStorageInfo_[readTsIndex_.load()].second;
    }
    // Bug14: 锁内读 size，与 push_back/clear 互斥
    if (readDataInfo.isEos_ && GetBufferSize() == 0 && readTsIndex_.load() + 1 >= GetBackPlayListSize() &&
        curTsFinished) {
        readDataInfo.realReadLength_ = 0;
        MEDIA_LOG_I("HLS buffer is empty, eos, type: %{public}d", type_);
        return true;
    }
    return false;
}

bool HlsSegmentManager::ReadHeaderData(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    if (playlistDownloader_ == nullptr) {
        return false;
    }
    if (!playlistDownloader_->IsHlsFmp4()) {
        if (curStreamId_ <= 0) {
            curStreamId_ = playlistDownloader_->GetCurStreamId();
            MEDIA_LOG_I("HLS read first stream id: %{public}u, type: %{public}d", curStreamId_, type_);
        }
        if (readDataInfo.streamId_ != static_cast<int32_t>(curStreamId_)) {
            readDataInfo.nextStreamId_ = static_cast<int32_t>(curStreamId_);
            MEDIA_LOG_I("HLS read change stream, type ts, current: %{public}u, next: %{public}u, type: %{public}d",
                readDataInfo.streamId_, curStreamId_, type_);
            return true;
        }
        return false;
    }
    if (curStreamId_ <= 0 && readDataInfo.streamId_ > 0) {
        curStreamId_ = static_cast<uint32_t>(readDataInfo.streamId_);
        isNeedReadHeader_.store(true);
        MEDIA_LOG_D("HLS read first stream id: %{public}u, type: %{public}d", curStreamId_, type_);
    } else if (readDataInfo.streamId_ > 0 && readDataInfo.streamId_ != static_cast<int32_t>(curStreamId_)) {
        readDataInfo.nextStreamId_ = static_cast<int32_t>(curStreamId_);
        isNeedReadHeader_.store(true);
        MEDIA_LOG_I("HLS read change stream, current: %{public}u, next: %{public}u, type: %{public}d",
            readDataInfo.streamId_, curStreamId_, type_);
        return true;
    }
    if (readDataInfo.streamId_ > 0 && curStreamId_ == static_cast<uint32_t>(readDataInfo.streamId_) &&
        isNeedReadHeader_.load()) {
        auto headerRet = playlistDownloader_->ReadFmp4Header(buff, readDataInfo.wantReadLength_,
            readDataInfo.realReadLength_, readDataInfo.streamId_);
        FALSE_RETURN_V_MSG(headerRet, true, "HLS read fmp4 header failed, type: %{public}d", type_);
        isNeedReadHeader_.store(false);
        MEDIA_LOG_I("HLS read fmp4 header, len: %{public}u, type: %{public}d", readDataInfo.realReadLength_, type_);
        return true;
    }
    return false;
}

void HlsSegmentManager::HandleSpliceEnd(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    uint32_t curTsIndex = readTsIndex_.load();
    uint32_t nextTsIndex = curTsIndex + 1;
    uint64_t tsEndOffset;
    bool nextRegistered;
    {
        AutoLock lock(tsInfoMutex_);
        auto it = tsStorageInfo_.find(curTsIndex);
        if (it == tsStorageInfo_.end() || !it->second.second) {
            return;
        }
        tsEndOffset = SpliceOffset(curTsIndex, it->second.first);
        nextRegistered = tsStorageInfo_.find(nextTsIndex) != tsStorageInfo_.end();
    }
    if (readOffset_ < tsEndOffset) {
        return;
    }
    MEDIA_LOG_I("HLS read reach splice end, current: %{public}u, type: %{public}d, readTsIndex_: %{public}u",
        readDataInfo.streamId_, type_, curTsIndex);

    if (!nextRegistered) {
        MEDIA_LOG_I("HLS read reach splice end but next segment %{public}u not registered yet,"
            " wait for writer, type: %{public}d", nextTsIndex, type_);
        return;
    }
    isTsEnd_.store(true);
    notNeedReadBack_.store(true);
    if (playlistDownloader_->IsHlsFmp4()) {
        isNeedReadHeader_.store(true);
    }
    RemoveFmp4PaddingData(buff, readDataInfo);
    readTsIndex_.fetch_add(1);
    // Bug12(#176): 锁内快照后清理，与控制线程置换点互斥
    auto clearBuffer = GetCacheMediaBufferSnapshot();
    if (clearBuffer != nullptr) {
        clearBuffer->ClearFragmentBeforeOffset(SpliceOffset(readTsIndex_.load(), 0));
    }
    readOffset_ = SpliceOffset(readTsIndex_.load(), 0);
    {
        AutoLock lock(tsInfoMutex_);
        if (tsStreamIdInfo_.find(readTsIndex_.load()) != tsStreamIdInfo_.end() &&
            readDataInfo.streamId_ > 0 &&
            readDataInfo.streamId_ != static_cast<int32_t>(tsStreamIdInfo_[readTsIndex_.load()])) {
            curStreamId_ = tsStreamIdInfo_[readTsIndex_.load()];
            isNeedResetOffset_.store(playlistDownloader_->IsHlsFmp4() ? true : isNeedResetOffset_.load());
            isTsEnd_.store(false);
            MEDIA_LOG_I("HLS read change stream next time, current: %{public}u, next: %{public}u, type: %{public}d",
                readDataInfo.streamId_, tsStreamIdInfo_[readTsIndex_.load()], type_);
        }
    }
}

void HlsSegmentManager::ReadCacheBuffer(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    if (ReadHeaderData(buff, readDataInfo)) {
        return;
    }
    // Bug12(#176): 锁内快照后读取，防止控制线程置换 buffer 导致撕裂读/TOCTOU
    auto cacheBuffer = GetCacheMediaBufferSnapshot();
    FALSE_RETURN_MSG(cacheBuffer != nullptr, "ReadCacheBuffer cacheBuffer is nullptr");
    readDataInfo.realReadLength_ = cacheBuffer->Read(buff, readOffset_, readDataInfo.wantReadLength_);
    readOffset_ += readDataInfo.realReadLength_;
    ffmpegOffset_ = readDataInfo.ffmpegOffset + readDataInfo.realReadLength_;
    if ((IsHlsFmp4() && readDataInfo.streamId_ > 0) || IsPureByteRange()) {
        uint64_t remain = cacheBuffer->GetBufferSize(readOffset_);
        if (remain > 0 && remain < AES_BLOCK_LEN && GetAesDecryptor() != nullptr) {
            size_t readRemain = cacheBuffer->Read(buff + readDataInfo.realReadLength_, readOffset_,
                readDataInfo.wantReadLength_ - std::min(readDataInfo.wantReadLength_, readDataInfo.realReadLength_));
            readOffset_ += readRemain;
            ffmpegOffset_ += readRemain;
            readDataInfo.realReadLength_ += readRemain;
            MEDIA_LOG_I("HLS read remain, readOffset: " PUBLIC_LOG_U64 " read remain: " PUBLIC_LOG_ZU
                ", type: %{public}d", readOffset_.load(), readRemain, type_);
        }
    }
    HandleSpliceEnd(buff, readDataInfo);
    canWrite_ = true;
}

void HlsSegmentManager::RemoveFmp4PaddingData(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    if (GetAesDecryptor() == nullptr || readDataInfo.realReadLength_ < 1) {
        return;
    }
    if ((IsHlsFmp4() && readDataInfo.streamId_ > 0) || IsPureByteRange()) {
        size_t endValue = buff[readDataInfo.realReadLength_ - 1];
        if (endValue < 1 || endValue > AES_BLOCK_LEN || endValue > readDataInfo.realReadLength_) {
            MEDIA_LOG_W("HLS invalid PKCS#7 padding value");
            return;
        }
        size_t paddingStart = readDataInfo.realReadLength_ - endValue;
        // PKCS#7 standard: if n bytes of padding are required, the value of each padding byte is n.
        if (paddingStart >= readDataInfo.wantReadLength_) {
            MEDIA_LOG_W("HLS buffer out-of-bounds read");
            return;
        }
        bool validPadding = true;
        for (size_t i = paddingStart; i < readDataInfo.realReadLength_ - 1; i++) {
            if (buff[i] != endValue) {
                MEDIA_LOG_W("HLS invalid PKCS#7 padding");
                validPadding = false;
                break;
            }
        }
        if (validPadding) {
            readOffset_ -= endValue;
            ffmpegOffset_ -= endValue;
            readDataInfo.realReadLength_ -= endValue;
        }
    }
}

bool HlsSegmentManager::IsCurrentTsFinished()
{
    auto index = (!isFirstFrameArrived_ && type_ == HlsSegmentType::SEG_SUBTITLE) ?
        readTsIndex_.load() : writeTsIndex_.load();
    AutoLock tsLock(tsInfoMutex_);
    return tsStorageInfo_.find(index) != tsStorageInfo_.end() && tsStorageInfo_[index].second;
}

bool HlsSegmentManager::CheckCanReadOneSeconds(uint64_t wantReadLength)
{
    MEDIA_LOG_D("HLS CheckCanReadOneSeconds in, type: %{public}d", type_);
    uint64_t len = isFirstFrameArrived_ ? 1 : wantReadLength;
    std::unique_lock<std::mutex> lock(canReadMutex_);
    canReadCond_.wait_for(lock, std::chrono::milliseconds(ONE_SECONDS), [this, len]() {
        return GetCrossTsBuffersize() >= len ||
            (IsCurrentTsFinished() && GetSeekable() == Seekable::SEEKABLE) ||
            IsAllDownloadFinish();
    });
    auto canRead = GetCrossTsBuffersize() >= len ||
        (IsCurrentTsFinished() && GetSeekable() == Seekable::SEEKABLE) ||
        IsAllDownloadFinish();
    if (!canRead) {
        MEDIA_LOG_I("HLS CheckCanReadOneSeconds out, can read: %{public}d, type: %{public}d", canRead, type_);
    }
    return canRead || playlistDownloader_->IsLive();
}

bool HlsSegmentManager::IsAllDownloadFinish()
{
    bool tsFinished = false;
    {
        AutoLock tsLock(tsInfoMutex_);
        tsFinished = tsStorageInfo_.find(writeTsIndex_) != tsStorageInfo_.end() &&
            tsStorageInfo_[writeTsIndex_].second;
    }
    return (CheckReadStatus() || isStopped) && tsFinished && GetSeekable() == Seekable::SEEKABLE;
}

Status HlsSegmentManager::Read(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    // Bug12(#176): 锁内快照判空，防止控制线程置换 buffer 导致撕裂读/TOCTOU
    FALSE_RETURN_V(GetCacheMediaBufferSnapshot() != nullptr, Status::ERROR_AGAIN);
    uint64_t now = static_cast<uint64_t>(steadyClock_.ElapsedMilliseconds());
    readTime_.store(now);
    bool isLive = playlistDownloader_ != nullptr ? playlistDownloader_->IsLive() : false;
    if (!CheckDataIntegrity() && !isLive) {
        MEDIA_LOG_W("HLS Read in, fix download, type: %{public}d", type_);
        SeekToTsForRead(readTsIndex_.load());
        return Status::ERROR_AGAIN;
    }

    HandleFfmpegReadback(readDataInfo.ffmpegOffset);
    auto ret = ReadDelegate(buff, readDataInfo);

    // Bug12(#176): GetFreeSize 经锁内快照读取，与置换点互斥
    auto freeBuffer = GetCacheMediaBufferSnapshot();
    FALSE_RETURN_V_MSG(freeBuffer != nullptr, Status::ERROR_AGAIN, "Read freeBuffer is nullptr");
    uint64_t freeSize = freeBuffer->GetFreeSize();
    if (isNeedResume_.load()) {
        ClearChunksInLargeSegment();
        if (freeSize > GetDownloadResumeThreshold()) {
            isNeedResume_.store(false);
            downloader_->Resume();
            MEDIA_LOG_I("HLS download resume, type: %{public}d", type_);
        }
    }
    readTotalBytes_ += readDataInfo.realReadLength_;
    if (now > lastReadCheckTime_ && now - lastReadCheckTime_ > SAMPLE_INTERVAL) {
        readRecordDuringTime_ = now - lastReadCheckTime_;
        double readDuration = static_cast<double>(readRecordDuringTime_) / S_2_MS;
        if (readDuration > ZERO_THRESHOLD) {
            double readSpeed = readTotalBytes_ * BYTES_TO_BIT / readDuration;    // bps
            readBitrate_ = readSpeed > 0 ? static_cast<uint64_t>(readSpeed) : readBitrate_;
            MEDIA_LOG_D("Current read speed: " PUBLIC_LOG_D32 " Kbit/s,Current buffer size: " PUBLIC_LOG_U64 " KByte"
                ", type: %{public}d", static_cast<int32_t>(readSpeed / KILO),
                static_cast<uint64_t>(GetBufferSize() / KILO), type_);
            MediaAVCodec::AVCodecTrace trace("HlsSegmentManager::Read, read speed: " +
                std::to_string(readSpeed) + " bit/s, bufferSize: " + std::to_string(GetBufferSize()) + " Byte");
            readTotalBytes_ = 0;
        }
        lastReadCheckTime_ = now;
        readRecordDuringTime_ = 0;
    }
    return ret;
}

void HlsSegmentManager::PrepareToSeek()
{
    isTsEnd_.store(false);
    FALSE_RETURN_MSG(!isInterruptNeeded_, "HLS Seek return, isInterruptNeeded_.");
    int64_t timeoutMs = static_cast<int64_t>(SEEK_STATUS_RETRY_TIMES) * SEEK_STATUS_SLEEP_TIME;
    bool ok = playlistDownloader_->WaitForParseAndNotifyFinished(timeoutMs);
    if (!ok && !playlistDownloader_->IsParseAndNotifyFinished()) {
        MEDIA_LOG_I("HLS Seek may be failed, type: %{public}d", type_);
    }

    playList_->Clear();
    downloader_->Cancel();

    // 持 cacheBufferMutex_ 置换/重置，与 SaveData 写路径快照互斥，避免置换期间撕裂读/UAF (#176)
    int32_t initRet;
    {
        AutoLock lock(cacheBufferMutex_);
        if (cacheMediaBuffer_ == nullptr) {
            cacheMediaBuffer_ = std::make_shared<CacheMediaChunkBufferHlsImpl>();
        } else {
            cacheMediaBuffer_->Reset();
        }
        initRet = cacheMediaBuffer_->Init(totalBufferSize_, CHUNK_SIZE);
    }
    memorySize_ = totalBufferSize_;
    MEDIA_LOG_I("HLS Seek, reset cache media buffer, ret: %{public}d, size: %{public}zu, type: %{public}d",
        initRet, totalBufferSize_, type_);
    canWrite_ = true;
    isNeedResume_.store(false);

    AutoLock lock(tsInfoMutex_);
    tsStorageInfo_.clear();
    tsStreamIdInfo_.clear();
    
    NZERO_LOG(memset_s(singleBlock_, AES_BLOCK_LEN, 0x00, AES_BLOCK_LEN));
    singleBlockLen_ = 0;
    NZERO_LOG(memset_s(decryptBuffer_, AES_DECRYPT_LEN, 0x00, AES_DECRYPT_LEN));
    decryptLen_ = 0;
    auto aesDecryptor = GetAesDecryptor();
    FALSE_RETURN_MSG(aesDecryptor != nullptr, "aesDecryptor_ is nullptr");
    aesDecryptor->ResetIv();
}

bool HlsSegmentManager::SeekToTime(int64_t seekTime, SeekMode mode)
{
    MediaAVCodec::AVCodecTrace trace("HlsSegmentManager::SeekToTime");
    MEDIA_LOG_I("HLS Seek: buffer size " PUBLIC_LOG_U64 ", seekTime " PUBLIC_LOG_D64 " mode: " PUBLIC_LOG_D32
        ", type: %{public}d", GetBufferSize(), seekTime, mode, type_);
    int64_t start = loopInterruptClock_.ElapsedSeconds();
    while (isSelectingBitrate_.load()) {
        int64_t now = loopInterruptClock_.ElapsedSeconds();
        int64_t duration = now - std::min(start, now);
        if (duration > SEEK_WAIT_TIME) {
            MEDIA_LOG_E("SeekToTime select timeout");
            return false;
        }
    }
    AutoLock lock(switchMutex_);
    FALSE_RETURN_V(playlistDownloader_ != nullptr, false);
    // Bug12(#176): 锁内快照判空，防止 PrepareToSeek 前后置换 buffer 的撕裂读窗口
    FALSE_RETURN_V(GetCacheMediaBufferSnapshot() != nullptr, false);
    if (GetBufferSize() == 0 && seekTime == 0) {
        NotifyInitSuccess();
    }
    isSeekingFlag.store(true);
    seekTime_ = static_cast<uint64_t>(seekTime);
    PrepareToSeek();
    isSeekingFlag.store(false);
    FALSE_RETURN_V_MSG(!isInterruptNeeded_, true, "HLS Seek return, isInterruptNeeded_.");
    auto totalDuration = playlistDownloader_->GetDuration();
    FALSE_RETURN_V(totalDuration != -1, false);
    if (seekTime_ < static_cast<uint64_t>(totalDuration)) {
        if (playlistDownloader_->IsHlsFmp4()) {
            isNeedReadHeader_.store(true);
        }

        // while in source loader downloading, set seek flag to wait seeking operator done
        isSourceLoaderSeeking_.store(sourceLoader_ != nullptr);
        SeekToTs(seekTime, mode);
    } else {
        // Bug14: 锁内读 size/empty，与 PlaylistBackup 写入互斥
        size_t backPlayListSize = GetBackPlayListSize();
        readTsIndex_.store(backPlayListSize > 0 ? backPlayListSize - 1 : 0); // 0
        {
            AutoLock tsLock(tsInfoMutex_);
            tsStorageInfo_[readTsIndex_.load()].second = true;
        }
    }
    HandleSeekReady(curStreamId_, CheckBreakCondition());
    MEDIA_LOG_I("HLS SeekToTime end, type: %{public}d", type_);
    isSeekedFlag_ = true;
    notNeedReadBack_.store(false);
    isSourceLoaderSeeking_.store(false);
    return true;
}

size_t HlsSegmentManager::GetContentLength() const
{
    return 0;
}

int64_t HlsSegmentManager::GetDuration() const
{
    FALSE_RETURN_V(playlistDownloader_ != nullptr, 0);
    MEDIA_LOG_I("HLS GetDuration " PUBLIC_LOG_D64 ", type: %{public}d", playlistDownloader_->GetDuration(), type_);
    return playlistDownloader_->GetDuration();
}

std::pair<int64_t, bool> HlsSegmentManager::GetStartInfo() const
{
    FALSE_RETURN_V(playlistDownloader_ != nullptr, std::make_pair(0, false));
    return playlistDownloader_->GetStartInfo();
}

Seekable HlsSegmentManager::GetSeekable() const
{
    FALSE_RETURN_V(playlistDownloader_ != nullptr, Seekable::INVALID);
    return playlistDownloader_->GetSeekable();
}

std::vector<SeekRange> HlsSegmentManager::GetSeekableRanges() const
{
    FALSE_RETURN_V(playlistDownloader_ != nullptr, {});
    return playlistDownloader_->GetSeekableRanges();
}

void HlsSegmentManager::SetCallback(const std::shared_ptr<Callback>& cb)
{
    FALSE_RETURN(playlistDownloader_ != nullptr);
    callback_ = cb;
    playlistDownloader_->SetCallback(cb);
}

void HlsSegmentManager::ResetPlaylistCapacity(size_t size)
{
    size_t remainCapacity = playList_->Capacity() - playList_->Size();
    if (remainCapacity >= size) {
        return;
    }
    size_t newCapacity = playList_->Size() + size;
    playList_->ResetCapacity(newCapacity);
}

void HlsSegmentManager::PlaylistBackup(const PlayInfo& fragment)
{
    FALSE_RETURN(playlistDownloader_ != nullptr);
    if (playlistDownloader_->IsLive()) {
        std::lock_guard<std::mutex> seekCandidatesLock(seekCandidatesMutex_);
        auto sameFragment = std::find_if(seekCandidates_.begin(), seekCandidates_.end(),
            [&fragment](const PlayInfo& item) {
                return item.url_ == fragment.url_ && item.rangeUrl_ == fragment.rangeUrl_ &&
                    item.offset_ == fragment.offset_ && item.length_ == fragment.length_;
            });
        if (sameFragment != seekCandidates_.end()) {
            return;
        }
        seekCandidates_.push_back(fragment);
    }
    if (playlistDownloader_->IsParseFinished() && (playlistDownloader_->IsLive())) {
        {
            // Bug14: clear 与读线程（CheckPlaylist/SeekToTsForRead 等）互斥
            std::lock_guard<std::mutex> backPlayListLock(backPlayListMutex_);
            backPlayList_.clear();
        }
        return;
    }
    if (playlistDownloader_->IsParseFinished()) {
        // Bug14: push_back 可能触发 deque 扩容，与读线程迭代互斥
        std::lock_guard<std::mutex> backPlayListLock(backPlayListMutex_);
        backPlayList_.push_back(fragment);
    }
}

void HlsSegmentManager::OnPlayListChanged(const std::vector<PlayInfo>& playList)
{
    MEDIA_LOG_I("HLS OnPlayListChanged in: %{public}zu, type: %{public}d", playList.size(), type_);
    AutoLock lock(switchMutex_);
    if (!isStreamInfoReported_ && type_ == HlsSegmentType::SEG_VIDEO && streamInfoReadyCallback_ &&
        playlistDownloader_ && playlistDownloader_->IsParseFinished()) {
        isStreamInfoReported_ = true;
        streamInfoReadyCallback_();
    }
    HandlePlayListChanged(playList);
    if (!isDownloadStarted_ && !playList_->Empty() && !isInterruptNeeded_.load()) {
        auto playInfo = playList_->Pop();
        std::string url = playInfo.url_;
        isDownloadStarted_ = true;
        {
            AutoLock tsLock(tsInfoMutex_);
            if (tsStorageInfo_.find(0) != tsStorageInfo_.end() && tsStorageInfo_[0].second) {
                writeTsIndex_++;
            } else {
                writeTsIndex_ > 0 ? writeTsIndex_++ : 0;
            }
        }
        
        PutRequestIntoDownloader(playInfo);
    }
    if (playlistDownloader_ != nullptr && playlistDownloader_->IsLiveEnd()) {
        lastPlaychanged_.store(true);
    }
    MEDIA_LOG_I("HLS OnPlayListChanged out playlist: %{public}zu, back: %{public}zu, writeTsIndex_: %{public}u,"
        "type: %{public}d", playList_->Size(), GetBackPlayListSize(), writeTsIndex_.load(), type_);
}

bool HlsSegmentManager::HandleBitrateSelectFragment(const PlayInfo& fragment)
{
    if (isSelectingBitrate_.load() && fragment.sequence_ > currentSequence_) {
        isSelectingBitrate_.store(true);
    }
    if (isSelectingBitrate_.load()) {
        {
            std::lock_guard<std::mutex> lock(fragmentMapMutex_);
            EvictFragmentMapIfNeeded(fragmentDownloadStart, "fragmentDownloadStart");
            fragmentDownloadStart[fragment.url_] = true;
        }
        if (currentSequence_ == fragment.sequence_) {
            MEDIA_LOG_I("HLS Switch bitrate, type: %{public}d", type_);
            isSelectingBitrate_.store(false);
        } else {
            return true; // skip this fragment, continue loop
        }
    }
    return false;
}

void HlsSegmentManager::HandlePlayListChanged(const std::vector<PlayInfo>& playList)
{
    ResetPlaylistCapacity(static_cast<size_t>(playList.size()));
    int64_t loopStartTime = loopInterruptClock_.ElapsedSeconds();
    for (uint32_t i = 0; i < static_cast<uint32_t>(playList.size()); i++) {
        if (CheckLoopTimeout(loopStartTime)) {
            break;
        }
        if (isInterruptNeeded_.load()) {
            MEDIA_LOG_I("HLS OnPlayListChanged isInterruptNeeded, type: %{public}d", type_);
            break;
        }
        auto fragment = playList[i];
        PlaylistBackup(fragment);
        if (HandleBitrateSelectFragment(fragment)) {
            continue;
        }
        PlayInfo playerTmp = fragment;
        {
            std::lock_guard<std::mutex> lock(infoIndexMapMutex_);
            if (InfoIndexMap_.urlMap.find(fragment.url_) == InfoIndexMap_.urlMap.end()) {
                // duration_ is already in nanoseconds; no HST_USECOND conversion needed.
                uint64_t addRes = 0;
                if (!SafeAdd(InfoIndexMap_.lastPlay.sumDuration_, playerTmp.duration_, addRes)) {
                    addRes = InfoIndexMap_.lastPlay.sumDuration_;
                }
                playerTmp.sumDuration_ = addRes;
                InfoIndexMap_.urlMap[fragment.url_] = playerTmp;
                InfoIndexMap_.lastPlay = playerTmp;
            }
        }
        {
            std::lock_guard<std::mutex> lock(fragmentMapMutex_);
            auto startIt = fragmentDownloadStart.find(fragment.url_);
            bool alreadyStarted = (startIt != fragmentDownloadStart.end() && startIt->second);
            auto pushedIt = fragmentPushed.find(fragment.url_);
            bool alreadyPushed = (pushedIt != fragmentPushed.end() && pushedIt->second);
            if (!alreadyStarted && !alreadyPushed) {
                EvictFragmentMapIfNeeded(fragmentPushed, "fragmentPushed");
                playList_->Push(fragment);
                fragmentPushed[fragment.url_] = true;
            }
        }
    }
}

bool HlsSegmentManager::GetStartedStatus()
{
    FALSE_RETURN_V(playlistDownloader_ != nullptr, false);
    return playlistDownloader_->GetPlayListDownloadStatus() && startedPlayStatus_;
}

bool HlsSegmentManager::CacheBufferFullLoop()
{
    MEDIA_LOGI_LIMIT(SAVE_DATA_LOG_FREQUENCY, "HLS CacheMediaBuffer full, waiting seek or read");
    if (isSeekingFlag.load()) {
        MEDIA_LOG_I("HLS CacheMediaBuffer full, isSeeking, return true, type: %{public}d", type_);
        return true;
    }
    OSAL::SleepFor(CACHE_BUFFER_FULL_LOOP_INTERVAL);
    return false;
}

std::shared_ptr<CacheMediaChunkBufferImpl> HlsSegmentManager::GetCacheMediaBufferSnapshot() const
{
    // Bug12(#176): 与置换点（PrepareToSeek/InitCacheWithDuration/析构）持同一把锁取快照，
    // 保证返回的 shared_ptr 指向的对象在调用方使用期间存活
    AutoLock lock(cacheBufferMutex_);
    return cacheMediaBuffer_;
}

std::deque<PlayInfo> HlsSegmentManager::GetBackPlayListSnapshot() const
{
    // Bug14: 与写点（PlaylistBackup push_back/clear、SelectBitRate/SelectMedia clear）持同锁快照，
    // 避免调用方迭代期间 deque 扩容/clear 导致迭代器失效
    std::lock_guard<std::mutex> lock(backPlayListMutex_);
    return backPlayList_;
}

size_t HlsSegmentManager::GetBackPlayListSize() const
{
    // Bug14: 锁内读 size，避免 size() 读写撕裂与循环边界漂移
    std::lock_guard<std::mutex> lock(backPlayListMutex_);
    return backPlayList_.size();
}

std::map<std::string, std::string> HlsSegmentManager::GetHttpHeaderSnapshot() const
{
    // Bug32: 与 SaveHttpHeader 写入持同锁拷贝，调用方使用副本，消除读撕裂
    std::lock_guard<std::mutex> lock(httpHeaderMutex_);
    return httpHeader_;
}

uint32_t HlsSegmentManager::SaveCacheBufferDataNotblock(uint8_t* data, uint32_t len)
{
    // Bug12(#176): 锁内快照 cacheMediaBuffer_ 后使用，防止置换点在判空与使用之间将其
    // 替换/析构导致 UAF；快照 shared_ptr 保证本函数内对象存活
    auto cacheBuffer = GetCacheMediaBufferSnapshot();
    FALSE_RETURN_V_MSG(cacheBuffer != nullptr, 0, "SaveCacheBufferDataNotblock cacheBuffer is nullptr");
    uint64_t freeSize = cacheBuffer->GetFreeSize();
    uint64_t throttleThreshold = GetDownloadThrottleThreshold();
    uint64_t totalSize = GetMemorySize();
    if (len + throttleThreshold >= freeSize && len + throttleThreshold <= totalSize - CHUNK_SIZE) {
        if (!isNeedResume_.load()) {
            isNeedResume_.store(true);
            MEDIA_LOG_I("HLS stop write, freeSize: " PUBLIC_LOG_U64 " len: " PUBLIC_LOG_U32
                ",type: %{public}d", freeSize, len, type_);
        }
        return 0;
    }

    size_t res = cacheBuffer->Write(data, writeOffset_, len);
    writeOffset_ += res;
    MEDIA_LOGI_LIMIT(SAVE_DATA_LOG_FREQUENCY, "SaveCacheBufferDataNotblock writeOffset " PUBLIC_LOG_U64 " res "
        PUBLIC_LOG_ZU " len: " PUBLIC_LOG_U32 ", type: %{public}d", writeOffset_.load(), res, len, type_);
    {
        AutoLock lock(tsInfoMutex_);
        if (tsStorageInfo_.find(writeTsIndex_) != tsStorageInfo_.end()) {
            tsStorageInfo_[writeTsIndex_].first += res;
        }
    }

    writeBitrateCaculator_->UpdateWriteBytes(res);
    ClearChunksOfFragment();
    HandleCachedDuration();
    writeBitrateCaculator_->StartClock();
    uint64_t writeTime = writeBitrateCaculator_->GetWriteTime();
    if (writeTime > ONE_SECONDS) {
        writeBitrateCaculator_->ResetClock();
    }
    if (res != len && !isNeedResume_.load()) {
        isNeedResume_.store(true);
        MEDIA_LOG_W("HLS stop write, write not complete, freeSize: " PUBLIC_LOG_U64 " len: " PUBLIC_LOG_U32
            ", written: " PUBLIC_LOG_ZU ", type: %{public}d", freeSize, len, res, type_);
    }
    return res;
}

void HlsSegmentManager::HandleSaveDataLoopContinue()
{
    HandleCachedDuration();
    writeBitrateCaculator_->StartClock();
    uint64_t writeTime = writeBitrateCaculator_->GetWriteTime();
    if (writeTime > ONE_SECONDS) {
        writeBitrateCaculator_->ResetClock();
    }
}

uint32_t HlsSegmentManager::SaveCacheBufferData(uint8_t* data, uint32_t len, bool notBlock)
{
    // Bug12(#176): 锁内快照 cacheMediaBuffer_ 后使用，防止置换点在判空与使用之间将其
    // 替换/析构导致 UAF；长阻塞写循环期间置换 buffer 也可安全继续写旧 buffer
    auto cacheBuffer = GetCacheMediaBufferSnapshot();
    FALSE_RETURN_V_MSG(cacheBuffer != nullptr, 0, "SaveCacheBufferData cacheBuffer is nullptr");
    if (notBlock) {
        return SaveCacheBufferDataNotblock(data, len);
    }
    size_t hasWriteSize = 0;
    while (hasWriteSize < len && !isInterruptNeeded_.load() && !isInterrupt_.load()) {
        size_t res = cacheBuffer->Write(data + hasWriteSize, writeOffset_, len - hasWriteSize);
        writeOffset_ += res;
        hasWriteSize += res;
        {
            AutoLock lock(tsInfoMutex_);
            if (tsStorageInfo_.find(writeTsIndex_) != tsStorageInfo_.end()) {
                tsStorageInfo_[writeTsIndex_].first += res;
            }
        }
        writeBitrateCaculator_->UpdateWriteBytes(res);
        MEDIA_LOGI_LIMIT(SAVE_DATA_LOG_FREQUENCY, "SaveCache writeOffset " PUBLIC_LOG_U64 " res " PUBLIC_LOG_ZU
            ", type: %{public}d", writeOffset_.load(), res, type_);
        ClearChunksOfFragment();
        if (res > 0 || hasWriteSize == len) {
            HandleSaveDataLoopContinue();
            continue;
        }
        writeBitrateCaculator_->StopClock();
        MEDIA_LOG_W("HLS CacheMediaBuffer full, type: %{public}d", type_);
        canWrite_ = false;
        while (!isInterrupt_.load() && !canWrite_.load() && !isInterruptNeeded_.load()) {
            if (CacheBufferFullLoop()) {
                return len;
            }
        }
        canWrite_ = true;
    }
    if (isInterruptNeeded_.load() || isInterrupt_.load()) {
        MEDIA_LOG_W("HLS isInterruptNeeded %{public}d, isInterrupt: %{public}d, type: %{public}d",
            isInterruptNeeded_.load(), isInterrupt_.load(), type_);
        return 0;
    }
    return hasWriteSize;
}

uint32_t HlsSegmentManager::SaveData(uint8_t* data, uint32_t len, bool notBlock)
{
    // Bug12(#176): 锁内快照 cacheMediaBuffer_，防止 PrepareToSeek 等置换点在判空与使用之间
    // 将其替换/析构导致 UAF；快照 shared_ptr 保证本次写路径全程对象存活
    auto cacheBuffer = GetCacheMediaBufferSnapshot();
    if (cacheBuffer == nullptr || data == nullptr) {
        return 0;
    }
    int64_t start = loopInterruptClock_.ElapsedSeconds();
    while (isSourceLoaderSeeking_.load()) {
        int64_t now = loopInterruptClock_.ElapsedSeconds();
        int64_t duration = now - std::min(start, now);
        if (duration > SEEK_WAIT_TIME) {
            MEDIA_LOG_E("SaveData sourceloader timeout");
            return 0;
        }
    }
    OnWriteCacheBuffer(len);
    if (isSeekingFlag.load()) {
        return len;
    }
    startedPlayStatus_ = true;
    uint32_t res = 0;
    if (GetAesDecryptor() == nullptr) {
        res = SaveCacheBufferData(data, len, notBlock);
    } else {
        res = SaveEncryptData(data, len, notBlock);
    }
    uint64_t freeSize = cacheBuffer->GetFreeSize();
    MEDIA_LOG_D("HLS SaveData, writeOffset: " PUBLIC_LOG_U64 " writeTsIndex: " PUBLIC_LOG_U32 " bufferSize: "
        PUBLIC_LOG_U64 ", free size: " PUBLIC_LOG_U64 ", stream id: " PUBLIC_LOG_D32 ", type: %{public}d",
        writeOffset_.load(), writeTsIndex_.load(), GetCrossTsBuffersize(), freeSize, curStreamId_, type_);
    canReadCond_.notify_all();
    return res;
}

uint32_t HlsSegmentManager::FillSingleBlock(uint8_t *&data, uint32_t &len)
{
    auto fillLen = std::min(static_cast<uint32_t>(AES_BLOCK_LEN) - singleBlockLen_, len);
    FALSE_RETURN_V_MSG(memcpy_s(singleBlock_ + singleBlockLen_, AES_BLOCK_LEN - singleBlockLen_, data, fillLen) == EOK,
        0, "FillSingleBlock memcpy_s failed");

    // update in buffer index & single block index
    len -= fillLen;
    data += fillLen;
    singleBlockLen_ += fillLen;
    return fillLen;
}

uint32_t HlsSegmentManager::DecryptDataLeft(uint8_t *&data, uint32_t &len, bool notBlock)
{
    auto aesDecryptor = GetAesDecryptor();
    FALSE_RETURN_V_MSG(aesDecryptor != nullptr, 0, "aesDecryptor is nullptr");
    if (!singleBlockLen_) { // if single block has no data, decrypt from 'SaveData' buffer
        return 0;
    }

    // Not enough data to fill singleBlock_ to a complete AES block, store and wait for more data
    if (singleBlockLen_ + len < AES_BLOCK_LEN) {
        MEDIA_LOG_I("HLS DecryptDataLeft not enough data, len: %{public}u, type: %{public}d",
            singleBlockLen_ + len, type_);
        return FillSingleBlock(data, len);
    }

    // fill single block to 16 bytes and decrypt
    uint32_t lastWrittenLen {singleBlockLen_};
    FillSingleBlock(data, len);

    // decrypt single block
    aesDecryptor->Decrypt(singleBlock_, decryptBuffer_, singleBlockLen_);
    decryptLen_ = singleBlockLen_;
    singleBlockLen_ = 0;

    auto writtenLen = SaveCacheBufferData(decryptBuffer_, decryptLen_, notBlock);
    if (writtenLen != decryptLen_) {
        MEDIA_LOG_W("HLS DecryptDataLeft write cache error, decrypt len: %{public}u, written len: %{public}u"
            ", type: %{public}d", decryptLen_, writtenLen, type_);
    }
    decryptLen_ -= writtenLen;
    return writtenLen - std::min(writtenLen, lastWrittenLen);
}

uint32_t HlsSegmentManager::DecryptData(uint8_t *&data, uint32_t &len, bool notBlock)
{
    auto aesDecryptor = GetAesDecryptor();
    FALSE_RETURN_V_MSG(aesDecryptor != nullptr, 0, "aesDecryptor is nullptr");
    // decrypt encryptedBuffer, min(AES_DECRYPT_COUNT, encryptedLen / AES_BLOCK_LEN) * AES_BLOCK_LEN
    auto decryptCount = std::min(AES_DECRYPT_COUNT, len / AES_BLOCK_LEN);
    auto aesDecryptLen = decryptCount * AES_BLOCK_LEN;

    // decrypt buffer
    aesDecryptor->Decrypt(data, decryptBuffer_, aesDecryptLen);

    // update encrypt buffer index
    len -= aesDecryptLen;
    data += aesDecryptLen;
    decryptLen_ = aesDecryptLen;

    // write decryptBuffer_ to cache
    auto writtenLen = SaveCacheBufferData(decryptBuffer_, decryptLen_, notBlock);
    if (writtenLen != decryptLen_) {
        MEDIA_LOG_W("HLS DecryptData write cache error, decrypt len: %{public}u, written len: %{public}u"
            ", type: %{public}d", decryptLen_, writtenLen, type_);
    }
    decryptLen_ -= writtenLen;
    return writtenLen;
}

uint32_t HlsSegmentManager::SaveEncryptData(uint8_t *data, uint32_t len, bool notBlock)
{
    // reset decryptBuffer_, decryptLen_
    MEDIA_LOG_D("HLS SaveEncryptData in, len: %{public}u, remain: %{public}u, type: %{public}d",
        len, singleBlockLen_, type_);
    NZERO_LOG(memset_s(decryptBuffer_, AES_DECRYPT_LEN, 0x00, AES_DECRYPT_LEN));
    decryptLen_ = 0;
    uint32_t encryptedLen {len};
    uint8_t *encryptedBuffer = data;
    uint32_t totalWrittenLen {};
    auto leftDataWrittenLen = DecryptDataLeft(encryptedBuffer, encryptedLen, notBlock);
    totalWrittenLen += leftDataWrittenLen;
    while (encryptedLen >= AES_BLOCK_LEN) {
        auto writtenLen = DecryptData(encryptedBuffer, encryptedLen, notBlock);
        totalWrittenLen += writtenLen;
    }
    if (encryptedLen > 0) { // singleBlockLen_ == 0, encryptedLen < AES_BLOCK_LEN
        // fill to single block
        totalWrittenLen += FillSingleBlock(encryptedBuffer, encryptedLen);
    }
    MEDIA_LOG_D("HLS SaveEncryptData done, len: %{public}u, write: %{public}u, remain: %{public}u, type: %{public}d",
        len, totalWrittenLen, singleBlockLen_, type_);
    return totalWrittenLen;
}

void HlsSegmentManager::DownloadRecordHistory(int64_t nowTime)
{
    if (std::abs(nowTime - static_cast<int64_t>(lastWriteTime_)) < SAMPLE_INTERVAL) {
        return;
    }
    MEDIA_LOG_I("HLS OnWriteRingBuffer nowTime: " PUBLIC_LOG_D64
        " lastWriteTime:" PUBLIC_LOG_D64  ", type: %{public}d", nowTime, lastWriteTime_, type_);
    lastWriteBit_ = 0;
    lastWriteTime_ = static_cast<uint64_t>(nowTime);
    if (!autoBufferSize_ || userDefinedBufferDuration_) {
        return;
    }
    if (CheckRiseBufferSize()) {
        RiseBufferSize();
    } else if (CheckPulldownBufferSize()) {
        DownBufferSize();
    } else {
        MEDIA_LOG_D("DownloadRecordHistory, no rise, no down, type: %{public}d", type_);
    }
}

void HlsSegmentManager::OnWriteCacheBuffer(uint32_t len)
{
    {
        AutoLock lock(initCacheMutex_);
        if (initCacheSize_.load() != -1) {
            if (IsCachedInitSizeReady(initCacheSize_.load()) && bufferingCbFunc_) {
                bufferingCbFunc_(type_, BufferingInfoType::BUFFERING_END);
                initCacheSize_.store(-1);
                expectOffset_.store(-1);
            }
        }
    }
    int64_t nowTime = steadyClock_.ElapsedMilliseconds();
    if (startDownloadTime_ == 0) {
        startDownloadTime_ = nowTime;
        lastReportUsageTime_ = nowTime;
    }
    uint32_t writeBits = len * BYTES_TO_BIT;   // bit
    bufferedDuration_ += writeBits;
    totalBits_ += writeBits;
    lastWriteBit_ += writeBits;
    dataUsage_ += writeBits;
    if ((totalBits_ > START_PLAY_WATER_LINE) && (playDelayTime_ == 0)) {
        auto startPlayTime = steadyClock_.ElapsedMilliseconds();
        playDelayTime_ = startPlayTime - openTime_;
        MEDIA_LOG_D("Start play delay time: " PUBLIC_LOG_D64 ", type: %{public}d", playDelayTime_, type_);
    }
    DownloadRecordHistory(nowTime);
    DownloadReport();
}

double HlsSegmentManager::CalculateCurrentDownloadSpeed()
{
    double downloadRate = 0;
    double tmpNumerator = static_cast<double>(downloadBits_);
    double tmpDenominator = static_cast<double>(downloadDuringTime_) / S_2_MS;
    if (tmpDenominator > ZERO_THRESHOLD) {
        downloadRate = tmpNumerator / tmpDenominator;
        avgDownloadSpeed_ = downloadRate;
        downloadDuringTime_ = 0;
        downloadBits_ = 0;
    }
    
    return downloadRate;
}

void HlsSegmentManager::DownloadReport()
{
    uint64_t now = static_cast<uint64_t>(steadyClock_.ElapsedMilliseconds());
    if (now > lastCheckTime_ && now - lastCheckTime_ > SAMPLE_INTERVAL) {
        uint64_t curDownloadBits = totalBits_ - lastBits_;
        if (curDownloadBits >= IS_DOWNLOAD_MIN_BIT) {
            downloadDuringTime_ = now - lastCheckTime_;
            downloadBits_ = curDownloadBits;
            totalDownloadDuringTime_ += downloadDuringTime_;

            std::shared_ptr<RecordData> recordBuff = std::make_shared<RecordData>();
            double downloadRate = CalculateCurrentDownloadSpeed();
            recordBuff->downloadRate = downloadRate;
            uint64_t remainingBuffer = GetBufferSize();
            MEDIA_LOG_D("Current download speed : " PUBLIC_LOG_D32 " Kbit/s,Current buffer size : " PUBLIC_LOG_U64
                " KByte, type: %{public}d", static_cast<int32_t>(downloadRate / KILO),
                static_cast<uint64_t>(remainingBuffer / KILO), type_);
            MediaAVCodec::AVCodecTrace trace("HlsSegmentManager::DownloadReport, download speed: " +
                std::to_string(downloadRate) + " bit/s, bufferSize: " + std::to_string(remainingBuffer) + " Byte");
            // Remaining playable time: s
            uint64_t bufferDuration = 0;
            if (readBitrate_ > 0) {
                bufferDuration = bufferedDuration_ / static_cast<uint64_t>(readBitrate_);
            } else {
                bufferDuration = bufferedDuration_ / CURRENT_BIT_RATE;
            }
            recordBuff->bufferDuring = bufferDuration;
            recordData_ = recordBuff;
            recordCount_++;
        }
        // Total amount of downloaded data
        lastBits_ = totalBits_;
        lastCheckTime_ = now;
    }
    if (!isDownloadFinish_ && (static_cast<int64_t>(now) - lastReportUsageTime_) > DATA_USAGE_INTERVAL) {
        MEDIA_LOG_D("Data usage: " PUBLIC_LOG_U64 " bits in " PUBLIC_LOG_D32 "ms, type: %{public}d", dataUsage_,
            DATA_USAGE_INTERVAL, type_);
        dataUsage_ = 0;
        lastReportUsageTime_ = static_cast<int64_t>(now);
    }
}

void HlsSegmentManager::OnDrmInfoChanged(const std::multimap<std::string, std::vector<uint8_t>>& drmInfos)
{
    if (segEventCb_) {
        HlsSegEvent event {.segType = type_, .type = PluginEventType::SOURCE_DRM_INFO_UPDATE, .drmInfos = drmInfos,
            .str = "drm_info_update"};
        segEventCb_(event);
    }
}

void HlsSegmentManager::OnTimedMetaDataChanged(const std::shared_ptr<MediaAVCodec::AVTimedMetaData> &metadata)
{
    FALSE_RETURN_MSG_W(metadata != nullptr, "OnTimedMetaDataChanged: metadata is nullptr, ignore");
    MEDIA_LOG_I("OnTimedMetaDataChanged: id=" PUBLIC_LOG_S ", start=" PUBLIC_LOG_D64
        ", duration=" PUBLIC_LOG_D64, metadata->id.c_str(), metadata->start, metadata->duration);
    if (segEventCb_) {
        HlsSegEvent event {.segType = type_, .type = PluginEventType::SOURCE_TIMED_METADATA,
            .timedMetaData = metadata, .str = "timed_meta_data"};
        segEventCb_(event);
    }
}

void HlsSegmentManager::SetStatusCallback(StatusCallbackFunc cb)
{
    FALSE_RETURN(playlistDownloader_ != nullptr);
    statusCallback_ = cb;
    playlistDownloader_->SetStatusCallback(cb);
}

std::vector<uint32_t> HlsSegmentManager::GetBitRates()
{
    FALSE_RETURN_V(playlistDownloader_ != nullptr, std::vector<uint32_t>());
    return playlistDownloader_->GetBitRates();
}

bool HlsSegmentManager::SelectBitRate(uint32_t bitRate)
{
    AutoLock lock(switchMutex_);
    FALSE_RETURN_V(playlistDownloader_ != nullptr, false);
    FALSE_RETURN_V(playList_ != nullptr, false);
    if (type_ == HlsSegmentType::SEG_AUDIO ||
        type_ == HlsSegmentType::SEG_SUBTITLE ||
        playlistDownloader_->IsBitrateSame(bitRate)) {
        // audio do not auto select bitrate
        return true;
    }
    auto callback = callback_.lock();
    if (callback && isAutoSelectBitrate_ && !CheckReadStatus()) {
        bool switchFlag = true;
        switchFlag = callback->CanAutoSelectBitRate();
        if (!switchFlag) {
            return true;
        }
        callback->SetSelectBitRateFlag(true, bitRate);
    }
    if (isEos_) {
        MEDIA_LOG_I("HLS download done, type: %{public}d", type_);
    }
    // report change bitrate start
    ReportBitrateStart(bitRate);

    playlistDownloader_->Cancel();

    // clear request queue
    playList_->SetActive(false, true);
    playList_->SetActive(true);
    {
        std::lock_guard<std::mutex> fragmentLock(fragmentMapMutex_);
        fragmentDownloadStart.clear();
        fragmentPushed.clear();
    }
    {
        // Bug14: clear 与读线程互斥
        std::lock_guard<std::mutex> backPlayListLock(backPlayListMutex_);
        backPlayList_.clear();
    }
    {
        std::lock_guard<std::mutex> seekCandidatesLock(seekCandidatesMutex_);
        seekCandidates_.clear();
    }
    MEDIA_LOG_D("SelectBitRate, writeTsIndex_: " PUBLIC_LOG_U32, writeTsIndex_.load());
    // switch to des bitrate
    playlistDownloader_->SelectBitRate(bitRate);
    playlistDownloader_->Start();
    isSelectingBitrate_.store(true);
    playlistDownloader_->UpdateManifest();
    return true;
}

void HlsSegmentManager::SeekToTs(uint64_t seekTime, SeekMode mode)
{
    MEDIA_LOG_I("SeekToTs: in, type: %{public}d", type_);
    writeTsIndex_ = 0;
    uint64_t totalDuration = 0;
    isDownloadStarted_ = false;
    playList_->Clear();
    int64_t loopStartTime = loopInterruptClock_.ElapsedSeconds();
    seekPlayList_ = SeekListHelper(playlistDownloader_->IsLive());
    for (size_t index = 0; index < seekPlayList_.size(); index++) {
        if (CheckLoopTimeout(loopStartTime)) {
            break;
        }
        const auto &item = seekPlayList_[index];
        uint64_t segDuration = item.duration_;
        uint64_t newTotal = 0;
        if (!SafeAdd(totalDuration, segDuration, newTotal)) {
            newTotal = totalDuration;
        }
        totalDuration = newTotal;
        if (seekTime >= totalDuration) {
            writeTsIndex_++;
            continue;
        }
        bool isLast = (index + 1 == seekPlayList_.size());
        if (RequestNewTs(seekTime, mode, totalDuration, item, isLast) == -1) {
            seekFailedCount_ ++;
            MEDIA_LOG_D("Seek failed count: " PUBLIC_LOG_D32 ", type: %{public}d", seekFailedCount_, type_);
            continue;
        }
    }
}

bool HlsSegmentManager::AdjustSeekStartPos(uint64_t seekTime, SeekMode mode, uint64_t totalDuration,
    bool isLast, PlayInfo& playInfo)
{
    uint64_t segDuration = playInfo.duration_;
    uint64_t lastTotalDuration = 0;
    if (!SafeSub(totalDuration, segDuration, lastTotalDuration)) {
        lastTotalDuration = 0;
    }
    if (mode == SeekMode::SEEK_PREVIOUS_SYNC) {
        if (lastTotalDuration <= seekTime) {
            seekStartTimePos_ = static_cast<int64_t>(lastTotalDuration);
        }
        playInfo.startTimePos_ = 0;
        return true;
    }
    int64_t startTimePos = 0;
    if (lastTotalDuration <= seekTime) {
        startTimePos = static_cast<int64_t>(seekTime) - static_cast<int64_t>(lastTotalDuration);
        seekStartTimePos_ = static_cast<int64_t>(lastTotalDuration);
        if (startTimePos > static_cast<int64_t>(segDuration / HALF_DIVIDE) && !isLast) {
            writeTsIndex_++;
            seekStartTimePos_ = static_cast<int64_t>(totalDuration);
            MEDIA_LOG_I("RequestNewTs update writeTsIndex " PUBLIC_LOG_U32 ", type: %{public}d",
                writeTsIndex_.load(), type_);
            return false;
        }
        startTimePos = 0;
    }
    playInfo.startTimePos_ = startTimePos;
    return true;
}

int64_t HlsSegmentManager::RequestNewTs(uint64_t seekTime, SeekMode mode, uint64_t totalDuration,
    const PlayInfo& item, bool isLast)
{
    MediaAVCodec::AVCodecTrace trace("HlsSegmentManager::RequestNewTs");
    // Default copy keeps all fields in sync; seek-session fields are overwritten below.
    PlayInfo playInfo = item;
    if (!AdjustSeekStartPos(seekTime, mode, totalDuration, isLast, playInfo)) {
        return -1;
    }
    bool inCurrentPlaylist = playlistDownloader_ != nullptr ?
        playlistDownloader_->IsFragmentInCurrentPlayList(playInfo.url_, playInfo.rangeUrl_,
            playInfo.offset_, playInfo.length_) : false;
    if (!inCurrentPlaylist) {
        seekStartTimePos_ = static_cast<int64_t>(totalDuration);
        return -1;
    }
    PushPlayInfo(playInfo);
    return 0;
}

void HlsSegmentManager::PushPlayInfo(PlayInfo playInfo)
{
    {
        std::lock_guard<std::mutex> lock(fragmentMapMutex_);
        EvictFragmentMapIfNeeded(fragmentDownloadStart, "fragmentDownloadStart");
        fragmentDownloadStart[playInfo.url_] = false;
    }
    curStreamId_ = playInfo.streamId_;
    if (!isDownloadStarted_) {
        isDownloadStarted_ = true;
        // To avoid downloader potentially stopped by curl error caused by break readbuffer blocking in seeking
        OSAL::SleepFor(6); // sleep 6ms
        readOffset_ = SpliceOffset(writeTsIndex_.load(), 0);
        writeOffset_ = readOffset_.load();
        readTsIndex_.store(writeTsIndex_.load());
        {
            AutoLock lock(tsInfoMutex_);
            if (playlistDownloader_->IsLive()) {
                tsStorageInfo_.clear();
            } else {
                tsStorageInfo_[writeTsIndex_] = std::make_pair(0, false);
            }
        }
        PutRequestIntoDownloader(playInfo);
    } else {
        playList_->Push(playInfo);
    }
}

void HlsSegmentManager::SeekToTsForRead(uint32_t currentTsIndex)
{
    MEDIA_LOG_I("SeekToTimeForRead: currentTsIndex " PUBLIC_LOG_U32 ", type: %{public}d", currentTsIndex, type_);
    // Bug12(#176): 锁内快照判空，防止置换 buffer 的撕裂读窗口
    FALSE_RETURN_MSG(GetCacheMediaBufferSnapshot() != nullptr, "cacheMediaBuffer_ is nullptr");
    AutoLock lock(switchMutex_);
    isSeekingFlag.store(true);
    PrepareToSeek();

    writeTsIndex_ = 0;
    isDownloadStarted_ = false;
    playList_->Clear();
    int64_t loopStartTime = loopInterruptClock_.ElapsedSeconds();
    if (playlistDownloader_->IsLive()) {
        readOffset_ = 0;
        writeOffset_ = 0;
        readTsIndex_.store(0);
    }
    // Bug14: 持 switchMutex_ 期间锁内快照 backPlayList_ 再迭代，
    // 避免 RequestNewTsForRead（PutRequestIntoDownloader 链）期间 PlaylistBackup push_back 扩容导致迭代器失效
    auto backPlayListSnapshot = GetBackPlayListSnapshot();
    for (const auto &item : backPlayListSnapshot) {
        if (CheckLoopTimeout(loopStartTime)) {
            break;
        }
        if (writeTsIndex_ < currentTsIndex) {
            writeTsIndex_++;
            continue;
        }
        if (RequestNewTsForRead(item) == -1) {
            seekFailedCount_++;
            MEDIA_LOG_D("Seek failed count: " PUBLIC_LOG_U32 ", type: %{public}d", seekFailedCount_, type_);
            continue;
        }
    }
    MEDIA_LOG_I("SeekToTimeForRead end, type: %{public}d", type_);
    isSeekingFlag.store(false);
}

int64_t HlsSegmentManager::RequestNewTsForRead(const PlayInfo& item)
{
    PlayInfo playInfo = item;
    playInfo.startTimePos_ = 0;
    PushPlayInfo(playInfo);
    return 0;
}

void HlsSegmentManager::NotifyBitrateChange(uint32_t bitRate)
{
    auto callback = callback_.lock();
    if (callback != nullptr) {
        callback->OnEvent({PluginEventType::NETWORK_BITRATE_CHANGED, {bitRate},
            "network bitrate change"});
        callback->OnEvent({PluginEventType::LOADING_RATE_CHANGED, {bitRate},
            "loading rate change"});
    }
}

void HlsSegmentManager::ResetDecryptBuffer()
{
    NZERO_LOG(memset_s(singleBlock_, AES_BLOCK_LEN, 0x00, AES_BLOCK_LEN));
    singleBlockLen_ = 0;
    NZERO_LOG(memset_s(decryptBuffer_, AES_DECRYPT_LEN, 0x00, AES_DECRYPT_LEN));
    decryptLen_ = 0;
    auto aesDecryptor = GetAesDecryptor();
    if (aesDecryptor != nullptr) {
        aesDecryptor->ResetIv();
    }
}

void HlsSegmentManager::UpdateDownloadFinished(const std::string &url, const std::string& location)
{
    (void) url;
    (void) location;
    auto downloadRequest = GetDownloadRequest();
    uint32_t bitRate = downloadRequest->GetBitRate();
    {
        AutoLock lock(tsInfoMutex_);
        tsStorageInfo_[writeTsIndex_].second = true;
    }
    ResetDecryptBuffer();
    auto playInfo = playList_->Pop(POP_TIME_OUT_MS);
    if (!playInfo.url_.empty()) {
        if (isSeekingFlag.load()) {
            MEDIA_LOG_I("UpdateDownloadFinished skip PutRequestIntoDownloader during seek, type: %{public}d",
                type_);
            isDownloadStarted_ = false;
            return;
        }
        writeTsIndex_++;
        int64_t fragmentSize = downloadRequest->GetFileContentLength();
        uint64_t duration = downloadRequest->GetDuration();
        CalculateBitRate(fragmentSize, duration);
        PutRequestIntoDownloader(playInfo);
    } else {
        isDownloadStarted_ = false;
        if (isSeekingFlag.load()) {
            return;
        }
        isDownloadFinish_ = true;
        MEDIA_LOG_D("Download done, average download speed : " PUBLIC_LOG_D32 " bit/s, type: %{public}d",
            avgDownloadSpeed_, type_);
        int64_t nowTime = steadyClock_.ElapsedMilliseconds();
        auto downloadTime = std::abs(nowTime - startDownloadTime_) / 1000;
        MEDIA_LOG_D("Download done, data usage: " PUBLIC_LOG_U64 " bits in " PUBLIC_LOG_D64 "ms, type: %{public}d",
            totalBits_, downloadTime * 1000, type_);
    }

    if (type_ == HlsSegmentType::SEG_SUBTITLE) {
        MEDIA_LOG_I("UpdateDownloadFinished subtitle no need auto select bitrate");
        return;
    }
    if ((bitRate > 0) && !isSelectingBitrate_ && isAutoSelectBitrate_ &&
        playlistDownloader_ != nullptr && playlistDownloader_->IsParseAndNotifyFinished() && !isSeekingFlag.load() &&
        !IsDownloadLastSplice()) {
        AutoSelectBitrate(bitRate);
    }
    NotifyBitrateChange(bitRate);
}

bool HlsSegmentManager::IsDownloadLastSplice()
{
    // Bug14: 锁内读 size，与 push_back/clear 互斥
    return playlistDownloader_ != nullptr && !playlistDownloader_->IsLive() &&
        writeTsIndex_ + 1 == GetBackPlayListSize();
}

void HlsSegmentManager::SetReadBlockingFlag(bool isReadBlockingAllowed)
{
    MEDIA_LOG_D("SetReadBlockingFlag entered, type: %{public}d, isReadBlockingAllowed: %{public}d",
        type_, isReadBlockingAllowed);
}

void HlsSegmentManager::SetIsTriggerAutoMode(bool isAuto)
{
    isAutoSelectBitrate_ = isAuto;
}

void HlsSegmentManager::ReportVideoSizeChange()
{
    FALSE_RETURN(segEventCb_);
    FALSE_RETURN(playlistDownloader_ != nullptr);
    int32_t videoWidth = playlistDownloader_->GetVideoWidth();
    int32_t videoHeight = playlistDownloader_->GetVideoHeight();
    MEDIA_LOG_I("HLS ReportVideoSizeChange videoWidth : " PUBLIC_LOG_D32 "videoHeight: "
        PUBLIC_LOG_D32 ", type: %{public}d", videoWidth, videoHeight, type_);
    changeBitRateCount_++;
    MEDIA_LOG_I("HLS Change bit rate count : " PUBLIC_LOG_U32 ", type: %{public}d", changeBitRateCount_, type_);
    std::pair<int32_t, int32_t> videoSize {videoWidth, videoHeight};
    HlsSegEvent event {.segType = type_, .type = PluginEventType::VIDEO_SIZE_CHANGE, .videoSize = videoSize,
        .str = "video_size_change"};
    segEventCb_(event);
}

void HlsSegmentManager::SetDemuxerState(int32_t streamId)
{
    MEDIA_LOG_I("HLS SetDemuxerState, type: %{public}d, streamId:" PUBLIC_LOG_D32, type_, streamId);
    isReadFrame_ = true;
    isFirstFrameArrived_ = true;
}

void HlsSegmentManager::SetDownloadErrorState()
{
    MEDIA_LOG_I("HLS SetDownloadErrorState, type: %{public}d", type_);
    downloadErrorState_ = true;
    if (segEventCb_ && !isReportedErrorCode_) {
        HlsSegEvent event {.segType = type_, .type = PluginEventType::CLIENT_ERROR,
            .networkError = NetworkClientErrorCode::ERROR_TIME_OUT,
            .str = "errorMessage:HLS download pause due to request failed"};
        segEventCb_(event);
        isTimeoutErrorNotified_.store(true);
    }
    Close(true);
}

void HlsSegmentManager::AutoSelectBitrate(uint32_t bitRate)
{
    MEDIA_LOG_I("HLS AutoSelectBitrate download bitrate " PUBLIC_LOG_D32 ", type: %{public}d", bitRate, type_);
    FALSE_RETURN(playlistDownloader_ != nullptr);
    std::vector<uint32_t> bitRates = playlistDownloader_->GetBitRates();
    if (bitRates.size() == 0) {
        return;
    }
    sort(bitRates.begin(), bitRates.end());
    uint32_t desBitRate = bitRates[0];
    int64_t loopStartTime = loopInterruptClock_.ElapsedSeconds();
    for (const auto &item : bitRates) {
        if (CheckLoopTimeout(loopStartTime)) {
            break;
        }
        if (item < bitRate * 0.8) { // 0.8
            desBitRate = item;
        } else {
            break;
        }
    }
    uint32_t curBitrate = playlistDownloader_->GetCurBitrate();
    if (desBitRate == curBitrate) {
        return;
    }
    uint32_t bufferLowSize = static_cast<uint32_t>(static_cast<double>(bitRate) / 8.0 * 0.3);

    // switch to high bitrate,if buffersize less than lowsize, do not switch
    if (curBitrate < desBitRate && GetBufferSize() < bufferLowSize) {
        MEDIA_LOG_I("AutoSelectBitrate curBitrate " PUBLIC_LOG_D32 ", desBitRate " PUBLIC_LOG_D32
            ", bufferLowSize " PUBLIC_LOG_D32 ", type: %{public}d", curBitrate, desBitRate, bufferLowSize, type_);
        return;
    }
    uint32_t bufferHighSize = minBufferSize_ * 0.8; // high size: buffersize * 0.8

    // switch to low bitrate, if buffersize more than highsize, do not switch
    if (curBitrate > desBitRate && GetBufferSize() > bufferHighSize) {
        MEDIA_LOG_I("HLS AutoSelectBitrate curBitrate " PUBLIC_LOG_D32 ", desBitRate " PUBLIC_LOG_D32
            ", bufferHighSize " PUBLIC_LOG_D32 ", type: %{public}d", curBitrate, desBitRate, bufferHighSize, type_);
        return;
    }
    MEDIA_LOG_I("HLS AutoSelectBitrate " PUBLIC_LOG_D32 " switch to " PUBLIC_LOG_D32 ", type: %{public}d", curBitrate,
        desBitRate, type_);
    SelectBitRate(desBitRate);
}

bool HlsSegmentManager::CheckRiseBufferSize()
{
    if (recordData_ == nullptr) {
        return false;
    }
    FALSE_RETURN_V(playlistDownloader_ != nullptr, false);
    bool isHistoryLow = false;
    std::shared_ptr<RecordData> search = recordData_;
    uint64_t playingBitrate = playlistDownloader_->GetCurrentBitRate();
    if (playingBitrate == 0) {
        playingBitrate = TransferSizeToBitRate(playlistDownloader_->GetVideoWidth());
    }
    if (search->downloadRate > playingBitrate) {
        MEDIA_LOG_I("HLS downloadRate: " PUBLIC_LOG_D64 "current bit rate: " PUBLIC_LOG_D64 ", increasing buffer size"
            ", type: %{public}d", static_cast<uint64_t>(search->downloadRate), playingBitrate, type_);
        isHistoryLow = true;
    }
    return isHistoryLow;
}

bool HlsSegmentManager::CheckPulldownBufferSize()
{
    FALSE_RETURN_V(recordData_ != nullptr, false);
    FALSE_RETURN_V(playlistDownloader_ != nullptr, false);
    bool isPullDown = false;
    uint64_t playingBitrate = playlistDownloader_->GetCurrentBitRate();
    if (playingBitrate == 0) {
        playingBitrate = TransferSizeToBitRate(playlistDownloader_->GetVideoWidth());
    }
    std::shared_ptr<RecordData> search = recordData_;
    if (search->downloadRate < playingBitrate) {
        MEDIA_LOG_I("HLS downloadRate: " PUBLIC_LOG_D64 "current bit rate: " PUBLIC_LOG_D64 ", reducing buffer size"
            ", type: %{public}d", static_cast<uint64_t>(search->downloadRate), playingBitrate, type_);
        isPullDown = true;
    }
    return isPullDown;
}

void HlsSegmentManager::RiseBufferSize()
{
    if (totalBufferSize_ >= maxCacheBufferSize_) {
        MEDIA_LOGI_LIMIT(SAVE_DATA_LOG_FREQUENCY, "HLS increasing buffer size failed, already reach the max buffer "
            "size: " PUBLIC_LOG_ZU ", current buffer size: " PUBLIC_LOG_ZU ", type: %{public}d", maxCacheBufferSize_,
            totalBufferSize_, type_);
        return;
    }
    size_t tmpBufferSize = totalBufferSize_ + ADJUST_SIZE;
    totalBufferSize_ = std::min(tmpBufferSize, maxCacheBufferSize_);
    MEDIA_LOG_I("HLS increasing buffer size: " PUBLIC_LOG_ZU ", type: %{public}d", totalBufferSize_, type_);
}

void HlsSegmentManager::DownBufferSize()
{
    if (totalBufferSize_ <= minBufferSize_) {
        MEDIA_LOG_I("HLS reducing buffer size failed, already reach the min buffer size: "
            PUBLIC_LOG_ZU ", current buffer size: " PUBLIC_LOG_ZU ", type: %{public}d", minBufferSize_,
            totalBufferSize_, type_);
        return;
    }
    size_t tmpBufferSize = totalBufferSize_ > ADJUST_SIZE ? totalBufferSize_ - ADJUST_SIZE : 0;
    totalBufferSize_ = std::max(tmpBufferSize, minBufferSize_);
    MEDIA_LOG_I("HLS reducing buffer size: " PUBLIC_LOG_ZU ", type: %{public}d", totalBufferSize_, type_);
}

void HlsSegmentManager::OnReadBuffer(uint32_t len)
{
    // Bytes to bit
    uint32_t duration = len * 8;
    if (duration >= bufferedDuration_) {
        bufferedDuration_ = 0;
    } else {
        bufferedDuration_ -= duration;
    }
}

void HlsSegmentManager::ActiveAutoBufferSize()
{
    if (userDefinedBufferDuration_) {
        MEDIA_LOG_I("HLS User has already setted a buffersize, not switch auto buffer size, type: %{public}d", type_);
        return;
    }
    autoBufferSize_ = true;
}

void HlsSegmentManager::InActiveAutoBufferSize()
{
    autoBufferSize_ = false;
}

uint64_t HlsSegmentManager::TransferSizeToBitRate(int width)
{
    if (width <= MIN_WIDTH) {
        return minBufferSize_;
    } else if (width >= MIN_WIDTH && width < SECOND_WIDTH) {
        return minBufferSize_ * TRANSFER_SIZE_RATE_2;
    } else if (width >= SECOND_WIDTH && width < THIRD_WIDTH) {
        return minBufferSize_ * TRANSFER_SIZE_RATE_3;
    } else {
        return minBufferSize_ * TRANSFER_SIZE_RATE_4;
    }
}

size_t HlsSegmentManager::GetTotalBufferSize()
{
    return totalBufferSize_;
}

void HlsSegmentManager::SetInterruptState(bool isInterruptNeeded)
{
    MEDIA_LOG_I("SetInterruptState: " PUBLIC_LOG_D32 ", type: %{public}d", isInterruptNeeded, type_);
    {
        AutoLock lk(bufferingEndMutex_);
        isInterruptNeeded_ = isInterruptNeeded;
        if (isInterruptNeeded_) {
            MEDIA_LOG_I("SetInterruptState bufferingEndCond NotifyAll, type: %{public}d", type_);
            bufferingEndCond_.NotifyAll();
        }
    }
    if (playlistDownloader_ != nullptr) {
        playlistDownloader_->SetInterruptState(isInterruptNeeded);
    }
    if (downloader_ != nullptr) {
        downloader_->SetInterruptState(isInterruptNeeded);
    }
}

void HlsSegmentManager::GetDownloadInfo(DownloadInfo& downloadInfo)
{
    if (recordSpeedCount_ == 0) {
        MEDIA_LOG_E("HlsSegmentManager is 0, can't get avgDownloadRate, type: %{public}d", type_);
        downloadInfo.avgDownloadRate = 0;
    } else {
        downloadInfo.avgDownloadRate = avgSpeedSum_ / recordSpeedCount_;
    }
    downloadInfo.avgDownloadSpeed = avgDownloadSpeed_;
    downloadInfo.totalDownLoadBits = totalBits_;
    downloadInfo.isTimeOut = isTimeOut_;
}

void HlsSegmentManager::GetPlaybackInfo(PlaybackInfo& playbackInfo)
{
    if (downloader_ != nullptr) {
        downloader_->GetIp(playbackInfo.serverIpAddress);
    }
    double tmpDownloadTime = static_cast<double>(totalDownloadDuringTime_) / S_2_MS;
    if (tmpDownloadTime > ZERO_THRESHOLD) {
        playbackInfo.averageDownloadRate = static_cast<int64_t>(totalBits_ / tmpDownloadTime);
    } else {
        playbackInfo.averageDownloadRate = 0;
    }
    playbackInfo.isDownloading = isDownloadFinish_ ? false : true;
    if (recordData_ != nullptr) {
        playbackInfo.downloadRate = static_cast<int64_t>(recordData_->downloadRate);
        uint64_t remainingBuffer = GetBufferSize();
        uint64_t bufferDuration = 0;
        if (readBitrate_ > 0) {
            bufferDuration = remainingBuffer / readBitrate_;
        } else {
            bufferDuration = remainingBuffer / CURRENT_BIT_RATE;
        }
        playbackInfo.bufferDuration = static_cast<int64_t>(bufferDuration);
    } else {
        playbackInfo.downloadRate = 0;
        playbackInfo.bufferDuration = 0;
    }
}

void HlsSegmentManager::ReportBitrateStart(uint32_t bitRate)
{
    FALSE_RETURN_MSG(segEventCb_, "HLS ReportBitrateStart no callback, type: %{public}d", type_);
    MEDIA_LOG_I("HLS ReportBitrateStart bitRate : " PUBLIC_LOG_U32, bitRate);
    HlsSegEvent event {.segType = type_, .type = PluginEventType::SOURCE_BITRATE_START, .bitRate = bitRate,
        .str = "source_bitrate_start"};
    segEventCb_(event);
}

std::pair<int32_t, int32_t> HlsSegmentManager::GetDownloadInfo()
{
    MEDIA_LOG_I("HlsSegmentManager::GetDownloadInfo, type: %{public}d", type_);
    if (recordSpeedCount_ == 0) {
        MEDIA_LOG_E("recordSpeedCount_ is 0, can't get avgDownloadRate, type: %{public}d", type_);
        return std::make_pair(0, static_cast<int32_t>(avgDownloadSpeed_));
    }
    auto rateAndSpeed = std::make_pair(avgSpeedSum_ / recordSpeedCount_, static_cast<int32_t>(avgDownloadSpeed_));
    return rateAndSpeed;
}

std::pair<int32_t, int32_t> HlsSegmentManager::GetDownloadRateAndSpeed()
{
    MEDIA_LOG_I("HlsSegmentManager::GetDownloadRateAndSpeed, type: %{public}d", type_);
    if (recordSpeedCount_ == 0) {
        MEDIA_LOG_E("recordSpeedCount_ is 0, can't get avgDownloadRate, type: %{public}d", type_);
        return std::make_pair(0, static_cast<int32_t>(avgDownloadSpeed_));
    }
    auto rateAndSpeed = std::make_pair(avgSpeedSum_ / recordSpeedCount_, static_cast<int32_t>(avgDownloadSpeed_));
    return rateAndSpeed;
}

Status HlsSegmentManager::SetCurrentBitRate(int32_t bitRate, int32_t streamID)
{
    MEDIA_LOG_I("HLS SetCurrentBitRate: " PUBLIC_LOG_D32 ", type: %{public}d, streamID: " PUBLIC_LOG_D32,
        bitRate, type_, streamID);
    if ((bitRate <= 0 && currentBitRate_ == 0) || playlistDownloader_ == nullptr) {
        currentBitRate_ = -1; // -1
    } else {
        int32_t playlistBitrate = static_cast<int32_t>(playlistDownloader_->GetCurBitrate());
        currentBitRate_ = std::max(playlistBitrate, static_cast<int32_t>(bitRate));
        MEDIA_LOG_I("HLS playlistBitrate: " PUBLIC_LOG_D32 " currentBitRate: " PUBLIC_LOG_D32 ", type: %{public}d",
            playlistBitrate, currentBitRate_, type_);
    }
    if (bufferDurationForPlaying_ > 0 && currentBitRate_ > 0) {
        waterlineForPlaying_ = static_cast<uint64_t>(static_cast<double>(currentBitRate_) /
            static_cast<double>(BYTES_TO_BIT) * bufferDurationForPlaying_);
    }
    auto downloadRequest = GetDownloadRequest();
    if (downloadRequest) {
        downloadRequest->SetBitRateToRequestSize(currentBitRate_);
    }
    return Status::OK;
}

void HlsSegmentManager::CalculateBitRate(size_t fragmentSize, uint64_t duration)
{
    if (fragmentSize == 0 || duration == 0) {
        return;
    }
    double bitRate = static_cast<double>(fragmentSize) * static_cast<double>(BYTES_TO_BIT)
                        * static_cast<double>(S_2_NS) / static_cast<double>(duration);
    uint32_t calculateBitRate = static_cast<uint32_t>(bitRate);
    uint32_t tmpBitRate = static_cast<uint32_t>(currentBitRate_);
    tmpBitRate = (calculateBitRate >> 1) + (tmpBitRate >> 1) + ((calculateBitRate | tmpBitRate) & 1);
    currentBitRate_ = static_cast<int32_t>(tmpBitRate);
    MEDIA_LOG_I("HLS Calculate avgBitRate: " PUBLIC_LOG_D32 ", type: %{public}d", currentBitRate_, type_);
}

void HlsSegmentManager::HandleCachedDuration()
{
    auto tmpBitRate = currentBitRate_;
    if (tmpBitRate <= 0 || !segEventCb_) {
        return;
    }
    uint64_t totalSize = GetTotalTsBuffersize();
    uint64_t mulRes = 0;
    if (!SafeMul(totalSize, BYTES_TO_BIT * S_2_MS, mulRes)) {
        MEDIA_LOG_W("HandleCachedDuration: SafeMul overflow, type: %{public}d", type_);
        cachedDuration_ = lastDurationReacord_;
        return;
    }
    cachedDuration_ = mulRes / static_cast<uint64_t>(tmpBitRate);
    if ((cachedDuration_ > lastDurationReacord_ &&
        cachedDuration_ - lastDurationReacord_ > DURATION_CHANGE_AMOUT_MILLISECONDS) ||
        (lastDurationReacord_ > cachedDuration_ &&
        lastDurationReacord_ - cachedDuration_ > DURATION_CHANGE_AMOUT_MILLISECONDS)) {
        MEDIA_LOG_D("HLS OnEvent cachedDuration: " PUBLIC_LOG_U64 ", type: %{public}d", cachedDuration_, type_);
        HlsSegEvent event {.segType = type_, .type = PluginEventType::CACHED_DURATION,
            .cachedDuration = cachedDuration_, .str = "buffering_duration"};
        segEventCb_(event);
        lastDurationReacord_ = cachedDuration_;
    }
}

void HlsSegmentManager::SetAppUid(int32_t appUid)
{
    if (downloader_) {
        downloader_->SetAppUid(appUid);
    }
    if (playlistDownloader_) {
        playlistDownloader_->SetAppUid(appUid);
    }
}

float HlsSegmentManager::GetCacheDuration(float ratio)
{
    if (ratio >= 1) {
        return CACHE_LEVEL_1;
    }
    return DEFAULT_CACHE_TIME;
}

uint64_t HlsSegmentManager::GetBufferSize() const
{
    uint64_t bufferSize = 0;
    // Bug12(#176): 锁内快照后读取（快照方法为 const，经 mutable cacheBufferMutex_ 保护）
    auto cacheBuffer = GetCacheMediaBufferSnapshot();
    if (cacheBuffer != nullptr) {
        bufferSize = cacheBuffer->GetBufferSize(readOffset_);
    }
    return bufferSize;
}

uint64_t HlsSegmentManager::GetCrossTsBuffersize()
{
    uint64_t bufferSize = 0;
    // Bug12(#176): 锁内快照后读取，与控制线程置换点互斥
    auto cacheBuffer = GetCacheMediaBufferSnapshot();
    if (cacheBuffer == nullptr) {
        return bufferSize;
    }
    bufferSize = cacheBuffer->GetBufferSize(readOffset_);
    size_t backPlayListSize = GetBackPlayListSize();
    if (backPlayListSize > 0 && readTsIndex_.load() + 1 < backPlayListSize) {
        uint64_t nextTsOffset = SpliceOffset(readTsIndex_.load() + 1, 0);
        uint64_t nextTsBuffersize = cacheBuffer->GetBufferSize(nextTsOffset);
        bufferSize += nextTsBuffersize;
    }
    return bufferSize;
}

bool HlsSegmentManager::IsCachedInitSizeReady(int32_t wantInitSize)
{
    if (wantInitSize < 0) {
        return false;
    }
    uint64_t bufferSize = 0;
    // Bug12(#176): 锁内快照后读取。调用方持 initCacheMutex_ 时形成
    // initCacheMutex_ -> cacheBufferMutex_ 单向嵌套；cacheBufferMutex_ 临界区内
    // 不获取任何锁，无反向路径，嵌套安全
    auto cacheBuffer = GetCacheMediaBufferSnapshot();
    if (cacheBuffer == nullptr) {
        return false;
    }
    // Bug14: 锁内读 size 作为循环边界，与 push_back/clear 互斥
    size_t listSize = GetBackPlayListSize();
    int64_t loopStartTime = loopInterruptClock_.ElapsedSeconds();
    for (size_t i = 0; i < listSize; i++) {
        if (CheckLoopTimeout(loopStartTime)) {
            break;
        }
        if (i + 1 == listSize) {
            return true;
        }
        bool tsFinished;
        {
            AutoLock lock(tsInfoMutex_);
            auto it = tsStorageInfo_.find(i);
            if (it == tsStorageInfo_.end()) {
                break;
            }
            tsFinished = it->second.second;
        }
        uint64_t currentTsStart = SpliceOffset(i, 0);
        bufferSize += cacheBuffer->GetBufferSize(currentTsStart);
        if (bufferSize >= static_cast<uint64_t>(wantInitSize)) {
            return true;
        }
        if (!tsFinished) {
            break;
        }
    }
    return false;
}

bool HlsSegmentManager::GetPlayable()
{
    if (!isFirstFrameArrived_) {
        return false;
    }
    size_t wantedLength = wantedReadLength_.load();
    size_t waterLine = wantedLength > 0 ? std::max(PLAY_WATER_LINE, wantedLength) : 0;
    return waterLine == 0 ? GetBufferSize() > waterLine : GetBufferSize() >= waterLine;
}

bool HlsSegmentManager::GetBufferingTimeOut()
{
    if (bufferingTime_.load() == 0) {
        return false;
    } else {
        size_t now = static_cast<size_t>(steadyClock_.ElapsedMilliseconds());
        return now >= bufferingTime_.load() ? now - bufferingTime_.load() >= timeoutInterval_ : false;
    }
}

bool HlsSegmentManager::GetReadTimeOut(bool isDelay)
{
    size_t now = static_cast<size_t>(steadyClock_.ElapsedMilliseconds());
    if (isDelay) { // NOT_READY
        timeoutInterval_ = MAX_BUFFERING_TIME_OUT_DELAY;
    }
    return (now >= readTime_.load()) ? (now - readTime_.load() >= timeoutInterval_) : false;
}

size_t HlsSegmentManager::GetSegmentOffset()
{
    if (playlistDownloader_) {
        if (playlistDownloader_->IsLive() || playlistDownloader_->IsLiveEnd()) {
            std::lock_guard<std::mutex> lock(infoIndexMapMutex_);
            std::string url = InfoIndexMap_.writeMap[readTsIndex_.load()];
            uint64_t sumDuration = InfoIndexMap_.urlMap[url].sumDuration_;
            // duration_ is already in nanoseconds; no HST_USECOND conversion needed.
            uint64_t lastDuration = static_cast<uint64_t>(InfoIndexMap_.urlMap[url].duration_);
            return sumDuration < lastDuration ? 0 : sumDuration - lastDuration;
        }
        return playlistDownloader_->GetSegmentOffset(readTsIndex_.load());
    }
    return 0;
}

std::string HlsSegmentManager::GetCurUrl()
{
    {
        std::lock_guard<std::mutex> lock(infoIndexMapMutex_);
        auto it = InfoIndexMap_.writeMap.find(readTsIndex_.load());
        if (it != InfoIndexMap_.writeMap.end() && !it->second.empty()) {
            return it->second;
        }
    }
    return curUrl_;
}

bool HlsSegmentManager::GetHLSDiscontinuity()
{
    if (playlistDownloader_) {
        return playlistDownloader_->GetHLSDiscontinuity();
    }
    return false;
}

Status HlsSegmentManager::StopBufferring(bool isAppBackground)
{
    MEDIA_LOG_W("HlsSegmentManager:StopBufferring enter, isBackground: %{public}d, type: %{public}d", isAppBackground,
        type_);
    // Bug12(#176): 锁内快照判空，防止置换 buffer 的撕裂读窗口
    if (GetCacheMediaBufferSnapshot() == nullptr || downloader_ == nullptr || playlistDownloader_ == nullptr) {
        MEDIA_LOG_E("StopBufferring error, type: %{public}d", type_);
        return Status::ERROR_NULL_POINTER;
    }
    downloader_->SetAppState(isAppBackground);
    if (isAppBackground) {
        isInterrupt_.store(true);
    } else {
        isInterrupt_.store(false);
    }
    bufferingTime_ = static_cast<size_t>(steadyClock_.ElapsedMilliseconds());
    downloader_->StopBufferring();
    playlistDownloader_->StopBufferring(isAppBackground);
    MEDIA_LOG_W("HlsSegmentManager:StopBufferring enter, isBackground: %{public}d, type: %{public}d", isAppBackground,
        type_);
    return Status::OK;
}

bool HlsSegmentManager::ClearChunksOfFragment()
{
    bool res = false;
    // Bug12(#176): 锁内快照后清理，与控制线程置换点互斥
    auto cacheBuffer = GetCacheMediaBufferSnapshot();
    FALSE_RETURN_V_MSG(cacheBuffer != nullptr, false, "ClearChunksOfFragment cacheBuffer is nullptr");
    uint64_t offsetBegin = SpliceOffset(readTsIndex_.load(), 0);
    uint64_t diff = readOffset_ > offsetBegin ? readOffset_ - offsetBegin : 0;
    if (diff > READ_BACK_SAVE_SIZE) {
        MEDIA_LOG_D("HLS ClearChunksOfFragment: " PUBLIC_LOG_U64 ", type: %{public}d", readOffset_.load(), type_);
        res = cacheBuffer->ClearChunksOfFragment(readOffset_ - READ_BACK_SAVE_SIZE);
    }
    return res;
}

void HlsSegmentManager::WaitForBufferingEnd()
{
}

void HlsSegmentManager::SetIsReportedErrorCode()
{
    isReportedErrorCode_ = true;
}

bool HlsSegmentManager::SetInitialBufferSize(int32_t offset, int32_t size)
{
    AutoLock lock(initCacheMutex_);
    bool isInitBufferSizeOk = CheckBreakCondition();
    auto downloadRequest = GetDownloadRequest();
    if (isInitBufferSizeOk || !downloader_ || !downloadRequest || isTimeoutErrorNotified_.load()) {
        MEDIA_LOG_I("HLS SetInitialBufferSize initCacheSize ok, type: %{public}d", type_);
        return false;
    }
    MEDIA_LOG_I("HLS SetInitialBufferSize initCacheSize " PUBLIC_LOG_U32 "offset:" PUBLIC_LOG_U32 ", type: %{public}d",
        size, offset, type_);
    return true;
}

void HlsSegmentManager::SetPlayStrategy(const std::shared_ptr<PlayStrategy>& playStrategy)
{
    if (playlistDownloader_ == nullptr || playStrategy == nullptr) {
        MEDIA_LOG_E("SetPlayStrategy error, type: %{public}d", type_);
        return;
    }
    if (playStrategy->width > 0 && playStrategy->height > 0) {
        playlistDownloader_->SetInitResolution(playStrategy->width, playStrategy->height);
    }
    if (playStrategy->bufferDurationForPlaying > 0) {
        bufferDurationForPlaying_ = playStrategy->bufferDurationForPlaying;
        waterlineForPlaying_ = static_cast<uint64_t>(static_cast<double>(CURRENT_BIT_RATE) /
            static_cast<double>(BYTES_TO_BIT) * bufferDurationForPlaying_);
        MEDIA_LOG_I("HLS buffer duration for playing : " PUBLIC_LOG ".3f, type: %{public}d", bufferDurationForPlaying_,
            type_);
    }
}

void HlsSegmentManager::NotifyInitSuccess()
{
    MEDIA_LOG_I("HLS NotifyInitSuccess in, type: %{public}d", type_);
    isDemuxerInitSuccess_.store(true);
    if (bufferDurationForPlaying_ <= 0) {
        return;
    }
    uint32_t playlistBitrate = 0;
    if (playlistDownloader_ != nullptr) {
        playlistBitrate = static_cast<uint32_t>(playlistDownloader_->GetCurBitrate());
    }
    if (playlistBitrate > 0) {
        waterlineForPlaying_ = static_cast<uint64_t>(static_cast<double>(playlistBitrate) /
            static_cast<double>(BYTES_TO_BIT) * bufferDurationForPlaying_);
    }
    bufferingTime_ = static_cast<size_t>(steadyClock_.ElapsedMilliseconds());
}

uint64_t HlsSegmentManager::GetCachedDuration()
{
    MEDIA_LOG_I("HLS GetCachedDuration: " PUBLIC_LOG_U64 ", type: %{public}d", cachedDuration_, type_);
    return cachedDuration_;
}

bool HlsSegmentManager::CheckLoopTimeout(int64_t loopStartTime)
{
    int64_t now = loopInterruptClock_.ElapsedSeconds();
    int64_t loopDuration = now > loopStartTime ? now - loopStartTime : 0;
    bool isLoopTimeout = loopDuration > LOOP_TIMEOUT;
    if (isLoopTimeout) {
        SetDownloadErrorState();
        MEDIA_LOG_E("loop timeout, type: %{public}d", type_);
    }
    return isLoopTimeout;
}

Status HlsSegmentManager::GetStreamInfo(std::vector<StreamInfo>& streams, bool isUpdate)
{
    Seekable seekable = Seekable::INVALID;
    int retry = 0;
    do {
        if (isUpdate) {
            break;
        }
        seekable = GetSeekable();
        retry++;
        if (seekable == Seekable::INVALID) {
            if (retry >= MAX_RETRY) {
                break;
            }
        }
    } while (seekable == Seekable::INVALID && !isInterruptNeeded_.load());

    if (playlistDownloader_) {
        playlistDownloader_->GetStreamInfo(streams, isUpdate);
        MEDIA_LOG_I("HLS GetStreamInfo " PUBLIC_LOG_ZU ", type: %{public}d", streams.size(), type_);
    }
    return Status::OK;
}

bool HlsSegmentManager::IsHlsFmp4()
{
    if (playlistDownloader_) {
        return playlistDownloader_->IsHlsFmp4();
    }
    return false;
}

bool HlsSegmentManager::IsPureByteRange()
{
    if (playlistDownloader_) {
        return playlistDownloader_->IsPureByteRange();
    }
    return false;
}

void HlsSegmentManager::HandleSeekReady(int32_t streamId, int32_t isEos)
{
    Format seekReadyInfo {};
    auto type = MediaAVCodec::MediaType::MEDIA_TYPE_AUD;
    switch (type_) {
        case HlsSegmentType::SEG_VIDEO:
            type = MediaAVCodec::MediaType::MEDIA_TYPE_VID;
            break;
        case HlsSegmentType::SEG_SUBTITLE:
            type = MediaAVCodec::MediaType::MEDIA_TYPE_SUBTITLE;
            break;
        default:
            type = MediaAVCodec::MediaType::MEDIA_TYPE_AUD;
            break;
    }
    seekReadyInfo.PutIntValue("currentStreamType", type);
    seekReadyInfo.PutIntValue("currentStreamId", streamId);
    seekReadyInfo.PutIntValue("isEOS", isEos);
    seekReadyInfo.PutLongValue("seekStartTimePos", seekStartTimePos_);
    MEDIA_LOG_D("StreamType: " PUBLIC_LOG_D32 " StreamId: " PUBLIC_LOG_D32 " isEOS: " PUBLIC_LOG_D32
        " seekStartTimePos: " PUBLIC_LOG_D64 ", type: %{public}d", type, streamId, isEos, seekStartTimePos_, type_);
    if (segEventCb_) {
        MEDIA_LOG_I("HLS Seek Ready, streamId: " PUBLIC_LOG_D32 ", isEOS: " PUBLIC_LOG_D32 ", time: " PUBLIC_LOG_D64
            ", type: " PUBLIC_LOG_D32, streamId, isEos, seekStartTimePos_, type_);
        HlsSegEvent event {.segType = type_, .type = PluginEventType::HLS_SEEK_READY, .seekReadyInfo = seekReadyInfo,
            .str = "hls_seek_ready"};
        segEventCb_(event);
    }
}

uint64_t HlsSegmentManager::GetTotalTsBuffersize()
{
    // Bug12(#176): 锁内快照后读取，与控制线程置换点互斥
    auto cacheBuffer = GetCacheMediaBufferSnapshot();
    FALSE_RETURN_V_MSG(cacheBuffer != nullptr, 0, "cacheMediaBuffer_ is nullptr.");
    uint64_t totalBufferSize = 0;
    uint32_t tsIndex = readTsIndex_.load();
    uint64_t offset = readOffset_;
    while (tsIndex < writeTsIndex_) {
        uint64_t bufferSize = cacheBuffer->GetBufferSize(offset);
        uint32_t loopTimes = tsIndex > readOffset_ ? tsIndex - readOffset_ : 0;
        if (bufferSize == 0 || loopTimes > MAX_LOOP_TIMES) {
            break;
        }
        totalBufferSize += bufferSize;
        tsIndex++;
        offset = SpliceOffset(tsIndex, 0);
    }
    MEDIA_LOG_D("GetTotalTsBuffersize  readTsIndex_: " PUBLIC_LOG_U32 " tsIndex: "
        PUBLIC_LOG_U32 " offset: " PUBLIC_LOG_U64 ", type: %{public}d", readTsIndex_.load(), tsIndex, offset, type_);
    return totalBufferSize;
}

uint64_t HlsSegmentManager::GetMemorySize()
{
    return memorySize_;
}

uint64_t HlsSegmentManager::GetDownloadResumeThreshold()
{
    return GetMemorySize() * DOWNLOAD_RESUME_THRESHOLD_RATIO;
}

uint64_t HlsSegmentManager::GetDownloadThrottleThreshold()
{
    return GetMemorySize() * DOWNLOAD_THROTTLE_THRESHOLD_RATIO;
}

uint64_t HlsSegmentManager::GetsourceLoaderClearThreshold()
{
    return GetMemorySize() * SOURCE_LOADER_CLEAR_THRESHOLD_RATIO;
}

void HlsSegmentManager::ClearChunksInLargeSegment()
{
    // Bug12(#176): 锁内快照后清理，与控制线程置换点互斥
    auto cacheBuffer = GetCacheMediaBufferSnapshot();
    FALSE_RETURN_MSG(cacheBuffer != nullptr, "ClearChunksInLargeSegment cacheBuffer is nullptr");
    if (writeTsIndex_ == readTsIndex_.load() && writeOffset_ >= readOffset_ &&
        writeOffset_ - readOffset_ < GetsourceLoaderClearThreshold()) {
        cacheBuffer->ClearMiddleReadFragment(0, readOffset_);
    }
}

bool HlsSegmentManager::IsHlsEnd()
{
    bool readTsFinished;
    {
        AutoLock lock(tsInfoMutex_);
        readTsFinished = tsStorageInfo_.find(readTsIndex_.load()) != tsStorageInfo_.end() &&
            tsStorageInfo_[readTsIndex_.load()].second;
    }
    if (playlistDownloader_ != nullptr && playlistDownloader_->IsLiveEnd()) {
        if (lastPlaychanged_.load() && playList_->Size() == 0 && readTsIndex_.load() == writeTsIndex_ &&
            readTsFinished && GetBufferSize() == 0) {
            return true;
        }
        return false;
    }
    // Bug14: 锁内读 size，与 push_back/clear 互斥
    if (CheckReadStatus() && GetBufferSize() == 0 && readTsIndex_ + 1 == GetBackPlayListSize() &&
        readTsFinished) {
        if (isEos_) {
            MEDIA_LOG_I("HLS download done, type: %{public}d", type_);
        }
        return true;
    }
    return false;
}

void HlsSegmentManager::OnMasterReady(bool needAudioManager, bool needSubtitlesManager)
{
    if (type_ == HlsSegmentType::SEG_AUDIO) {
        return;
    }
    if (type_ == HlsSegmentType::SEG_SUBTITLE) {
        return;
    }
    if (masterReadyCallback_) {
        masterReadyCallback_(needAudioManager, needSubtitlesManager);
    }
}

void HlsSegmentManager::SetStreamInfoReadyCallback(std::function<void()> cb)
{
    streamInfoReadyCallback_ = std::move(cb);
}

void HlsSegmentManager::Clone(const std::shared_ptr<HlsSegmentManager> &other)
{
    FALSE_RETURN_MSG(other != nullptr, "other is nullptr");
    totalBufferSize_ = other->totalBufferSize_;
    callback_ = other->callback_;
    statusCallback_ = other->statusCallback_;
    isAutoSelectBitrate_ = other->isAutoSelectBitrate_;
    seekTime_ = other->seekTime_;
    downloadErrorState_ = other->downloadErrorState_;
    autoBufferSize_ = other->autoBufferSize_;
    isInterruptNeeded_.store(other->isInterruptNeeded_.load());
    // Bug32: Clone 可在运行期被调用，锁内拷贝双方的 httpHeader_，避免读撕裂
    httpHeader_ = other->GetHttpHeaderSnapshot();
    isStopped.store(other->isStopped.load());
    isInterrupt_.store(other->isInterrupt_.load());
    isFirstFrameArrived_ = other->isFirstFrameArrived_;
    isReportedErrorCode_ = other->isReportedErrorCode_;
    bufferDurationForPlaying_ = other->bufferDurationForPlaying_;
    waterlineForPlaying_ = other->waterlineForPlaying_;
    isDemuxerInitSuccess_.store(other->isDemuxerInitSuccess_.load());
    isTimeoutErrorNotified_.store(other->isTimeoutErrorNotified_.load());
    timeoutInterval_ = other->timeoutInterval_;
    bufferingCbFunc_ = other->bufferingCbFunc_;
    segEventCb_ = other->segEventCb_;
    InitCacheWithDuration();
    FALSE_RETURN_MSG(playlistDownloader_ != nullptr, "Clone no playlistDownloader_");
    playlistDownloader_->SetPlayListCallback(std::weak_ptr<PlayListChangeCallback>(weak_from_this()));
    FALSE_RETURN_MSG(other->playlistDownloader_ != nullptr, "Clone no other playlistDownloader_");
    playlistDownloader_->Clone(other->playlistDownloader_);
}

void HlsSegmentManager::SetMasterReadyCallback(std::function<void(bool, bool)> cb)
{
    masterReadyCallback_ = cb;
}

bool HlsSegmentManager::SelectMedia(int32_t streamId, HlsSegmentType mediaType)
{
    AutoLock lock(switchMutex_);
    FALSE_RETURN_V(playlistDownloader_ != nullptr, false);
    FALSE_RETURN_V(playList_ != nullptr, false);
    MEDIA_LOG_W("HLS SelectMedia: %{public}d, type: %{public}d", streamId, type_);
    auto isMediaSame = playlistDownloader_->IsMediaSame(streamId, mediaType);
    if (type_ == HlsSegmentType::SEG_VIDEO || isMediaSame) {
        // video do not auto select bitrate
        MEDIA_LOG_W("HLS SelectMedia skip, type: %{public}d, isMediaSame: %{public}d", type_, isMediaSame);
        return true;
    }

    playlistDownloader_->Cancel();

    // clear request queue
    playList_->SetActive(false, true);
    playList_->SetActive(true);
    {
        std::lock_guard<std::mutex> fragmentLock(fragmentMapMutex_);
        fragmentDownloadStart.clear();
        fragmentPushed.clear();
    }
    {
        // Bug14: clear 与读线程互斥
        std::lock_guard<std::mutex> backPlayListLock(backPlayListMutex_);
        backPlayList_.clear();
    }
    {
        std::lock_guard<std::mutex> seekCandidatesLock(seekCandidatesMutex_);
        seekCandidates_.clear();
    }

    // switch to des bitrate
    playlistDownloader_->SelectMedia(streamId, mediaType);
    isSelectingBitrate_.store(true);
    playlistDownloader_->Start();
    playlistDownloader_->UpdateMedia(mediaType);
    return true;
}

bool HlsSegmentManager::StartMediaDownload(int32_t streamId, HlsSegmentType mediaType)
{
    FALSE_RETURN_V_MSG(playlistDownloader_ != nullptr, false, "StartMediaDownload no playlistDownloader_");
    playlistDownloader_->SelectMedia(streamId, mediaType);
    playlistDownloader_->UpdateMedia(mediaType);
    return true;
}

std::shared_ptr<StreamInfo> HlsSegmentManager::GetStreamInfoById(int32_t streamId)
{
    if (playlistDownloader_) {
        auto streamInfo = playlistDownloader_->GetStreamInfoById(streamId);
        return streamInfo;
    }
    return nullptr;
}

int32_t HlsSegmentManager::GetDefaultMediaStreamId(HlsSegmentType mediaType)
{
    if (playlistDownloader_) {
        auto streamId = playlistDownloader_->GetDefaultMediaStreamId(mediaType);
        return streamId;
    }
    return 0;
}

HlsSegmentType HlsSegmentManager::GetSegType(uint32_t streamId)
{
    if (playlistDownloader_) {
        auto type = playlistDownloader_->GetSegType(streamId);
        return type;
    }
    return HlsSegmentType::SEG_VIDEO;
}

void HlsSegmentManager::SetSegmentBufferingCallback(HlsSegmentBufferingCbFunc bufferingCbFunc)
{
    bufferingCbFunc_ = bufferingCbFunc;
}

void HlsSegmentManager::SetSegmentAllCallback(HlsSegmentEventCbFunc segEventCallback)
{
    segEventCb_ = segEventCallback;
}

void HlsSegmentManager::SetDownloadRequest(std::shared_ptr<DownloadRequest> downloadRequest)
{
    std::unique_lock<std::shared_mutex> lock(downloadRequestMutex_);
    downloadRequest_ = std::move(downloadRequest);
}

std::shared_ptr<DownloadRequest> HlsSegmentManager::GetDownloadRequest()
{
    std::shared_lock<std::shared_mutex> lock(downloadRequestMutex_);
    return downloadRequest_;
}

std::vector<PlayInfo> HlsSegmentManager::SeekListHelper(bool isLive)
{
    std::vector<PlayInfo> seekList;
    if (isLive) {
        std::lock_guard<std::mutex> lock(seekCandidatesMutex_);
        seekList.reserve(seekCandidates_.size());
        for (const auto &fragment : seekCandidates_) {
            bool inCurrentPlaylist = playlistDownloader_ != nullptr ?
                playlistDownloader_->IsFragmentInCurrentPlayList(fragment.url_, fragment.rangeUrl_,
                    fragment.offset_, fragment.length_) : false;
            if (inCurrentPlaylist) {
                seekList.push_back(fragment);
            }
        }
    } else {
        // Bug14: 锁内快照后拷贝，避免迭代期间 PlaylistBackup push_back 触发 deque 扩容
        auto backPlayListSnapshot = GetBackPlayListSnapshot();
        return std::vector<PlayInfo>(backPlayListSnapshot.begin(), backPlayListSnapshot.end());
    }
    return seekList;
}

}
}
}
}