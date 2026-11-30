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

#ifndef HISTREAMER_M3U8_H
#define HISTREAMER_M3U8_H

#include <memory>
#include <string>
#include <list>
#include <vector>
#include <unordered_map>
#include <functional>
#include <utility>
#include <map>
#include <shared_mutex>
#include <atomic>
#include "hls_tags.h"
#include "playlist_downloader.h"
#include "download/downloader.h"
#include "download/download_metrics_info.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {

enum class M3U8MediaType : int32_t {
    M3U8_MEDIA_TYPE_INVALID = -1,
    M3U8_MEDIA_TYPE_AUDIO,
    M3U8_MEDIA_TYPE_VIDEO,
    M3U8_MEDIA_TYPE_SUBTITLES,
    M3U8_MEDIA_TYPE_CLOSED_CAPTIONS,
    M3U8_N_MEDIA_TYPES,
};

struct M3U8Segment {
    M3U8Segment(const std::string &uri, uint64_t duration, int64_t sequence, bool discont)
        : uri_(uri), duration_(duration), sequence_(sequence), discont_(discont) {}
    std::string uri_;
    uint64_t duration_;  // nanoseconds
    int64_t sequence_;
    bool discont_ {false};
    int64_t offset_ {0};
    int64_t length_ {0};
    uint64_t keyIndex_ {0};
};

struct DateRange {
    std::string id;
    std::string classify;
    int64_t start = 0;
    int64_t duration = 0;
    std::string assetList;
    std::map<std::string, std::string> contents;
};

struct M3U8Info {
    std::string uri;
    uint64_t duration = 0;  // nanoseconds
    bool discontinuity = false;
    bool bVod {false};
};

struct M3U8 : public std::enable_shared_from_this<M3U8> {
    M3U8(const std::string &uri, const std::string &name,
        const std::unordered_map<std::string, std::string> tagMasterMap = {},
        StatusCallbackFunc statusCallback = [](DownloadStatus,
        std::shared_ptr<Downloader>&, std::shared_ptr<DownloadRequest>&) {},
        std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader = nullptr);
    ~M3U8();
    void InitTagUpdatersMap();
    void UpdatePlaylistType(std::shared_ptr<Tag>& tag, M3U8Info& info);
    void UpdateTargetDuration(std::shared_ptr<Tag>& tag, M3U8Info& info);
    void UpdateMediaSequence(std::shared_ptr<Tag>& tag, M3U8Info& info);
    void UpdateDiscontSequence(std::shared_ptr<Tag>& tag, M3U8Info& info);
    void UpdateExtInf(std::shared_ptr<Tag>& tag, M3U8Info& info);
    void UpdateUri(std::shared_ptr<Tag>& tag, M3U8Info& info);
    void UpdateByteRange(std::shared_ptr<Tag>& tag, M3U8Info& info);
    void UpdateDiscontinuity(std::shared_ptr<Tag>& tag, M3U8Info& info);
    void UpdateKey(std::shared_ptr<Tag>& tag, M3U8Info& info);
    void UpdateMap(std::shared_ptr<Tag>& tag, M3U8Info& info);
    void UpdateSkip(std::shared_ptr<Tag>& tag, M3U8Info& info);
    void UpdateStart(std::shared_ptr<Tag>& tag, M3U8Info& info);
    void UpdateProgramDateTime(std::shared_ptr<Tag>& tag, M3U8Info& info);
    void UpdateDateRange(std::shared_ptr<Tag>& tag, M3U8Info& info);
    bool Update(const std::string& playList, bool isNeedCleanFiles, uint64_t totalKeyIndex = 0);
    void UpdateFromTags(std::list<std::shared_ptr<Tag>>& tags);
    void AddFile(M3U8Segment fragment, uint64_t duration);
    void GetExtInf(const std::shared_ptr<Tag>& tag, uint64_t& duration) const;
    void ParseExtInfDuration(const std::shared_ptr<ValuesListTag>& item, uint64_t& duration) const;
    uint64_t GetDuration() const;  // nanoseconds
    bool IsLive() const;
    uint64_t GetLiveUpdateGap() const;  // nanoseconds

    std::string uri_;
    std::string name_;
    std::unordered_map<HlsTag, std::function<void(std::shared_ptr<Tag>&, M3U8Info&)>> tagUpdatersMap_;
    std::unordered_map<std::string, std::string> tagMasterMap_;

    uint64_t targetDuration_ {0};  // nanoseconds
    bool bLive_ {};
    std::vector<M3U8Segment> files_;
    uint64_t sequence_ {1}; // default 1
    uint64_t initSequence_ {1}; // default 1
    int64_t discontSequence_ {0};
    uint64_t skipSegmentsNum_ {0};
    int64_t timeOffset_ {0};  // nanoseconds (EXT-X-START TIME-OFFSET, may be negative)
    bool precise_ {false};
    bool isStart_ {false};
    std::string playList_;
    void PrepareDecrptionKeys(std::shared_ptr<Tag>& tag);
    void ParseKey(const std::shared_ptr<AttributesTag> &tag);
    void DownloadKey(bool isKey);
    void InitKeyDownloader();
    uint32_t SaveData(uint8_t *data, uint32_t len, bool notBlock, uint64_t keyIndex);
    static void OnDownloadStatus(DownloadStatus status, std::shared_ptr<Downloader> &,
        std::shared_ptr<DownloadRequest> &request);
    bool SetDrmInfo(std::multimap<std::string, std::vector<uint8_t>>& drmInfo);
    void StoreDrmInfos(const std::multimap<std::string, std::vector<uint8_t>>& drmInfo);
    void ProcessDrmInfos(void);
    void ParseMap(const std::shared_ptr<AttributesTag>& tag);
    void DownloadMap(const std::string& uri, size_t offset, size_t length);
    uint32_t SaveMapData(uint8_t* data, uint32_t len, bool notBlock);
    void UpdateDownloadFinished(const std::string& url, const std::string& location);
    void SetDownloadCallback(const std::shared_ptr<DownloadMetricsInfo> &callback);
    uint64_t ExtractNumber(const std::string& uri);
    bool ShouldSkipSegment(const std::string& uri, uint64_t skippedSegments,
        uint64_t initSequence);
    void ProcessInfo(M3U8Info& info, uint64_t& duration);
    uint64_t CalcExistingDuration();
    void InitDownloadHeader();
    void GetKeyInfos(std::unordered_map<uint64_t, KeyInfo>& keyInfos);
    void ParseDateRange(const std::shared_ptr<AttributesTag>& tag);
    int64_t CalculateDateTimeOffset(const std::string& programDateTime, const std::string& startDate);
    void InitializeDownloadHeader(const std::string& uri, size_t offset, size_t length);
    void StartDownload();

    std::shared_ptr<std::string> method_;
    std::shared_ptr<std::string> keyUri_;
    uint8_t iv_[16] { 0 };
    uint8_t key_[16] { 0 };
    size_t keyLen_ { 0 };
    std::atomic<bool> hasExplicitIv_ {false};
    std::shared_ptr<Downloader> downloader_;
    std::shared_ptr<DownloadRequest> downloadRequest_;
    KeyDataSaveFunc keyDataSave_;
    StatusCallbackFunc statusCallback_;
    PlayListChangeCallback *callback_ { nullptr };
    bool startedDownloadStatus_ { false };
    bool isDecryptAble_ { false };
    std::atomic<bool> isDecryptKeyReady_ {false};
    std::multimap<std::string, std::vector<uint8_t>> localDrmInfos_;
    M3U8Info firstFragment_;
    std::atomic<bool> isFirstFragmentReady_ {false};
    bool hasDiscontinuity_ {false};
    std::vector<uint64_t> segmentOffsets_;
    std::map<std::string, std::string> httpHeader_ {};
    std::atomic<uint64_t> minFragDuration_ {0};  // nanoseconds
    std::atomic<bool> isInterruptNeeded_{false};
    uint8_t* fmp4Header_ {nullptr};
    std::string fmp4HeaderUri_;     // 存XMAP下载链接
    std::shared_ptr<Downloader> downloaderHeader_;
    DataSaveFunc dataSaveHeader_;
    std::atomic<bool> isHeaderReady_ {false};
    std::atomic<bool> isPureByteRange_ {false};
    uint32_t downloadHeaderLen_ {0};
    uint32_t fmp4HeaderLen {0};
    std::shared_ptr<DownloadRequest> downloadHeaderRequest_;
    int64_t offset_ {0};
    int64_t length_ {0};
    StatusCallbackFunc monitorStatusCallback_;
    ConditionVariable sleepCond_ {};
    Mutex sleepMutex_ {};
    Mutex headerMutex_ {};
    std::shared_ptr<DownloadMetricsInfo> downloadCallback_ {nullptr};
    std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader_ {nullptr};
    uint64_t keyIndex_ {0};
    std::unordered_map<uint64_t, KeyInfo> keyInfos_;
    std::shared_mutex keyMutex_;
    uint64_t sessionKeyIndex_ {0};
    bool isSessionKey_ {false};
    uint64_t totalKeyIndex_ {0};
    std::list<std::shared_ptr<DateRange>> dateRanges_;
    std::string currentProgramDateTime_;
};

struct M3U8Media {
    M3U8Media(const std::string &name, const std::string &uri, std::shared_ptr<M3U8> m3u8);
    M3U8MediaType type_ {M3U8MediaType::M3U8_MEDIA_TYPE_INVALID};
    std::string groupID_;
    std::string name_;
    std::string lang_;
    std::string uri_;
    std::string originCodec_;
    std::string channels_;
    std::string instreamId_;
    std::string characteristics_;
    bool isDefault_ {false};
    bool autoSelect_ {false};
    bool forced_ {false};
    std::shared_ptr<M3U8> m3u8_ {nullptr};
    uint32_t streamId_ {0};
    uint64_t sessionKeyIndex_ {0};
};

struct M3U8VariantStream {
    M3U8VariantStream(const std::string &name, const std::string &uri, std::shared_ptr<M3U8> m3u8);
    std::string name_;
    std::string uri_;
    std::string codecs_;
    std::string audio_;
    std::string subtitles_;
    uint64_t bandWidth_ {};
    uint64_t frameRate_ {0};
    int programID_ {};
    int width_ {};
    int height_ {};
    bool iframe_ {false};
    std::shared_ptr<M3U8> m3u8_;
    std::list<std::shared_ptr<M3U8Media>> audioMedia_;
    std::list<std::shared_ptr<M3U8Media>> subtitlesMedia_;
    uint32_t streamId_ {0};
    std::shared_ptr<M3U8Media> defaultAudio_;
    std::shared_ptr<M3U8Media> defaultSubtitles_;
    bool isVideo_ {false};
    bool isSimple_ {false};
    uint64_t sessionKeyIndex_ {0};
};

struct M3U8MasterPlaylist {
    M3U8MasterPlaylist(const std::string& playList, const std::string& uri, uint32_t initResolution = 0,
        const std::map<std::string, std::string>& httpHeader = std::map<std::string, std::string>(),
        StatusCallbackFunc statusCallback = [](DownloadStatus, std::shared_ptr<Downloader>&,
        std::shared_ptr<DownloadRequest>&) {});
    ~M3U8MasterPlaylist();
    void SetSourceloader(std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader);
    void StartParsing();
    void UpdateMediaPlaylist();
    void UpdateMasterPlaylist();
    void ParseMediaStreamInfo(std::shared_ptr<Tag>& tag);
    std::shared_ptr<M3U8Media> BuildMediaFromUriAttribute(const std::shared_ptr<AttributesTag>& item,
        const std::shared_ptr<Attribute>& uriAttribute);
    void ParseMediaStreamAttributes(const std::shared_ptr<AttributesTag>& item,
        const std::shared_ptr<M3U8Media>& media);
    void AppendMediaByType(const std::shared_ptr<M3U8Media>& media);
    void ParseStart(std::shared_ptr<Tag> &tag);
    void GetDefaultMedieStream(std::shared_ptr<M3U8VariantStream>& videoStream, std::string mediaType);
    void BindVideoMedia(std::string mediaType);
    void DownloadSessionKey(std::shared_ptr<Tag>& tag);
    void CreateVariantStream(const std::shared_ptr<Tag>& tag);
    void ChooseStreamByResolution();
    void ChooseStreamByStream(int32_t streamId);
    bool IsNearToInitResolution(const std::shared_ptr<M3U8VariantStream> &choosedStream,
    const std::shared_ptr<M3U8VariantStream> &currentStream);
    uint32_t GetResolutionDelta(uint32_t width, uint32_t height);
    void SetInterruptState(bool isInterruptNeeded);
    bool IsVideoStream(const std::string& codecs);
    std::string GetCodec(StreamType type, const std::string& codecs);
    std::string GetMimeType(const std::string& codecs);
    void ProcessAllTags(std::list<std::shared_ptr<Tag>>& tags);
    void ProcessStreamInfoTag(std::shared_ptr<Tag> tag);
    void SetDownloadCallback(const std::shared_ptr<DownloadMetricsInfo> &callback);
    void ParseAttributes(const std::shared_ptr<AttributesTag>& item, std::shared_ptr<M3U8VariantStream>& stream);
    std::list<std::shared_ptr<M3U8VariantStream>> variants_;
    std::shared_ptr<M3U8VariantStream> defaultVariant_;
    std::shared_ptr<M3U8VariantStream> firstVideoStream_;
    std::string uri_;
    std::string playList_;
    std::unordered_map<std::string, std::string> tagMasterMap_;
    uint64_t duration_ {0};  // nanoseconds
    int64_t timeOffset_ {0};  // nanoseconds (EXT-X-START TIME-OFFSET, may be negative)
    bool precise_ {false};
    bool isStart_ {false};
    std::atomic<bool> isSimple_ {false};
    std::atomic<bool> bLive_ {false};
    bool isDecryptAble_ { false };
    std::atomic<bool> isDecryptKeyReady_ {false};
    uint8_t iv_[16] { 0 };
    uint8_t key_[16] { 0 };
    size_t keyLen_ { 0 };
    std::atomic<bool> hasExplicitIv_ {false};
    std::atomic<bool> isParseSuccess_ {true};
    bool hasDiscontinuity_ {false};
    std::vector<uint64_t> segmentOffsets_;  // nanoseconds
    std::map<std::string, std::string> httpHeader_ {};
    uint32_t initResolution_ {0};
    std::atomic<bool> isInterruptNeeded_{false};
    std::atomic<bool> isFmp4_ {false};
    std::atomic<bool> isPureByteRange_ {false};
    uint32_t defaultStreamId_ {0};
    StatusCallbackFunc monitorStatusCallback_;
    std::shared_ptr<DownloadMetricsInfo> downloadCallback_ {nullptr};
    std::list<std::shared_ptr<M3U8Media>> audioList_;
    std::list<std::shared_ptr<M3U8Media>> subtitlesList_;
    std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader_ {nullptr};
    uint64_t sessionKeyIndex_ {0};
    uint64_t totalKeyIndex_ {0};
};
}
}
}
}
#endif
