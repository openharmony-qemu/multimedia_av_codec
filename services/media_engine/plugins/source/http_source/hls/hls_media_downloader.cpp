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
#define HST_LOG_TAG "HlsMediaDownloader"

#include <algorithm>
#include <arpa/inet.h>
#include <netdb.h>
#include <regex>
#include <utility>
#include "hls_media_downloader.h"
#include "media_downloader.h"
#include "common/media_core.h"
#include "utils/string_utils.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {

namespace {
    constexpr uint32_t AUDIO_BUFFERING_FLAG = 1;
    constexpr uint32_t VIDEO_BUFFERING_FLAG = 2;
    constexpr uint32_t SUBTITLES_BUFFERING_FLAG = 4;
}

//   hls manifest, m3u8 --- content get from m3u8 url, we get play list from the content
//   fragment --- one item in play list, download media data according to the fragment address.
HlsMediaDownloader::HlsMediaDownloader(int expectBufferDuration, bool userDefinedDuration,
    const std::map<std::string, std::string>& httpHeader,
    std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader)
{
    videoSegManager_ = std::make_shared<HlsSegmentManager>(
        expectBufferDuration, userDefinedDuration, httpHeader, HlsSegmentType::SEG_VIDEO, sourceLoader);
    downloadMetricsInfo_ = std::make_shared<DownloadMetricsInfo>();
    if (videoSegManager_ != nullptr && downloadMetricsInfo_ != nullptr) {
        videoSegManager_->SetDownloadCallback(downloadMetricsInfo_);
    }
    videoSegManager_->Init();
}

HlsMediaDownloader::HlsMediaDownloader(std::string mimeType,
    const std::map<std::string, std::string>& httpHeader)
{
    videoSegManager_ = std::make_shared<HlsSegmentManager>(mimeType, HlsSegmentType::SEG_VIDEO, httpHeader);
    downloadMetricsInfo_ = std::make_shared<DownloadMetricsInfo>();
    if (videoSegManager_ != nullptr && downloadMetricsInfo_ != nullptr) {
        videoSegManager_->SetDownloadCallback(downloadMetricsInfo_);
    }
    videoSegManager_->Init();
}

void HlsMediaDownloader::Init()
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "Init no video segment manager found!");
    auto weakDownloader = weak_from_this();
    auto callback = [weakDownloader] (bool needAudioManager, bool needSubtitlesManager) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "masterReadyCb, Hls Media Downloader already destoryed.");
        shareDownloader->OnMasterReady(needAudioManager, needSubtitlesManager);
    };
    videoSegManager_->SetMasterReadyCallback(callback);
    auto streamInfoReadyCb = [weakDownloader] () {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "streamInfoReadyCb, Hls Media Downloader already destoryed.");
        shareDownloader->UpdateStreamStatistics();
    };
    videoSegManager_->SetStreamInfoReadyCallback(streamInfoReadyCb);
    auto bufferingCallback = [weakDownloader] (HlsSegmentType mediaType, BufferingInfoType type) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "bufferingEventCb, Hls Media Downloader already destoryed.");
        shareDownloader->PostBufferingEvent(mediaType, type);
    };
    videoSegManager_->SetSegmentBufferingCallback(bufferingCallback);
    auto segEventCallback = [weakDownloader] (HlsSegEvent event) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "allEventCb, Hls Media Downloader already destoryed.");
        shareDownloader->PostAllEvent(event);
    };
    videoSegManager_->SetSegmentAllCallback(segEventCallback);
}

void HlsMediaDownloader::OnMasterReady(bool needAudioManager, bool needSubtitlesManager)
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "OnMasterReady no video segment manager found!");
    MEDIA_LOG_I("HlsMediaDownloader OnMasterReady Audio: %{public}d, Subtitles: %{public}d", needAudioManager,
        needSubtitlesManager);
    std::shared_ptr<HlsSegmentManager> audioManager;
    std::shared_ptr<HlsSegmentManager> subtitleManager;
    {
        std::unique_lock<std::shared_mutex> lock(segManagerMutex_);
        if (needAudioManager && !audioSegManager_) {
            MEDIA_LOG_I("HlsMediaDownloader Audio OnMasterReady: %{public}" PRIu64, avcodecUniqueId_);
            audioManager = std::make_shared<HlsSegmentManager>(videoSegManager_, HlsSegmentType::SEG_AUDIO);
            audioSegManager_ = audioManager;
        }
        if (needSubtitlesManager && !subtitlesSegManager_) {
            MEDIA_LOG_I("HlsMediaDownloader Subtitles OnMasterReady: %{public}" PRIu64, avcodecUniqueId_);
            subtitleManager = std::make_shared<HlsSegmentManager>(videoSegManager_, HlsSegmentType::SEG_SUBTITLE);
            subtitlesSegManager_ = subtitleManager;
        }
    }
    if (audioManager != nullptr) {
        audioManager->Init();
        audioManager->Clone(videoSegManager_);
        auto audioDefaultStreamId = videoSegManager_->GetDefaultMediaStreamId(HlsSegmentType::SEG_AUDIO);
        audioManager->StartMediaDownload(audioDefaultStreamId, HlsSegmentType::SEG_AUDIO);
    }
    if (subtitleManager != nullptr) {
        subtitleManager->Init();
        subtitleManager->Clone(videoSegManager_);
        auto subtitlesDefaultStreamId = videoSegManager_->GetDefaultMediaStreamId(HlsSegmentType::SEG_SUBTITLE);
        subtitleManager->StartMediaDownload(subtitlesDefaultStreamId, HlsSegmentType::SEG_SUBTITLE);
    }
}

HlsMediaDownloader::~HlsMediaDownloader()
{
    MEDIA_LOG_I("%{public}" PRIu64 " ~HlsMediaDownloader dtor in", avcodecUniqueId_);
    videoSegManager_ = nullptr;
    audioSegManager_ = nullptr;
    subtitlesSegManager_ = nullptr;
    MEDIA_LOG_I("%{public}" PRIu64 " ~HlsMediaDownloader dtor out", avcodecUniqueId_);
}

std::string HlsMediaDownloader::GetContentType()
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, "", "GetContentType no video segment manager found!");
    return videoSegManager_->GetContentType();
}

bool HlsMediaDownloader::Open(const std::string& url, const std::map<std::string, std::string>& httpHeader)
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, false, "hls media downloader open failed, no video seg manager!");
    videoSegManager_->Open(url, httpHeader);
    return true;
}

void HlsMediaDownloader::UpdateStreamStatistics()
{
    if (reportInfo_ == nullptr || videoSegManager_ == nullptr) {
        return;
    }
    // 锁内快照 shared_ptr，锁外调用：这些方法可能同步控制下游任务（如 updateTask_ 的
    // Pause/Start 需等 jobMutex_），而 job(UpdateManifest) 可能正在 OnMasterReady 中等
    // segManagerMutex_ unique 锁，持锁调用会形成 ABBA 死锁
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    std::vector<StreamInfo> videoStreams;
    videoSegManager->GetStreamInfo(videoStreams);
    reportInfo_->videoStreamCnt_ = videoStreams.size();
    if (audioSegManager != nullptr) {
        std::vector<StreamInfo> audioStreams;
        audioSegManager->GetStreamInfo(audioStreams);
        reportInfo_->audioStreamCnt_ = audioStreams.size();
    }
    if (subtitlesSegManager != nullptr) {
        std::vector<StreamInfo> subtitleStreams;
        subtitlesSegManager->GetStreamInfo(subtitleStreams);
        reportInfo_->subtitleCnt_ = subtitleStreams.size();
    }
}

void HlsMediaDownloader::Close(bool isAsync)
{
    MEDIA_LOG_I("%{public}" PRIu64 " HLS Close enter", avcodecUniqueId_);
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "hls media downloader open failed, no video seg manager!");
    // 锁内快照 shared_ptr，锁外调用：Close 内含同步 Stop 长操作，持 shared 锁执行会长时间
    // 阻塞 OnMasterReady 获取 unique 锁（其运行在 updateTask_ job 线程），甚至与
    // TaskInner::Stop 等待 jobMutex_ 的路径形成 ABBA 死锁
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    videoSegManager->Close(isAsync);

    if (audioSegManager != nullptr) {
        audioSegManager->Close(isAsync);
    }
    if (subtitlesSegManager != nullptr) {
        subtitlesSegManager->Close(isAsync);
    }
}

void HlsMediaDownloader::Pause()
{
    MEDIA_LOG_I("HLS Pause enter");
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "hls media downloader pause failed, no video seg manager!");
    // 锁内快照 shared_ptr，锁外调用：Pause 经 PlayListDownloader::Pause -> updateTask_->Pause()
    // 需等待 jobMutex_，而 job(UpdateManifest) 可能正在 OnMasterReady 中等待 segManagerMutex_
    // unique 锁，持 shared 锁调用会形成 ABBA 死锁
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    videoSegManager->Pause();

    if (audioSegManager != nullptr) {
        audioSegManager->Pause();
    }
    if (subtitlesSegManager != nullptr) {
        subtitlesSegManager->Pause();
    }
}

void HlsMediaDownloader::Resume()
{
    MEDIA_LOG_I("HLS Resume enter");
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "hls media downloader resume failed, no video seg manager!");
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause：避免持锁调用任务控制接口形成 ABBA 死锁
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    videoSegManager->Resume();

    if (audioSegManager != nullptr) {
        audioSegManager->Resume();
    }
    if (subtitlesSegManager != nullptr) {
        subtitlesSegManager->Resume();
    }
}

Status HlsMediaDownloader::Read(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    auto segManager = GetSegmentManager(readDataInfo.streamId_);
    FALSE_RETURN_V_MSG(segManager != nullptr, Status::ERROR_AGAIN, "Read no segment manager found!");
    return segManager->Read(buff, readDataInfo);
}

bool HlsMediaDownloader::SeekToTime(int64_t seekTime, SeekMode mode)
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, false, "SeekToTime no video segment manager found!");
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause：Seek 可能触发清单更新/任务控制，避免 ABBA
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    auto ret = videoSegManager->SeekToTime(seekTime, mode);
    FALSE_RETURN_V_MSG(ret != false, ret, "video segment manager seek failed!");
    if (audioSegManager != nullptr) {
        ret = audioSegManager->SeekToTime(seekTime, mode);
    }
    FALSE_RETURN_V_MSG(ret != false, ret, "audio segment manager seek failed!");
    if (subtitlesSegManager != nullptr) {
        ret = subtitlesSegManager->SeekToTime(seekTime, mode);
    }
    MEDIA_LOG_I("HLS SeekToTime finished, mode: " PUBLIC_LOG_D32, static_cast<int32_t>(mode));
    return ret;
}

bool HlsMediaDownloader::MediaSeekTimeByStreamId(int64_t seekTime, SeekMode mode, int32_t streamId)
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, false, "MediaSeekTimeByStreamId no video segment manager found!");
    // 锁内快照 shared_ptr，锁外调用，理由同 SeekToTime
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    auto segType = videoSegManager->GetSegType(streamId);
    if (segType == HlsSegmentType::SEG_AUDIO && audioSegManager) {
        return audioSegManager->SeekToTime(seekTime, mode);
    }
    if (segType == HlsSegmentType::SEG_SUBTITLE && subtitlesSegManager) {
        return subtitlesSegManager->SeekToTime(seekTime, mode);
    }
    MEDIA_LOG_E("no media segment manager found");
    return false;
}

size_t HlsMediaDownloader::GetContentLength() const
{
    return 0;
}

int64_t HlsMediaDownloader::GetDuration() const
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, 0, "GetDuration no video segment manager found!");
    return videoSegManager_->GetDuration();
}

std::pair<int64_t, bool> HlsMediaDownloader::GetStartInfo() const
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, std::make_pair(0, false),
        "GetStartInfo no video segment manager found!");
    return videoSegManager_->GetStartInfo();
}

Seekable HlsMediaDownloader::GetSeekable() const
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, Seekable::INVALID, "GetSeekable no video segment manager found!");
    return videoSegManager_->GetSeekable();
}

std::vector<SeekRange> HlsMediaDownloader::GetSeekableRanges() const
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, {}, "GetSeekableRanges no video segment manager found!");
    return videoSegManager_->GetSeekableRanges();
}

void HlsMediaDownloader::SetCallback(const std::shared_ptr<Callback>& cb)
{
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        callback_ = cb;
    }
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "SetCallback no video segment manager found!");
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause：避免持锁回调形成 ABBA 死锁
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> segLock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    videoSegManager->SetCallback(cb);
    FALSE_RETURN_MSG(audioSegManager != nullptr, "SetCallback no audio segment manager found!");
    audioSegManager->SetCallback(cb);
    FALSE_RETURN_MSG(subtitlesSegManager != nullptr, "SetCallback no subtitles segment manager found!");
    subtitlesSegManager->SetCallback(cb);
}

bool HlsMediaDownloader::GetStartedStatus()
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, false, "GetStartedStatus no video segment manager found!");
    auto isVideoStarted = videoSegManager_->GetStartedStatus();
    if (audioSegManager_ != nullptr) {
        isVideoStarted = isVideoStarted && audioSegManager_->GetStartedStatus();
    }
    if (subtitlesSegManager_ != nullptr) {
        isVideoStarted = isVideoStarted && subtitlesSegManager_->GetStartedStatus();
    }
    return isVideoStarted;
}

void HlsMediaDownloader::SetStatusCallback(StatusCallbackFunc cb)
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "SetStatusCallback no video segment manager found!");
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    videoSegManager->SetStatusCallback(cb);
    if (audioSegManager != nullptr) {
        audioSegManager->SetStatusCallback(cb);
    }
    if (subtitlesSegManager != nullptr) {
        subtitlesSegManager->SetStatusCallback(cb);
    }
}

std::vector<uint32_t> HlsMediaDownloader::GetBitRates()
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, std::vector<uint32_t>(),
        "GetBitRates no video segment manager found!");
    return videoSegManager_->GetBitRates();
}

bool HlsMediaDownloader::SelectBitRate(uint32_t bitRate)
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, false, "SelectBitRate no video segment manager found!");
    return videoSegManager_->SelectBitRate(bitRate);
}

void HlsMediaDownloader::SetReadBlockingFlag(bool isReadBlockingAllowed)
{
    MEDIA_LOG_D("SetReadBlockingFlag entered");
}

void HlsMediaDownloader::SetIsTriggerAutoMode(bool isAuto)
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "SetIsTriggerAutoMode no video segment manager found!");
    videoSegManager_->SetIsTriggerAutoMode(isAuto);
}

void HlsMediaDownloader::SetDemuxerState(int32_t streamId)
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "SetDemuxerState no video segment manager found!");
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    videoSegManager->SetDemuxerState(streamId);
    if (audioSegManager != nullptr) {
        audioSegManager->SetDemuxerState(streamId);
    }
    if (subtitlesSegManager != nullptr) {
        subtitlesSegManager->SetDemuxerState(streamId);
    }
}

void HlsMediaDownloader::SetDownloadErrorState()
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "SetDownloadErrorState no video segment manager found!");
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    videoSegManager->SetDownloadErrorState();
    if (audioSegManager != nullptr) {
        audioSegManager->SetDownloadErrorState();
    }
    if (subtitlesSegManager != nullptr) {
        subtitlesSegManager->SetDownloadErrorState();
    }
}

void HlsMediaDownloader::AutoSelectBitrate(uint32_t bitRate)
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "AutoSelectBitrate no video segment manager found!");
    videoSegManager_->AutoSelectBitrate(bitRate);
}

void HlsMediaDownloader::SetInterruptState(bool isInterruptNeeded)
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "SetInterruptState no video segment manager found!");
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    videoSegManager->SetInterruptState(isInterruptNeeded);
    if (audioSegManager != nullptr) {
        audioSegManager->SetInterruptState(isInterruptNeeded);
    }
    if (subtitlesSegManager != nullptr) {
        subtitlesSegManager->SetInterruptState(isInterruptNeeded);
    }
}

void HlsMediaDownloader::SetSourceStatisticsDfx(
    std::shared_ptr<OHOS::MediaAVCodec::SourceStatisticsReportInfo> rpInfoPtr)
{
    reportInfo_ = rpInfoPtr;
}

void HlsMediaDownloader::GetDownloadInfo(DownloadInfo& downloadInfo)
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "GetDownloadInfo no video segment manager found!");
    videoSegManager_->GetDownloadInfo(downloadInfo);
    if (downloadMetricsInfo_ != nullptr) {
        downloadInfo.totalDownLoadBytes = downloadMetricsInfo_->GetTotalTotalDownLoadBytes();
        downloadInfo.totalLoadingTime = downloadMetricsInfo_->GetTotalTotalDownloadTime();
        downloadInfo.loadingCount = downloadMetricsInfo_->GetTotalDownloadCount();
        downloadInfo.firstDownloadTime = downloadMetricsInfo_->GetTotalFirstDownloadTime();
        downloadInfo.firstFrameDecapsulationTime = downloadMetricsInfo_->GetTotalFirstDownloadTimestamp();
    }
}

void HlsMediaDownloader::GetPlaybackInfo(PlaybackInfo& playbackInfo)
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "GetPlaybackInfo no video segment manager found!");
    return videoSegManager_->GetPlaybackInfo(playbackInfo);
}

std::pair<int32_t, int32_t> HlsMediaDownloader::GetDownloadInfo()
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, std::make_pair(0, 0),
        "GetDownloadInfo pair no video segment manager found!");
    return videoSegManager_->GetDownloadInfo();
}

Status HlsMediaDownloader::SetCurrentBitRate(int32_t bitRate, int32_t streamID)
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, Status::ERROR_UNKNOWN,
        "SetCurrentBitRate no video segment manager found!");
    auto ret = videoSegManager_->SetCurrentBitRate(bitRate, streamID);
    return ret;
}

void HlsMediaDownloader::SetAppUid(int32_t appUid)
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "SetAppUid no video segment manager found!");
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    videoSegManager->SetAppUid(appUid);
    if (audioSegManager != nullptr) {
        audioSegManager->SetAppUid(appUid);
    }
    if (subtitlesSegManager != nullptr) {
        subtitlesSegManager->SetAppUid(appUid);
    }
}

uint64_t HlsMediaDownloader::GetBufferSize() const
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, 0, "GetBufferSize no video segment manager found!");
    return videoSegManager_->GetBufferSize();
}

bool HlsMediaDownloader::GetPlayable()
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, false, "GetPlayable no video segment manager found!");
    return videoSegManager_->GetPlayable();
}

bool HlsMediaDownloader::GetBufferingTimeOut()
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, true, "GetBufferingTimeOut no video segment manager found!");
    return videoSegManager_->GetBufferingTimeOut();
}

bool HlsMediaDownloader::GetReadTimeOut(bool isDelay)
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, true, "GetReadTimeOut no video segment manager found!");
    return videoSegManager_->GetReadTimeOut(isDelay);
}

size_t HlsMediaDownloader::GetSegmentOffset(StreamType streamType)
{
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    if (streamType == StreamType::AUDIO && audioSegManager != nullptr) {
        return audioSegManager->GetSegmentOffset();
    }
    if (streamType == StreamType::SUBTITLE && subtitlesSegManager != nullptr) {
        return subtitlesSegManager->GetSegmentOffset();
    }
    FALSE_RETURN_V_MSG(videoSegManager != nullptr, 0, "GetSegmentOffset no video segment manager found!");
    return videoSegManager->GetSegmentOffset();
}

bool HlsMediaDownloader::GetHLSDiscontinuity()
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, false, "GetHLSDiscontinuity no video segment manager found!");
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    auto ret = videoSegManager->GetHLSDiscontinuity();
    FALSE_RETURN_V_MSG(ret != true, ret, "video segment manager GetHLSDiscontinuity true!");
    if (audioSegManager != nullptr) {
        ret = audioSegManager->GetHLSDiscontinuity();
    }
    FALSE_RETURN_V_MSG(ret != true, ret, "audio segment manager GetHLSDiscontinuity true!");
    if (subtitlesSegManager != nullptr) {
        ret = subtitlesSegManager->GetHLSDiscontinuity();
    }
    return ret;
}

Status HlsMediaDownloader::StopBufferring(bool isAppBackground)
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, Status::ERROR_UNKNOWN,
        "StopBufferring no video segment manager found!");
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause：StopBufferring 可能暂停任务，避免 ABBA
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    auto ret = videoSegManager->StopBufferring(isAppBackground);
    FALSE_RETURN_V_MSG(ret == Status::OK, ret, "video segment manager StopBufferring failed!");
    if (audioSegManager != nullptr) {
        ret = audioSegManager->StopBufferring(isAppBackground);
    }
    FALSE_RETURN_V_MSG(ret == Status::OK, ret, "audio segment manager StopBufferring failed!");
    if (subtitlesSegManager != nullptr) {
        ret = subtitlesSegManager->StopBufferring(isAppBackground);
    }
    return ret;
}

void HlsMediaDownloader::WaitForBufferingEnd()
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "WaitForBufferingEnd no video segment manager found!");
    return videoSegManager_->WaitForBufferingEnd();
}

void HlsMediaDownloader::SetIsReportedErrorCode()
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "SetIsReportedErrorCode no video segment manager found!");
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    videoSegManager->SetIsReportedErrorCode();
    if (audioSegManager != nullptr) {
        audioSegManager->SetIsReportedErrorCode();
    }
    if (subtitlesSegManager != nullptr) {
        subtitlesSegManager->SetIsReportedErrorCode();
    }
}

bool HlsMediaDownloader::SetInitialBufferSize(int32_t offset, int32_t size)
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, false, "SetInitialBufferSize no video segment manager found!");
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    auto ret = videoSegManager->SetInitialBufferSize(offset, size);
    FALSE_RETURN_V_MSG(ret != false, ret, "video segment manager SetInitialBufferSize failed!");
    if (audioSegManager != nullptr) {
        ret = audioSegManager->SetInitialBufferSize(offset, size);
    }
    FALSE_RETURN_V_MSG(ret != false, ret, "audio segment manager SetInitialBufferSize failed!");
    if (subtitlesSegManager != nullptr) {
        ret = subtitlesSegManager->SetInitialBufferSize(offset, size);
    }
    return ret;
}

void HlsMediaDownloader::SetPlayStrategy(const std::shared_ptr<PlayStrategy>& playStrategy)
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "SetPlayStrategy no video segment manager found!");
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    videoSegManager->SetPlayStrategy(playStrategy);
    if (audioSegManager != nullptr) {
        audioSegManager->SetPlayStrategy(playStrategy);
    }
    if (subtitlesSegManager != nullptr) {
        subtitlesSegManager->SetPlayStrategy(playStrategy);
    }
}

void HlsMediaDownloader::NotifyInitSuccess()
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "NotifyInitSuccess no video segment manager found!");
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    videoSegManager->NotifyInitSuccess();
    if (audioSegManager != nullptr) {
        audioSegManager->NotifyInitSuccess();
    }
    if (subtitlesSegManager != nullptr) {
        subtitlesSegManager->NotifyInitSuccess();
    }
}

uint64_t HlsMediaDownloader::GetCachedDuration()
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, 0, "GetCachedDuration no video segment manager found!");
    return videoSegManager_->GetCachedDuration();
}

Status HlsMediaDownloader::GetStreamInfo(std::vector<StreamInfo>& streams, bool isUpdate)
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, Status::ERROR_UNKNOWN,
        "GetStreamInfo no video segment manager found!");
    return videoSegManager_->GetStreamInfo(streams, isUpdate);
}

bool HlsMediaDownloader::IsHlsFmp4()
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, false, "IsHlsFmp4 no video segment manager found!");
    return videoSegManager_->IsHlsFmp4();
}

uint64_t HlsMediaDownloader::GetMemorySize()
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, 0, "GetMemorySize no video segment manager found!");
    return videoSegManager_->GetMemorySize();
}

bool HlsMediaDownloader::IsHlsEnd(int32_t streamId)
{
    auto segManager = GetSegmentManager(streamId);
    FALSE_RETURN_V_MSG(segManager != nullptr, false, "IsHlsEnd no segment manager found!");
    return segManager->IsHlsEnd();
}

std::string HlsMediaDownloader::GetMaskUrlByReadIndex(int32_t streamId)
{
    auto segManager = GetSegmentManager(streamId);
    FALSE_RETURN_V_MSG(segManager != nullptr, "", "GetMaskUrlByReadIndex no segment manager found!");
    std::string url = segManager->GetCurUrl();
    return StringUtil::MaskUrl(url);
}

std::shared_ptr<HlsSegmentManager> HlsMediaDownloader::GetSegmentManager(uint32_t streamId)
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, nullptr, "GetSegmentManager no video segment manager found!");
    // 锁内快照 shared_ptr，锁外调用，理由同 Pause
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    auto segType = videoSegManager->GetSegType(streamId);
    switch (segType) {
        case HlsSegmentType::SEG_AUDIO:
            return audioSegManager;
        case HlsSegmentType::SEG_SUBTITLE:
            return subtitlesSegManager;
        case HlsSegmentType::SEG_VIDEO:
        default:
            return videoSegManager;
    }
}

Status HlsMediaDownloader::SelectVideoStream(int32_t streamId,
    const std::shared_ptr<HlsSegmentManager>& videoSegManager,
    const std::shared_ptr<HlsSegmentManager>& audioSegManager,
    const std::shared_ptr<HlsSegmentManager>& subtitlesSegManager,
    const std::shared_ptr<Callback>& callback)
{
    std::shared_ptr<StreamInfo> streamInfo = videoSegManager->GetStreamInfoById(streamId);
    if (streamInfo == nullptr) {
        MEDIA_LOG_W("HLS SelectStream can not find streamId");
        return Status::ERROR_INVALID_PARAMETER;
    }
    SelectBitRate(streamInfo->bitRate);
    if (callback) {
        callback->SetSelectBitRateFlag(true, streamInfo->bitRate);
    }
    if (audioSegManager != nullptr) {
        auto defaultAudioStreamId = videoSegManager->GetDefaultMediaStreamId(HlsSegmentType::SEG_AUDIO);
        audioSegManager->SelectMedia(defaultAudioStreamId, HlsSegmentType::SEG_AUDIO);
    }
    if (subtitlesSegManager != nullptr) {
        auto defaultSubtitlesStreamId = videoSegManager->GetDefaultMediaStreamId(HlsSegmentType::SEG_SUBTITLE);
        subtitlesSegManager->SelectMedia(defaultSubtitlesStreamId, HlsSegmentType::SEG_SUBTITLE);
    }
    return Status::OK;
}

Status HlsMediaDownloader::SelectStream(int32_t streamId)
{
    FALSE_RETURN_V_MSG(videoSegManager_ != nullptr, Status::ERROR_UNKNOWN,
        "SelectStream no video segment manager found!");
    MEDIA_LOG_I("HLS SelectStream streamId:" PUBLIC_LOG_D32, streamId);
    std::shared_ptr<Callback> callback;
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        callback = callback_.lock();
    }
    // 锁内快照 shared_ptr，锁外调用：SelectBitRate -> HlsSegmentManager::SelectBitRate ->
    // playlistDownloader_->UpdateManifest() 非live场景会同步回调 OnMasterReady，而
    // OnMasterReady 需要获取 segManagerMutex_ unique 锁；若此处持 shared 锁调用，
    // 同一线程内 unique_lock 会永久等待自身持有的 shared 锁（自死锁）
    std::shared_ptr<HlsSegmentManager> videoSegManager;
    std::shared_ptr<HlsSegmentManager> audioSegManager;
    std::shared_ptr<HlsSegmentManager> subtitlesSegManager;
    {
        std::shared_lock<std::shared_mutex> lock(segManagerMutex_);
        videoSegManager = videoSegManager_;
        audioSegManager = audioSegManager_;
        subtitlesSegManager = subtitlesSegManager_;
    }
    auto segType = videoSegManager->GetSegType(streamId);
    if (segType == HlsSegmentType::SEG_VIDEO) {
        return SelectVideoStream(streamId, videoSegManager, audioSegManager, subtitlesSegManager, callback);
    } else if (segType == HlsSegmentType::SEG_AUDIO) {
        FALSE_RETURN_V_MSG(audioSegManager != nullptr, Status::ERROR_UNKNOWN,
            "SelectStream no audio segment manager found!");
        audioSegManager->SelectMedia(streamId, HlsSegmentType::SEG_AUDIO);
        return Status::OK;
    } else if (segType == HlsSegmentType::SEG_SUBTITLE) {
        FALSE_RETURN_V_MSG(subtitlesSegManager != nullptr, Status::ERROR_UNKNOWN,
            "SelectStream no subtitles segment manager found!");
        subtitlesSegManager->SelectMedia(streamId, HlsSegmentType::SEG_SUBTITLE);
        return Status::OK;
    } else {
        return Status::ERROR_INVALID_PARAMETER;
    }
}

void HlsMediaDownloader::SetDefaultStreamId(int32_t &videoStreamId, int32_t &audioStreamId, int32_t &subTitleStreamId)
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "SetDefaultStreamId no video segment manager found!");
    videoSegManager_->SetDefaultStreamId(videoStreamId, audioStreamId, subTitleStreamId);
}

void HlsMediaDownloader::InjectDownloader(std::shared_ptr<Downloader> downloader)
{
    FALSE_RETURN_MSG(videoSegManager_ != nullptr, "InjectDownloader: no videoSegManager");
    videoSegManager_->InjectDownloader(downloader);
}

void HlsMediaDownloader::PostAllEvent(HlsSegEvent event)
{
    std::shared_ptr<Callback> callback;
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        callback = callback_.lock();
    }
    FALSE_RETURN_MSG(callback, "PostAllEvent no callback, %{public}d", event.type);
    MEDIA_LOG_I("PostAllEvent: %{public}d, msg: %{public}s", event.type, event.str.c_str());
    switch (event.type) {
        case PluginEventType::CLIENT_ERROR:
            callback->OnEvent({event.type, event.networkError, event.str});
            break;
        case PluginEventType::INITIAL_BUFFER_SUCCESS:
            callback->OnEvent({event.type, event.bufferType, event.str});
            break;
        case PluginEventType::SOURCE_DRM_INFO_UPDATE:
            callback->OnEvent({event.type, event.drmInfos, event.str});
            break;
        case PluginEventType::SOURCE_TIMED_METADATA:
            callback->OnEvent({event.type, event.timedMetaData, event.str});
            break;
        case PluginEventType::VIDEO_SIZE_CHANGE:
            callback->OnEvent({event.type, event.videoSize, event.str});
            break;
        case PluginEventType::SOURCE_BITRATE_START:
            callback->OnEvent({event.type, event.bitRate, event.str});
            break;
        case PluginEventType::CACHED_DURATION:
            callback->OnEvent({event.type, event.cachedDuration, event.str});
            break;
        case PluginEventType::EVENT_BUFFER_PROGRESS:
            if (event.segType == HlsSegmentType::SEG_VIDEO) {
                callback->OnEvent({event.type, event.percent, event.str});
            }
            break;
        case PluginEventType::HLS_SEEK_READY:
            callback->OnEvent({event.type, event.seekReadyInfo, event.str});
            break;
        default:
            break;
    }
}

void HlsMediaDownloader::PostBufferingEvent(HlsSegmentType mediaType, BufferingInfoType type)
{
    std::shared_ptr<Callback> callback;
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        callback = callback_.lock();
    }
    FALSE_RETURN_MSG(callback, "PostBufferingEvent no callback");
    uint32_t flag;
    switch (mediaType) {
        case HlsSegmentType::SEG_VIDEO:
            flag = VIDEO_BUFFERING_FLAG;
            break;
        case HlsSegmentType::SEG_AUDIO:
            flag = AUDIO_BUFFERING_FLAG;
            break;
        case HlsSegmentType::SEG_SUBTITLE:
            flag = SUBTITLES_BUFFERING_FLAG;
            break;
        default:
            MEDIA_LOG_D("PostBufferingEvent unknown media type");
            return;
    }
    bool needStartEvent = false;
    bool needEndEvent = false;
    {
        std::lock_guard<std::mutex> bufferingLock(bufferingMutex_);
        MEDIA_LOG_I("PostBufferingEvent flag: %{public}u, start: %{public}d, end: %{public}d, type: %{public}d",
            bufferingFlag_, type == BufferingInfoType::BUFFERING_START, type == BufferingInfoType::BUFFERING_END, type);
        if (type == BufferingInfoType::BUFFERING_START) {
            needStartEvent = (bufferingFlag_ == 0);
            bufferingFlag_ |= flag;
        } else if (type == BufferingInfoType::BUFFERING_END) {
            uint32_t lastBufferingFlag = bufferingFlag_;
            if ((bufferingFlag_ & flag) > 0) {
                bufferingFlag_ ^= flag;
            }
            needEndEvent = (lastBufferingFlag > 0 && bufferingFlag_ == 0);
        } else {
            MEDIA_LOG_D("PostBufferingEvent unknown type");
        }
    }
    // 回调在锁外执行，callback 为锁前快照，避免持锁回调形成 ABBA 死锁
    if (needStartEvent) {
        MEDIA_LOG_I("PostBufferingEvent buffering start");
        callback->OnEvent({PluginEventType::BUFFERING_START, {BufferingInfoType::BUFFERING_START}, "start"});
    }
    if (needEndEvent) {
        MEDIA_LOG_I("PostBufferingEvent buffering end");
        callback->OnEvent({PluginEventType::BUFFERING_END, {BufferingInfoType::BUFFERING_END}, "end"});
    }
}
}
}
}
}