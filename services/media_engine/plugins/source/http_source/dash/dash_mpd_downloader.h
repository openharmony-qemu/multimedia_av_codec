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

#ifndef HISTREAMER_DASH_MPD_DOWNLOADER_H
#define HISTREAMER_DASH_MPD_DOWNLOADER_H

#include <cstddef>
#include <memory>
#include <shared_mutex>
#include <string>
#include <vector>
#include <mutex>
#include "avcodec_common.h"
#include "dash_common.h"
#include "dash_mpd_def.h"
#include "dash_mpd_parser.h"
#include "dash_mpd_manager.h"
#include "dash_period_manager.h"
#include "dash_adpt_set_manager.h"
#include "dash_representation_manager.h"
#include "download/downloader.h"
#include "media_downloader.h"
#include "meta/media_types.h"
#include "download/download_metrics_info.h"
#include "plugin/plugin_base.h"
#include "plugin/source_plugin.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {

struct MpdStreamResource {
    std::vector<std::string> urls;
    StreamInfo info {};
};

using DashMpdEvent = enum DashMpdEvent {
    DASH_MPD_EVENT_OPEN_OK,
    DASH_MPD_EVENT_STREAM_INIT,
    DASH_MPD_EVENT_PARSE_OK,
    DASH_MPD_EVENT_PARSE_FAILED
};

enum DashMpdGetRet {
    DASH_MPD_GET_ERROR,
    DASH_MPD_GET_DONE, // get segment normal
    DASH_MPD_GET_UNDONE, // get segment null, as segment list is empty
    DASH_MPD_GET_FINISH // get segment finish
};

using DashMpdSwitchType = enum DashMpdSwitchType {
    DASH_MPD_SWITCH_TYPE_NONE,
    DASH_MPD_SWITCH_TYPE_AUTO,
    DASH_MPD_SWITCH_TYPE_SMOOTH
};

struct DashMpdBitrateParam {
    DashMpdBitrateParam()
    {
        waitSegmentFinish_ = false;
        waitSidxFinish_ = false;
        streamId_ = -1;
        bitrate_ = 0;
        type_ = DASH_MPD_SWITCH_TYPE_NONE;
        position_ = -1;
        nextSegTime_ = 0;
    }

    bool waitSegmentFinish_;
    bool waitSidxFinish_;
    int streamId_;
    unsigned int bitrate_;
    DashMpdSwitchType type_;
    int64_t position_;
    uint64_t nextSegTime_;
};

struct DashMpdTrackParam {
    DashMpdTrackParam()
    {
        waitSidxFinish_ = false;
        isEnd_ = false;
        type_ = MediaAVCodec::MediaType::MEDIA_TYPE_AUD;
        streamId_ = -1;
        position_ = -1;
        nextSegTime_ = 0;
    }

    bool waitSidxFinish_;
    bool isEnd_;
    MediaAVCodec::MediaType type_;
    int streamId_;
    int64_t position_;
    uint64_t nextSegTime_;
};

struct MediaSegSampleInfo {
    MediaSegSampleInfo()
    {
        segCount_ = 0;
        segDuration_ = 0;
    }

    int segCount_;
    uint64_t segDuration_;  // nanoseconds
    std::string mediaUrl_;
};

struct DashMpdCallback {
    virtual ~DashMpdCallback() = default;
    virtual void OnMpdInfoUpdate(DashMpdEvent mpdEvent) = 0;
    virtual void OnDrmInfoChanged(const std::multimap<std::string, std::vector<uint8_t>>& drmInfos) = 0;
    virtual void OnTimedMetaDataChanged(const std::shared_ptr<MediaAVCodec::AVTimedMetaData> &metadata) = 0;
};

class DashMpdDownloader : public std::enable_shared_from_this<DashMpdDownloader> {
public:
    explicit DashMpdDownloader(std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader = nullptr);
    virtual ~DashMpdDownloader();

    void Init();
    void SetSourceStatisticsDfx(std::shared_ptr<OHOS::MediaAVCodec::SourceStatisticsReportInfo> rpInfoPtr);
    void Open(const std::string &url);
    void Close(bool isAsync);
    void SetStatusCallback(StatusCallbackFunc cb);
    void SetMpdCallback(const std::shared_ptr<DashMpdCallback>& callback);
    int64_t GetDuration() const;
    Seekable GetSeekable() const;
    std::vector<SeekRange> GetSeekableRanges() const;
    std::vector<uint32_t> GetBitRates() const;
    std::vector<uint32_t> GetBitRatesByHdr(bool isHdr) const;
    int64_t SeekToTs(int streamId, int64_t seekTime, std::shared_ptr<DashSegment> &seg);
    uint32_t GetPeriodIndexBySeekTime(int64_t seekTime) const;
    void UpdateDownloadFinished(const std::string &url);
    int GetInUseVideoStreamId() const;
    DashMpdGetRet GetNextSegmentByStreamId(int streamId, std::shared_ptr<DashSegment> &seg);
    DashMpdGetRet GetBreakPointSegment(int streamId, int64_t breakpoint, std::shared_ptr<DashSegment> &seg);
    DashMpdGetRet GetNextVideoStream(DashMpdBitrateParam &param, int &streamId);
    void SelectNearestBandwidthStream(uint32_t bitrate,
        std::shared_ptr<DashStreamDescription> &currentStream, std::shared_ptr<DashStreamDescription> &destStream);
    DashMpdGetRet GetNextTrackStream(DashMpdTrackParam &param);
    void SelectTrackStreamByParam(const DashMpdTrackParam &param,
        std::shared_ptr<DashStreamDescription> &currentStream, std::shared_ptr<DashStreamDescription> &destStream);
    void AlignTrackSequence(const std::shared_ptr<DashStreamDescription> &destStream,
        const std::shared_ptr<DashStreamDescription> &currentStream, DashMpdTrackParam &param);
    Status GetStreamInfo(std::vector<StreamInfo> &streams);
    std::shared_ptr<DashStreamDescription> GetStreamByStreamId(int streamId);
    std::shared_ptr<DashStreamDescription> GetStreamByPeriodIndex(uint32_t periodIndex,
        MediaAVCodec::MediaType type);
    std::shared_ptr<DashStreamDescription> GetUsingStreamByType(MediaAVCodec::MediaType type);
    std::shared_ptr<DashInitSegment> GetInitSegmentByStreamId(int streamId);
    uint32_t GetCurrentPeriodIndex() const
    {
        return currentPeriodIndex_.load();
    }
    void SetCurrentPeriodIndex(uint32_t index)
    {
        std::lock_guard<std::mutex> lock(mpdInfoMutex_);
        if (mpdInfo_ != nullptr && index < mpdInfo_->periodInfoList_.size()) {
            currentPeriodIndex_.store(index);
        }
    }
    uint32_t GetPeriodCount() const
    {
        std::lock_guard<std::mutex> lock(mpdInfoMutex_);
        return (mpdInfo_ != nullptr) ? static_cast<uint32_t>(mpdInfo_->periodInfoList_.size()) : 0;
    }
    void SetCurrentNumberSeqByStreamId(int streamId, int64_t numberSeq);
    void UpdateCurrentNumberSeqByTime(const std::shared_ptr<DashStreamDescription> &streamDesc, uint64_t nextSegTime);
    void SetHdrStart(bool isHdrStart);
    void SetInitResolution(unsigned int width, unsigned int height);
    void SetDefaultLang(const std::string &lang, MediaAVCodec::MediaType type);
    void SetInterruptState(bool isInterruptNeeded);
    std::string GetUrl() const;
    std::string GetContentType();
    void SetDownloadCallback(const std::shared_ptr<DownloadMetricsInfo> &callback);
    void SetCallback(const std::shared_ptr<Callback>& cb);
    void SetDefaultStreamId(int32_t &videoStreamId, int32_t &audioStreamId, int32_t &subTitleStreamId);
    // Inject an externally established Downloader to reuse the sniffer's RCP session.
    // Replaces the self-built downloader_ used for MPD downloads.
    void InjectDownloader(std::shared_ptr<Downloader> downloader);
    std::vector<std::shared_ptr<MediaAVCodec::AVTimedMetaData>> GetCurrentPeriodTimedMetadata() const;
    static std::vector<MpdStreamResource> ParseMpdResources(const uint8_t* data, size_t size,
        const std::string& rootUrl);

    static void BuildMpdStreamResources(std::shared_ptr<DashMpdDownloader>& downloader,
        std::vector<MpdStreamResource>& resources);
    void CollectSegmentUrls(const std::shared_ptr<DashStreamDescription>& streamDesc, std::vector<std::string>& urls);

private:
    struct TimelineIterState {
        int64_t segmentSeq = -1;
        uint64_t startTime = 0;
    };
    void ParseManifest();
    DashMpdInfo* ParseMpdContentUnderLock(const std::string &content);
    void ParseSidx();
    void NotifyParseSidxResult();
    void OpenStream(std::shared_ptr<DashStreamDescription> stream);
    void DoOpen(const std::string &url, int64_t startRange = -1, int64_t endRange = -1);
    uint32_t SaveData(uint8_t *data, uint32_t len, bool notBlock);
    void SetOndemandSegBase();
    bool SetOndemandSegBase(std::list<DashAdptSetInfo *> adptSetList);
    bool SetOndemandSegBase(std::list<DashRepresentationInfo *> repList);
    bool CheckToDownloadSidxWithInitSeg(std::shared_ptr<DashStreamDescription> streamDesc);
    bool GetStreamsInfoInMpd();
    void GetStreamsInfoInPeriod(DashPeriodInfo *periodInfo, unsigned int periodIndex, const std::string &mpdBaseUrl);
    void GetStreamsInfoInAdptSet(DashAdptSetInfo *adptSetInfo, const std::string &periodBaseUrl,
                                 DashStreamDescription &streamDesc);
    unsigned int GetResolutionDelta(unsigned int width, unsigned int height);
    bool IsChoosedVideoStream(const std::shared_ptr<DashStreamDescription> &choosedStream,
        const std::shared_ptr<DashStreamDescription> &currentStream);
    bool IsNearToInitResolution(const std::shared_ptr<DashStreamDescription> &choosedStream,
        const std::shared_ptr<DashStreamDescription> &currentStream);
    bool IsLangMatch(const std::string &lang, MediaAVCodec::MediaType type);
    bool ChooseStreamToPlay(MediaAVCodec::MediaType type, int32_t streamId);
    bool ChooseStreamToPlay(MediaAVCodec::MediaType type);
    std::shared_ptr<DashStreamDescription> ChooseStreamInLock(MediaAVCodec::MediaType type);
    // 调用方须持有 streamDescriptionsMutex_
    void UpdateCurrentNumberSeqByTimeInLock(const std::shared_ptr<DashStreamDescription> &streamDesc,
        uint64_t nextSegTime);
    uint64_t GetSegTimeBySeq(const std::vector<std::shared_ptr<DashSegment>> &segments, int64_t segSeq);
    uint64_t GetSegTimeByStream(const std::shared_ptr<DashStreamDescription> &streamDesc, int64_t segSeq);
    DashSegmentInitValue GetSegmentsInMpd(std::shared_ptr<DashStreamDescription> streamDesc);
    DashSegmentInitValue GetSegmentsInPeriod(DashPeriodInfo *periodInfo, const std::string &mpdBaseUrl,
                                             std::shared_ptr<DashStreamDescription> streamDesc);
    DashSegmentInitValue GetSegmentsInAdptSet(DashAdptSetInfo *adptSetInfo, const std::string &periodBaseUrl,
                                              std::shared_ptr<DashStreamDescription> streamDesc);
    DashSegmentInitValue GetSegmentsInRepresentation(DashRepresentationInfo *repInfo, const std::string &adptSetBaseUrl,
                                                     std::shared_ptr<DashStreamDescription> streamDesc);
    DashSegmentInitValue GetSegmentsByPeriodInfo(DashPeriodInfo *periodInfo, DashAdptSetInfo *adptSetInfo,
                                                 std::string &periodBaseUrl,
                                                 std::shared_ptr<DashStreamDescription> streamDesc);
    DashSegmentInitValue GetSegmentsByAdptSetInfo(const DashAdptSetInfo *adptSetInfo,
        const DashRepresentationInfo *repInfo, std::string &baseUrl,
        std::shared_ptr<DashStreamDescription> streamDesc);
    DashRepresentationInfo *GetRepresemtationFromAdptSet(DashAdptSetInfo *adptSetInfo, unsigned int repIndex);

    DashSegmentInitValue GetSegmentsWithSegTemplate(const DashSegTmpltInfo *segTmpltInfo, std::string id,
                                                    std::shared_ptr<DashStreamDescription> streamDesc);
    DashSegmentInitValue GetSegmentsWithTmpltStatic(const DashSegTmpltInfo *segTmpltInfo, const std::string &mediaUrl,
                                                    std::shared_ptr<DashStreamDescription> streamDesc);
    DashSegmentInitValue GetSegmentsWithTmpltDurationStatic(const DashSegTmpltInfo *segTmpltInfo,
        const std::string &mediaUrl, unsigned int timeScale, std::shared_ptr<DashStreamDescription> desc);
    DashSegmentInitValue GetSegmentsWithTmpltTimelineStatic(const DashSegTmpltInfo *segTmpltInfo,
        const std::string &mediaUrl, unsigned int timeScale, std::shared_ptr<DashStreamDescription> desc);
    bool ProcessTimelineEntry(std::list<DashSegTimeline*>::iterator &it,
        const std::list<DashSegTimeline*>& timelineList, uint64_t timeScale,
        std::shared_ptr<DashStreamDescription> desc, TimelineIterState &state);

    DashSegmentInitValue GetSegmentsWithSegList(DashSegListInfo *segListInfo, const std::string &baseUrl,
                                                std::shared_ptr<DashStreamDescription> streamDesc);
    void GetSegDurationFromTimeline(uint64_t periodDuration, unsigned int timeScale,
                                    const DashMultSegBaseInfo *multSegBaseInfo, DashList<uint64_t> &durationList);
    void ExpandSegDuration(const DashSegTimeline *timeline, int64_t segCount, unsigned int timeScale,
                           uint64_t &startTime, DashList<uint64_t> &durationList);
    int64_t GetSegCountFromTimeline(DashList<DashSegTimeline *>::iterator &it,
                                const DashList<DashSegTimeline *>::const_iterator &end,
                                uint64_t periodDuration, unsigned int timeScale, uint64_t startTime);

    DashSegmentInitValue GetSegmentsWithBaseUrl(std::list<std::string> baseUrlList,
                                                std::shared_ptr<DashStreamDescription> streamDesc);

    bool GetInitSegFromPeriod(const std::string &periodBaseUrl, const std::string &repId,
                              std::shared_ptr<DashStreamDescription> streamDesc);
    bool GetInitSegFromAdptSet(const std::string &adptSetBaseUrl, const std::string &repId,
                               std::shared_ptr<DashStreamDescription> streamDesc);
    bool GetInitSegFromRepresentation(const std::string &repBaseUrl, const std::string &repId,
                                      std::shared_ptr<DashStreamDescription> streamDesc);
    DashMpdGetRet GetSegmentsInNewStream(std::shared_ptr<DashStreamDescription> destStream);
    void UpdateInitSegUrl(std::shared_ptr<DashStreamDescription> streamDesc, const DashUrlType *urlType,
        int segTmpltFlag, std::string representationID);

    bool PutStreamToDownload();
    void GetDrmInfos(std::vector<DashDrmInfo>& drmInfos);
    void ProcessDrmInfos();
    void ProcessSingleDrmInfo(const DashDrmInfo &drmInfo,
        std::multimap<std::string, std::vector<uint8_t>> &drmInfoMap);
    void GetDrmInfos(const std::string &drmId, const DashList<DashDescriptor *> &contentProtections,
                     std::vector<DashDrmInfo> &drmInfoList);
    void BuildSidxEntries(std::list<std::shared_ptr<SubSegmentIndex>> &subSegIndexList,
                          const std::shared_ptr<DashStreamDescription>& streamDesc) const;
    bool AppendSidxEntry(const std::shared_ptr<SubSegmentIndex> &subSegIndex, const std::string &segUrl,
                         uint64_t &segDurSum, uint64_t &segAddDuration, int64_t &segSeq) const;
    bool ComputeNextSegmentIndex(const std::shared_ptr<DashStreamDescription> &streamDesc,
                                 int64_t &segmentIndex) const;
    void GetStreamDescriptions(const std::string &periodBaseUrl, DashStreamDescription &streamDesc,
        const std::string &adptSetBaseUrl, std::list<DashRepresentationInfo *> &repList);
    void FillStreamDescription(DashStreamDescription &streamDesc, const DashRepresentationInfo *rep,
        unsigned int index, DashVideoType defaultType);
    void GetAdpDrmInfos(std::vector<DashDrmInfo> &drmInfos, DashPeriodInfo *const &periodInfo,
                        const std::string &periodDrmId);

    void SetDownloadRequest(std::shared_ptr<DownloadRequest> downloadRequest);
    std::shared_ptr<DownloadRequest> GetDownloadRequest();
    std::string GetMimeType(const std::string &mimeType, StreamType type);
    StreamInfo AssignStreamInfo(unsigned int index);
    void FillStreamInfoType(StreamInfo& info, const std::shared_ptr<DashStreamDescription>& desc);
    void DfxAudioCntIncrease();
    void DfxSubtitleCntIncrease();
    bool ContainsNonDigit(const std::string& str);
    bool ParseFrameRateToUint32(const std::string& str, uint32_t& value);
    void UpdateSeekRanges();
    std::shared_ptr<DashStreamDescription> FindStreamByStreamId(int streamId) const;
    bool FindTargetPeriodIndex(const std::shared_ptr<DashStreamDescription> &currentStream,
        int64_t seekTime, uint32_t &targetPeriodIndex, uint64_t &periodStartTime) const;
    void SwitchStreamIfNeeded(std::shared_ptr<DashStreamDescription> &currentStream, uint32_t targetPeriodIndex);
    void FindSegmentByRelativeTime(std::shared_ptr<DashStreamDescription> &currentStream,
        int64_t relativeTime, std::shared_ptr<DashSegment> &seg, uint32_t targetPeriodIndex, uint64_t &totalDuration);

    std::shared_ptr<DashSegment> BuildLazyFromTimeline(
        const std::shared_ptr<DashStreamDescription>& streamDesc, uint64_t index, uint64_t totalCount) const;
    std::shared_ptr<DashSegment> BuildLazyFromSidx(
        const std::shared_ptr<DashStreamDescription>& streamDesc, uint64_t index, uint64_t totalCount) const;
    std::shared_ptr<DashSegment> BuildLazyFromSegList(
        const std::shared_ptr<DashStreamDescription>& streamDesc, uint64_t index, uint64_t totalCount) const;
    std::shared_ptr<DashSegment> BuildLazyFromDuration(
        const std::shared_ptr<DashStreamDescription>& streamDesc, uint64_t index, uint64_t totalCount) const;
    std::shared_ptr<DashSegment> BuildLazySegment(const std::shared_ptr<DashStreamDescription>& streamDesc,
        uint64_t index) const;

private:
    std::string url_ {};
    std::mutex downloadContentMutex_;
    std::string downloadContent_ {}; // mpd content or sidx content
    std::string defaultAudioLang_ {};
    std::string defaultSubtitleLang_ {};
    std::weak_ptr<DashMpdCallback> callback_;
    std::shared_ptr<Downloader> downloader_ {nullptr};
    std::shared_ptr<Downloader> selfDownloader_ {nullptr}; // saved during InjectDownloader for fallback
    std::shared_ptr<DownloadRequest> downloadRequest_ {nullptr};
    std::shared_ptr<DashMpdParser> mpdParser_ {nullptr};
    std::shared_ptr<DashMpdManager> mpdManager_ {nullptr};
    std::shared_ptr<DashPeriodManager> periodManager_ {nullptr};
    std::shared_ptr<DashAdptSetManager> adptSetManager_ {nullptr};
    std::shared_ptr<DashRepresentationManager> representationManager_ {nullptr};
    DashMpdInfo* mpdInfo_ {nullptr};
    uint64_t duration_ {0};  // nanoseconds
    std::vector<std::shared_ptr<DashStreamDescription>> streamDescriptions_;
    std::shared_ptr<DashStreamDescription> currentDownloadStream_ {nullptr};
    DataSaveFunc dataSave_ {nullptr};
    StatusCallbackFunc statusCallback_ {nullptr};
    bool ondemandSegBase_ {false};
    std::atomic<bool> notifyOpenOk_ {false};
    bool isHdrStart_ {false};
    unsigned int initResolution_ {0};
    std::atomic<bool> isInterruptNeeded_{false};
    std::vector<DashDrmInfo> localDrmInfos_;
    std::shared_ptr<DownloadMetricsInfo> downloadCallback_ {nullptr};
    std::weak_ptr<Callback> eventCallback_;
    std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader_ {nullptr};
    std::shared_ptr<OHOS::MediaAVCodec::SourceStatisticsReportInfo> reportInfo_ {nullptr};
    std::shared_mutex downloadRequestMutex_;
    int32_t videoStreamId_ {-1};
    int32_t audioStreamId_ {-1};
    int32_t subTitleStreamId_ {-1};
    std::atomic<uint32_t> currentPeriodIndex_ {0};
    mutable std::mutex seekRangeMutex_ {};
    std::vector<SeekRange> seekRanges_ {};

    // protects streamDescriptions_ and the shared DashStreamDescription objects inside
    mutable std::mutex streamDescriptionsMutex_ {};
    // protects mpdInfo_ pointer and its pointee during MPD (re)parse / Clear
    mutable std::mutex mpdInfoMutex_ {};
    // protects currentDownloadStream_ handed over between OpenStream and ParseSidx
    std::mutex currentDownloadStreamMutex_ {};
};
}
}
}
}
#endif