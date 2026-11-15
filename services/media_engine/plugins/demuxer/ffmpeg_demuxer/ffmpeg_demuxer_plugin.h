/*
 * Copyright (C) 2023-2026 Huawei Device Co., Ltd.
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

#ifndef FFMPEG_DEMUXER_PLUGIN_H
#define FFMPEG_DEMUXER_PLUGIN_H

#ifndef USE_FF_DEMUXER
#define USE_FF_DEMUXER
#endif

#include <atomic>
#include <vector>
#include <thread>
#include <map>
#include <queue>
#include <mutex>
#include <shared_mutex>
#include <list>
#include <set>
#include <unordered_map>
#include "buffer/avbuffer.h"
#include "plugin/demuxer_plugin.h"
#include "avpacket_memory.h"
#include "avpacket_wrapper.h"
#include "block_queue_pool.h"
#include "multi_stream_parser_manager.h"
#include "reference_parser_manager.h"
#include "meta/meta.h"
#include "qos.h"
#include "time_range_manager.h"

#ifdef __cplusplus
extern "C" {
#endif
#include "libavformat/avformat.h"
#include "libavformat/internal.h"
#include "libavcodec/avcodec.h"
#include "libavutil/dict.h"
#include "libavutil/opt.h"
#include "libavutil/parseutils.h"
#include "libavcodec/bsf.h"
#include "libavformat/demux.h"
#ifdef __cplusplus
}
#endif

namespace OHOS {
namespace Media {
namespace Plugins {
namespace Ffmpeg {
extern const std::vector<AVCodecID> g_streamContainedXPS;
constexpr uint64_t FILE_SIZE_THRESHOLD = 1ULL * 1024 * 1024 * 1024; // 1GB
constexpr uint32_t SOFT_LIMIT_MULTIPLIER = 2;
constexpr uint32_t HARD_LIMIT_MULTIPLIER = 4;
constexpr uint32_t SOFT_LIMIT_MIN = 20;
constexpr uint32_t HARD_LIMIT_MIN = 50;
constexpr uint64_t INVALID_READ_CONFIG_EPOCH = UINT64_MAX;
class FFmpegDemuxerPlugin : public DemuxerPlugin {
public:
    using CachePressureCallback = DemuxerPlugin::CachePressureCallback;

    explicit FFmpegDemuxerPlugin(std::string name);
    ~FFmpegDemuxerPlugin() override;
    Status Reset() override;
    Status Start() override;
    Status Stop() override;
    Status Flush() override;
    Status SetDataSource(const std::shared_ptr<DataSource>& source,
        const std::shared_ptr<Media::Meta>& configs = nullptr) override;
    /**
     * Judgment for VIDEO_HDR_TYPE:
     * 1. Only applicable to H.265 streams. This attribute is not included in non-H.265 streams.
     * 2. If COLOR_PRIMARIES or COLOR_MATRIX_COEFFICIENT is not BT2020, assign the value as NONE.
     * 3. If ITU_T_T35 type PREFIX_SEI is included:
     *    1) If COUNTRY_CODE is 0xB5 or 0x26, and PROVIDER_CODE is 0x04 and PROVIDER_ORIENTED_CODE is 0x05,
     *       assign the value as HDR_VIVID.
     *    2) If COUNTRY_CODE is 0xB5 and PROVIDER_CODE is 0x3C, assign the value as HDR10.
     * 4. If ITU_T_T35 is not included, check if there are special boxes in the file:
     *    1) If CUVV box exists, assign the value as HDR_VIVID.
     *    2) If DVCC, DVVC, or DVH1 box exists, assign the value as HDR10.
     * 5. If none of the above conditions are met, determine based on COLOR_TRANSFER_CHARACTERISTIC:
     *    1) If the transfer function is PQ, assign the value as HDR10.
     *    2) If the transfer function is HLG, assign the value as HLG.
     * 6. If none of the above conditions are satisfied, assign the value as NONE,
     *    which may indicate SDR or non-standard HDR.
     */
    Status GetMediaInfo(MediaInfo& mediaInfo) override;
    Status GetUserMeta(std::shared_ptr<Meta> meta) override;
    Status SelectTrack(uint32_t trackId) override;
    Status UnselectTrack(uint32_t trackId) override;
    Status SeekTo(int32_t trackId, int64_t seekTime, SeekMode mode, int64_t& realSeekTime) override;
    Status ReadSample(uint32_t trackId, std::shared_ptr<AVBuffer> sample) override;
    Status ReadSample(uint32_t trackId, std::shared_ptr<AVBuffer> sample, uint32_t timeout) override;
    Status ReadSampleZeroCopy(uint32_t trackId, std::shared_ptr<AVBuffer> sample, uint32_t timeout) override;
    Status GetNextSampleSize(uint32_t trackId, int32_t& size) override;
    Status GetNextSampleSize(uint32_t trackId, int32_t& size, uint32_t timeout) override;
    Status Pause() override;
    Status GetLastPTSByTrackId(uint32_t trackId, int64_t &lastPTS) override;
    Status GetDrmInfo(std::multimap<std::string, std::vector<uint8_t>>& drmInfo) override;
    void ResetEosStatus() override;
    bool IsRefParserSupported() override;
    Status ParserRefUpdatePos(int64_t timeStampMs, bool isForward = true) override;
    Status ParserRefInfo() override;
    Status GetFrameLayerInfo(std::shared_ptr<AVBuffer> videoSample, FrameLayerInfo &frameLayerInfo) override;
    Status GetFrameLayerInfo(uint32_t frameId, FrameLayerInfo &frameLayerInfo) override;
    Status GetGopLayerInfo(uint32_t gopId, GopLayerInfo &gopLayerInfo) override;
    Status GetIFramePos(std::vector<uint32_t> &IFramePos) override;
    Status Dts2FrameId(int64_t dts, uint32_t &frameId) override;
    Status SeekMs2FrameId(int64_t seekMs, uint32_t &frameId) override;
    Status FrameId2SeekMs(uint32_t frameId, int64_t &seekMs) override;
    Status GetIndexByRelativePresentationTimeUs(const uint32_t trackIndex,
        const uint64_t relativePresentationTimeUs, uint32_t &index) override;
    Status GetRelativePresentationTimeUsByIndex(const uint32_t trackIndex,
        const uint32_t index, uint64_t &relativePresentationTimeUs) override;
    void SetCacheLimit(uint32_t limitSize) override;
    Status GetCurrentCacheSize(uint32_t trackId, uint32_t& size) override;
    Status GetCurrentCacheFrameCount(uint32_t trackId, uint32_t& frameCount) override;
    bool GetProbeSize(int32_t &offset, int32_t &size) override;
    void SetInterruptState(bool isInterruptNeeded) override;
    Status SetDataSourceWithProbSize(const std::shared_ptr<DataSource>& source,
        const int32_t probSize) override;
    Status BoostReadThreadPriority() override;
    Status SetAVReadPacketStopState(bool state) override;
    Status SeekToStart() override;
    Status SeekToKeyFrame(int32_t trackId, int64_t seekTime,
        SeekMode mode, int64_t& realSeekTime, uint32_t timeoutMs) override;
    Status SeekToFrameByDts(int32_t trackId, int64_t seekTime,
        SeekMode mode, int64_t& realSeekTime, uint32_t timeoutMs) override;
    bool GetVideoTrack(int &trackIndex) const;
    bool GetAudioTrack(int &trackIndex) const;
    Status SeekToRmKeyFrame(int trackIndex, int64_t seekTime, int64_t ffTime, SeekMode mode, int64_t &realSeekTime);

    // cache pressure control
    Status SetCachePressureCallback(CachePressureCallback cb) override;
    Status SetTrackCacheLimit(uint32_t trackId, uint32_t limitBytes, uint32_t windowMs = 500) override;
    // set read timeout for init/seek, if dataSource keeps returning ERROR_AGAIN beyond timeout, will report error
    Status SetReadTimeoutForInitSeek(int64_t timeoutMs) override;
private:
    enum ThreadState : unsigned int {
        NOT_STARTED,
        WAITING,
        READING,
    };
   
    enum InvokerType : unsigned int {
        INVOKER_NONE = 0,
        INIT,
        FLUSH,
        READ,
        SEEK,
        DESTORY,
    };

    enum DumpMode : unsigned long {
        DUMP_NONE = 0,
        DUMP_READAT_INPUT = 0b001,
        DUMP_AVPACKET_OUTPUT = 0b010,
        DUMP_AVBUFFER_OUTPUT = 0b100,
    };
    enum IndexAndPTSConvertMode : unsigned int {
        GET_FIRST_PTS,
        INDEX_TO_RELATIVEPTS,
        RELATIVEPTS_TO_INDEX,
        GET_ALL_FRAME_PTS,
    };
    enum AVReadPacketStopState : unsigned int {
        UNSET = 0,
        TRUE,
        FALSE,
    };
    struct IOContext {
        std::shared_ptr<DataSource> dataSource {nullptr};
        int64_t offset {0};
        uint64_t fileSize {0};
        bool eos {false};
        std::atomic<bool> retry {false};
        uint64_t initDownloadDataSize {0};
        std::atomic<bool> initCompleted {false};
        DumpMode dumpMode {DUMP_NONE};
        bool isLimit {false};
        bool isLimitType {false};
        int32_t sizeLimit {0};
        int32_t readSizeCnt {0};
        std::atomic<bool> initErrorAgain {false};
        std::mutex invokerTypeMutex;
        std::atomic<InvokerType> invokerType {INVOKER_NONE};
        std::atomic<bool> readCbReady {false};
        std::atomic<AVReadPacketStopState> avReadPacketStopState {UNSET};
        std::atomic<int64_t> readStartTimeMs {0};
        std::atomic<int64_t> readTimeoutMs {0};
    };

    static bool IsReadTimeoutExpired(IOContext* ioContext);

    // Snapshot of the AVStream fields needed at runtime, built in SetDataSource so
    // other threads can read stream metadata without touching FFmpeg structs directly.
    struct AVStreamSnapshot {
        bool valid {false};
        AVCodecID codecId {AV_CODEC_ID_NONE};
        AVMediaType codecType {AVMEDIA_TYPE_UNKNOWN};
        AVRational timeBase {0, 1};
        int32_t sampleRate {0};
        int32_t frameSize {0};
        int32_t channels {0};
        int32_t blockAlign {0};
        int32_t bitsPerCodedSample {0};
        int64_t bitRate {0};
        uint32_t codecTag {0};
        int32_t extradataSize {0};
        int64_t startTime {AV_NOPTS_VALUE};
        bool needCombineFrame {false};
        bool isVideo {false};
        bool isAudio {false};
    };

    bool SelectedVideo();
    bool NeedDropAfterSeek(uint32_t trackId, int64_t pts);
    std::atomic<int64_t> seekTime_ = AV_NOPTS_VALUE;
    std::atomic<SeekMode> seekMode_ = SeekMode::SEEK_NEXT_SYNC;
    void ConvertCsdToAnnexb(const AVStream& avStream, Meta &format);
    int64_t GetFileDuration(const AVFormatContext& avFormatContext);
    int64_t GetStreamDuration(const AVStream& avStream);

    bool FrameReady(Status ret);
    int SelectSeekTrack() const;
    Status CheckSeekParams(int64_t seekTime, SeekMode mode) const;
    bool SyncSeekThread();
    Status DoSeekInternal(int trackIndex, int64_t seekTime, int64_t ffTime, SeekMode mode, int64_t& realSeekTime);
    bool IsUseFirstFrameDts(int trackIndex, int64_t seekTime);
    void GetStreamInitialParams();
    void SetStreamInitialParams(uint32_t trackId, Meta &format);

    static int AVReadPacket(void* opaque, uint8_t* buf, int bufSize);
    static int HandleReadOK(IOContext* ioContext, int dataSize);
    static int HandleReadAgain(IOContext* ioContext, int dataSize, int& tryCount);
    static int HandleNonReadAgain(IOContext* ioContext, int& tryCount);
    static int HandleReadEOS(IOContext* ioContext);
    static int HandleReadError(int result);
    static void UpdateInitDownloadData(IOContext* ioContext, int dataSize);
    static void UpdateReadSizeCnt(IOContext* ioContext, int dataSize);
    static int AVWritePacket(void* opaque, const uint8_t* buf, int bufSize);
    static int64_t AVSeek(void* opaque, int64_t offset, int whence);
    AVIOContext* AllocAVIOContext(int flags, IOContext *ioContext);
    std::shared_ptr<AVFormatContext> InitAVFormatContext(IOContext *ioContext);
    static int CheckContextIsValid(void* opaque, int &bufSize);
    void NotifyInitializationCompleted();
    void PrepareSetDataSourceContext();
    Status InitInputFormatContext();

    void InitParser();
    void InitBitStreamContext(const AVStream& avStream);
    Status ConvertAvcToAnnexb(AVPacket& pkt);
    Status PushEOSToAllCache();
    bool TrackIsSelected(const uint32_t trackId);
    bool TrackIsSelectedLocked(const uint32_t trackId) const;
    Status HandleReadFrameResult(int ffmpegRet);
    Status ReadPacketToCacheQueue(const uint32_t readId);
    Status AddPacketToCacheQueue(AVPacketWrapperPtr pkt, bool requireSelectedTrack = false,
        uint64_t expectedReadConfigEpoch = INVALID_READ_CONFIG_EPOCH, bool* packetAccepted = nullptr);
    Status CachePacketLocked(AVPacketWrapperPtr pktWrapper, int32_t trackId, uint32_t& cacheBytes);
    Status SetDrmCencInfo(std::shared_ptr<AVBuffer> sample, std::shared_ptr<SamplePacket> samplePacket);
    void WriteBufferAttr(std::shared_ptr<AVBuffer> sample, std::shared_ptr<SamplePacket> samplePacket);
    Status BufferIsValid(std::shared_ptr<AVBuffer> sample, std::shared_ptr<SamplePacket> samplePacket);
    Status ConvertAVPacketToSample(std::shared_ptr<AVBuffer> sample, std::shared_ptr<SamplePacket> samplePacket);
    Status ConvertAVPacketToSampleMemory(std::shared_ptr<AVBuffer> sample, std::shared_ptr<SamplePacket> samplePacket);
    Status PreparePacketForConversion(std::shared_ptr<AVBuffer> sample, std::shared_ptr<SamplePacket> samplePacket,
        AVPacketWrapperPtr& tempPktWrapper, bool& combined);
    Status PrepareBufferMetadata(std::shared_ptr<AVBuffer> sample, std::shared_ptr<SamplePacket> samplePacket,
        AVPacketWrapperPtr tempPktWrapper, uint32_t& copySize);
    Status WritePacketDataAndUpdateInfo(std::shared_ptr<AVBuffer> sample, std::shared_ptr<SamplePacket> samplePacket,
        AVPacketWrapperPtr tempPktWrapper, uint32_t copySize, bool combined);
    Status ConvertToAnnexbAndUpdateSample(std::shared_ptr<AVBuffer> sample,
        std::shared_ptr<SamplePacket> samplePacket, AVPacketWrapperPtr& tempPktWrapper);
    Status SkipPacketAfterPacketConvertError(uint32_t trackId, const std::shared_ptr<SamplePacket>& samplePacket,
        bool popSample, bool restoreCacheInfo);
    Status ConvertPacketToAnnexbByCodec(std::shared_ptr<AVBuffer> sample, AVPacket& pkt,
        std::shared_ptr<SamplePacket> dstSamplePacket, AVCodecID codecId);
    Status ConvertPacketToAnnexb(std::shared_ptr<AVBuffer> sample, AVPacketWrapperPtr avpacketWrapper,
        std::shared_ptr<SamplePacket> dstSamplePacket);
    Status ConvertPacketToAnnexb(AVPacketWrapperPtr srcWrapper, std::shared_ptr<SamplePacket> samplePacket,
        AVPacketWrapperPtr& outWrapper);
    Status SetEosSample(std::shared_ptr<AVBuffer> sample, bool replaceMemory);
    Status WriteBuffer(std::shared_ptr<AVBuffer> outBuffer, const uint8_t *writeData, uint32_t writeSize);
    void ParseDrmInfo(const MetaDrmInfo *const metaDrmInfo, size_t drmInfoSize,
        std::multimap<std::string, std::vector<uint8_t>>& drmInfo);
    void UpdateCachedDrmInfoFromStream(AVStream* avStream);
    bool NeedCombineFrame(uint32_t trackId);
    bool SupplementAudioTimestampIfNeeded(std::shared_ptr<AVBuffer> sample, const AVPacket &firstPkt,
        const AVStreamSnapshot &snapshot, uint32_t trackIndex);
    bool SupplementAudioDurationIfNeeded(std::shared_ptr<AVBuffer> sample, const AVPacket &firstPkt,
        const AVStreamSnapshot &snapshot);
    bool SupplementAudioPtsDtsIfNeeded(std::shared_ptr<AVBuffer> sample, const AVPacket &firstPkt,
        const AVStreamSnapshot &snapshot, uint32_t trackIndex);
    static int32_t GetFrameSamplesFromFFmpeg(const AVStreamSnapshot &snapshot, int32_t pktSize);
    static int32_t GetAacFrameSamplesFromAdts(const AVPacket &pkt);
    AVPacketWrapperPtr CombinePackets(std::shared_ptr<SamplePacket> samplePacket);
    Status ConvertHevcToAnnexb(AVPacket& pkt, std::shared_ptr<SamplePacket> samplePacket);
    Status ConvertVvcToAnnexb(AVPacket& pkt, std::shared_ptr<SamplePacket> samplePacket);
    
    struct ConvertToAnnexbParams {
        std::shared_ptr<SamplePacket> samplePacket {nullptr};
        uint8_t *outBuffer {nullptr};
        int32_t outBufferSize {0};
        int32_t &outDataSize;
        uint8_t *sideData {nullptr};
        size_t sideDataSize {0};

        // 构造函数，用于初始化引用成员
        explicit ConvertToAnnexbParams(int32_t &outSizeRef) : outDataSize(outSizeRef) {}
    };
    Status ConvertHevcToAnnexb(AVPacket& pkt, const ConvertToAnnexbParams &params);
    Status ConvertVvcToAnnexb(AVPacket& pkt, const ConvertToAnnexbParams &params);
    Status ConvertPacketToAnnexbWithParser(AVPacket* srcAVPacket, std::shared_ptr<SamplePacket> samplePacket,
        AVPacketWrapperPtr& outWrapper, const AVStreamSnapshot* snapshot);
    bool HasCodecParameters();
    Status GetMediaInfo();
    void ResetParam();
    void UpdateStreamSnapshots();
    const AVStreamSnapshot* GetStreamSnapshot(uint32_t trackId) const;
    AVStreamSnapshot* GetStreamSnapshotForUpdate(uint32_t trackId);

    bool WebvttPktProcess(AVPacket *pkt);
    bool IsWebvttMP4(const AVStream *avStream);
    bool IsLessMaxReferenceParserFrames(uint32_t trackIndex);
    void WebvttMP4EOSProcess(const AVPacket *pkt);
    Status CheckCacheDataLimit(uint32_t trackId);

    Status GetPresentationTimeUsFromFfmpegMOV(IndexAndPTSConvertMode mode,
        uint32_t trackIndex, int64_t absolutePTS, uint32_t index);
    Status PTSAndIndexConvertSttsAndCttsProcess(IndexAndPTSConvertMode mode,
        const AVStream* avStream, int64_t absolutePTS, uint32_t index);
    Status PTSAndIndexConvertOnlySttsProcess(IndexAndPTSConvertMode mode,
        const AVStream* avStream, int64_t absolutePTS, uint32_t index);
    struct PtsAndDtsConvertParam {
        const AVStream* avStream;
        int64_t dts;
        int64_t cttsDuration;
        int64_t globalOffset;
        int64_t pts;
        int64_t finalDts;
    };
    Status CalculatePtsAndDts(PtsAndDtsConvertParam& param);
    void InitPTSandIndexConvert();
    void IndexToRelativePTSProcess(int64_t pts, uint32_t index);
    void RelativePTSToIndexProcess(int64_t pts, int64_t absolutePTS);
    void PTSAndIndexConvertSwitchProcess(IndexAndPTSConvertMode mode,
        int64_t pts, int64_t absolutePTS, uint32_t index, int64_t dts);
    void ResetContext();
    int64_t absolutePTSIndexZero_ = INT64_MAX;
    std::priority_queue<int64_t> indexToRelativePTSMaxHeap_;
    uint32_t indexToRelativePTSFrameCount_ = 0;
    uint32_t relativePTSToIndexPosition_ = 0;
    int64_t relativePTSToIndexPTSMin_ = INT64_MAX;
    int64_t relativePTSToIndexPTSMax_ = INT64_MIN;
    int64_t relativePTSToIndexRightDiff_ = INT64_MAX;
    int64_t relativePTSToIndexLeftDiff_ = INT64_MAX;
    int64_t relativePTSToIndexTempDiff_ = INT64_MAX;
    Status InitIoContext();
    void InitIoContextInDemuxer(const std::shared_ptr<DataSource>& source);
    Status ParserRefInit();
    Status ParserRefInfoLoop(AVPacket *pkt, uint32_t curStreamId);
    Status UpdateParserGopId(int32_t iFramePosSize);
    Status SelectProGopId();
    void ParserBoxInfo();
    AVStream *GetVideoStream();

    std::mutex mutex_ {};
    std::shared_mutex sharedMutex_;
    // Read-thread paths use this mutex directly and must never acquire sharedMutex_ while holding it.
    // Lock order: never acquire selectedTrackMutex_ while holding a per-track mutex. Cache lifecycle
    // transitions only hold selectedTrackMutex_ and never take a per-track mutex.
    std::mutex selectedTrackMutex_;
    std::unordered_map<uint32_t, std::shared_ptr<std::mutex>> trackMtx_;
    Seekable seekable_;
    IOContext ioContext_;
    std::vector<uint32_t> selectedTrackIds_;
    FfmpegBlockQueuePool cacheQueue_;
    MediaInfo mediaInfo_;
    FileType fileType_ = FileType::UNKNOW;

    std::shared_ptr<AVInputFormat> pluginImpl_ {nullptr};
    std::shared_ptr<AVFormatContext> formatContext_ {nullptr};
    std::map<uint32_t, std::shared_ptr<AVBSFContext>> avbsfContexts_ {};
    std::vector<AVStreamSnapshot> streamSnapshots_;
    
    void UpdateReferenceIds();
    std::map<int32_t, std::vector<int32_t>> referenceIdsMap_ {};

    Status ParseVideoFirstFrames();
    Status ParseVideoFirstFramesFull();
    Status ProcessFullPacketFirstFrame(AVPacketWrapperPtr& pktWrapper, int32_t ffmpegRet, bool extraType);
    Status ParseVideoFirstFramesLimited();
    Status ConvertVideoExtraDataForParsers();
    Status ReadAndValidateLimitedPacket(AVPacketWrapperPtr& pktWrapper);
    Status ProcessLimitedPacketFirstFrame(AVPacketWrapperPtr& pktWrapper,
        bool extraType, int32_t trackId, AVStream *stream);
    bool CheckLimitedProbeExitConditions(bool hasVideoTrack, bool hasAudioTrack,
        uint32_t softLimit, uint32_t hardLimit);
    void MarkPendingTracksForFirstFrame();
    void SupplementFirstFrameIfPending(uint32_t trackId,
        const std::shared_ptr<SamplePacket>& samplePacket);
    void MaybeInitSeekCalibAfterRead(uint32_t trackId, AVPacket *pkt);
    Status WaitForCacheReady(uint32_t trackId);
    uint32_t CalculateRelevantTrackCount() const;
    uint32_t CalculateSoftLimit(uint32_t trackCount) const;
    uint32_t CalculateHardLimit(uint32_t trackCount) const;
    bool HasVideoTrack() const;
    bool HasAudioTrack() const;
    bool IsSyncFrame(AVStream *stream, AVPacket *pkt) const;
    bool AllVideoFirstFramesReady();
    bool AllSupportTrackFramesReady();
    Status SetVideoFirstFrame(AVPacketWrapperPtr pkt, bool isConvert = true);
    Status AccumulateXpsPkt(AVPacketWrapperPtr pkt);
    void AccumulateXpsPktRelease(uint32_t trackIndex);
    void AccumulateXpsPktReleaseAll();
    Status AccumulateXpsPktLocked(AVPacketWrapperPtr pkt);
    void AccumulateXpsPktReleaseLocked(uint32_t trackIndex);
    enum class AccumulateAction {
        ERROR,
        NOT_SUPPORT_TYPE,
        ACCUMULATE_COMPLETED,
        ACCUMULATE_NOT_COMPLETED,
    };
    AccumulateAction ProcessAccumulateXpsPkt(AVPacketWrapperPtr& pktWrapper,
        int ffmpegRet, Status& status);
    std::mutex accumulatePktMutex_ {};
    std::map<int32_t, AVPacketWrapperPtr> accumulatePktMap_ {};
    std::map<int32_t, bool> accumulatePktFinishMap_ {};
    bool VideoFirstFrameValid(uint32_t trackIndex);
    std::map<int32_t, AVPacketWrapperPtr> videoFirstFrameMap_ {};
    std::unordered_map<int32_t, int64_t> seekCalibMap_ {};
    uint32_t initReadFrameCount_ = 0;
    bool hasVideoFirstFrame_ = false;
    bool hasAudioFirstFrame_ = false;
    std::set<uint32_t> firstFramePendingTracks_ {};
    bool TrackIsChecked(const uint32_t trackId);
    std::vector<uint32_t> checkedTrackIds_ {};
    enum class CachePhase : uint8_t {
        BOOTSTRAP,
        RUNTIME,
    };
    void RetireBootstrapCaches();
    void RetireBootstrapCachesLocked();
    Status InvalidateCachesForDiscontinuity();
    CachePhase cachePhase_ {CachePhase::BOOTSTRAP};
    uint64_t readConfigEpoch_ {0};

    std::shared_ptr<MultiStreamParserManager> streamParsers_ {nullptr};

    void ParseHEVCMetadataInfo(const AVStream& avStream, Meta &format);
    void ProcessHevcFirstFrame(uint32_t trackId, AVStream* avStream, bool parserReady, bool firstFrameReady,
                               Meta &meta);
    void BuildTrackMeta(uint32_t trackId, AVStream* avStream);
    std::atomic<bool> parserState_ = true;
    IOContext parserRefIoContext_;
    std::shared_ptr<AVFormatContext> parserRefCtx_{nullptr};
    int parserRefIdx_ = -1;
    std::shared_mutex sharedReferenceParserMutex_;
    std::shared_ptr<ReferenceParserManager> referenceParser_{nullptr};
    int32_t parserCurGopId_ = 0;
    int64_t pendingSeekMsTime_ = -1;
    int64_t parserRefStartTime_ = -1;
    std::list<uint32_t> processingIFrame_;
    std::vector<uint32_t> IFramePos_;
    int64_t minPts_ = 0;
    std::unordered_map<int32_t, int64_t> trackMinPtsMap_;
    std::unordered_map<int32_t, int64_t> trackMinDtsMap_;
    std::mutex minTsMutex_;
    uint32_t ptsCnt_ = 0;
    bool isSdtpExist_ = false;
    std::mutex syncMutex_;
    bool updatePosIsForward_ = true;
    bool isInit_ = false;
    uint32_t cachelimitSize_ = 0;
    bool outOfLimit_ = false;
    bool setLimitByUser = false;
    std::atomic<bool> isInterruptNeeded_{false};
    // cache pressure control
    void MaybeNotifyCachePressure(uint32_t trackId, uint32_t cacheBytes);
    int64_t NowMs() const;
    CachePressureCallback cachePressureCb_{nullptr};
    std::unordered_map<uint32_t, uint32_t> trackCacheLimitMap_; // per track bytes limit
    std::unordered_map<uint32_t, uint32_t> trackThrottleWindowMs_;
    std::unordered_map<uint32_t, int64_t> trackLastNotifyMs_;
    std::mutex cachePressureMutex_;

    // dfx
    struct TrackDfxInfo {
        int frameIndex = 0; // for each track
        int64_t lastPts {AV_NOPTS_VALUE};
        int64_t lastPos {0};
        int64_t lastDuration {0};
        bool dumpFirstInfo = false;
    };
    enum Stage : int32_t {
        FIRST_READ = 0,
        FILE_END   = 1,
    };
    void UpdateLastPacketInfo(int32_t trackId, int64_t pts, int64_t pos, int64_t duration);
    void DumpPacketInfo(int32_t trackId, Stage stage);
    struct DumpParam {
        DumpMode mode;
        uint8_t* buf;
        int trackId;
        int64_t offset;
        int size;
        int index;
        int64_t pts;
        int64_t pos;
    };
    std::unordered_map<int, TrackDfxInfo> trackDfxInfoMap_;
    DumpMode dumpMode_ {DUMP_NONE};
    static std::atomic<int> readatIndex_;
    int avpacketIndex_ {0};

    static void Dump(const DumpParam &dumpParam);

    std::map<int64_t, int64_t> pts2DtsMap_;
    std::unordered_map<int32_t, int64_t> iFramePtsMap_;
    Status GetGopIdFromSeekPos(int64_t seekMs, int32_t &gopId);
    Status ParserRefCheckVideoValid(const AVStream *videoStream);
    bool IsMultiVideoTrack();
    int AVReadFrameLimit(AVPacket *pkt);
    Status SetAVReadFrameLimit();
    void SetAVReadFrameLimitDefault();
    bool Mp4CheckKeyFrame(AVStream* stream);

    Status WaitForLoop(const uint32_t trackId, const uint32_t timeout);
    Status GetSampleSizeFromCache(uint32_t trackId, const std::shared_ptr<SamplePacket>& samplePacket, int32_t& size);
    bool ShouldWaitForRead(uint32_t trackId);
    void PrepareAsyncRead(uint32_t trackId);
    void FFmpegReadLoop();
    bool NeedWaitForRead(uint32_t trackId);
    void HandleReadWait();
    bool EnsurePacketAllocated(AVPacketWrapperPtr& pktWrapper);
    bool ReadAndProcessFrame(AVPacketWrapperPtr& pktWrapper);
    bool HandleAVPacketNormal(AVPacketWrapperPtr& pktWrapper, uint64_t readConfigEpoch);
    void HandleAVPacketEndOfStream(AVPacketWrapperPtr& pktWrapper);
    void HandleAVPacketReadError(AVPacketWrapperPtr& pktWrapper, int ffmpegRet);
    bool ReadOnePacketAndProcessWebVTT(AVPacketWrapperPtr& pktWrapper);
    void ReleaseFFmpegReadLoop();
    std::unique_ptr<std::thread> readThread_ {nullptr};
    std::condition_variable readLoopCv_;
    static std::condition_variable readCbCv_;
    std::condition_variable readCacheCv_;
    static std::mutex readPacketMutex_;
    std::mutex getNextSampleMutex_;
    std::mutex readSampleMutex_;
    std::mutex fFmpegReadLoopMutex_;
    std::atomic<uint32_t> trackId_ {0};
    std::atomic<ThreadState> threadState_ {ThreadState::NOT_STARTED};
    std::atomic<Status> readLoopStatus_ = {Status::OK};
    std::atomic<bool> isPauseReadPacket_ = false;

    enum class ReadMode : uint32_t {
        NONE = 0,
        SYNC = 1U << 0,
        ASYNC = 1U << 1,
    };

    static constexpr uint32_t ReadModeToFlags(ReadMode mode)
    {
        return static_cast<uint32_t>(mode);
    }
    std::atomic<uint32_t> readModeFlags_ {0};
    std::mutex seekWaitMutex_;
    std::condition_variable seekWaitCv_;
    std::atomic<bool> threadReady_ {false};
    std::atomic<bool> isWaitingForReadThread_ {false};
    std::unordered_map<uint32_t, Meta> streamInitialParam_;

    std::atomic<bool> isAsyncReadThreadPrioritySet_ = false;
    void UpdateAsyncReadThreadPriority();

    // DRM info cache to avoid race condition in async mode
    std::multimap<std::string, std::vector<uint8_t>> cachedDrmInfo_;
    std::mutex cachedDrmInfoMutex_;
    std::atomic<bool> drmInfoCached_ {false};

    struct MinTsPacketInfo {
        bool isInit = false;
        bool isUpd = false;
        int32_t streamIndex = -1;
        int64_t minPts = AV_NOPTS_VALUE;
        int64_t minDts = AV_NOPTS_VALUE;
    };
    MinTsPacketInfo minTsPktInfo_ {};
    Status GetFileFirstPacket();
    void InitMinTsPacketInfo(AVPacket *pkt);
    void UpdMinTsPacketInfo(AVPacket *pkt);
    void RecordTrackMinTs(AVPacket *pkt);
    Status CalculateGlobalOffset(const AVStream* avStream, int64_t rawFirstPts, int64_t& globalOffset);
    bool IsSkipGetMinTsPktInfo();
    Status SeekToStartInternal();
    int RMSeekToStart();

    int AVSeekFrameLock(int idx, int64_t timestamp, int flags);
    TimeRangeManager timeRangeManager_;
    Status ReadUntilKeyFrame(AVPacketWrapperPtr pkt, int trackIndex,
        TimeoutGuard &timeoutGuard, TimeRange &readRange);
    Status SeekToKeyFrameCheckParam(int64_t seekTime, SeekMode mode,
        int32_t &trackIndex, int64_t &ffTime, AVStream* &avStream);

    struct SeekToFrameByDtsContext {
        int32_t trackIndex {0};
        AVStream* avStream {nullptr};
        int64_t ffDts {AV_NOPTS_VALUE};
    };
    Status SeekToFrameByDtsCheckParam(int32_t trackId, int64_t seekTime, SeekMode mode,
        SeekToFrameByDtsContext &ctx);
    Status ReadUntilDtsReached(SeekToFrameByDtsContext &ctx, int64_t seekTime,
        int64_t &realSeekTime, TimeoutGuard &timeoutGuard);
    Status ResetAfterSeek(int64_t seekTime, SeekMode mode);
    Status ReadRmUntilPos(AVPacket *pkt, int64_t pos);

    std::unordered_map<int32_t, int32_t> mp4FirstKeyFrameIdx_; // key: track index, value: first key frame index
    Plugins::DemuxerMode demuxerMode_ {Plugins::DemuxerMode::FULL_PARSE};
};

} // namespace Ffmpeg
} // namespace Plugins
} // namespace Media
} // namespace OHOS
#endif // FFMPEG_DEMUXER_PLUGIN_H
