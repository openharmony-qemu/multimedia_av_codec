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
 
#ifndef HISTREAMER_HLS_SEG_MANAGER_H
#define HISTREAMER_HLS_SEG_MANAGER_H

#include <mutex>
#include <atomic>
#include <shared_mutex>
#include <thread>
#include <unistd.h>
#include <utility>
#include <unordered_map>
#include "avcodec_dfx_component.h"
#include "playlist_downloader.h"
#include "av_common.h"
#include "download/downloader.h"
#include "media_downloader.h"
#include "openssl/aes.h"
#include "osal/task/task.h"
#include "osal/utils/ring_buffer.h"
#include "osal/utils/steady_clock.h"
#include "common/media_source.h"
#include "common/media_core.h"
#include "utils/aes_decryptor.h"
#include "utils/media_cached_buffer.h"
#include "utils/write_bitrate_caculator.h"
#include "osal/task/mutex.h"
#include "osal/task/condition_variable.h"
#include "download/download_metrics_info.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {

struct InfoIndexMap {
    std::map<std::string, PlayInfo> urlMap;
    std::map<uint32_t, std::string> writeMap;
    PlayInfo lastPlay;
};

struct HlsSegEvent {
    HlsSegmentType segType {HlsSegmentType::SEG_VIDEO};
    PluginEventType type;
    NetworkClientErrorCode networkError;
    BufferingInfoType bufferType;
    std::multimap<std::string, std::vector<uint8_t>> drmInfos;
    std::pair<int32_t, int32_t> videoSize;
    uint32_t bitRate;
    uint64_t cachedDuration;
    int percent;
    Format seekReadyInfo {};
    std::shared_ptr<MediaAVCodec::AVTimedMetaData> timedMetaData;
    std::string str;
};

using HlsSegmentBufferingCbFunc = std::function<void(HlsSegmentType, BufferingInfoType)>;
using HlsSegmentEventCbFunc = std::function<void(HlsSegEvent)>;
constexpr uint32_t CHUNK_SIZE = 16 * 1024;
class HlsMediaDownloader;
class HlsSegmentManager : public PlayListChangeCallback, public std::enable_shared_from_this<HlsSegmentManager> {
public:
    explicit HlsSegmentManager(int expectBufferDuration, bool userDefinedDuration,
        const std::map<std::string, std::string>& httpHeader = std::map<std::string, std::string>(),
        HlsSegmentType type = HlsSegmentType::SEG_VIDEO,
        std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader = nullptr);
    explicit HlsSegmentManager(std::string mimeType, HlsSegmentType type,
        const std::map<std::string, std::string>& httpHeader = std::map<std::string, std::string>());
    explicit HlsSegmentManager(const std::shared_ptr<HlsSegmentManager> &other, HlsSegmentType type);
    ~HlsSegmentManager() override;
    void Init();
    bool Open(const std::string& url, const std::map<std::string, std::string>& httpHeader);
    void Close(bool isAsync);
    void Pause();
    void Resume();
    Status Read(unsigned char* buff, ReadDataInfo& readDataInfo);
    bool SeekToTime(int64_t seekTime, SeekMode mode);
    void Clone(const std::shared_ptr<HlsSegmentManager> &other);
    void SetMasterReadyCallback(std::function<void(bool, bool)> cb);
    void SetStreamInfoReadyCallback(std::function<void()> cb);
    HlsSegmentType GetSegType(uint32_t streamId);

    size_t GetContentLength() const;
    int64_t GetDuration() const;
    std::pair<int64_t, bool> GetStartInfo() const;
    Seekable GetSeekable() const;
    std::vector<SeekRange> GetSeekableRanges() const;
    void SetCallback(const std::shared_ptr<Callback>& cb);
    void OnPlayListChanged(const std::vector<PlayInfo>& playList) override;
    void OnMasterReady(bool needAudioManager, bool needSubtitlesManager) override;
    void SetStatusCallback(StatusCallbackFunc cb);
    bool GetStartedStatus();
    std::vector<uint32_t> GetBitRates();
    bool SelectBitRate(uint32_t bitRate);
    void OnDrmInfoChanged(const std::multimap<std::string, std::vector<uint8_t>>& drmInfos) override;
    void OnTimedMetaDataChanged(const std::shared_ptr<MediaAVCodec::AVTimedMetaData> &metadata) override;
    void SetIsTriggerAutoMode(bool isAuto);
    void SetReadBlockingFlag(bool isReadBlockingAllowed);
    void SeekToTs(uint64_t seekTime, SeekMode mode);
    void PutRequestIntoDownloader(const PlayInfo& playInfo);
    int64_t RequestNewTs(uint64_t seekTime, SeekMode mode, uint64_t totalDuration,
        const PlayInfo& item, bool isLast);
    bool AdjustSeekStartPos(uint64_t seekTime, SeekMode mode, uint64_t totalDuration,
        bool isLast, PlayInfo& playInfo);
    void UpdateDownloadFinished(const std::string &url, const std::string& location);
    void NotifyBitrateChange(uint32_t bitRate);
    bool IsCurrentTsFinished();
    void AutoSelectBitrate(uint32_t bitRate);
    size_t GetTotalBufferSize();
    void SetInterruptState(bool isInterruptNeeded);
    void GetPlaybackInfo(PlaybackInfo& playbackInfo);
    void ReportBitrateStart(uint32_t bitRate);
    std::pair<int32_t, int32_t> GetDownloadRateAndSpeed();
    void GetDownloadInfo(DownloadInfo& downloadInfo);
    std::pair<int32_t, int32_t> GetDownloadInfo();
    void ReportVideoSizeChange();
    Status SetCurrentBitRate(int32_t bitRate, int32_t streamID);
    uint64_t GetBufferSize() const;
    bool GetPlayable();
    bool GetBufferingTimeOut();
    bool GetReadTimeOut(bool isDelay);
    void SetAppUid(int32_t appUid);
    size_t GetSegmentOffset();
    std::string GetCurUrl();
    bool GetHLSDiscontinuity();
    Status StopBufferring(bool isAppBackground);
    void WaitForBufferingEnd();
    void SetIsReportedErrorCode();
    void SetPlayStrategy(const std::shared_ptr<PlayStrategy>& playStrategy);
    bool SetInitialBufferSize(int32_t offset, int32_t size);
    void NotifyInitSuccess();
    uint64_t GetCachedDuration();
    Status GetStreamInfo(std::vector<StreamInfo>& streams, bool isUpdate = false);
    bool IsHlsFmp4();
    uint64_t GetMemorySize();
    uint64_t GetDownloadResumeThreshold();
    uint64_t GetDownloadThrottleThreshold();
    uint64_t GetsourceLoaderClearThreshold();
    void ClearChunksInLargeSegment();
    std::string GetContentType();
    bool IsHlsEnd();
    bool SelectMedia(int32_t streamId, HlsSegmentType mediaType);
    bool StartMediaDownload(int32_t streamId, HlsSegmentType mediaType);
    std::shared_ptr<StreamInfo> GetStreamInfoById(int32_t streamId);
    int32_t GetDefaultMediaStreamId(HlsSegmentType mediaType);
    void SetDemuxerState(int32_t streamId);
    void SetDownloadErrorState();
    void SetSegmentBufferingCallback(HlsSegmentBufferingCbFunc bufferingCbFunc);
    void SetSegmentAllCallback(HlsSegmentEventCbFunc segEventCallback);
    void SetDownloadCallback(const std::shared_ptr<DownloadMetricsInfo> &callback);
    void SetDefaultStreamId(int32_t &videoStreamId, int32_t &audioStreamId, int32_t &subTitleStreamId);
    // Inject an externally established Downloader to reuse the sniffer's RCP session.
    // Replaces the self-built downloader_ used for playlist downloads.
    void InjectDownloader(std::shared_ptr<Downloader> downloader);
    void SetSourceStatisticsDfx(std::shared_ptr<OHOS::MediaAVCodec::SourceStatisticsReportInfo> rpInfoPtr);

public:
    static constexpr size_t VIDEO_MIN_BUFFER_SIZE = 1 * 1024 * 1024;
    static constexpr size_t VIDEO_MAX_CACHE_BUFFER_SIZE = 4 * 1024 * 1024;
    static constexpr size_t AES_BLOCK_LEN = 16;
    static constexpr size_t AES_DECRYPT_COUNT = 16;
    static constexpr size_t AES_DECRYPT_LEN = AES_BLOCK_LEN * AES_DECRYPT_COUNT;
    static const std::map<HlsSegmentType, size_t> MIN_BUFFER_SIZE;
    static const std::map<HlsSegmentType, size_t> MAX_CACHE_BUFFER_SIZE;

private:
    void InitCacheWithDuration();
    void SaveHttpHeader(const std::map<std::string, std::string>& httpHeader);
    bool IsFragmentRepeatRequest(const std::string& url);
    void MarkFragmentDownloadStart(const std::string& url);
    void InitReadIndexOnFirstRequest();
    void UpdateTsStorageAndIndexMap(const std::string& url);
    uint32_t SaveData(uint8_t *data, uint32_t len, bool notBlock);
    // Bug12(#176): 锁内快照 cacheMediaBuffer_，与置换点互斥；纯只读，声明 const
    std::shared_ptr<CacheMediaChunkBufferImpl> GetCacheMediaBufferSnapshot() const;
    // Bug14: 锁内快照 backPlayList_，避免与 push_back/clear 并发的迭代器失效与撕裂读
    std::deque<PlayInfo> GetBackPlayListSnapshot() const;
    size_t GetBackPlayListSize() const;
    // Bug32: 锁内拷贝 httpHeader_，与 SaveHttpHeader 写入互斥
    std::map<std::string, std::string> GetHttpHeaderSnapshot() const;
    Status ReadDelegate(unsigned char* buff, ReadDataInfo& readDataInfo);
    void ReadCacheBuffer(unsigned char* buff, ReadDataInfo& readDataInfo);
    void HandleSpliceEnd(unsigned char* buff, ReadDataInfo& readDataInfo);
    uint32_t SaveEncryptData(uint8_t *data, uint32_t len, bool notBlock);
    uint32_t FillSingleBlock(uint8_t *&data, uint32_t &len);
    uint32_t DecryptDataLeft(uint8_t *&data, uint32_t &len, bool notBlock);
    uint32_t DecryptData(uint8_t *&data, uint32_t &len, bool notBlock);
    void ResetDecryptBuffer();
    void InitMediaDownloader();
    void DownloadRecordHistory(int64_t nowTime);
    void OnWriteCacheBuffer(uint32_t len);
    void OnReadBuffer(uint32_t len);
    double GetAveDownSpeed();
    uint64_t GetMinBuffer();
    void DownloadReport();
    void ReportDownloadSpeed();
    bool CheckRiseBufferSize();
    bool CheckPulldownBufferSize();

    void RiseBufferSize();
    void DownBufferSize();
    void ActiveAutoBufferSize();
    void InActiveAutoBufferSize();
    uint64_t TransferSizeToBitRate(int width);
    bool CheckReadStatus();
    Status CheckPlaylist(unsigned char* buff, ReadDataInfo& readDataInfo);
    bool CheckBreakCondition();
    uint32_t GetDecrptyRealLen(uint8_t* writeDataPoint, uint32_t waitLen, uint32_t writeLen);
    void ResetPlaylistCapacity(size_t size);
    void PlaylistBackup(const PlayInfo& fragment);
    void HandleCachedDuration();
    void UpdateWaterLineAbove();
    void CalculateBitRate(size_t fragmentSize, uint64_t duration);
    double CalculateCurrentDownloadSpeed();
    void UpdateCachedPercent(BufferingInfoType infoType);
    float GetCacheDuration(float ratio);
    void HandleFfmpegReadback(uint64_t ffmpegOffset);
    void SeekToTsForRead(uint32_t currentTsIndex);
    int64_t RequestNewTsForRead(const PlayInfo& item);
    void PushPlayInfo(PlayInfo playInfo);
    void PrepareToSeek();
    void SeekToTail();
    void InitRequestBookkeeping(const PlayInfo& playInfo);
    bool CheckDataIntegrity();
    uint32_t SaveCacheBufferData(uint8_t* data, uint32_t len, bool notBlock);
    uint32_t SaveCacheBufferDataNotblock(uint8_t* data, uint32_t len);
    bool ClearChunksOfFragment();
    uint64_t GetCrossTsBuffersize();
    bool IsCachedInitSizeReady(int32_t wantInitSize);
    bool CacheBufferFullLoop();
    bool IsNeedBufferForPlaying();
    bool CheckLoopTimeout(int64_t loopStartTime);
    void HandleSaveDataLoopContinue();
    bool ReadHeaderData(unsigned char* buff, ReadDataInfo& readDataInfo);
    void HandleSeekReady(int32_t streamId, int32_t isEos);
    void RemoveFmp4PaddingData(unsigned char* buff, ReadDataInfo& readDataInfo);
    uint64_t GetTotalTsBuffersize();
    bool IsPureByteRange();
    void SetDownloaderRequestCb(StatusCallbackFunc& statusCallback, DownloadDoneCbFunc& downloadDoneCallback);
    void SetType(HlsSegmentType type);
    bool CheckTsEndOrEos(ReadDataInfo& readDataInfo);
    void SetDownloadRequest(std::shared_ptr<DownloadRequest> downloadRequest);
    std::shared_ptr<DownloadRequest> GetDownloadRequest();
    bool CheckCanReadOneSeconds(uint64_t wantReadLength);
    void HandlePlayListChanged(const std::vector<PlayInfo>& playList);
    void UpdateAesDecryptor(const PlayInfo& playInfo);
    bool IsAllDownloadFinish();
    bool IsDownloadLastSplice();
    bool CheckLiveToVodEnd(); 
    bool CheckVodEnd(); 
    bool CheckLiveLastSegment();
    std::shared_ptr<AesDecryptor> GetAesDecryptor();
    void SetAesDecryptor(std::shared_ptr<AesDecryptor> aesDecryptor);
    std::vector<PlayInfo> SeekListHelper(bool isLive);
    void ConfigureAndDownload(const PlayInfo& playInfo, bool isRequestWholeFile, int64_t startTimePos,
        DownloadDoneCbFunc downloadDoneCallback);
    void EvictFragmentMapIfNeeded(std::map<std::string, bool>& fragmentMap, const std::string& tag);
    bool HandleBitrateSelectFragment(const PlayInfo& fragment);

private:
    uint64_t avcodecUniqueId_ = MediaAVCodec::AllocateUniqueId();
    HlsSegmentType type_ = HlsSegmentType::SEG_VIDEO;
    size_t minBufferSize_ = VIDEO_MIN_BUFFER_SIZE;
    size_t maxCacheBufferSize_ = VIDEO_MAX_CACHE_BUFFER_SIZE;
    size_t totalBufferSize_ {0};
    std::shared_ptr<Downloader> downloader_;
    std::shared_ptr<DownloadRequest> downloadRequest_;
    std::weak_ptr<Callback> callback_;
    DataSaveFunc dataSave_;
    StatusCallbackFunc statusCallback_;
    std::function<void(bool, bool)> masterReadyCallback_;
    std::function<void()> streamInfoReadyCallback_;
    bool isStreamInfoReported_ {false};
    bool startedPlayStatus_ {false};

    std::shared_ptr<PlayListDownloader> playlistDownloader_;

    std::shared_ptr<BlockingQueue<PlayInfo>> playList_;
    std::map<std::string, bool> fragmentDownloadStart;
    std::map<std::string, bool> fragmentPushed;
    std::mutex fragmentMapMutex_;
    std::deque<PlayInfo> backPlayList_;
    mutable std::mutex backPlayListMutex_;  // 保护 backPlayList_ 的读写（const 快照读 / push_back / clear）
    mutable std::mutex httpHeaderMutex_;  // 保护 httpHeader_ 的读写（const 读快照与 SaveHttpHeader 写入互斥）
    std::deque<PlayInfo> seekCandidates_;
    std::vector<PlayInfo> seekPlayList_;    // used in SeekToTs and RequestNewTs
    std::atomic<bool> isSelectingBitrate_ {false};
    bool isDownloadStarted_ {false};
    std::atomic<bool> lastPlaychanged_ {false};

    /* aes decrypt */
    std::shared_ptr<AesDecryptor> aesDecryptor_;
    uint8_t singleBlock_[AES_BLOCK_LEN] {};
    uint32_t singleBlockLen_ {};
    uint8_t decryptBuffer_[AES_DECRYPT_LEN] {};
    uint32_t decryptLen_ {};
    /* aes decrypt */

    uint64_t totalLen_ = 0;
    std::string curUrl_;
    std::atomic<uint32_t> writeTsIndex_ {0};
    bool isAutoSelectBitrate_ {false};
    uint64_t seekTime_ = 0;

    bool isReadFrame_ {false};
    bool isTimeOut_ {false};
    bool downloadErrorState_ {false};
    uint64_t bufferedDuration_ {0};
    uint64_t readBitrate_ {1 * 1024 * 1024}; // bps
    bool userDefinedBufferDuration_ {false};
    uint64_t expectDuration_ {0};
    bool autoBufferSize_ {true};
    uint64_t lastCheckTime_ {0};
    uint32_t recordCount_ {0};
    uint64_t lastRecordTime_ {0};
    std::atomic<bool> isInterruptNeeded_{false};

    uint64_t lastWriteTime_ {0};
    uint64_t lastWriteBit_ {0};
    SteadyClock steadyClock_;

    uint64_t totalBits_ {0};        // 总下载量

    uint64_t lastBits_ {0};         // 上一统计周期的总下载量

    uint64_t downloadDuringTime_ {0};    // 累计有效下载时长 ms

    uint64_t downloadBits_ {0};          // 累计有效时间内下载数据量 bit
    uint32_t changeBitRateCount_ {0};  // 设置码率次数
    int32_t seekFailedCount_ {0};   // seek失败次数
    int64_t openTime_ {0};
    int64_t playDelayTime_ {0};
    int64_t startDownloadTime_ {0};
    int32_t avgDownloadSpeed_ {0};
    bool isDownloadFinish_ {false};
    double avgSpeedSum_ {0};
    uint32_t recordSpeedCount_ {0};

    int64_t lastReportUsageTime_ {0};
    uint64_t dataUsage_ {0};

    struct RecordData {
        double downloadRate {0};
        uint64_t bufferDuring {0};
    };
    std::shared_ptr<RecordData> recordData_ {nullptr};
    std::map<std::string, std::string> httpHeader_ {};
    std::atomic<bool> isStopped = false;
    std::string mimeType_;
    size_t waterLineAbove_ {0};
    std::atomic<bool> isInterrupt_ {false};
    bool isFirstFrameArrived_ {false};
    std::atomic<bool> isSeekingFlag {false};
    std::atomic<bool> isSourceLoaderSeeking_ {false};
    Mutex switchMutex_ {};
    uint32_t lastRealLen_ {0};

    uint64_t lastReadCheckTime_ = 0;
    uint64_t readTotalBytes_ = 0;
    uint64_t readRecordDuringTime_ = 0;
    uint64_t totalDownloadDuringTime_ {0};
    int32_t currentBitRate_ {0};
    int32_t fragmentBitRate_ {0};
    uint64_t lastDurationReacord_ {0};
    uint64_t lastCachedSize_ {0};
    std::atomic<bool> isBufferingStart_ {false};
    // cacheMediaBuffer_ 会被 PrepareToSeek/InitCacheWithDuration 在控制线程置换，
    // 而 SaveData 写路径在 Downloader 线程读取：所有访问须持 cacheBufferMutex_，
    // 写路径通过 GetCacheMediaBufferSnapshot 取快照后使用，避免 TOCTOU/撕裂读
    mutable Mutex cacheBufferMutex_ {};
    std::shared_ptr<CacheMediaChunkBufferImpl> cacheMediaBuffer_;
    std::atomic<uint64_t> readOffset_ {0};
    std::atomic<uint64_t> writeOffset_ {0};
    std::map<uint32_t, std::pair<uint32_t, bool>> tsStorageInfo_ {};
    std::atomic<uint32_t> readTsIndex_ {0};
    std::atomic<bool> canWrite_ {true};
    uint64_t ffmpegOffset_ = 0;
    std::atomic<size_t> wantedReadLength_ {0};
    std::atomic<size_t> bufferingTime_ {0};
    std::atomic<size_t> readTime_ {0};
    FairMutex tsInfoMutex_ {};
    std::shared_ptr<WriteBitrateCaculator> writeBitrateCaculator_ {nullptr};

    FairMutex bufferingEndMutex_ {};
    ConditionVariable bufferingEndCond_;
    bool isReportedErrorCode_ {false};
    std::atomic<int32_t> expectOffset_ {-1};
    std::atomic<int32_t> initCacheSize_ {-1};
    Mutex initCacheMutex_ {};
    double bufferDurationForPlaying_ {0};
    uint64_t waterlineForPlaying_ {0};
    std::atomic<bool> isDemuxerInitSuccess_ {false};
    std::atomic<bool> isTimeoutErrorNotified_ {false};
	
    size_t timeoutInterval_ {0};
    std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader_ {nullptr};
    std::atomic<bool> isNeedResume_ {false};
    uint64_t cachedDuration_ {0};
    SteadyClock loopInterruptClock_;

    std::map<uint32_t, uint32_t> tsStreamIdInfo_ {};
    uint32_t curStreamId_ {0};
    std::atomic<bool> isNeedReadHeader_ {false};
    std::atomic<bool> isNeedResetOffset_ {false};
    uint64_t memorySize_ {0};

    int64_t seekStartTimePos_ {0};
    std::atomic<bool> isTsEnd_ {false};
    std::atomic<bool> notNeedReadBack_ {false};
    HlsSegmentEventCbFunc segEventCb_;
    HlsSegmentBufferingCbFunc bufferingCbFunc_;
    std::string masterString_;
    bool isEos_ {false};
    std::shared_mutex downloadRequestMutex_;

    std::mutex canReadMutex_;
    std::condition_variable canReadCond_;
    std::shared_ptr<DownloadMetricsInfo> downloadCallback_ {nullptr};
    InfoIndexMap InfoIndexMap_;
    std::mutex infoIndexMapMutex_;
    std::shared_ptr<OHOS::MediaAVCodec::SourceStatisticsReportInfo> reportInfo_ {nullptr};
    std::shared_mutex aesDecryptorMutex_;
    int64_t currentSequence_ {0};
    bool isSeekedFlag_ {false};
    mutable std::mutex seekCandidatesMutex_;
};
}
}
}
}
#endif