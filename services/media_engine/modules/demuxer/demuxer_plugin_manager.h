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

#ifndef DEMUXER_PLUGIN_MANAGER_H
#define DEMUXER_PLUGIN_MANAGER_H

#include <atomic>
#include <limits>
#include <string>
#include <shared_mutex>

#include "avcodec_common.h"
#include "buffer/avbuffer.h"
#include "common/media_source.h"
#include "demuxer/type_finder.h"
#include "filter/filter.h"
#include "meta/media_types.h"
#include "osal/task/task.h"
#include "plugin/plugin_base.h"
#include "plugin/plugin_info.h"
#include "plugin/plugin_time.h"
#include "plugin/demuxer_plugin.h"
#include "source/source.h"
#include "osal/task/mutex.h"
#include "osal/task/condition_variable.h"
#include "demuxer_types.h"

namespace OHOS {
namespace Media {

class BaseStreamDemuxer;

class DataSourceImpl : public Plugins::DataSource {
public:
    explicit DataSourceImpl(const std::shared_ptr<BaseStreamDemuxer>& stream, int32_t streamID);
    ~DataSourceImpl() override = default;
    Status ReadAt(int64_t offset, std::shared_ptr<Buffer>& buffer, size_t expectedLen) override;
    Status GetSize(uint64_t& size) override;
    Plugins::Seekable GetSeekable() override;
    Status SetStreamID(int32_t streamID);
    int32_t GetStreamID() override;
    bool IsDash() override;
    void SetIsDash(bool flag);
private:
    bool IsOffsetValid(int64_t offset) const;
private:
    std::shared_ptr<BaseStreamDemuxer> stream_;
    int32_t streamID_;
    bool isDash_ = false;
    std::mutex readMutex_;
};

class MediaStreamInfo {
public:
    int32_t streamID = -1;
    bool activated = false;
    Plugins::StreamType type;
    uint64_t sniffSize;
    uint32_t bitRate;
    std::string pluginName = "";
    std::shared_ptr<Plugins::DemuxerPlugin> plugin = nullptr;
    std::shared_ptr<DataSourceImpl> dataSource = nullptr;
    // shared_ptr keeps MediaStreamInfo copy-assignable (unittests assign map entries); copies share the lock.
    std::shared_ptr<std::shared_mutex> streamMediaInfoMutex = std::make_shared<std::shared_mutex>();
    Plugins::MediaInfo mediaInfo;   // dash中每个streamid只有一个track
};

class MediaTrackMap {
public:
    int32_t trackID = -1;
    int32_t streamID = -1;
    int32_t innerTrackIndex = -1;
};

class DemuxerPluginManager {
public:
    explicit DemuxerPluginManager();
    virtual ~DemuxerPluginManager();

    Status InitDefaultPlay(const std::vector<Plugins::StreamInfo>& streams);
    std::shared_ptr<Plugins::DemuxerPlugin> GetPluginByStreamID(int32_t streamID);
    void GetTrackInfoByStreamID(int32_t streamID, int32_t& trackId, int32_t& innerTrackId);
    void GetTrackInfoByStreamID(int32_t streamID, int32_t& trackId, int32_t& innerTrackId, TrackType type);
    
    int32_t GetTmpStreamIDByTrackID(int32_t trackId);
    int32_t GetTmpInnerTrackIDByTrackID(int32_t trackId);
    TrackType GetTmpTrackTypeByTrackID(int32_t trackId);
    void UpdateTempTrackMapInfo(int32_t oldTrackId, int32_t newTrackId, int32_t newInnerTrackIndex);
    void UpdateTempTrackMapByStreamId(int32_t oldTrackId, int32_t newStreamId, TrackType type);
    void DeleteTempTrackMapInfo(int32_t oldTrackId);

    int32_t GetInnerTrackIDByTrackID(int32_t trackId);
    Plugins::StreamType GetStreamTypeByTrackID(int32_t trackId);
    int32_t GetStreamIDByTrackID(int32_t trackId);
    int32_t GetStreamIDByTrackType(TrackType type);
    int32_t GetStreamDemuxerNewStreamID(TrackType trackType, std::shared_ptr<BaseStreamDemuxer> streamDemuxer);
    
    TrackType GetTrackTypeByTrackID(int32_t trackID);

    Status SetReadTimeoutForInitSeek(int64_t timeoutMs);
    Status LoadCurrentAllPlugin(std::shared_ptr<BaseStreamDemuxer> streamDemuxer, MediaInfo& mediaInfo);
    Status LoadCurrentSubtitlePlugin(std::shared_ptr<BaseStreamDemuxer> streamDemuxer,
        Plugins::MediaInfo& mediaInfo);
    Status LoadDemuxerPlugin(int32_t streamID, std::shared_ptr<BaseStreamDemuxer> streamDemuxer);
    Status Reset();
    Status Start();
    Status Pause();
    Status Stop();
    Status Flush();
    Status SeekTo(int64_t seekTime, Plugins::SeekMode mode, int64_t& realSeekTime);
    Status SeekToStart(int64_t seekTime, int64_t& realSeekTime);
    Status SeekToKeyFrame(int64_t seekTime, Plugins::SeekMode mode,
        int64_t& realSeekTime, DemuxerCallerType callerType);
    Status SeekToFrameByDts(int32_t streamID, int32_t trackId, int64_t seekTime, Plugins::SeekMode mode,
        int64_t& realSeekTime);
    int32_t GetStreamID(int32_t trackId);
    int32_t GetInnerTrackID(int32_t trackId);
    inline bool IsDash() const
    {
        return isDash_;
    }
    bool IsSubtitle() const;
    Status StopPlugin(int32_t streamId, std::shared_ptr<BaseStreamDemuxer> streamDemuxer);
    Status StartPlugin(int32_t streamId, std::shared_ptr<BaseStreamDemuxer> streamDemuxer);
    Status RebootPlugin(int32_t streamId, TrackType trackType, std::shared_ptr<BaseStreamDemuxer> streamDemuxer,
        bool& isRebooted);
    Status StartAllPlugin(std::shared_ptr<BaseStreamDemuxer> streamDemuxer);
    Status StopAllPlugin();
    Status UpdateDefaultStreamID(Plugins::MediaInfo& mediaInfo, Plugins::StreamType type, int32_t newStreamID);
    Status SingleStreamSeekTo(int64_t seekTime, Plugins::SeekMode mode, int32_t streamID, int64_t& realSeekTime);

    std::shared_ptr<Meta> GetUserMeta();
    uint32_t GetCurrentBitRate();
    size_t GetStreamCount() const;
    void SetResetEosStatus(bool flag);
    void SetInterruptState(bool isInterruptNeeded);
    bool CheckTrackIsActive(int32_t trackId);
    int32_t AddExternalSubtitle();
    Status localSubtitleSeekTo(int64_t seekTime);
    Status localSubtitleSeekToStart(int64_t seekTime);
    void NotifyInitialBufferingEnd(bool isInitialBufferingSucc);
    void SetApiVersion(int32_t apiVersion);
    void SetIsHlsFmp4(bool isHlsFmp4);
    bool GetPluginName(std::string& pluginName);
    void SetPlayerMode(bool isPlayerMode);
    int32_t GetTmpTrackIdByTrackId(int32_t trackId);
    Plugins::MediaInfo GetMediaInfo();

private:
    bool CreatePlugin(std::string pluginName, int32_t id);
    Status InitPlugin(std::shared_ptr<BaseStreamDemuxer> streamDemuxer, const std::string& pluginName, int32_t id);
    void MediaTypeFound(std::shared_ptr<BaseStreamDemuxer> streamDemuxer, const std::string& pluginName, int32_t id);
    void InitAudioTrack(const Plugins::StreamInfo& info);
    void InitVideoTrack(const Plugins::StreamInfo& info);
    void InitSubtitleTrack(const Plugins::StreamInfo& info);
    void AddMediaInfo(int32_t streamID, Plugins::MediaInfo& mediaInfo);
    static Status UpdateGeneralValue(int32_t trackCount, const Meta& format, Meta& formatNew);
    static Status AddGeneral(const MediaStreamInfo& info, Meta& formatNew);

    Status AddTrackMapInfo(int32_t streamID, int32_t trackIndex);
    Status UpdateMediaInfo(int32_t streamID);
    bool IsSubtitleMime(const std::string& mime);
    void WaitForInitialBufferingEnd(std::shared_ptr<BaseStreamDemuxer> streamDemuxer, int32_t offset, int32_t size);
private:
    std::map<int32_t, MediaStreamInfo> streamInfoMap_; // <streamId, MediaStreamInfo>
    std::map<int32_t, MediaTrackMap> trackInfoMap_;    // 保存所有的track信息，使用映射的trackID <trackId, MediaTrackMap>
    std::map<int32_t, MediaTrackMap> temp2TrackInfoMap_;     // 保存正在播放的track和tempTrackInfoMap_索引映射
    int32_t curVideoStreamID_ = -1;
    int32_t curAudioStreamID_ = -1;
    int32_t curSubTitleStreamID_ = -1;

    Plugins::MediaInfo curMediaInfo_;
    bool isDash_ = false;
    bool needResetEosStatus_ = false;
    FairMutex initialBufferingEndMutex_ {};
    std::atomic<bool> isInitialBufferingSucc_ = false;
    std::atomic<bool> isInitialBufferingNotified_ = false;
    ConditionVariable initialBufferingEndCond_;
    int32_t apiVersion_ {0};
    bool isHlsFmp4_ {false};
    std::string pluginName_ {};
    std::atomic<bool> isPlayerMode_ = false;
    std::atomic<int64_t> readTimeoutForInitSeekMs_ {-1};
    std::shared_mutex mediaInfoMutex_;
};
} // namespace Media
} // namespace OHOS
#endif // MEDIA_DEMUXER_H
