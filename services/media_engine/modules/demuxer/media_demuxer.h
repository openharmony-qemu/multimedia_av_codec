/*
 * Copyright (c) 2023-2025 Huawei Device Co., Ltd.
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

#ifndef MEDIA_DEMUXER_H
#define MEDIA_DEMUXER_H

#include <atomic>
#include <deque>
#include <limits>
#include <string>
#include <shared_mutex>
#include <unordered_set>
#include <utility>
#include <vector>

#include "osal/task/condition_variable.h"
#include "avcodec_common.h"
#include "buffer/avbuffer.h"
#include "common/media_source.h"
#include "common/seek_callback.h"
#include "common/event.h"
#include "demuxer/type_finder.h"
#include "demuxer/sample_queue.h"
#include "demuxer/sample_queue_controller.h"
#include "filter/filter.h"
#include "meta/media_types.h"
#include "osal/task/autolock.h"
#include "osal/task/task.h"
#include "osal/utils/steady_clock.h"
#include "plugin/plugin_base.h"
#include "plugin/plugin_info.h"
#include "plugin/plugin_time.h"
#include "plugin/demuxer_plugin.h"
#include "interrupt_listener.h"
#include "performance_utils.h"
#include "media_sync_manager.h"
#include "avcodec_list.h"
#include "demuxer_types.h"

namespace OHOS {
namespace Media {
class BaseStreamDemuxer;
class DemuxerPluginManager;
class Source;
class InterstitialController;
class InterstitialScheduler;

using MediaSource = OHOS::Media::Plugins::MediaSource;
using MediaSyncManager = OHOS::Media::Pipeline::MediaSyncManager;
using FileType = OHOS::Media::Plugins::FileType;
using FuncPreReadSample = std::function<int64_t(int32_t trackId)>;
using CachePressureCallback = std::function<void(uint32_t trackId, uint32_t cachedBytes)>;

extern std::unordered_set<FileType> ptsManagedFileTypes;

class AVBufferQueueProducer;
enum class DemuxerTrackType : int32_t {
    VIDEO = 0,
    AUDIO,
    SUBTITLE,
};

enum MediaChangeReason : int32_t {
    MEDIA_CHANGE_NETWORK_QUALITY = 1,
    MEDIA_CHANGE_MANUAL = 2,
};

enum MediaChangeResult : int32_t {
    MEDIA_CHANGE_SUCCESS = 0,
    MEDIA_CHANGE_FAILED = 1,
};

enum ReadSampleMode : uint8_t {
    READ_SAMPLE_SYNC = 0,
    READ_SAMPLE_ASYNC = 1
};

struct MediaChangeInfo {
    bool isLocalFd;
    int32_t streamType;
    int32_t changeReason;
    int32_t changeResult;
    int32_t streamIdBefore;
    int32_t streamIdAfter;
    uint32_t bitrateBefore;
    uint32_t bitrateAfter;
    int32_t videoWidthBefore;
    int32_t videoHeightBefore;
    int32_t videoWidthAfter;
    int32_t videoHeightAfter;
    uint32_t videoFrameRateBefore;
    uint32_t videoFrameRateAfter;
    uint32_t audioChannelsBefore;
    uint32_t audioChannelsAfter;
    uint32_t audioSampleRateBefore;
    uint32_t audioSampleRateAfter;
    std::string audioLangBefore;
    std::string audioLangAfter;
    std::string subtitleLangBefore;
    std::string subtitleLangAfter;
    std::string audioMimeTypeBefore;
    std::string audioMimeTypeAfter;
    std::string videoMimeTypeBefore;
    std::string videoMimeTypeAfter;
    int32_t videoTypeBefore;
    int32_t videoTypeAfter;
    std::string codecsBefore;
    std::string codecsAfter;
    std::string originCodecsBefore;
    std::string originCodecsAfter;
};

class MediaDemuxer : public std::enable_shared_from_this<MediaDemuxer>,
                     public Plugins::Callback,
                     public InterruptListener,
                     public SampleQueueCallback {
public:
    explicit MediaDemuxer();
    ~MediaDemuxer() override;

    Status SetDataSource(const std::shared_ptr<MediaSource> &source);
    Status SetSubtitleSource(const std::shared_ptr<MediaSource> &source);
    void SetBundleName(const std::string& bundleName);
    Status SetOutputBufferQueue(int32_t trackId, const sptr<AVBufferQueueProducer>& producer);

    std::shared_ptr<Meta> GetGlobalMetaInfo();
    std::vector<std::shared_ptr<Meta>> GetStreamMetaInfo() const;
    std::shared_ptr<Meta> GetUserMeta();

    Status SeekTo(int64_t seekTime, Plugins::SeekMode mode, int64_t& realSeekTime);
    Status SeekToStart(int64_t seekTime, Plugins::SeekMode mode, int64_t& realSeekTime);
    Status SeekToKeyFrame(int64_t seekTime, Plugins::SeekMode mode,
        int64_t& realSeekTime, DemuxerCallerType callerType);
    Status Reset();
    Status Start();
    Status Stop();
    Status Pause();
    Status PauseDragging();
    Status PauseAudioAlign();
    Status Resume();
    Status ResumeDragging();
    Status ResumeAudioAlign();
    Status Flush();
    Status Preroll();
    Status PausePreroll();
    void HandleForSourceSwitch();
    Status ReselectTracks();
    void ClearSampleQueues();

    Status StartTask(int32_t trackId);
    Status StartTask(Plugins::MediaType mediaType);
    Status SelectTrack(uint32_t trackIndex); // Interface for AVDemuxer
    Status UnselectTrack(uint32_t trackIndex); // Interface for AVDemuxer
    Status ReadSample(uint32_t trackIndex, std::shared_ptr<AVBuffer> sample); // Interface for AVDemuxer
    Status GetBitRates(std::vector<uint32_t> &bitRates);
    uint32_t GetCurrentBitRate() const;
    Status SelectStreamId(int32_t streamId, bool isAudioStream = true);
    Status SelectBitRate(uint32_t bitRate, bool isAutoSelect = false, bool isForceSelect = false);
    Status GetDownloadInfo(DownloadInfo& downloadInfo);
    Status GetPlaybackInfo(PlaybackInfo& playbackInfo);
    Status GetMediaKeySystemInfo(std::multimap<std::string, std::vector<uint8_t>> &infos);
    void SetDrmCallback(const std::shared_ptr<OHOS::MediaAVCodec::AVDemuxerCallback> &callback);
    void HandleEvent(const Plugins::PluginEvent &event);
    void OnEvent(const Plugins::PluginEvent &event) override;
    void OnEventBuffer(const Plugins::PluginEvent &event, std::shared_ptr<Pipeline::EventReceiver> eventReceiver);
    void OnSeekReadyEvent(const Plugins::PluginEvent &event);
    void OnDashSeekReadyEvent(const Plugins::PluginEvent &event);
    void OnHlsSeekReadyEvent(const Plugins::PluginEvent &event);
    void OnDfxEvent(const Plugins::PluginDfxEvent &event) override;
    void SetReadSampleMode(ReadSampleMode readSampleMode);
    void SetReadSampleTimeout(uint32_t timeoutMs);

    Status SetPerfRecEnabled(bool isPerfRecEnabled);

    std::map<int32_t, sptr<AVBufferQueueProducer>> GetBufferQueueProducerMap();
    Status PauseTaskByTrackId(int32_t trackId);
    bool IsRenderNextVideoFrameSupported();

    void SetEventReceiver(const std::shared_ptr<Pipeline::EventReceiver> &receiver);
    bool GetDuration(int64_t& durationMs);
    bool GetStartInfo(std::pair<int64_t, bool>& startInfo);
    std::vector<Plugins::SeekRange> GetSeekableRanges();
    std::vector<Plugins::SeekRange> GetLoadedRanges();
    void SetPlayerId(std::string playerId);
    void SetDumpInfo(bool isDump, uint64_t instanceId);

    Status OptimizeDecodeSlow(bool isDecodeOptimizationEnabled);
    Status SetDecoderFramerateUpperLimit(int32_t decoderFramerateUpperLimit, int32_t trackId);
    Status SetSpeed(float speed);
    Status SetFrameRate(double framerate, int32_t trackId);
    void OnInterrupted(bool isInterruptNeeded) override;
    void OnDumpInfo(int32_t fd);
    bool IsLocalDrmInfosExisted();
    Status DisableMediaTrack(Plugins::MediaType mediaType);
    void OnBufferAvailable(int32_t trackId);

    void SetSelectBitRateFlag(bool flag, uint32_t desBitRate) override;
    bool CanAutoSelectBitRate() override;

    bool IsRefParserSupported();
    Status StartReferenceParser(int64_t startTimeMs, bool isForward = true);
    Status GetFrameLayerInfo(std::shared_ptr<AVBuffer> videoSample, FrameLayerInfo &frameLayerInfo);
    Status GetFrameLayerInfo(uint32_t frameId, FrameLayerInfo &frameLayerInfo);
    Status GetGopLayerInfo(uint32_t gopId, GopLayerInfo &gopLayerInfo);
    bool IsVideoEos();
    bool HasEosTrack();
    inline bool IsAudioDemuxDecodeAsync() const
    {
        return isAudioDemuxDecodeAsync_;
    }
    Status GetIFramePos(std::vector<uint32_t> &IFramePos);
    Status Dts2FrameId(int64_t dts, uint32_t &frameId);
    Status SeekMs2FrameId(int64_t seekMs, uint32_t &frameId);
    Status FrameId2SeekMs(uint32_t frameId, int64_t &seekMs);
    void RegisterVideoStreamReadyCallback(const std::shared_ptr<VideoStreamReadyCallback> &callback);
    void DeregisterVideoStreamReadyCallback();

    Status GetIndexByRelativePresentationTimeUs(const uint32_t trackIndex,
        const uint64_t relativePresentationTimeUs, uint32_t &index); // Interface for AVDemuxer
    Status GetRelativePresentationTimeUsByIndex(const uint32_t trackIndex,
        const uint32_t index, uint64_t &relativePresentationTimeUs); // Interface for AVDemuxer
    Status ResumeDemuxerReadLoop();
    Status PauseDemuxerReadLoop();
    Status SetTranscoderMode();
    Status SetPlayerMode();
    Status SetMetadataMode();
    Status SetSkippingAudioDecAndEnc();
    Status SetMovingPhotoConvertMode();
    void SetCacheLimit(uint32_t limitSize);
    void SetEnableOnlineFdCache(bool isEnableFdCache);
    void WaitForBufferingEnd();
    int32_t GetCurrentVideoTrackId();
    int32_t GetCurrentAudioTrackId();
    int32_t GetTargetVideoTrackId(std::vector<std::shared_ptr<Meta>> trackInfos);
    void SetIsEnableReselectVideoTrack(bool isEnable);
    void SetApiVersion(int32_t apiVersion);
    bool IsLocalFd();
    Status RebootPlugin();
    uint64_t GetCachedDuration();
    void RestartAndClearBuffer();
    bool IsFlvLive();

    void SetSyncCenter(std::shared_ptr<MediaSyncManager> syncCenter);
    void SetInterstitialController(std::shared_ptr<InterstitialController> controller);
    std::shared_ptr<InterstitialController> GetInterstitialController() const;
    std::shared_ptr<InterstitialScheduler> SetInterstitialScheduler(std::shared_ptr<InterstitialScheduler> scheduler);
    std::shared_ptr<InterstitialScheduler> GetInterstitialScheduler() const;
    bool HasVideo();
    bool HasAudio();
    int64_t GetTranscoderStartPtsValue() const { return transcoderStartPts_ > 0 ? transcoderStartPts_ : 0; }
    bool IsSeekToTimeSupported();
    const std::string& GetOriginalCodecName() const;

    void SetIsCreatedByFilter(bool isCreatedByFilter);

    Status GetCurrentCacheSize(uint32_t trackIndex, uint32_t& size); // Interface for AVDemuxer
    Status StopBufferring(bool isAppBackground);
    
    void SetMediaMuted(OHOS::Media::MediaType mediaType, bool isMuted);
    void SetDisableMedia(OHOS::Media::MediaType disableMedia);
    void HandleDecoderErrorFrame(int64_t pts);
    inline bool IsVideoMuted() const
    {
        return isVideoMuted_ || needRestore_;
    }
    void NotifyResumeUnMute();
    bool BoostThreadPriorityIfNeeded();
    bool IsWatchDevice();
    bool IsBuffering();
    void SetHiplayerCallback(const std::shared_ptr<Pipeline::FilterCallback> &callback);
    bool IsMimeInDolbyList(const std::string& mime);
    bool IsAudioSupport(const std::string& mime);
    void SetTrackSelectionFilter(const TrackSelectionFilter &filter);
    void SetIsTriggerAutoMode(bool isAutoSelect);
    Status SetPlayStrategy(const std::shared_ptr<PlayStrategy> playStrategy);
    bool IsCloudFd();
    void SetCodecList(const std::shared_ptr<MediaAVCodec::AVCodecList> &codecList);
    using CodecListCreator = std::function<std::shared_ptr<MediaAVCodec::AVCodecList>()>;
    void SetCodecListCreator(CodecListCreator creator);
    void OnNewTrackRender(uint64_t renderSeqNum);
    bool IsNeedSelectTrack(int32_t trackId);
    int32_t GetBuiltInSubtitleNum();
    bool IsBuiltInSubtitleTrackId(int32_t trackId);
    void UpdateAudioTrack(int32_t trackId);
    void ResetForSeek(int64_t seekTime);

    static constexpr int32_t TRACK_ID_INVALID = -1;

private:
    class AVBufferQueueProducerListener;
    class TrackWrapper;
    struct FilteredStreamMap;
    struct MediaMetaData {
        std::vector<std::shared_ptr<Meta>> trackMetas;
        std::shared_ptr<Meta> globalMeta;
    };

    struct MediaChangeParams {
        bool isLocalFd = false;
        int32_t trackIdBefore = -1;
        int32_t trackIdAfter = -1;
        int32_t streamIdBefore = -1;
        int32_t streamIdAfter = -1;
        MediaStreamType streamType = MEDIA_STREAM_TYPE_VIDEO;
        MediaChangeReason reason = MEDIA_CHANGE_MANUAL;
        int32_t videoTrackIdBefore = -1;
        int32_t videoTrackIdAfter = -1;
        int32_t audioTrackIdBefore = -1;
        int32_t audioTrackIdAfter = -1;
        int32_t subtitleTrackIdBefore = -1;
        int32_t subtitleTrackIdAfter = -1;
    };

    struct MediaChangeRecord {
        uint64_t changeSeqNum = 0;
        
        bool isLocalFd = false;
        int32_t trackIdBefore = -1;
        int32_t trackIdAfter = -1;
        int32_t streamIdBefore = -1;
        int32_t streamIdAfter = -1;
        bool isStreamIdChange = false;
        
        int32_t streamType = 0;
        MediaChangeReason changeReason;
        bool hasReported = false;
        
        uint32_t bitrateBefore = 0;
        uint32_t bitrateAfter = 0;
        int32_t videoWidthBefore = 0;
        int32_t videoWidthAfter = 0;
        int32_t videoHeightBefore = 0;
        int32_t videoHeightAfter = 0;
        uint32_t videoFrameRateBefore = 0;
        uint32_t videoFrameRateAfter = 0;
        uint32_t audioChannelsBefore = 0;
        uint32_t audioChannelsAfter = 0;
        uint32_t audioSampleRateBefore = 0;
        uint32_t audioSampleRateAfter = 0;
        std::string audioLangBefore;
        std::string audioLangAfter;
        std::string subtitleLangBefore;
        std::string subtitleLangAfter;
        std::string audioMimeTypeBefore;
        std::string audioMimeTypeAfter;
        std::string videoMimeTypeBefore;
        std::string videoMimeTypeAfter;
        std::string codecsBefore;
        std::string codecsAfter;
        std::string originCodecsBefore;
        std::string originCodecsAfter;
        int32_t videoTypeBefore = 0;
        int32_t videoTypeAfter = 0;
    };

    struct MaintainBaseInfo {
        int64_t segmentOffset = -1;
        int64_t basePts = -1;
        int64_t candidateBasePts = -1;
        int64_t lastPts = 0;
        int64_t lastPtsModifyedMax = -1;
        bool isLastPtsChange = false;
    };

    struct SyncFrameInfo {
        int64_t pts = -1;
        int32_t skipOpenGopUnrefFrameCnt = 0;
    };

    bool isHttpSource_ = false;
    std::string videoMime_{};
    std::string audioMime_{};
    std::string originalCodecName_{};

    static constexpr int32_t DEFAULT_DECODE_FRAMERATE_UPPER_LIMIT = 120;
    static inline bool IsValidTrackId(const int32_t trackId) { return trackId >= 0; }

    Status BoostReadThreadPriority();

    Status InnerPrepare();
    void InitMediaMetaData(const Plugins::MediaInfo& mediaInfo);
    void UpdateMjpegMediaMetaData(Plugins::MediaInfo& mediaInfo);
    void InitDefaultTrack(const Plugins::MediaInfo& mediaInfo, int32_t& videoTrackId,
        int32_t& audioTrackId, int32_t& subtitleTrackId, std::string& videoMime);
    bool IsOffsetValid(int64_t offset) const;
    std::shared_ptr<Meta> GetTrackMeta(int32_t trackId);
    Status AddDemuxerCopyTask(int32_t trackId, TaskType type);
    Status AddDemuxerCopyTaskByTrack(int32_t trackId, DemuxerTrackType type);
    void AddDemuxerCopyTaskByTrackIfFilter(int32_t trackId, DemuxerTrackType type);
    void AddDemuxerCopyTaskIfFilter(int32_t trackId, TaskType type);
    void AddHandleFlvSelectBitrateTask();
    Status InitNotifySampleTasks(int32_t trackId, int32_t trackType);

    void InitIsAudioDemuxDecodeAsync();
    Status StopAllTask();
    Status PauseAllTask();
    Status PauseAllTaskAsync();
    Status ResumeAllTask();
    void AccelerateTrackTask(int32_t trackId);
    void SetTrackNotifyFlag(int32_t trackId, bool isNotifyNeeded);
    void AccelerateSampleConsumerTask(int32_t trackId);
    void ResetInner();
    void HandleDrmInfoUpdate(const Plugins::PluginEvent &event);
    void DispatchPluginEvent(const Plugins::PluginEvent &event,
 	         const std::shared_ptr<Pipeline::EventReceiver> &eventReceiver);
    bool GetDrmInfosUpdated(const std::multimap<std::string, std::vector<uint8_t>> &newInfos,
        std::multimap<std::string, std::vector<uint8_t>> &result);
    bool BuildNetworkLoadedRange(Plugins::SeekRange &range);
    Status ProcessDrmInfos();
    void HandleSourceDrmInfoEvent(const std::multimap<std::string, std::vector<uint8_t>> &info);
    Status ReportDrmInfos(const std::multimap<std::string, std::vector<uint8_t>> &info);

    void DumpBufferToFile(int32_t trackId, std::shared_ptr<AVBuffer> buffer);
    bool IsBufferDroppable(std::shared_ptr<AVBuffer> sample, int32_t trackId);
    bool CheckDropAudioFrame(std::shared_ptr<AVBuffer> sample, int32_t trackId);
    bool IsTrackDisabled(Plugins::MediaType mediaType);
    bool CheckTrackEnabledById(int32_t trackId);
    bool HandleDashChangeStream(int32_t trackId, bool isNeedAllEos = false);

    void GetMemoryUsage(int32_t trackId, std::shared_ptr<Plugins::DemuxerPlugin> &pluginTemp);
    void ReportMemoryUsage(int32_t trackId, std::shared_ptr<Plugins::DemuxerPlugin> &pluginTemp);
    Status SeekToTimeAfter();
    void ResetSampleQueueStatus(int64_t seekTime);
    void HandleSeekToTime(int64_t seekTime);
    bool SelectBitRateChangeStream(int32_t trackId);
    bool SelectTrackChangeStream(int32_t trackId);
    bool HandleSelectTrackChangeStream(int32_t trackId, int32_t newStreamID, int32_t& newTrackId);
    void HandleSelectTrackStreamSeek(int32_t streamID, int32_t& trackId);
    std::shared_ptr<Plugins::DemuxerPlugin> GetCurFFmpegPlugin();
    void UpdateThreadPriority(int32_t trackId);
    bool IsNeedMapToInnerTrackID();
    int64_t GetReadLoopRetryUs(int32_t trackId);
    uint64_t GetSampleQueueDuration();
    void UpdateSampleQueueCache();
    void ReportEosEvent();
    Status GenerateDfxBufferQueue(int32_t trackId);
    void InitEnableDfxBufferQueue();
    void CopyBufferToDfxBufferQueue(std::shared_ptr<AVBuffer> buffer, bool dropable);
    void ChooseDefaultStreams();
    void UpdateDefaultStreamIds(bool isVideoNoFiltered, bool isAudioNoFiltered, bool isSubtitleNoFiltered);

    bool IsLangMatch(const std::string& lang, OHOS::Media::MediaType mediaType);
    void AutoSelectTrackByBitrate(int32_t trackId, bool isSelectHigherBitrate = false);

    Plugins::Seekable seekable_;
    Plugins::Seekable subSeekable_;
    std::string uri_;
    std::string SubtitleUri_;
    uint64_t mediaDataSize_;
    uint64_t subMediaDataSize_;

    std::shared_ptr<MediaSource> mediaSource_;
    std::shared_ptr<Source> source_;
    std::shared_ptr<Source> subtitleSource_;
    MediaMetaData mediaMetaData_;
    std::string currentPlayType_ = {};

    int64_t DoBeforeEachLoop(int32_t trackId);
    int64_t DoBeforeSubtitleTrackReadLoop(int32_t trackId);
    void CheckAndReportBufferingStatus(EventType type);
    void HandleNotAllTrackEos(int32_t trackId);
    int64_t ReadLoop(int32_t trackId);
    Status CopyFrameToUserQueue(int32_t trackId);
    bool GetBufferFromUserQueue(int32_t queueIndex, int32_t size = 0);
    Status InnerReadSample(int32_t trackId, std::shared_ptr<AVBuffer> sample, bool isAVDemuxer);
    Status InnerSelectTrack(int32_t trackId);
    Status HandleReadSample(int32_t trackId);
    int64_t ParserRefInfo();
    void TryReclaimParserTask();

    Status HandleSelectTrack(int32_t trackId);
    void RecordLocalFdMediaChange(int32_t trackId, int32_t curTrackId, TrackType trackType, MediaStreamType streamType);
    Status HandleSegmentMediaSelectTrack(int32_t trackId);
    void ReportTrackChangeEvent(int32_t trackId);
    Status DoSelectTrack(int32_t trackId, int32_t curTrackId);
    Status HandleRebootPlugin(int32_t trackId, bool& isRebooted);
    Status HandleHlsRebootPlugin(int32_t trackId);
    Status HandleSegmentChange(int32_t trackId, bool isAVInOneStream);
    Status HandleSegmentEos(int32_t trackId);
    Status HandleHlsSeek();
    bool IsAVInOneStream();
    Status HandleSeekChangeStream(int32_t currentStreamId, int32_t newStreamId, int32_t trackId);
    bool IsSubtitleMime(const std::string& mime);
    void HandleAutoMaintainPts(int32_t trackeId, std::shared_ptr<AVBuffer> sample);
    void HandleFmp4PassthroughPts(int32_t trackId, std::shared_ptr<AVBuffer> sample,
        std::shared_ptr<MaintainBaseInfo> baseInfo, int64_t curPacketPts);
    void HandleSegmentPtsReanchor(int32_t trackId, std::shared_ptr<AVBuffer> sample,
        std::shared_ptr<MaintainBaseInfo> baseInfo, int64_t curPacketPts);
    void InitPtsInfo();
    void MarkSeekBegin(int64_t seekTime, Plugins::SeekMode mode);
    void ReportFirstVideoFrameIfPending(int32_t trackId, int64_t samplePts);
    void InitMediaStartPts();
    void TranscoderInitMediaStartPts();
    void UpdateBufferQueueListener(int32_t trackId);
    bool IsOpenGopBufferDroppable(std::shared_ptr<AVBuffer> sample, int32_t trackId);
    void HandleEosDrag(int32_t trackId, bool isDiscardable = false);
    void UpdateSyncFrameInfo(std::shared_ptr<AVBuffer> sample, int32_t trackId, bool isDiscardable = false);
    void EnterDraggingOpenGopCnt();
    void ResetDraggingOpenGopCnt();
    Status ReadSampleWithPerfRecord(const std::shared_ptr<Plugins::DemuxerPlugin> &pluginTemp,
        const int32_t &innerTrackID, const std::shared_ptr<AVBuffer> &sample, bool isAVDemuxer);
    Status HandleTrackEos(int32_t trackId);
    void SetOutputBufferPts(std::shared_ptr<AVBuffer> &outputBuffer);
    void TranscoderUpdateOutputBufferPts(int32_t trackId, std::shared_ptr<AVBuffer> &outputBuffer);

    Status AddSampleBufferQueue(int32_t trackId);
    int64_t SampleConsumerLoop(int32_t trackId);
    void SetTrackNotifySampleConsumerFlag(int32_t trackId, bool isNotifySampleConsumerNeeded);
    bool IsRightMediaTrack(int32_t trackId, DemuxerTrackType type) const;
    int64_t GetLastVideoBufferAbsPts(int32_t trackId) const;
    void UpdateLastVideoBufferAbsPts(int32_t trackId);
    std::string InferDemuxerPluginNameByContentType();
    bool IsHitPlugin(std::string& plugin, std::string& contentType);
    Status OnSelectBitrateOk(int64_t startPts, uint32_t bitRate) override;
    Status SelectBitrateForNonSQ(int64_t startPts, uint32_t bitRate);
    Status OnSampleQueueBufferAvailable(int32_t queueId) override;
    Status OnSampleQueueBufferConsume(int32_t queueId) override;
    Status NotifySampleQueueBufferConsume(int32_t queueId);
    Status HandleSelectBitrateForFlvLive(int64_t startPts, uint32_t bitrate);
    bool IsIgonreBuffering();
    void InitEnableSampleQueueFlag();
    inline bool GetEnableSampleQueueFlag() const
    {
        // Do not enable sampleQueue for pure audio in dataSrc scenarios.
        return enableSampleQueue_ && (!IsNeedPreDownload() || isAudioDemuxDecodeAsync_) && !isTranscoderMode_;
    }
    Status StartTaskWithSampleQueue(int32_t trackId);
    Status PushBufferToQueue(int32_t trackId, std::shared_ptr<AVBuffer>& buffer, bool available);
    void StartTaskInner(int32_t trackId);
    void InitAudioTrack();
    void InitVideoTrack();
    void InitSubtitleTrack();
    void HandlePacketConvertError(int32_t trackId);
    void HandleVideoTrack(int32_t trackId);
    Status HandlePushBuffer(int32_t trackId, std::shared_ptr<AVBuffer>& dstBuffer,
                            sptr<AVBufferQueueProducer>& bufferQueue, Status status);
    void HandleSeek(int32_t trackId);
    void RecordErrorCount(int32_t queueIndex, Status ret);
    void HandleVideoSampleQueue();
    bool IsSegmentEos();
    void ResetSegmentEosMap();
    Status CopyAndPushBufferBySlices(int32_t trackId, std::shared_ptr<AVBuffer> &srcBuffer,
        std::shared_ptr<AVBuffer> &dstBuffer, int32_t sliceSize = 0);
    Status RequestDstBuffer(int32_t trackId, int32_t size, std::shared_ptr<AVBuffer> &dstBuffer);
    Status CheckAndReleaseRemainBuffer(std::shared_ptr<AVBuffer> &srcBuffer, int32_t trackId);
    Status ReleaseSrcBuffer(std::shared_ptr<AVBuffer> &srcBuffer, int32_t trackId);
    void ConsumeWaterLoopControl(int32_t trackId, std::shared_ptr<SampleQueue> sampleQueue);
    void StartConsume(int32_t trackId);
    void ProduceWaterLoopControl(int32_t trackId);
    void BufferingStatus();
    int32_t GetMainTrackId();
    void RecordDemuxerTimeStamp(AVBuffer& buffer, StallingStage stage);
    std::string GetMime();
    std::string GetMarkedUrl(int32_t trackId);
    void CachePressuredCallback(int32_t trackId, uint32_t cachedBytes);
    bool NeedDroped(int32_t trackId);
    void AfterDrop(int32_t trackId);
    void AfterSeekNeedDrop(int32_t trackId);
    Status SetCachePressureCallback();
    bool SourceDropFrame(int32_t trackId);
    int64_t HandleFrameDropForTrack(int32_t trackId);
    bool GetTrackIsBuffering(int32_t trackId);
    void SetTrackIsBuffering(int32_t trackId, bool isBuffering);
    Status ReadSampleToDrop(int32_t trackId, std::shared_ptr<AVBuffer> sample);
    uint32_t GetTrackNeedDropFrame(int32_t trackId);
    void SetTrackNeedDropFrame(int32_t trackId, uint32_t frameCount);
    bool GetTrackSeekNeedDrop(int32_t trackId);
    void SetTrackSeekNeedDrop(int32_t trackId, bool needDrop);
    Status HandleSelectSubtitle(int64_t seekTime, Plugins::SeekMode mode, int32_t trackId);
    Status HandleSelectSubtitleStream(int64_t seekTime, Plugins::SeekMode mode, int32_t streamId);
    void ResetAfterSeek(Status ret);
    void OnEventStream(const Plugins::PluginEvent &event);
    void HandleSignificantBitrateChange(uint32_t prevBitRate, uint32_t newBitRate);
    int64_t GetCurrentTimeMs();
    void UpdateTrackMap();
    void UpdateDisableVideoTrackMap();
    void UpdateDisableAudioTrackMap();
    bool IsNeedPreDownload() const;
    void UpdateSegmentOffset(int32_t trackId);
    void UpdateSegmentOffset(int32_t oldTrackId, int32_t newTrackId);
    int32_t GetStreamTypeByTrackId(int32_t trackId);
    void SetCurrentSegmentOffset(int32_t trackId, size_t segmentOffset);
    int64_t GetCurrentSegmentOffset(int32_t trackId, int64_t oldSegmentOffset);
    bool IsSubtitleTrackId(int32_t trackId);
    void WaitTrackSelectionFilter(uint32_t bitRate, int32_t streamId, DemuxerTrackType type);
    void ProcessTrackSelectionFilter();
    void InitVideoAudioBasePtsDiff();
    void ReportMediaChangedEvent();
    void CheckPtsDiscontinuity(int32_t trackId, std::shared_ptr<AVBuffer> buffer);
    bool HandleInterstitialEos(int32_t trackId, const std::shared_ptr<AVBuffer>& dstBuffer);
    void DriveInterstitialTicks();
    void PauseAllTasksForSwitch();
    void StopSourceAndPlugin();
    void HandleTimedMetadataEvent(const Plugins::PluginEvent& event);
    Status PushDirectBuffer(int32_t trackId, std::shared_ptr<SampleQueue>& sampleQueue,
        std::shared_ptr<AVBuffer>& dstBuffer, sptr<AVBufferQueueProducer>& bufferQueue);
    Status PushBufferBySlices(int32_t trackId, std::shared_ptr<SampleQueue>& sampleQueue,
        std::shared_ptr<AVBuffer>& dstBuffer, sptr<AVBufferQueueProducer>& bufferQueue);
    void ReportMediaChangedFailedEvent();
    void PushCodecCheckBuffer(int32_t trackId, bool isStreamSwitch = false);
    void CheckCodecChange(const std::shared_ptr<SampleQueue> &sampleQueue, int32_t trackId, bool& needRelease);
    void CheckCodecChange(const std::shared_ptr<AVBuffer>& buffer, int32_t trackId, bool& needRelease);
    Status PauseConsumerTaskByTrackId(int32_t trackId);
    void InitBuiltInSubtitleTrack();
    Status InitBuiltInSubtitleBufferQueue(int32_t trackId, const sptr<AVBufferQueueProducer>& producer);
    void CorrectVideoPtsIfMissing(int32_t trackId, const std::shared_ptr<AVBuffer> &sample);
    void RestoreSamplePtsDtsIfInvalid(int32_t trackId, const std::shared_ptr<AVBuffer> &sample);
    void CacheAndInvalidateVideoSample(int32_t trackId, const std::shared_ptr<AVBuffer> &sample);

    std::atomic<bool> isFlvLiveSelectingBitRate_ = false;
    uint64_t demuxerCacheDuration_ = 0;
    uint64_t sourceCacheDuration_ = 0;
    int64_t lastClockTimeMs_ = 0;
    bool enableSampleQueue_ = true;
    std::weak_ptr<InterstitialController> interstitialController_;
    mutable std::mutex interstitialSchedulerMutex_;
    std::shared_ptr<InterstitialScheduler> interstitialScheduler_;
    std::atomic<int64_t> lastInterstitialCheckMs_{0};

    Mutex mapMutex_{};
    std::map<int32_t, std::shared_ptr<TrackWrapper>> trackMap_;
    std::map<int32_t, sptr<AVBufferQueueProducer>> bufferQueueMap_;
    std::map<int32_t, std::shared_ptr<AVBuffer>> bufferMap_;

    // memoryUsage
    std::unordered_map<uint32_t, uint32_t> trackMemoryUsages_; // Event parameter
    std::mutex memoryReportLimitMutex_ {};
    std::unordered_map<int32_t, uint32_t> memoryReportLimitCount_;
    std::unordered_map<uint32_t, FuncPreReadSample> funcBeforeReadSampleMap_;

    std::map<int32_t, std::shared_ptr<SampleQueue>> sampleQueueMap_;
    std::map<int32_t, bool> hlsSegmentEosMap_;
    std::map<int32_t, bool> eosMap_;
    std::map<int32_t, bool> segmentEosMap_;
    std::map<int32_t, uint32_t> requestBufferErrorCountMap_;
    std::atomic<bool> isThreadExit_ = true;
    bool useBufferQueue_ = false;
    bool isAccurateSeekForHLS_ = false;
    int64_t videoStartTime_{0};

    std::shared_mutex drmMutex{};
    std::mutex isSelectTrackMutex_{};
    std::mutex rebootPluginMutex_{};
    std::multimap<std::string, std::vector<uint8_t>> localDrmInfos_;
    std::shared_ptr<OHOS::MediaAVCodec::AVDemuxerCallback> drmCallback_;

    std::map<int32_t, std::unique_ptr<Task>> taskMap_;
    std::map<int32_t, std::unique_ptr<Task>> sampleConsumerTaskMap_;
    std::shared_ptr<MediaSyncManager> syncCenter_;
    bool isFlvLiveStream_ = false;
    std::unique_ptr<Task> handleFlvSelectBitrateTask_;
    std::unique_ptr<Task> notifySampleConsumeTask_;
    std::unique_ptr<Task> notifySampleProduceTask_;

    std::shared_ptr<Pipeline::EventReceiver> eventReceiver_;
    int64_t lastSeekTime_{Plugins::HST_TIME_NONE};
    bool isSeeked_{false};
    std::atomic<bool> isInClosestSeekWindow_{false};
    std::atomic<int64_t> closestSeekTargetPts_ {HST_TIME_NONE}; // us, video pts that ends the closest-seek fast window
    std::atomic<int64_t> closestSeekStartTimeMs_ {0}; // monotonic ms when the closest-seek fast window opened
    int32_t videoTrackId_ {TRACK_ID_INVALID};
    int32_t audioTrackId_ {TRACK_ID_INVALID};
    int32_t subtitleTrackId_ {TRACK_ID_INVALID};
    bool firstAudio_{true};
    std::mutex stopMutex_ {};

    std::atomic<bool> isStopped_ = true;
    std::atomic<bool> isPaused_ = false;
    std::shared_ptr<BaseStreamDemuxer> streamDemuxer_;
    std::shared_ptr<BaseStreamDemuxer> subStreamDemuxer_;
    std::string bundleName_ {};
    std::string playerId_;

    std::atomic<bool> isDecodeOptimizationEnabled_ {false};
    std::atomic<float> speed_ {1.0f};
    std::atomic<double> framerate_ {0.0};
    std::atomic<int32_t> decoderFramerateUpperLimit_ {DEFAULT_DECODE_FRAMERATE_UPPER_LIMIT};

    std::string subtitlePluginName_;
    std::shared_ptr<Plugins::DemuxerPlugin> subtitlePlugin_;
    std::shared_ptr<MediaSource> subtitleMediaSource_;
    bool isDump_ = false;
    std::shared_ptr<DemuxerPluginManager> demuxerPluginManager_;
    std::atomic<bool> isSelectBitRate_ = false;
    std::atomic<bool> isManualBitRateSetting_ = false;
    uint32_t targetBitRate_ = 0;
    std::string dumpPrefix_ = "";
    std::unordered_set<Plugins::MediaType> disabledMediaTracks_ {};
    OHOS::Media::MediaType disableMedia_ = OHOS::Media::MediaType::MEDIA_TYPE_MAX_COUNT;

    std::unique_ptr<Task> parserRefInfoTask_;
    bool isFirstParser_ = true;
    bool isParserTaskEnd_ = false;
    bool isAudioDemuxDecodeAsync_ = true;
    bool isVideoTrackDisabled_ = true;
    std::mutex parserTaskMutex_ {};
    int64_t duration_ {0};
    FileType fileType_ = FileType::UNKNOW;

    std::mutex prerollMutex_ {};
    std::atomic<bool> inPreroll_ = false;

    std::map<int32_t, int32_t> inSelectTrackType_{};
    std::map<int32_t, std::pair<int32_t, int32_t>> seekReadyStreamInfo_{};
    std::condition_variable rebootPluginCondition_;
    std::atomic<bool> isSelectTrack_ = false;
    std::atomic<bool> shouldCheckAudioFramePts_ = false;
    int64_t lastAudioPts_ = 0;
    int64_t lastVideoPts_ = 0;
    int64_t lastAudioPtsInMute_ = 0;
    std::atomic<bool> isOnEventNoMemory_ = false;
    std::atomic<bool> isSeekError_ = false;
    std::atomic<bool> shouldCheckSubtitleFramePts_ = false;
    int64_t lastSubtitlePts_ = 0;
    std::shared_ptr<VideoStreamReadyCallback> VideoStreamReadyCallback_ = nullptr;
    std::mutex draggingMutex_ {};
    std::atomic<bool> isDemuxerLoopExecuting_ {false};
    std::atomic<bool> isFirstFrameAfterSeek_ {false};
    std::atomic<bool> isInterruptNeeded_ {false};
    std::atomic<bool> isAutoMaintainPts_ {false};
    std::map<int32_t, std::shared_ptr<MaintainBaseInfo>> maintainBaseInfos_;
    std::mutex maintainBaseMutex_;
    std::map<int32_t, int64_t> currentSegmentOffsetMap_;
    std::mutex segmentOffsetMutex_;
    int64_t mediaStartPts_ {HST_TIME_NONE};
    int64_t transcoderStartPts_ {HST_TIME_NONE};
    bool isEnableReselectVideoTrack_ {false};
    int32_t targetVideoTrackId_ {TRACK_ID_INVALID};
    SyncFrameInfo syncFrameInfo_ {};
    std::mutex syncFrameInfoMutex_ {};
    bool isTranscoderMode_ {false};
    bool isPlayerMode_ {false};
    bool isMetadataMode_ {false};
    bool isSkippingAudioDecAndEnc_ {false};
    bool isMovingPhotoConvertMode_ {false};
    bool perfRecEnabled_ { false };
    PerfRecorder perfRecorder_ {};
    int32_t apiVersion_ {0};
    std::atomic<bool> isHlsFmp4_ {false};
    bool isHls_ {false};

    // First-video-frame observation: one-shot flags only, log pairs carry timestamps themselves.
    std::atomic<bool> startupFirstFramePending_ {false};
    std::atomic<bool> seekFirstFramePending_ {false};

    bool isCreatedByFilter_ {false};

    int64_t seekTimeoutMs_ {60000};
    int64_t videoSeekTime_ {0};
    bool isInSeekDropAudio_ {false};
    std::atomic<int32_t> convertErrorTime_ {0};
    bool isVideoMuted_ = false;
    bool needReleaseVideoDecoder_ = false;
    bool needRestore_ {false};
    bool hasSetLargeSize_ {false};

    uint32_t timeout_ = {10}; // 10 represents 10ms. Optimization can consider dynamic adjustment.
    ReadSampleMode readSampleMode_ = READ_SAMPLE_SYNC;  // Readsample sync or async, sync by default
    bool enableAsyncDemuxer_ = true;

    bool enableDfxBufferQueue_ {false};
    std::atomic<bool> isPrepared_ {false};
    std::shared_ptr<AVBufferQueue> dfxBufferQueue_ {nullptr};
    sptr<AVBufferQueueProducer> dfxBufferQueueProducer_ {nullptr};
    sptr<AVBufferQueueConsumer> dfxBufferQueueConsumer_ {nullptr};
    std::shared_ptr<SampleQueueController> sampleQueueController_;
    std::mutex bufferingMapMutex_ {};
    std::map<int32_t, bool> isBufferingMap_;
    SteadyClock produceSteadyClock_;
    uint64_t produceLastCountTime_ {0};

    std::atomic<bool> isBuffering_ {false};
    int64_t lastCacheDuration_ {0};
    std::map<int32_t, std::atomic<bool>> hasDropedMap_;
    std::map<int32_t, int64_t> afterDropDts_;
    std::mutex afterSeekNeedDropMutex_ {};
    std::map<int32_t, bool> afterSeekNeedDrop_;
    bool videoNeedIFrame_ {false};
    std::mutex frameCountNeedDropMutex_ {};
    std::recursive_mutex streamMapMutex_ {};
    std::map<int32_t, uint32_t> frameCountNeedDrop_;
    std::shared_ptr<Pipeline::FilterCallback> hiplayerCallback_;
    std::vector<std::string> dolbyList_ {};
    std::atomic<bool> isAutoSelect_ {true};
    std::atomic<bool> isForceAutoSelect_ {false};
    std::atomic<uint32_t> curDownloadBitRate_ {0};
    std::atomic<uint32_t> prevBitRate_ {0};
    std::atomic<uint32_t> lastSwitchDownloadRate_ {0};
    std::string defaultAudioLang_ {};
    std::string defaultSubtitleLang_ {};
    bool isHdrStart_ {false};
    uint32_t initResolution_ {0};
    int32_t defaultVideoStreamId_ {-1};
    int32_t defaultAudioStreamId_ {-1};
    int32_t defaultSubtitleStreamId_ {-1};
    std::atomic<uint32_t> waitVideoBitrate_ {0};
    std::atomic<int32_t> waitAudioStreamId_ {-1};
    std::atomic<int32_t> waitSubtitleStreamId_ {-1};
    TrackSelectionFilter trackSelectionFilter_;
    int64_t lastCheckAutoSelectTimeMs_ {0};
    uint32_t lastAutoSelectBitRate_ {0};
    std::shared_ptr<MediaAVCodec::AVCodecList> codecList_ {nullptr};
    CodecListCreator codecListCreator_ {nullptr};
    std::unique_ptr<FilteredStreamMap> filteredStreamMap_;
    int64_t videoAudioBasePtsDiff = -1;

    std::deque<MediaChangeRecord> mediaChangeHistory_;
    std::atomic<uint64_t> mediaChangeSeqNum_{0};
    std::atomic<uint64_t> activeChangeSeqNum_{0};
    uint64_t lastReportedSeqNum_{0};
    int32_t lastReportedStreamId_{-1};
    int32_t lastReportedTrackId_{-1};
    uint32_t lastReportedBitrate_{0};
    int32_t lastReportedVideoWidth_{0};
    int32_t lastReportedVideoHeight_{0};
    uint32_t lastReportedVideoFrameRate_{0};
    uint32_t lastReportedAudioChannels_{0};
    uint32_t lastReportedAudioSampleRate_{0};
    std::string lastReportedCodecs_;
    std::string lastReportedOriginCodecs_;
    int32_t lastReportedVideoType_{0};
    std::map<int32_t, int64_t> lastSubtitlePtsMap_;
    std::atomic<int64_t> lastVideoDts_ {HST_TIME_NONE};
    std::atomic<int64_t> seekTime_ {0};
    std::atomic<int64_t> currentVideoPts_ {0};
    std::atomic<int64_t> currentVideoDts_ {0};
    
    void RecordMediaChange(const MediaChangeParams& params);
    bool IsBackToOriginalStream(const MediaChangeRecord& firstRecord, const MediaChangeRecord& lastRecord);
    bool CheckParameterChange(const MediaChangeRecord& firstRecord, const MediaChangeRecord& lastRecord);
    void ProcessHistoryOnSeek();
    void RemoveUnreportedRecords();
    void CleanUpReportedRecords();
    void ClearMediaChangeHistory();
    void UpdateLastReportedState(const MediaChangeRecord& record);
    std::vector<int32_t> subtitleTrackIdVec_ {};
    
private:
    std::deque<MediaChangeRecord>::iterator GetLatestUnreportedRecord();
    void FillChangeInfoFromRecord(MediaChangeInfo& changeInfo, const MediaChangeRecord& record,
        bool isFailed = false);
    void FillChangeInfo(MediaChangeInfo& changeInfo, const MediaChangeRecord& record, bool isFailed, bool isLocalFd);
    void FillChangeInfoCommon(MediaChangeInfo& changeInfo, const MediaChangeRecord& record, bool isFailed);
    void FillRecordFromStream(MediaChangeRecord& record, int32_t streamIdBefore, int32_t streamIdAfter);
    void FillRecordBeforeFromLastReported(MediaChangeRecord& record);
    void FillRecordAfterFromRecord(MediaChangeRecord& record, const MediaChangeRecord& source);
    void FillVideoParamsFromVideoTrack(MediaChangeRecord& record, int32_t videoTrackIdBefore,
        int32_t videoTrackIdAfter);
    void FillSubtitleParamsFromSubtitleTrack(MediaChangeRecord& record, int32_t subtitleTrackIdBefore,
        int32_t subtitleTrackIdAfter);
    void FillAudioParamsFromAudioTrack(MediaChangeRecord& record, int32_t audioTrackIdBefore,
        int32_t audioTrackIdAfter);
    void FillVideoParamsFromVideoStream(MediaChangeRecord& record);
    void FillSubtitleParamsFromSubtitleStream(MediaChangeRecord& record);
    void FillAudioParamsFromAudioStream(MediaChangeRecord& record);
    void TrimHistorySize();
    
    void RecordSelectTrackMediaChange(int32_t curTrackId, int32_t trackId, int32_t currentStreamID,
        int32_t targetStreamID, MediaStreamType streamType);
    
    MediaStreamType GetDashChangeStreamType(DemuxerTrackType trackType);
    
    void RecordSelectBitRateMediaChange(uint32_t bitRate, bool isAutoSelect);
    void AdjustMediaChangeRecords(int32_t currentStreamID, int32_t newStreamID);
    uint64_t FindActiveChangeSeqNum(int32_t newStreamID);
    
    int32_t GetInnerTrackId(int32_t trackId);
    void TagSampleWithLatestChange(std::shared_ptr<AVBuffer> sample, int32_t trackId);
    Status SelectBuiltInSubtitleTrack(int32_t trackId, int32_t curTrackId);
    Status UpdateSubtitleLastPts(int32_t trackId);
    bool IsSubtitleQueueStale(int32_t queueIndex);
};
} // namespace Media
} // namespace OHOS
#endif // MEDIA_DEMUXER_H
