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

#define MEDIA_PLUGIN
#define HST_LOG_TAG "FfmpegDemuxerPlugin"
#include <unistd.h>
#include <algorithm>
#include <malloc.h>
#include <string>
#include <sstream>
#include <iomanip>
#include <map>
#include <fstream>
#include <chrono>
#include <limits>
#include <optional>
#include "avcodec_trace.h"
#include "avcodec_log.h"
#include "demuxer_utils.h"
#include "securec.h"
#include "ffmpeg_format_helper.h"
#include "ffmpeg_utils.h"
#include "buffer/avbuffer.h"
#include "plugin/plugin_buffer.h"
#include "plugin/plugin_definition.h"
#include "common/log.h"
#include "meta/video_types.h"
#include "demuxer_log_compressor.h"
#include "ffmpeg_demuxer_plugin.h"
#include "meta/format.h"
#include "syspara/parameters.h"
#include "xcollie/xcollie.h"
#include "xcollie/xcollie_define.h"
namespace {
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = { LOG_CORE, LOG_DOMAIN_DEMUXER, "FfmpegDemuxerPlugin" };
}

namespace OHOS {
namespace Media {
namespace Plugins {
namespace Ffmpeg {
const uint32_t DEFAULT_READ_SIZE = 4096;
const uint32_t DEFAULT_SNIFF_SIZE = 4096 * 4;
const int32_t MP3_PROBE_SCORE_LIMIT = 5;
const int32_t DEF_PROBE_SCORE_LIMIT = 50;
// ADTS fixed header is 7 bytes (or 9 bytes if CRC present; we only need byte[6] here).
constexpr int32_t ADTS_FIXED_HEADER_SIZE = 7;
constexpr uint8_t ADTS_SYNCWORD_BYTE0 = 0xFF; // ADTS syncword high 8 bits
constexpr uint8_t ADTS_SYNCWORD_MASK_BYTE1 = 0xF0; // ADTS syncword high 4 bits in byte[1]
constexpr uint8_t ADTS_RAW_DATA_BLOCKS_MASK = 0x03; // raw_data_blocks_in_frame is 2 bits in byte[6]
constexpr int32_t AAC_SAMPLES_PER_RAW_DATA_BLOCK = 1024; // AAC-LC: 1024 PCM samples per raw_data_block
constexpr int64_t US_PER_SEC = 1000000LL; // 1 second = 1,000,000 microseconds (AVBuffer timestamps use us)
const uint32_t RANK_MAX = 100;
const uint64_t INIT_DOWNLOADS_DATA_SIZE_THRESHOLD = 2 * 1024 * 1024;
const int64_t LIVE_FLV_PROBE_SIZE = 100 * 1024 * 2;
const uint32_t DEFAULT_CACHE_LIMIT = 50 * 1024 * 1024; // 50M
const int64_t INIT_TIME_THRESHOLD = 1000;
const uint32_t ID3V2_HEADER_SIZE = 10;
const int32_t MS_TO_US = 1000;
const uint32_t DEFAULT_CACHE_PRESSURE_WINDOW_MS = 500;
const int32_t MS_TO_NS = 1000 * 1000;
const uint32_t REFERENCE_PARSER_PTS_LIST_UPPER_LIMIT = 200000;
const int DEFAULT_CHANNEL_CNT = 3;
const int READ_SIZE_LIMIT_FACTOR = 2;
const int READ_SIZE_LIMIT_DEFAULT = 4096 * 2160 * 3 * 2;
const char* PLUGIN_NAME_PREFIX = "avdemux_";
const char* PLUGIN_NAME_MP3 = "mp3";
const char* PLUGIN_NAME_AAC = "aac";
const char* PLUGIN_NAME_MPEGPS = "mpeg";
const int32_t MPEGPS_START_CODE_SIZE = 4;
const uint8_t MPEGPS_START_CODE[] = {0x00, 0x00, 0x01, 0xBA};

const uint32_t SETTIMER_TIMEOUT = 5; // second
const uint32_t RM_READ_TIMEOUT_MS = SETTIMER_TIMEOUT * 1000;
constexpr int64_t LOG_INTERVAL_MS = 2000; // 2s
constexpr uint32_t LOG_MAX_COUNT = 10; // 10 times
constexpr int32_t SEEK_TRACK_DEFAULT = -1;
constexpr int32_t RECHECK_TIMES = 5;
constexpr int32_t MAX_READ_CNT = 5;
constexpr int32_t FLV_EOS_TAG_SIZE = 4;

// id3v2 tag position
const int32_t POS_0 = 0;
const int32_t POS_1 = 1;
const int32_t POS_2 = 2;
const int32_t POS_3 = 3;
const int32_t POS_4 = 4;
const int32_t POS_5 = 5;
const int32_t POS_6 = 6;
const int32_t POS_7 = 7;
const int32_t POS_8 = 8;
const int32_t POS_9 = 9;
const int32_t POS_14 = 14;
const int32_t POS_21 = 21;
const int32_t POS_FF = 0xff;
const int32_t LEN_MASK = 0x7f;
const int32_t TAG_MASK = 0x80;
const int32_t TAG_VERSION_MASK = 0x10;

const std::vector<AVCodecID> g_streamContainedXPS = {
    AV_CODEC_ID_H264,
    AV_CODEC_ID_HEVC,
    AV_CODEC_ID_VVC
};
namespace {
std::mutex g_mtx;

int Sniff(const std::string& pluginName, std::shared_ptr<DataSource> dataSource);
int SniffWithSize(const std::string& pluginName, std::shared_ptr<DataSource> dataSource, int probSize);
int SniffMPEGPS(const std::string& pluginName, std::shared_ptr<DataSource> dataSource);

Status RegisterPlugins(const std::shared_ptr<Register>& reg);

inline std::string ProcessPluginName(const std::string& pluginName)
{
    size_t pos = pluginName.find("avdemux_");
    if (pos != std::string::npos) {
        return pluginName.substr(pos + strlen("avdemux_")); // Get the name after avdemux_
    }
    return pluginName;
}

static const std::map<SeekMode, int32_t>  g_seekModeToFFmpegSeekFlags = {
    { SeekMode::SEEK_PREVIOUS_SYNC, AVSEEK_FLAG_BACKWARD },
    { SeekMode::SEEK_NEXT_SYNC, AVSEEK_FLAG_FRAME },
    { SeekMode::SEEK_CLOSEST_SYNC, AVSEEK_FLAG_FRAME | AVSEEK_FLAG_BACKWARD }
};

static const std::map<AVCodecID, std::string> g_bitstreamFilterMap = {
    { AV_CODEC_ID_H264, "h264_mp4toannexb" },
    { AV_CODEC_ID_HEVC, "hevc_mp4toannexb" },
};

static const std::map<AVCodecID, VideoStreamType> g_streamParserMap = {
    { AV_CODEC_ID_HEVC, VideoStreamType::HEVC },
    { AV_CODEC_ID_VVC,  VideoStreamType::VVC },
};

static const std::vector<AVMediaType> g_streamMediaTypeVec = {
    AVMEDIA_TYPE_AUDIO,
    AVMEDIA_TYPE_VIDEO,
    AVMEDIA_TYPE_SUBTITLE,
    AVMEDIA_TYPE_TIMEDMETA,
    AVMEDIA_TYPE_AUXILIARY
};

static const std::vector<AVMediaType> g_streamGetFirstFrameTypeVec = {
    AVMEDIA_TYPE_AUDIO,
    AVMEDIA_TYPE_VIDEO,
    AVMEDIA_TYPE_AUXILIARY
};

static const std::vector<FileType> g_streamCheckFileTypeVec = {
    FileType::MPEGTS,
    FileType::MPEGPS,
    FileType::VOB
};

static const std::vector<FileType> g_fileContainSkipInfo = {
    FileType::OGG,
    FileType::MP3
};

static const std::vector<FileType> g_fileSkipGetMinTsPktInfo = {
    FileType::FLV,
    FileType::MKV,
    FileType::WMV,
    FileType::WMA,
    FileType::MPEGTS,
    FileType::MPEGPS,
    FileType::RM
};

template <typename T>
typename std::enable_if<std::is_integral<T>::value && std::is_signed<T>::value, bool>::type SignedIntSafeAdd(
    T a, T b, T& result)
{
    using Limits = std::numeric_limits<T>;
    if (b > 0 && a > Limits::max() - b) {
        return false;
    }
    if (b < 0 && a < Limits::min() - b) {
        return false;
    }
    result = a + b;
    return true;
}

template <typename T>
typename std::enable_if<std::is_integral<T>::value && std::is_signed<T>::value, bool>::type SignedIntSafeSub(
    T a, T b, T& result)
{
    using Limits = std::numeric_limits<T>;
    if (b > 0 && a < Limits::min() + b) {
        return false;
    }
    if (b < 0 && a > Limits::max() + b) {
        return false;
    }
    result = a - b;
    return true;
}

bool HaveValidParser(const AVCodecID codecId)
{
    return g_streamParserMap.count(codecId) != 0;
}

int64_t GetFileDuration(const AVFormatContext& avFormatContext)
{
    int64_t duration = 0;
    const AVDictionaryEntry *metaDuration = av_dict_get(avFormatContext.metadata, "DURATION", NULL, 0);
    int64_t us;
    if (metaDuration != nullptr && (av_parse_time(&us, metaDuration->value, 1) == 0)) {
        if (us > duration) {
            MEDIA_LOG_D("Get duration from file");
            duration = us;
        }
    }

    if (duration <= 0) {
        for (uint32_t i = 0; i < avFormatContext.nb_streams; ++i) {
            auto streamDuration = (ConvertTimeFromFFmpeg(avFormatContext.streams[i]->duration,
                avFormatContext.streams[i]->time_base)) / 1000; // us
            if (streamDuration > duration) {
                MEDIA_LOG_D("Get duration from stream " PUBLIC_LOG_U32, i);
                duration = streamDuration;
            }
        }
    }
    return duration;
}

int64_t GetStreamDuration(const AVStream& avStream)
{
    int64_t duration = 0;
    const AVDictionaryEntry *metaDuration = av_dict_get(avStream.metadata, "DURATION", NULL, 0);
    int64_t us;
    if (metaDuration != nullptr && (av_parse_time(&us, metaDuration->value, 1) == 0)) {
        if (us > duration) {
            MEDIA_LOG_D("Get duration from stream");
            duration = us;
        }
    }
    return duration;
}

bool CheckStartTime(const AVFormatContext *formatContext, const AVStream *stream, int64_t &timeStamp, int64_t seekTime)
{
    int64_t startTime = 0;
    int64_t num = 1000; // ms convert us
    FALSE_RETURN_V_MSG_E(stream != nullptr, false, "String is nullptr");
    if (stream->start_time != AV_NOPTS_VALUE) {
        startTime = stream->start_time;
        if (timeStamp > 0 && startTime > INT64_MAX - timeStamp) {
            MEDIA_LOG_E("Seek value overflow with start time: " PUBLIC_LOG_D64 " timeStamp: " PUBLIC_LOG_D64,
                startTime, timeStamp);
            return false;
        }
    }
    MEDIA_LOG_D("StartTime: " PUBLIC_LOG_D64, startTime);
    int64_t fileDuration = formatContext->duration;
    int64_t streamDuration = stream->duration;
    if (fileDuration == AV_NOPTS_VALUE || fileDuration <= 0) {
        fileDuration = GetFileDuration(*formatContext);
    }
    if (streamDuration == AV_NOPTS_VALUE || streamDuration <= 0) {
        streamDuration = GetStreamDuration(*stream);
    }
    MEDIA_LOG_D("File duration=" PUBLIC_LOG_D64 ", stream duration=" PUBLIC_LOG_D64, fileDuration, streamDuration);
    // when timestemp out of file duration, return error
    if (fileDuration > 0 && seekTime > fileDuration / num) { // fileDuration us
        MEDIA_LOG_E("Seek to timestamp=" PUBLIC_LOG_D64 " failed, max=" PUBLIC_LOG_D64, timeStamp, fileDuration);
        return false;
    }
    // when timestemp out of stream duration, seek to end of stream
    if (streamDuration > 0 && timeStamp > streamDuration) {
        MEDIA_LOG_W("Out of stream, seek to " PUBLIC_LOG_D64, timeStamp);
        timeStamp = streamDuration;
    }
    if (stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO || stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO ||
        stream->codecpar->codec_type == AVMEDIA_TYPE_AUXILIARY) {
        MEDIA_LOG_D("Reset timeStamp by start time [" PUBLIC_LOG_D64 "/" PUBLIC_LOG_D64 "]",
            timeStamp, timeStamp + startTime);
        timeStamp += startTime;
    }
    return true;
}

int ConvertFlagsToFFmpeg(AVStream *avStream, int64_t ffTime, SeekMode mode, int64_t seekTime, FileType fileType)
{
    FALSE_RETURN_V_MSG_E(avStream != nullptr && avStream->codecpar != nullptr, -1, "AVStream is nullptr");
    if (avStream->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE && ffTime == 0) {
        return AVSEEK_FLAG_FRAME;
    }
    if (FFmpegFormatHelper::IsAudioType(*avStream) && seekTime != 0) {
        int64_t streamDuration = avStream->duration;
        if (streamDuration == AV_NOPTS_VALUE || streamDuration <= 0) {
            streamDuration = GetStreamDuration(*avStream);
        }
        // When the seekTime is within the last 0.5s, still use BACKWARD mode to ensure consistent func behavior.
        int64_t buffering = ConvertTimeToFFmpeg(500 * MS_TO_NS, avStream->time_base); // 0.5s
        if (streamDuration > 0  && (streamDuration < buffering || ffTime >= streamDuration - buffering)) {
            return AVSEEK_FLAG_BACKWARD;
        }
        FALSE_RETURN_V_MSG_E(g_seekModeToFFmpegSeekFlags.count(mode) != 0, AVSEEK_FLAG_BACKWARD,
            "Seek mode is invalid");
        return g_seekModeToFFmpegSeekFlags.at(mode);
    }
    if (!FFmpegFormatHelper::IsVideoType(*avStream) || seekTime == 0) {
        return AVSEEK_FLAG_BACKWARD;
    }
    if (mode == SeekMode::SEEK_NEXT_SYNC || mode == SeekMode::SEEK_PREVIOUS_SYNC) {
        return g_seekModeToFFmpegSeekFlags.at(mode);
    }
    // find closest time in next and prev
    int keyFrameNext = av_index_search_timestamp(avStream, ffTime, AVSEEK_FLAG_FRAME);
    FALSE_RETURN_V_MSG_E(keyFrameNext >= 0, AVSEEK_FLAG_BACKWARD, "Not next key frame");

    int keyFramePrev = av_index_search_timestamp(avStream, ffTime, AVSEEK_FLAG_BACKWARD);
    FALSE_RETURN_V_MSG_E(keyFramePrev >= 0, AVSEEK_FLAG_FRAME, "Not pre key frame");

    int64_t ffTimePrev = CalculateTimeByFrameIndex(avStream, keyFramePrev);
    int64_t ffTimeNext = CalculateTimeByFrameIndex(avStream, keyFrameNext);
    MEDIA_LOG_D("FfTime=" PUBLIC_LOG_D64 ", ffTimePrev=" PUBLIC_LOG_D64 ", ffTimeNext=" PUBLIC_LOG_D64,
        ffTime, ffTimePrev, ffTimeNext);

    // [FLV FIX] For FLV video codecs, check if the next keyframe is an EOS frame
    // If size == FLV_EOS_TAG_SIZE, use AVSEEK_FLAG_BACKWARD to avoid seek to EOS frame
    const AVCodecID codecId = avStream->codecpar->codec_id;
    const bool isFlvEosTagCodec = codecId == AV_CODEC_ID_H264 ||
        codecId == AV_CODEC_ID_HEVC || codecId == AV_CODEC_ID_MPEG4;
    if (fileType == FileType::FLV && isFlvEosTagCodec) {
        const AVIndexEntry *entry = avformat_index_get_entry(avStream, keyFrameNext);
        if (entry != nullptr && entry->size == FLV_EOS_TAG_SIZE) {
            return AVSEEK_FLAG_BACKWARD;
        }
    }

    return (ffTimePrev == ffTimeNext || (ffTimeNext - ffTime < ffTime - ffTimePrev)) ?
        AVSEEK_FLAG_FRAME : AVSEEK_FLAG_BACKWARD;
}

bool IsSupportedTrackType(const AVStream& avStream)
{
    return (std::find(g_streamMediaTypeVec.cbegin(), g_streamMediaTypeVec.cend(),
        avStream.codecpar->codec_type) != g_streamMediaTypeVec.cend());
}

bool IsSupportedGetFirstFrame(const AVStream& avStream)
{
    return (std::find(g_streamGetFirstFrameTypeVec.cbegin(), g_streamGetFirstFrameTypeVec.cend(),
        avStream.codecpar->codec_type) != g_streamGetFirstFrameTypeVec.cend());
}

bool IsSupportedTrack(const AVStream& avStream)
{
    FALSE_RETURN_V_MSG_E(avStream.codecpar != nullptr, false, "Codecpar is nullptr");
    if (!IsSupportedTrackType(avStream)) {
        MEDIA_LOG_E("Unsupport track type: " PUBLIC_LOG_D32, avStream.codecpar->codec_type);
        return false;
    }
    if (avStream.codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
        if (FFmpegFormatHelper::IsImageTrack(avStream)) {
            MEDIA_LOG_E("Unsupport image track");
            return false;
        }
    }
    return true;
}

void FfmpegLogPrint(void* avcl, int level, const char* fmt, va_list vl)
{
    (void)avcl;
    char buf[500] = {0}; // 500
    int ret = vsnprintf_s(buf, sizeof(buf), sizeof(buf) - 1, fmt, vl);
    if (ret < 0) {
        return;
    }
    switch (level) {
        case AV_LOG_WARNING:
            MEDIA_LOG_D("[FFLogW] " PUBLIC_LOG_S, buf);
            break;
        case AV_LOG_ERROR:
            AVCODEC_LOG_LIMIT_IN_TIME(AVCODEC_LOGE, LOG_INTERVAL_MS, LOG_MAX_COUNT, "[FFLogE] " PUBLIC_LOG_S, buf);
            break;
        case AV_LOG_FATAL:
            AVCODEC_LOG_LIMIT_IN_TIME(AVCODEC_LOGE, LOG_INTERVAL_MS, LOG_MAX_COUNT, "[FFLogF] " PUBLIC_LOG_S, buf);
            break;
        case AV_LOG_PANIC:
            AVCODEC_LOG_LIMIT_IN_TIME(AVCODEC_LOGE, LOG_INTERVAL_MS, LOG_MAX_COUNT, "[FFLogP] " PUBLIC_LOG_S, buf);
            break;
        case AV_LOG_INFO:
            MEDIA_LOG_D("[FFLogI] " PUBLIC_LOG_S, buf);
            break;
        case AV_LOG_DEBUG:
            MEDIA_LOG_D("[FFLogD] " PUBLIC_LOG_S, buf);
            break;
        default:
            break;
    }
}

template <typename... Args>
std::optional<int32_t> CheckedProductForInt32(Args... args)
{
    static_assert(sizeof...(Args) > 0, "CheckedProductForInt32 requires at least 1 arguments");
    static_assert((std::is_same_v<Args, int32_t> && ...), "All arguments must be int32_t");
    if (((args == 0) || ...)) {
        return 0;
    }
    int64_t accumulator = 1;
    constexpr int64_t minLimit = std::numeric_limits<int32_t>::min();
    constexpr int64_t maxLimit = std::numeric_limits<int32_t>::max();
    auto step = [&accumulator](int64_t nextValue) -> bool {
        accumulator *= nextValue;
        return (accumulator >= minLimit && accumulator <= maxLimit);
    };
    if ((step(static_cast<int64_t>(args)) && ...)) {
        return static_cast<int32_t>(accumulator);
    }
    return std::nullopt;
}

static bool IsEnableSeekTimeCalib(const std::shared_ptr<AVFormatContext> &formatContext)
{
    FALSE_RETURN_V_MSG_E(formatContext != nullptr, false, "AVFormatContext is nullptr");
    if (FileType::FLV == FFmpegFormatHelper::GetFileTypeByName(*formatContext)) {
        return true;
    }
    return false;
}
} // namespace

std::atomic<int> FFmpegDemuxerPlugin::readatIndex_ = 0;
FFmpegDemuxerPlugin::FFmpegDemuxerPlugin(std::string name)
    : DemuxerPlugin(std::move(name)),
      seekable_(Seekable::SEEKABLE),
      ioContext_(),
      selectedTrackIds_(),
      cacheQueue_("cacheQueue"),
      parserRefIoContext_()
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    MEDIA_LOG_D("In");
#ifndef _WIN32
    (void)mallopt(M_SET_THREAD_CACHE, M_THREAD_CACHE_DISABLE);
    (void)mallopt(M_DELAYED_FREE, M_DELAYED_FREE_DISABLE);
#endif
    av_log_set_callback(FfmpegLogPrint);
#ifdef BUILD_ENG_VERSION
    std::string dumpModeStr = OHOS::system::GetParameter("FFmpegDemuxerPlugin.dump", "0");
    dumpMode_ = static_cast<DumpMode>(strtoul(dumpModeStr.c_str(), nullptr, 2)); // 2 is binary
    MEDIA_LOG_D("Dump mode = %s(%lu)", dumpModeStr.c_str(), dumpMode_);
#endif
    MEDIA_LOG_D("Out");
}

FFmpegDemuxerPlugin::~FFmpegDemuxerPlugin()
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    MEDIA_LOG_D("In");
    ioContext_.avReadPacketStopState.store(AVReadPacketStopState::TRUE);
    ReleaseFFmpegReadLoop();
#ifndef _WIN32
    (void)mallopt(M_FLUSH_THREAD_CACHE, 0);
#endif
    {
        std::lock_guard<std::mutex> selectedTrackLock(selectedTrackMutex_);
        formatContext_ = nullptr;
    }
    pluginImpl_ = nullptr;
    for (auto &item : avbsfContexts_) {
        if (item.second != nullptr) {
            item.second = nullptr;
        }
    }
    streamParsers_ = nullptr;
    referenceParser_ = nullptr;
    parserRefCtx_ = nullptr;
    {
        std::lock_guard<std::mutex> selectedTrackLock(selectedTrackMutex_);
        selectedTrackIds_.clear();
    }
    videoFirstFrameMap_.clear();
    MEDIA_LOG_D("Out");
}

void FFmpegDemuxerPlugin::Dump(const DumpParam &dumpParam)
{
    std::string path;
    switch (dumpParam.mode) {
        case DUMP_READAT_INPUT:
            path = "Readat_index." + std::to_string(dumpParam.index) + "_offset." + std::to_string(dumpParam.offset) +
                "_size." + std::to_string(dumpParam.size);
            break;
        case DUMP_AVPACKET_OUTPUT:
            path = "AVPacket_index." + std::to_string(dumpParam.index) + "_track." +
                std::to_string(dumpParam.trackId) + "_pts." + std::to_string(dumpParam.pts) + "_pos." +
                std::to_string(dumpParam.pos);
            break;
        case DUMP_AVBUFFER_OUTPUT:
            path = "AVBuffer_track." + std::to_string(dumpParam.trackId) + "_index." +
                std::to_string(dumpParam.index) + "_pts." + std::to_string(dumpParam.pts);
            break;
        default:
            return;
    }
    std::ofstream ofs;
    path = "/data/ff_dump/" + path;
    ofs.open(path, std::ios::out); //  | std::ios::app
    if (ofs.is_open()) {
        ofs.write(reinterpret_cast<char*>(dumpParam.buf), dumpParam.size);
        ofs.close();
    }
    MEDIA_LOG_D("Dump path:" PUBLIC_LOG_S, path.c_str());
}

bool FFmpegDemuxerPlugin::GetProbeSize(int32_t &offset, int32_t &size)
{
    offset = 0;
    size = 5000000; // 5000000 ff init probe size
    return true;
}

void FFmpegDemuxerPlugin::ResetParam()
{
    readatIndex_ = 0;
    avpacketIndex_ = 0;
    readModeFlags_.store(0, std::memory_order_release);
    ioContext_.offset = 0;
    ioContext_.retry = false;
    ioContext_.eos = false;
    ioContext_.initDownloadDataSize = 0;
    mediaInfo_ = MediaInfo();
    if (formatContext_ != nullptr) {
        Status ret = InvalidateCachesForDiscontinuity();
        if (ret != Status::OK) {
            MEDIA_LOG_W("Invalidate caches while reset failed: " PUBLIC_LOG_D32, ret);
        }
    }
    {
        std::lock_guard<std::mutex> selectedTrackLock(selectedTrackMutex_);
        for (size_t i = 0; i < selectedTrackIds_.size(); ++i) {
            cacheQueue_.RemoveTrackQueue(selectedTrackIds_[i]);
        }
        selectedTrackIds_.clear();
        cachePhase_ = CachePhase::BOOTSTRAP;
    }
    checkedTrackIds_.clear();
    firstFramePendingTracks_.clear();
    pluginImpl_.reset();
    {
        std::lock_guard<std::mutex> selectedTrackLock(selectedTrackMutex_);
        formatContext_.reset();
    }
    streamSnapshots_.clear();

    streamParsers_.reset();
    avbsfContexts_.clear();
    trackMtx_.clear();
    trackDfxInfoMap_.clear();
    minTsPktInfo_.isInit = false;
    minTsPktInfo_.isUpd = false;
    minTsPktInfo_.streamIndex = -1;
    minTsPktInfo_.minPts = AV_NOPTS_VALUE;
    minTsPktInfo_.minDts = AV_NOPTS_VALUE;
    {
        std::lock_guard<std::mutex> lock(minTsMutex_);
        trackMinPtsMap_.clear();
        trackMinDtsMap_.clear();
    }
    AccumulateXpsPktReleaseAll();
}

Status FFmpegDemuxerPlugin::Reset()
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    MEDIA_LOG_D("In");
    ReleaseFFmpegReadLoop();
    ResetParam();
    {
        std::lock_guard<std::mutex> drmLock(cachedDrmInfoMutex_);
        cachedDrmInfo_.clear();
        drmInfoCached_.store(false);
    }
    return Status::OK;
}

void FFmpegDemuxerPlugin::InitBitStreamContext(const AVStream& avStream)
{
    FALSE_RETURN_MSG(avStream.codecpar != nullptr, "Codecpar is nullptr");
    AVCodecID codecID = avStream.codecpar->codec_id;
    MEDIA_LOG_D("For track " PUBLIC_LOG_D32, avStream.index);
    FALSE_RETURN_MSG(g_bitstreamFilterMap.count(codecID) != 0, "Can not match any BitStreamContext");
    const AVBitStreamFilter* avBitStreamFilter = av_bsf_get_by_name(g_bitstreamFilterMap.at(codecID).c_str());

    FALSE_RETURN_MSG((avBitStreamFilter != nullptr), "Call av_bsf_get_by_name failed for" PUBLIC_LOG_S,
            g_bitstreamFilterMap.at(codecID).c_str());

    if (avbsfContexts_.count(avStream.index) <= 0 || !avbsfContexts_[avStream.index]) {
        AVBSFContext* avbsfContext {nullptr};
        int ret = av_bsf_alloc(avBitStreamFilter, &avbsfContext);
        FALSE_RETURN_MSG((ret >= 0 && avbsfContext != nullptr),
            "Call av_bsf_alloc failed, err:" PUBLIC_LOG_S, AVStrError(ret).c_str());

        ret = avcodec_parameters_copy(avbsfContext->par_in, avStream.codecpar);
        if (ret < 0) {
            av_bsf_free(&avbsfContext);
            MEDIA_LOG_E("Call avcodec_parameters_copy failed, err:" PUBLIC_LOG_S, AVStrError(ret).c_str());
            return;
        }

        ret = av_bsf_init(avbsfContext);
        if (ret < 0) {
            if (avbsfContext) {
                av_bsf_free(&avbsfContext);
            }
            MEDIA_LOG_E("Call av_bsf_init failed, err:" PUBLIC_LOG_S, AVStrError(ret).c_str());
            return;
        }

        avbsfContexts_[avStream.index] = std::shared_ptr<AVBSFContext>(avbsfContext, [](AVBSFContext* ptr) {
            if (ptr) {
                av_bsf_free(&ptr);
            }
        });
    }
    FALSE_RETURN_MSG(avbsfContexts_[avStream.index] != nullptr,
        "Stream " PUBLIC_LOG_S " will not be converted to annexb", g_bitstreamFilterMap.at(codecID).c_str());
    MEDIA_LOG_D("Track " PUBLIC_LOG_D32 " will convert to annexb", avStream.index);
}

Status FFmpegDemuxerPlugin::ConvertAvcToAnnexb(AVPacket& pkt)
{
    int32_t trackId = pkt.stream_index;
    int ret = av_bsf_send_packet(avbsfContexts_[trackId].get(), &pkt);
    FALSE_RETURN_V_MSG_E(ret >= 0, Status::ERROR_UNKNOWN,
        "Call av_bsf_send_packet failed, err:" PUBLIC_LOG_S, AVStrError(ret).c_str());
    av_packet_unref(&pkt);

    ret = av_bsf_receive_packet(avbsfContexts_[trackId].get(), &pkt);
    FALSE_RETURN_V_MSG_E(ret >= 0, Status::ERROR_PACKET_CONVERT_FAILED,
        "Call av_bsf_receive_packet failed, err:" PUBLIC_LOG_S, AVStrError(ret).c_str());
    return Status::OK;
}

Status FFmpegDemuxerPlugin::ConvertHevcToAnnexb(AVPacket& pkt, std::shared_ptr<SamplePacket> samplePacket)
{
    size_t cencInfoSize = 0;
    AVPacket *firstPkt = (samplePacket->pkts[0] != nullptr) ? samplePacket->pkts[0]->GetAVPacket() : nullptr;
    FALSE_RETURN_V_MSG_E(firstPkt != nullptr, Status::ERROR_INVALID_OPERATION, "First pkt is nullptr");
    uint8_t *cencInfo = av_packet_get_side_data(firstPkt, AV_PKT_DATA_ENCRYPTION_INFO, &cencInfoSize);
    PacketConvertInfo convertInfo {cencInfo, cencInfoSize, false};
    streamParsers_->ConvertPacketToAnnexb(pkt.stream_index, &(pkt.data), pkt.size, convertInfo);
    if (NeedCombineFrame(firstPkt->stream_index) &&
        streamParsers_->IsSyncFrame(pkt.stream_index, pkt.data, pkt.size)) {
        pkt.flags = static_cast<int32_t>(static_cast<uint32_t>(pkt.flags) | static_cast<uint32_t>(AV_PKT_FLAG_KEY));
    }
    return Status::OK;
}

Status FFmpegDemuxerPlugin::ConvertVvcToAnnexb(AVPacket& pkt, std::shared_ptr<SamplePacket> samplePacket)
{
    PacketConvertInfo convertInfo {nullptr, 0, false};
    streamParsers_->ConvertPacketToAnnexb(pkt.stream_index, &(pkt.data), pkt.size, convertInfo);
    return Status::OK;
}

Status FFmpegDemuxerPlugin::WriteBuffer(
    std::shared_ptr<AVBuffer> outBuffer, const uint8_t *writeData, uint32_t writeSize)
{
    FALSE_RETURN_V_MSG_E(outBuffer != nullptr, Status::ERROR_NULL_POINTER, "Buffer is nullptr");
    if (writeData != nullptr && writeSize > 0) {
        FALSE_RETURN_V_MSG_E(outBuffer->memory_ != nullptr, Status::ERROR_NULL_POINTER, "Memory is nullptr");
        const int32_t capacity = outBuffer->memory_->GetCapacity();
        FALSE_RETURN_V_MSG_E(capacity >= 0 && writeSize <= static_cast<uint32_t>(capacity),
                             Status::ERROR_INVALID_OPERATION, "Write size exceeds buffer capacity");
        int32_t ret = outBuffer->memory_->Write(writeData, static_cast<int32_t>(writeSize), 0);
        FALSE_RETURN_V_MSG_E(ret >= 0, Status::ERROR_INVALID_OPERATION, "Memory write failed");
    }

    MEDIA_LOG_D("CurrentBuffer: [" PUBLIC_LOG_D64 "/" PUBLIC_LOG_D64 "/" PUBLIC_LOG_U32 "]",
        outBuffer->pts_, outBuffer->duration_, outBuffer->flag_);
    return Status::OK;
}

Status FFmpegDemuxerPlugin::SetDrmCencInfo(
    std::shared_ptr<AVBuffer> sample, std::shared_ptr<SamplePacket> samplePacket)
{
    FALSE_RETURN_V_MSG_E(sample != nullptr, Status::ERROR_INVALID_OPERATION, "Sample is nullptr");
    // Sync read needs check memory_, async read doesn't.
    bool isAsyncRead = (readModeFlags_.load(std::memory_order_acquire) & ReadModeToFlags(ReadMode::ASYNC)) != 0;
    FALSE_RETURN_V_MSG_E(isAsyncRead || sample->memory_ != nullptr, Status::ERROR_INVALID_OPERATION,
        "Memory is nullptr");
    FALSE_RETURN_V_MSG_E((samplePacket != nullptr && samplePacket->pkts.size() > 0), Status::ERROR_INVALID_OPERATION,
        "Packet is nullptr");
    AVPacket *firstPkt = (samplePacket->pkts[0] != nullptr) ? samplePacket->pkts[0]->GetAVPacket() : nullptr;
    FALSE_RETURN_V_MSG_E((firstPkt != nullptr && firstPkt->size >= 0),
        Status::ERROR_INVALID_OPERATION, "Packet empty");

    size_t cencInfoSize = 0;
    MetaDrmCencInfo *cencInfo = (MetaDrmCencInfo *)av_packet_get_side_data(firstPkt,
        AV_PKT_DATA_ENCRYPTION_INFO, &cencInfoSize);
    if ((cencInfo != nullptr) && (cencInfoSize == sizeof(MetaDrmCencInfo))) {
        std::vector<uint8_t> drmCencVec(reinterpret_cast<uint8_t *>(cencInfo),
            (reinterpret_cast<uint8_t *>(cencInfo)) + sizeof(MetaDrmCencInfo));
        sample->meta_->SetData(Media::Tag::DRM_CENC_INFO, std::move(drmCencVec));
    }
    return Status::OK;
}

bool FFmpegDemuxerPlugin::NeedCombineFrame(uint32_t trackId)
{
    const auto* snapshot = GetStreamSnapshot(trackId);
    FALSE_RETURN_V_MSG_D(snapshot != nullptr && snapshot->valid, false, "Stream snapshot is invalid");
    return snapshot->needCombineFrame;
}

AVPacketWrapperPtr FFmpegDemuxerPlugin::CombinePackets(std::shared_ptr<SamplePacket> samplePacket)
{
    FALSE_RETURN_V_MSG_E(samplePacket != nullptr && !samplePacket->pkts.empty(), nullptr, "SamplePacket is invalid");
    AVPacketWrapperPtr firstWrapper = samplePacket->pkts[0];
    AVPacket *firstPkt = (firstWrapper != nullptr) ? firstWrapper->GetAVPacket() : nullptr;
    FALSE_RETURN_V_MSG_E(firstPkt != nullptr, nullptr, "First pkt is nullptr");
    if (!NeedCombineFrame(firstPkt->stream_index) || samplePacket->pkts.size() <= 1) {
        return firstWrapper;
    }

    int totalSize = 0;
    for (const auto &pktWrapper : samplePacket->pkts) {
        FALSE_RETURN_V_MSG_E(pktWrapper != nullptr && pktWrapper->GetAVPacket() != nullptr, nullptr,
            "AVPacket is nullptr");
        int newTotalSize = 0;
        FALSE_RETURN_V_MSG_E(!__builtin_add_overflow(totalSize, pktWrapper->GetSize(), &newTotalSize),
                             nullptr, "TotalSize overflow");
        totalSize = newTotalSize;
    }

    AVPacketWrapperPtr tempWrapper = std::make_shared<AVPacketWrapper>();
    FALSE_RETURN_V_MSG_E(tempWrapper != nullptr && tempWrapper->GetAVPacket() != nullptr, nullptr, "Create failed");
    AVPacket *tempPkt = tempWrapper->GetAVPacket();
    int ret = av_new_packet(tempPkt, totalSize);
    FALSE_RETURN_V_MSG_E(ret >= 0, nullptr, "Call av_new_packet failed");
    av_packet_copy_props(tempPkt, firstPkt);

    int offset = 0;
    for (const auto &pktWrapper : samplePacket->pkts) {
        AVPacket *pkt = pktWrapper->GetAVPacket();
        if (pkt == nullptr || tempPkt->data == nullptr || pkt->data == nullptr ||
            offset < 0 || pkt->size < 0 || offset > INT_MAX - pkt->size || offset + pkt->size > totalSize) {
            MEDIA_LOG_E("Memcpy param invalid: totalSize=" PUBLIC_LOG_D32 ", offset=" PUBLIC_LOG_D32 ", pkt->size="
                PUBLIC_LOG_D32, totalSize, offset, (pkt != nullptr) ? pkt->size : -1);
            tempWrapper.reset();
            return nullptr;
        }
        ret = memcpy_s(tempPkt->data + offset, tempPkt->size - offset, pkt->data, pkt->size);
        if (ret != EOK) {
            MEDIA_LOG_E("Memcpy failed, ret:" PUBLIC_LOG_D32, ret);
            return nullptr;
        }
        offset += pkt->size;
    }
    tempPkt->size = totalSize;
    MEDIA_LOG_D("Combine " PUBLIC_LOG_ZU " packets, total size=" PUBLIC_LOG_D32,
        samplePacket->pkts.size(), totalSize);
    return tempWrapper;
}

Status FFmpegDemuxerPlugin::SkipPacketAfterPacketConvertError(uint32_t trackId,
    const std::shared_ptr<SamplePacket>& samplePacket, bool popSample, bool restoreCacheInfo)
{
    AVPacketWrapperPtr firstWrapper =
        (samplePacket != nullptr && !samplePacket->pkts.empty()) ? samplePacket->pkts[0] : nullptr;
    AVPacket *firstPkt = (firstWrapper != nullptr) ? firstWrapper->GetAVPacket() : nullptr;
    int64_t pts = (firstPkt != nullptr) ? firstPkt->pts : AV_NOPTS_VALUE;
    int64_t dts = (firstPkt != nullptr) ? firstPkt->dts : AV_NOPTS_VALUE;
    int64_t pos = (firstPkt != nullptr) ? firstPkt->pos : -1;
    MEDIA_LOG_W("Skip packet due to annexb convert error, trackId=" PUBLIC_LOG_U32 ", ret=" PUBLIC_LOG_D32
        ", pts=" PUBLIC_LOG_D64 ", dts=" PUBLIC_LOG_D64 ", pos=" PUBLIC_LOG_D64,
        trackId, static_cast<int32_t>(Status::ERROR_PACKET_CONVERT_FAILED), pts, dts, pos);
    if (restoreCacheInfo && samplePacket != nullptr && !cacheQueue_.SetInfo(samplePacket)) {
        MEDIA_LOG_D("Set info failed before skip packet");
    }
    if (popSample) {
        cacheQueue_.Pop(trackId);
    }
    return Status::ERROR_PACKET_CONVERT_FAILED;
}

Status FFmpegDemuxerPlugin::ConvertPacketToAnnexbByCodec(std::shared_ptr<AVBuffer> sample, AVPacket& pkt,
    std::shared_ptr<SamplePacket> dstSamplePacket, AVCodecID codecId)
{
    if (codecId == AV_CODEC_ID_HEVC && streamParsers_ != nullptr &&
        streamParsers_->ParserIsInited(pkt.stream_index)) {
        Status ret = ConvertHevcToAnnexb(pkt, dstSamplePacket);
        SetDropTag(pkt, sample, AV_CODEC_ID_HEVC);
        return ret;
    }
    if (codecId == AV_CODEC_ID_VVC && streamParsers_ != nullptr &&
        streamParsers_->ParserIsInited(pkt.stream_index)) {
        return ConvertVvcToAnnexb(pkt, dstSamplePacket);
    }
    if ((codecId == AV_CODEC_ID_H264 || codecId == AV_CODEC_ID_HEVC) &&
        avbsfContexts_.count(pkt.stream_index) > 0 && avbsfContexts_[pkt.stream_index] != nullptr) {
        Status ret = ConvertAvcToAnnexb(pkt);
        SetDropTag(pkt, sample, codecId);
        return ret;
    }
    return Status::OK;
}

Status FFmpegDemuxerPlugin::ConvertPacketToAnnexb(std::shared_ptr<AVBuffer> sample,
    AVPacketWrapperPtr srcWrapper, std::shared_ptr<SamplePacket> dstSamplePacket)
{
    AVPacket *srcAVPacket = (srcWrapper != nullptr) ? srcWrapper->GetAVPacket() : nullptr;
    FALSE_RETURN_V_MSG_E(srcAVPacket != nullptr, Status::ERROR_NULL_POINTER, "srcAVPacket is nullptr");
    Status ret = Status::OK;
    if (dstSamplePacket->isAnnexb) {
        MEDIA_LOG_D("Has converted");
        return ret;
    }
    const AVStreamSnapshot* snapshot = GetStreamSnapshot(static_cast<uint32_t>(srcAVPacket->stream_index));
    FALSE_RETURN_V_MSG_E(snapshot != nullptr && snapshot->valid,
        Status::ERROR_INVALID_OPERATION, "Stream snapshot is invalid");
    ret = ConvertPacketToAnnexbByCodec(sample, *srcAVPacket, dstSamplePacket, snapshot->codecId);
    if (ret != Status::OK) {
        AVPacketWrapperPtr firstWrapper =
            (dstSamplePacket->pkts.size() > 0) ? dstSamplePacket->pkts[0] : nullptr;
        AVPacket *firstPkt = (firstWrapper != nullptr) ? firstWrapper->GetAVPacket() : nullptr;
        bool shouldRetry = ioContext_.retry;
        uint32_t trackId = (firstPkt != nullptr) ? static_cast<uint32_t>(firstPkt->stream_index) :
            static_cast<uint32_t>(srcAVPacket->stream_index);
        if (ret == Status::ERROR_PACKET_CONVERT_FAILED) {
            if (shouldRetry) {
                ioContext_.retry = false;
                formatContext_->pb->eof_reached = 0;
                formatContext_->pb->error = 0;
            }
            return ret;
        }
        if (firstPkt != nullptr) {
            if (cacheQueue_.SetInfo(dstSamplePacket) == false) {
                MEDIA_LOG_D("Set info failed before pop packet");
            }
            cacheQueue_.Pop(trackId);
        }
        if (shouldRetry) {
            ioContext_.retry = false;
            formatContext_->pb->eof_reached = 0;
            formatContext_->pb->error = 0;
            return Status::ERROR_AGAIN;
        }
    }
    dstSamplePacket->isAnnexb = true;
    return ret;
}

bool FFmpegDemuxerPlugin::VideoFirstFrameValid(uint32_t trackIndex)
{
    return videoFirstFrameMap_.count(trackIndex) > 0 && videoFirstFrameMap_[trackIndex] != nullptr;
}

void FFmpegDemuxerPlugin::WriteBufferAttr(std::shared_ptr<AVBuffer> sample, std::shared_ptr<SamplePacket> samplePacket)
{
    AVPacketWrapperPtr firstWrapper = (samplePacket->pkts.size() > 0) ? samplePacket->pkts[0] : nullptr;
    AVPacket *firstPkt = (firstWrapper != nullptr) ? firstWrapper->GetAVPacket() : nullptr;
    FALSE_RETURN_MSG(firstPkt != nullptr, "First pkt is nullptr");
    uint32_t trackIndex = static_cast<uint32_t>(firstPkt->stream_index);
    const AVStreamSnapshot* snapshot = GetStreamSnapshot(trackIndex);
    FALSE_RETURN_MSG(snapshot != nullptr && snapshot->valid, "Stream snapshot is invalid");
    AVRational timeBase = snapshot->timeBase;
    if (firstPkt->pts != AV_NOPTS_VALUE) {
        sample->pts_ = AvTime2Us(ConvertTimeFromFFmpeg(firstPkt->pts, timeBase));
    }
    if (firstPkt->duration != AV_NOPTS_VALUE) {
        int64_t duration = AvTime2Us(ConvertTimeFromFFmpeg(firstPkt->duration, timeBase));
        sample->duration_ = duration;
        sample->meta_->Set<Media::Tag::BUFFER_DURATION>(duration);
    }
    if (firstPkt->dts != AV_NOPTS_VALUE) {
        int64_t dts = AvTime2Us(ConvertTimeFromFFmpeg(firstPkt->dts, timeBase));
        sample->dts_ = dts;
        sample->meta_->Set<Media::Tag::BUFFER_DECODING_TIMESTAMP>(dts);
    }

    (void)SupplementAudioTimestampIfNeeded(sample, *firstPkt, *snapshot, trackIndex);

    if (snapshot->isVideo && snapshot->codecId != AV_CODEC_ID_H264) {
        if (VideoFirstFrameValid(trackIndex)) {
            AVPacketWrapperPtr firstFrameWrapper = videoFirstFrameMap_[trackIndex];
            AVPacket *firstFrame = (firstFrameWrapper != nullptr) ? firstFrameWrapper->GetAVPacket() : nullptr;
            if (firstFrame != nullptr && firstPkt->pos == firstFrame->pos && streamParsers_ != nullptr) {
                streamParsers_->ResetXPSSendStatus(trackIndex);
            }
        } else if (streamParsers_ != nullptr && firstPkt->dts != AV_NOPTS_VALUE && firstPkt->dts <= 0) {
            // Limited pre-read might skip caching the first frame; if current dts is non-positive, reset XPS state
            streamParsers_->ResetXPSSendStatus(trackIndex);
        }
    }

    if (std::find(
        g_fileContainSkipInfo.cbegin(), g_fileContainSkipInfo.cend(), fileType_) != g_fileContainSkipInfo.cend()) {
        uint8_t* skipInfoData = nullptr;
        size_t skipInfoDataSize = 0;
        skipInfoData = av_packet_get_side_data(firstPkt, AV_PKT_DATA_SKIP_SAMPLES, &skipInfoDataSize);
        if (skipInfoData != nullptr && skipInfoDataSize > 0) {
            std::vector<uint8_t> skipInfo(skipInfoDataSize);
            skipInfo.assign(skipInfoData, skipInfoData + skipInfoDataSize);
            sample->meta_->Set<Tag::BUFFER_SKIP_SAMPLES_INFO>(skipInfo);
        }
    }
}

bool FFmpegDemuxerPlugin::SupplementAudioTimestampIfNeeded(std::shared_ptr<AVBuffer> sample, const AVPacket &firstPkt,
    const AVStreamSnapshot &snapshot, uint32_t trackIndex)
{
    FALSE_RETURN_V_MSG_E(sample != nullptr && sample->meta_ != nullptr, false, "Sample or meta is nullptr");
    const bool isUnseekable = (seekable_ != Seekable::SEEKABLE);
    const bool isMpegTs = (fileType_ == FileType::MPEGTS);
    const bool hasInvalidPts = (firstPkt.pts == AV_NOPTS_VALUE);
    const bool hasInvalidDts = (firstPkt.dts == AV_NOPTS_VALUE);
    const bool hasInvalidDuration = (firstPkt.duration == AV_NOPTS_VALUE) || (firstPkt.duration <= 0);
    if (!isUnseekable || !isMpegTs || !snapshot.isAudio || (!hasInvalidPts && !hasInvalidDts && !hasInvalidDuration)) {
        return false;
    }

    const bool durationUpdated = SupplementAudioDurationIfNeeded(sample, firstPkt, snapshot);
    const bool ptsDtsUpdated = SupplementAudioPtsDtsIfNeeded(sample, firstPkt, snapshot, trackIndex);
    return durationUpdated || ptsDtsUpdated;
}

int32_t FFmpegDemuxerPlugin::GetFrameSamplesFromFFmpeg(const AVStreamSnapshot &snapshot, int32_t pktSize)
{
    // Prefer FFmpeg's own logic to avoid plugin-side magic numbers.
    AVCodecParameters par {};
    par.codec_type = snapshot.codecType;
    par.codec_id = snapshot.codecId;
    par.sample_rate = snapshot.sampleRate;
    par.ch_layout.nb_channels = snapshot.channels;
    par.block_align = snapshot.blockAlign;
    par.bits_per_coded_sample = snapshot.bitsPerCodedSample;
    par.bit_rate = snapshot.bitRate;
    par.codec_tag = snapshot.codecTag;
    par.frame_size = snapshot.frameSize;
    return av_get_audio_frame_duration2(&par, pktSize);
}

int32_t FFmpegDemuxerPlugin::GetAacFrameSamplesFromAdts(const AVPacket &pkt)
{
    // For ADTS AAC in TS, derive raw_data_blocks_in_frame from ADTS header.
    FALSE_RETURN_V_MSG_E(pkt.data != nullptr && pkt.size >= ADTS_FIXED_HEADER_SIZE, 0,
        "AAC ADTS parse failed due to invalid packet, size=" PUBLIC_LOG_D32, pkt.size);
    const uint8_t *data = pkt.data;
    const bool isAdts = (data[0] == ADTS_SYNCWORD_BYTE0) &&
        ((data[1] & ADTS_SYNCWORD_MASK_BYTE1) == ADTS_SYNCWORD_MASK_BYTE1);
    if (!isAdts) {
        return 0;
    }
    const int32_t rawBlocks = static_cast<int32_t>(data[6] & ADTS_RAW_DATA_BLOCKS_MASK);
    // ADTS header stores (raw_data_blocks_in_frame), actual blocks = rawBlocks + 1.
    return AAC_SAMPLES_PER_RAW_DATA_BLOCK * (rawBlocks + 1);
}

bool FFmpegDemuxerPlugin::SupplementAudioDurationIfNeeded(std::shared_ptr<AVBuffer> sample, const AVPacket &firstPkt,
    const AVStreamSnapshot &snapshot)
{
    FALSE_RETURN_V_MSG_E(sample != nullptr && sample->meta_ != nullptr, false, "Sample or meta is nullptr");
    const bool hasInvalidDuration = (firstPkt.duration == AV_NOPTS_VALUE) || (firstPkt.duration <= 0);
    if (!hasInvalidDuration || sample->duration_ > 0) {
        return false;
    }
    FALSE_RETURN_V_MSG_E(snapshot.sampleRate > 0, false,
        "Invalid sampleRate=" PUBLIC_LOG_D32 " when supplement duration, codecId=" PUBLIC_LOG_D32
        " pktSize=" PUBLIC_LOG_D32,
        snapshot.sampleRate, static_cast<int32_t>(snapshot.codecId), firstPkt.size);

    int32_t frameSamples = snapshot.frameSize;
    if (frameSamples <= 0) {
        frameSamples = GetFrameSamplesFromFFmpeg(snapshot, firstPkt.size);
    }
    if (frameSamples <= 0 && snapshot.codecId == AV_CODEC_ID_AAC) {
        frameSamples = GetAacFrameSamplesFromAdts(firstPkt);
    }
    if (frameSamples <= 0) {
        return false;
    }
    const int64_t durationUs = (static_cast<int64_t>(frameSamples) * US_PER_SEC) / snapshot.sampleRate;
    FALSE_RETURN_V_MSG_E(durationUs > 0, false,
        "Invalid durationUs=" PUBLIC_LOG_D64 ", frameSamples=" PUBLIC_LOG_D32 " sampleRate=" PUBLIC_LOG_D32,
        durationUs, frameSamples, snapshot.sampleRate);
    sample->duration_ = durationUs;
    sample->meta_->Set<Media::Tag::BUFFER_DURATION>(durationUs);
    return true;
}

bool FFmpegDemuxerPlugin::SupplementAudioPtsDtsIfNeeded(std::shared_ptr<AVBuffer> sample, const AVPacket &firstPkt,
    const AVStreamSnapshot &snapshot, uint32_t trackIndex)
{
    FALSE_RETURN_V_MSG_E(sample != nullptr && sample->meta_ != nullptr, false, "Sample or meta is nullptr");
    const bool hasInvalidPts = (firstPkt.pts == AV_NOPTS_VALUE);
    const bool hasInvalidDts = (firstPkt.dts == AV_NOPTS_VALUE);
    if (!hasInvalidPts && !hasInvalidDts) {
        return false;
    }

    if (hasInvalidDts && !hasInvalidPts) {
        sample->dts_ = sample->pts_;
        sample->meta_->Set<Media::Tag::BUFFER_DECODING_TIMESTAMP>(sample->pts_);
        return true;
    }
    if (hasInvalidPts && !hasInvalidDts) {
        sample->pts_ = sample->dts_;
        return true;
    }

    const auto &dfx = trackDfxInfoMap_[static_cast<int32_t>(trackIndex)];
    const int64_t stepDuration = (dfx.lastDuration > 0) ? dfx.lastDuration : sample->duration_;
    FALSE_RETURN_V_MSG_E(stepDuration > 0, false,
        "Cannot supplement pts/dts without duration, track=" PUBLIC_LOG_U32 " lastPts=" PUBLIC_LOG_D64
        " lastDuration=" PUBLIC_LOG_D64 " sampleDuration=" PUBLIC_LOG_D64,
        trackIndex, dfx.lastPts, dfx.lastDuration, sample->duration_);

    int64_t nextPtsUs = AV_NOPTS_VALUE;
    if (dfx.lastPts != AV_NOPTS_VALUE) {
        nextPtsUs = dfx.lastPts + stepDuration;
    } else if (snapshot.startTime != AV_NOPTS_VALUE) {
        nextPtsUs = AvTime2Us(ConvertTimeFromFFmpeg(snapshot.startTime, snapshot.timeBase));
    } else {
        // No history and no stream start_time: fall back to 0us as the origin.
        nextPtsUs = 0;
    }
    FALSE_RETURN_V_MSG_E(nextPtsUs != AV_NOPTS_VALUE, false, "Supplement pts/dts failed: nextPtsUs is NOPTS");

    sample->pts_ = nextPtsUs;
    sample->dts_ = nextPtsUs;
    sample->meta_->Set<Media::Tag::BUFFER_DECODING_TIMESTAMP>(nextPtsUs);
    return true;
}

Status FFmpegDemuxerPlugin::BufferIsValid(std::shared_ptr<AVBuffer> sample, std::shared_ptr<SamplePacket> samplePacket)
{
    FALSE_RETURN_V_MSG_E(samplePacket != nullptr && samplePacket->pkts.size() > 0 &&
        samplePacket->pkts[0] != nullptr && samplePacket->pkts[0]->GetAVPacket() != nullptr &&
        samplePacket->pkts[0]->GetSize() >= 0,
        Status::ERROR_INVALID_OPERATION, "Input packet is nullptr or empty");
    uint32_t trackId = static_cast<uint32_t>(samplePacket->pkts[0]->GetStreamIndex());
    const AVStreamSnapshot* snapshot = GetStreamSnapshot(trackId);
    FALSE_RETURN_V_MSG_E(snapshot != nullptr && snapshot->valid,
        Status::ERROR_INVALID_OPERATION, "Stream snapshot is invalid");
    MEDIA_LOG_D("Convert packet info for track " PUBLIC_LOG_D32, samplePacket->pkts[0]->GetStreamIndex());
    // Sync read needs check memory_, async read doesn't.
    bool isAsyncRead = (readModeFlags_.load(std::memory_order_acquire) & ReadModeToFlags(ReadMode::ASYNC)) != 0;
    if (isAsyncRead) {
        FALSE_RETURN_V_MSG_E(sample != nullptr && sample->meta_ != nullptr, Status::ERROR_INVALID_OPERATION,
            "Input sample is error");
    } else {
        FALSE_RETURN_V_MSG_E(sample != nullptr && sample->memory_ != nullptr && sample->meta_ != nullptr,
            Status::ERROR_INVALID_OPERATION, "Input sample is nullptr");
        FALSE_RETURN_V_MSG_E(sample->memory_->GetCapacity() >= 0, Status::ERROR_INVALID_DATA,
            "Invalid capability[%{public}d]", sample->memory_->GetCapacity());
    }
    return Status::OK;
}

void FFmpegDemuxerPlugin::UpdateLastPacketInfo(int32_t trackId, int64_t pts, int64_t pos, int64_t duration)
{
    trackDfxInfoMap_[trackId].lastPts = pts;
    trackDfxInfoMap_[trackId].lastDuration = duration;
    trackDfxInfoMap_[trackId].lastPos = pos;
}

Status FFmpegDemuxerPlugin::PreparePacketForConversion(std::shared_ptr<AVBuffer> sample,
    std::shared_ptr<SamplePacket> samplePacket, AVPacketWrapperPtr& tempPktWrapper, bool& combined)
{
    tempPktWrapper = CombinePackets(samplePacket);
    FALSE_RETURN_V_MSG_E(tempPktWrapper != nullptr && tempPktWrapper->GetAVPacket() != nullptr,
        Status::ERROR_INVALID_OPERATION, "Combine packets failed");
    combined = tempPktWrapper != nullptr && tempPktWrapper != samplePacket->pkts[0];
    if (cacheQueue_.ResetInfo(samplePacket) == false) {
        MEDIA_LOG_D("Reset info failed");
    }
    Status ret = ConvertPacketToAnnexb(sample, tempPktWrapper, samplePacket);
    if (ret != Status::OK && combined) {
        tempPktWrapper.reset();
    }
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Convert annexb failed");
    if (cacheQueue_.SetInfo(samplePacket) == false) {
        MEDIA_LOG_D("Set info failed");
    }
    return Status::OK;
}

Status FFmpegDemuxerPlugin::PrepareBufferMetadata(std::shared_ptr<AVBuffer> sample,
    std::shared_ptr<SamplePacket> samplePacket, AVPacketWrapperPtr tempPktWrapper, uint32_t& copySize)
{
    FALSE_RETURN_V_MSG_E(tempPktWrapper->GetSize() >= 0 &&
        static_cast<uint32_t>(tempPktWrapper->GetSize()) >= samplePacket->offset, Status::ERROR_INVALID_DATA,
        "Invalid size[%{public}d] offset[%{public}u]", tempPktWrapper->GetSize(), samplePacket->offset);
    uint32_t remainSize = static_cast<uint32_t>(tempPktWrapper->GetSize()) - samplePacket->offset;
    uint32_t capability = static_cast<uint32_t>(sample->memory_->GetCapacity()); // memory_ is checked in BufferIsValid
    copySize = remainSize < capability ? remainSize : capability;
    MEDIA_LOG_D("Convert size [" PUBLIC_LOG_D32 "/" PUBLIC_LOG_U32 "/" PUBLIC_LOG_U32 "/" PUBLIC_LOG_U32 "]",
        tempPktWrapper->GetSize(), remainSize, copySize, samplePacket->offset);
    SetDrmCencInfo(sample, samplePacket);
    sample->flag_ = ConvertFlagsFromFFmpeg(*tempPktWrapper->GetAVPacket(),
        (copySize != static_cast<uint32_t>(tempPktWrapper->GetSize())));
    return Status::OK;
}

Status FFmpegDemuxerPlugin::WritePacketDataAndUpdateInfo(std::shared_ptr<AVBuffer> sample,
    std::shared_ptr<SamplePacket> samplePacket, AVPacketWrapperPtr tempPktWrapper,
    uint32_t copySize, bool combined)
{
    Status ret = WriteBuffer(sample, tempPktWrapper->GetData() + samplePacket->offset, copySize);
    if (ret != Status::OK && combined) {
        tempPktWrapper.reset();
    }
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Write buffer failed");
    if (!samplePacket->isEOS) {
        UpdateLastPacketInfo(tempPktWrapper->GetStreamIndex(), sample->pts_, tempPktWrapper->GetPos(),
            sample->duration_);
    }
    
#ifdef BUILD_ENG_VERSION
    DumpParam dumpParam {DumpMode(DUMP_AVBUFFER_OUTPUT & dumpMode_), tempPktWrapper->GetData() + samplePacket->offset,
        tempPktWrapper->GetStreamIndex(), -1, copySize, trackDfxInfoMap_[tempPktWrapper->GetStreamIndex()].frameIndex++,
        tempPktWrapper->GetPts(), -1};
    Dump(dumpParam);
#endif
    if (combined) {
        tempPktWrapper.reset();
    }
    return Status::OK;
}

Status FFmpegDemuxerPlugin::ConvertAVPacketToSample(
    std::shared_ptr<AVBuffer> sample, std::shared_ptr<SamplePacket> samplePacket)
{
    Status bufferIsValid = BufferIsValid(sample, samplePacket);
    FALSE_RETURN_V_MSG_E(bufferIsValid == Status::OK, bufferIsValid, "AVBuffer or packet is invalid");
    WriteBufferAttr(sample, samplePacket);

    AVPacketWrapperPtr tempPktWrapper;
    bool combined = false;
    Status ret = PreparePacketForConversion(sample, samplePacket, tempPktWrapper, combined);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Prepare packet for conversion failed");

    if (tempPktWrapper != nullptr) {
        MaybeInitSeekCalibAfterRead(tempPktWrapper->GetStreamIndex(), tempPktWrapper->GetAVPacket());
    }

    uint32_t copySize = 0;
    ret = PrepareBufferMetadata(sample, samplePacket, tempPktWrapper, copySize);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Prepare buffer metadata failed");

    ret = WritePacketDataAndUpdateInfo(sample, samplePacket, tempPktWrapper, copySize, combined);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Write packet data failed");

    uint32_t remainSize = static_cast<uint32_t>(tempPktWrapper->GetSize()) - samplePacket->offset;
    if (copySize < remainSize) {
        FALSE_RETURN_V_MSG_E(samplePacket->offset <= UINT32_MAX - copySize, Status::ERROR_INVALID_DATA,
            "Invalid offset[%{public}u] copySize[%{public}u]", samplePacket->offset, copySize);
        samplePacket->offset += copySize;
        MEDIA_LOG_D("Buffer is not enough, next buffer to copy remain data");
        return Status::ERROR_NOT_ENOUGH_DATA;
    }
    return Status::OK;
}

Status FFmpegDemuxerPlugin::PushEOSToAllCache()
{
    std::lock_guard<std::mutex> lock(selectedTrackMutex_);
    Status ret = Status::OK;
    for (size_t i = 0; i < selectedTrackIds_.size(); ++i) {
        auto streamIndex = selectedTrackIds_[i];
        AVCODEC_LOG_LIMIT_IN_TIME(AVCODEC_LOGI, LOG_INTERVAL_MS, LOG_MAX_COUNT, "Track " PUBLIC_LOG_D32, streamIndex);
        std::shared_ptr<SamplePacket> eosSample = std::make_shared<SamplePacket>();
        eosSample->isEOS = true;
        cacheQueue_.Push(streamIndex, eosSample);
        ret = CheckCacheDataLimit(streamIndex);
    }
    return ret;
}

bool FFmpegDemuxerPlugin::WebvttPktProcess(AVPacket *pkt)
{
    if (pkt == nullptr) {
        return false;
    }
    auto trackId = pkt->stream_index;
    if (pkt->size > 0) {    // vttc
        return false;
    }
    // vtte
    if (!cacheQueue_.HasCache(trackId)) {
        av_packet_unref(pkt);
        return true;
    }
    std::shared_ptr<SamplePacket> cacheSamplePacket = cacheQueue_.Back(static_cast<uint32_t>(trackId));
    if (cacheSamplePacket == nullptr || cacheSamplePacket->pkts.empty() || cacheSamplePacket->pkts[0] == nullptr) {
        av_packet_unref(pkt);
        return true;
    }
    AVPacketWrapperPtr firstWrapper = cacheSamplePacket->pkts[0];
    AVPacket *firstPkt = firstWrapper != nullptr ? firstWrapper->GetAVPacket() : nullptr;
    if (firstPkt != nullptr && firstPkt->duration == 0 &&
        pkt->pts != AV_NOPTS_VALUE && firstPkt->pts != AV_NOPTS_VALUE) {
        bool subRet = SignedIntSafeSub(pkt->pts, firstPkt->pts, firstPkt->duration);
        if (!subRet) {
            MEDIA_LOG_E("Failed to calculate duration");
            av_packet_unref(pkt);
            return true;
        }
    }
    av_packet_unref(pkt);
    return true;
}

bool FFmpegDemuxerPlugin::IsWebvttMP4(const AVStream *avStream)
{
    return (avStream->codecpar->codec_id == AV_CODEC_ID_WEBVTT && FFmpegFormatHelper::IsMpeg4File(fileType_));
}

void FFmpegDemuxerPlugin::WebvttMP4EOSProcess(const AVPacket *pkt)
{
    if (pkt == nullptr || pkt->size != 0 || formatContext_ == nullptr || formatContext_->streams == nullptr ||
        pkt->stream_index < 0 || static_cast<uint32_t>(pkt->stream_index) >= formatContext_->nb_streams) {
        return;
    }
    auto trackId = static_cast<uint32_t>(pkt->stream_index);
    AVStream *avStream = formatContext_->streams[trackId];
    if (avStream == nullptr || avStream->codecpar == nullptr || !IsWebvttMP4(avStream) ||
        !cacheQueue_.HasCache(trackId)) {
        return;
    }
    std::shared_ptr<SamplePacket> cacheSamplePacket = cacheQueue_.Back(static_cast<uint32_t>(trackId));
    if (cacheSamplePacket == nullptr || cacheSamplePacket->pkts.empty() || cacheSamplePacket->pkts[0] == nullptr) {
        return;
    }
    AVPacketWrapperPtr firstWrapper = cacheSamplePacket->pkts[0];
    AVPacket *firstPkt = (firstWrapper != nullptr) ? firstWrapper->GetAVPacket() : nullptr;
    if (firstPkt != nullptr && firstPkt->duration == 0 && avStream->duration != AV_NOPTS_VALUE &&
        firstPkt->pts != AV_NOPTS_VALUE && !SignedIntSafeSub(avStream->duration, firstPkt->pts, firstPkt->duration)) {
        MEDIA_LOG_E("Failed to calculate WebVTT packet duration");
    }
}

void FFmpegDemuxerPlugin::ResetContext()
{
    if (formatContext_ != nullptr && formatContext_->pb != nullptr) {
        formatContext_->pb->eof_reached = 0;
        formatContext_->pb->error = 0;
    }
    ioContext_.retry = false;
    ioContext_.readStartTimeMs = 0;
}

bool FFmpegDemuxerPlugin::SelectedVideo()
{
    for (uint32_t index : selectedTrackIds_) {
        const AVStreamSnapshot* snapshot = GetStreamSnapshot(index);
        FALSE_RETURN_V_NOLOG(snapshot != nullptr && snapshot->valid, false);
        if (snapshot->codecType == AVMEDIA_TYPE_VIDEO) {
            return true;
        }
    }
    return false;
}

bool FFmpegDemuxerPlugin::NeedDropAfterSeek(uint32_t trackId, int64_t pts)
{
    FALSE_RETURN_V_NOLOG(seekTime_ != AV_NOPTS_VALUE && seekMode_ == SeekMode::SEEK_NEXT_SYNC, false);
    FALSE_RETURN_V_NOLOG(fileType_ != FileType::OGG && fileType_ != FileType::UNKNOW, false);
    const AVStreamSnapshot* snapshot = GetStreamSnapshot(trackId);
    FALSE_RETURN_V_NOLOG(snapshot != nullptr && snapshot->valid, false);
    FALSE_RETURN_V_NOLOG(snapshot->startTime != AV_NOPTS_VALUE, false);
    if (snapshot->startTime < 0) {
        FALSE_RETURN_V_NOLOG(pts <= INT64_MAX + snapshot->startTime, false);
    } else if (snapshot->startTime > 0) {
        FALSE_RETURN_V_NOLOG(pts >= INT64_MIN + snapshot->startTime, false);
    }
    if (!SelectedVideo() && snapshot->isAudio && // audio seek
        AvTime2Us(ConvertTimeFromFFmpeg(pts - snapshot->startTime, snapshot->timeBase)) < seekTime_ * MS_TO_US) {
        MEDIA_LOG_W("Seek frame behind time, drop");
        return true;
    }
    seekTime_ = AV_NOPTS_VALUE;
    return false;
}

int FFmpegDemuxerPlugin::AVReadFrameLimit(AVPacket *pkt)
{
    std::lock_guard<std::mutex> sLock(syncMutex_);
    if (!ioContext_.isLimitType) {
        return av_read_frame(formatContext_.get(), pkt);
    }

    ioContext_.isLimit = true;
    int ffmpegRet = av_read_frame(formatContext_.get(), pkt);
    ioContext_.isLimit = false;
    ioContext_.readSizeCnt = 0;
    return ffmpegRet;
}

Status FFmpegDemuxerPlugin::HandleReadFrameResult(int ffmpegRet)
{
    if (ffmpegRet == AVERROR_EOF) { // eos
        WebvttMP4EOSProcess(nullptr);
        Status ret = PushEOSToAllCache();
        FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Push eos failed");
        return Status::END_OF_STREAM;
    }
    if (ffmpegRet < 0) { // fail
        if (ioContext_.retry) {
            AVCODEC_LOG_LIMIT_IN_TIME(AVCODEC_LOGW, LOG_INTERVAL_MS, LOG_MAX_COUNT,
                "Call av_read_frame failed:" PUBLIC_LOG_S ", retry: " PUBLIC_LOG_D32,
                AVStrError(ffmpegRet).c_str(), int(ioContext_.retry));
            ResetContext();
            return Status::ERROR_AGAIN;
        }
        MEDIA_LOG_E("Call av_read_frame failed:" PUBLIC_LOG_S ", retry: " PUBLIC_LOG_D32,
            AVStrError(ffmpegRet).c_str(), int(ioContext_.retry));
        return Status::ERROR_UNKNOWN;
    }
    return Status::OK;
}

Status FFmpegDemuxerPlugin::ReadPacketToCacheQueue(const uint32_t readId)
{
    std::lock_guard<std::mutex> lock(mutex_);
    AVPacketWrapperPtr pktWrapper = nullptr;
    bool continueRead = true;
    Status ret = Status::OK;
    while (continueRead) {
        FALSE_RETURN_V(!isInterruptNeeded_.load(), Status::ERROR_WRONG_STATE);
        if (!pktWrapper) {
            pktWrapper = std::make_shared<AVPacketWrapper>();
            FALSE_RETURN_V_MSG_E(pktWrapper != nullptr && pktWrapper->GetAVPacket() != nullptr,
                Status::ERROR_NULL_POINTER, "Create AVPacketWrapper failed");
        }
        int ffmpegRet = AVReadFrameLimit(pktWrapper->GetAVPacket());
        Status accumulateStatus = Status::OK;
        auto action = ProcessAccumulateXpsPkt(pktWrapper, ffmpegRet, accumulateStatus);
        FALSE_RETURN_V_MSG_E(accumulateStatus == Status::OK, accumulateStatus, "PsAccumulateXpsPkt failed");
        if (action == AccumulateAction::ACCUMULATE_NOT_COMPLETED) {
            pktWrapper = nullptr;
            continue;
        }
        UpdMinTsPacketInfo(pktWrapper->GetAVPacket());
        ret = HandleReadFrameResult(ffmpegRet);
        if (ret != Status::OK) {
            AccumulateXpsPktReleaseAll();
            return ret;
        }
        auto trackId = pktWrapper->GetStreamIndex();
        if (!TrackIsSelected(trackId) || NeedDropAfterSeek(trackId, pktWrapper->GetPts())) {
            av_packet_unref(pktWrapper->GetAVPacket());
            continue;
        }
        AVStream *avStream = formatContext_->streams[trackId];
        if (IsWebvttMP4(avStream) && WebvttPktProcess(pktWrapper->GetAVPacket())) {
            pktWrapper.reset();
            break;
        } else if (!IsWebvttMP4(avStream) && (!NeedCombineFrame(readId) ||
            (cacheQueue_.HasCache(static_cast<uint32_t>(trackId)) &&
            IsBeginAsAnnexb(pktWrapper->GetData(), pktWrapper->GetSize())))) {
            continueRead = false;
        }
        ret = AddPacketToCacheQueue(pktWrapper);
        FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Add cache failed");
        // 生命周期交由 SamplePacket 持有，这里清掉本地引用，方便下一轮重新分配
        pktWrapper.reset();
    }
    return ret;
}

Status FFmpegDemuxerPlugin::SetEosSample(std::shared_ptr<AVBuffer> sample, bool replaceMemory)
{
    MEDIA_LOG_D("In");
    FALSE_RETURN_V_MSG_E(sample != nullptr, Status::ERROR_INVALID_PARAMETER, "AVBuffer is nullptr");
    if (!replaceMemory) {
        FALSE_RETURN_V_MSG_E(sample->memory_ != nullptr, Status::ERROR_INVALID_PARAMETER,
            "AVBuffer memory is nullptr");
    }
    sample->pts_ = 0;
    sample->flag_ = (uint32_t)(AVBufferFlag::EOS);
    if (replaceMemory) {
        auto avPacketWrapper = std::make_shared<AVPacketWrapper>();
        FALSE_RETURN_V_MSG_E(avPacketWrapper != nullptr && avPacketWrapper->GetAVPacket() != nullptr,
            Status::ERROR_INVALID_OPERATION, "Create pktWrapper failed");
        auto pkt = avPacketWrapper->GetAVPacket();
        int ret = av_new_packet(pkt, 1);
        FALSE_RETURN_V_MSG_E(ret >= 0, Status::ERROR_INVALID_OPERATION, "Call av_new_packet failed");
        auto avPacketMemory = std::make_shared<AVPacketMemory>(avPacketWrapper);
        FALSE_RETURN_V_MSG_E(avPacketMemory != nullptr, Status::ERROR_INVALID_OPERATION, "Create pktMemory failed");
        sample->memory_ = std::static_pointer_cast<Media::AVMemory>(avPacketMemory);
    } else {
        Status ret = WriteBuffer(sample, nullptr, 0);
        FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Write buffer failed");
    }
    AVCODEC_LOG_LIMIT_IN_TIME(AVCODEC_LOGI, LOG_INTERVAL_MS, LOG_MAX_COUNT, "Out");
    return Status::OK;
}

Status FFmpegDemuxerPlugin::Start()
{
    return Status::OK;
}

Status FFmpegDemuxerPlugin::Stop()
{
    return Status::OK;
}

// Write packet unimplemented, return 0
int FFmpegDemuxerPlugin::AVWritePacket(void* opaque, const uint8_t* buf, int bufSize)
{
    (void)opaque;
    (void)buf;
    (void)bufSize;
    return 0;
}

int FFmpegDemuxerPlugin::CheckContextIsValid(void* opaque, int &bufSize)
{
    int ret = -1;
    auto ioContext = static_cast<IOContext*>(opaque);
    FALSE_RETURN_V_MSG_E(ioContext != nullptr, ret, "IOContext is nullptr");
    FALSE_RETURN_V_MSG_E(ioContext->dataSource != nullptr, ret, "DataSource is nullptr");
    FALSE_RETURN_V_MSG_E(ioContext->offset <= INT64_MAX - static_cast<int64_t>(bufSize), ret, "Offset invalid");

    if (ioContext->dataSource->IsDash() && ioContext->eos == true) {
        AVCODEC_LOG_LIMIT_IN_TIME(AVCODEC_LOGI, LOG_INTERVAL_MS, LOG_MAX_COUNT, "Read eos");
        return AVERROR_EOF;
    }

    MEDIA_LOG_D("Offset: " PUBLIC_LOG_D64 ", totalSize: " PUBLIC_LOG_U64, ioContext->offset, ioContext->fileSize);
    if (ioContext->fileSize > 0) {
        FALSE_RETURN_V_MSG_E(static_cast<uint64_t>(ioContext->offset) <= ioContext->fileSize, ret, "Out of file size");
        if (static_cast<size_t>(ioContext->offset + bufSize) > ioContext->fileSize) {
            bufSize = static_cast<int64_t>(ioContext->fileSize) - ioContext->offset;
        }
    }

    if (ioContext->isLimit) {
        int32_t remainingSize = ioContext->sizeLimit - ioContext->readSizeCnt;
        if (remainingSize <= 0) {
            AVCODEC_LOG_LIMIT_IN_TIME(AVCODEC_LOGW, LOG_INTERVAL_MS, LOG_MAX_COUNT,
                "Read limit cur: " PUBLIC_LOG_D32 ", limit: " PUBLIC_LOG_D32 ", read: " PUBLIC_LOG_D32,
                ioContext->readSizeCnt, ioContext->sizeLimit, bufSize);
            return ret;
        }
        if (bufSize > remainingSize) {
            bufSize = remainingSize;
        }
    }
    return 0;
}

void FFmpegDemuxerPlugin::UpdateReadSizeCnt(IOContext* ioContext, int dataSize)
{
    if (ioContext == nullptr || !ioContext->isLimit || dataSize <= 0) {
        return;
    }
    int32_t remainingSize = ioContext->sizeLimit - ioContext->readSizeCnt;
    if (dataSize > remainingSize) {
        MEDIA_LOG_W("Actual read size exceeds limit, cur: " PUBLIC_LOG_D32 ", limit: " PUBLIC_LOG_D32
            ", read: " PUBLIC_LOG_D32, ioContext->readSizeCnt, ioContext->sizeLimit, dataSize);
        ioContext->readSizeCnt = ioContext->sizeLimit;
        return;
    }
    ioContext->readSizeCnt += dataSize;
}

int64_t FFmpegDemuxerPlugin::AVSeek(void* opaque, int64_t offset, int whence)
{
    auto ioContext = static_cast<IOContext*>(opaque);
    uint64_t newPos = 0;
    FALSE_RETURN_V_MSG_E(ioContext != nullptr, newPos, "IOContext is nullptr");
    switch (whence) {
        case SEEK_SET:
            newPos = static_cast<uint64_t>(offset);
            ioContext->offset = newPos;
            MEDIA_LOG_D("Whence: " PUBLIC_LOG_D32 ", pos = " PUBLIC_LOG_D64 ", newPos = " PUBLIC_LOG_U64,
                whence, offset, newPos);
            break;
        case SEEK_CUR:
            newPos = ioContext->offset + offset;
            MEDIA_LOG_D("Whence: " PUBLIC_LOG_D32 ", pos = " PUBLIC_LOG_D64 ", newPos = " PUBLIC_LOG_U64,
                whence, offset, newPos);
            break;
        case SEEK_END:
        case AVSEEK_SIZE: {
            FALSE_RETURN_V_MSG_E(ioContext->dataSource != nullptr, newPos, "DataSource is nullptr");
            if (ioContext->dataSource->IsDash()) {
                return -1;
            }
            uint64_t mediaDataSize = 0;
            if (ioContext->dataSource->GetSize(mediaDataSize) == Status::OK && (mediaDataSize > 0)) {
                newPos = mediaDataSize + offset;
                MEDIA_LOG_D("Whence: " PUBLIC_LOG_D32 ", pos = " PUBLIC_LOG_D64 ", newPos = " PUBLIC_LOG_U64,
                    whence, offset, newPos);
            }
            break;
        }
        default:
            MEDIA_LOG_E("Unexpected whence " PUBLIC_LOG_D32, whence);
            break;
    }
    if (whence != AVSEEK_SIZE) {
        ioContext->offset = newPos;
    }
    MEDIA_LOG_D("Current offset: " PUBLIC_LOG_D64 ", new pos: " PUBLIC_LOG_U64, ioContext->offset, newPos);
    return newPos;
}

AVIOContext* FFmpegDemuxerPlugin::AllocAVIOContext(int flags, IOContext *ioContext)
{
    auto buffer = static_cast<unsigned char*>(av_malloc(DEFAULT_READ_SIZE));
    FALSE_RETURN_V_MSG_E(buffer != nullptr, nullptr, "Call av_malloc failed");

    AVIOContext* avioContext = avio_alloc_context(
        buffer, DEFAULT_READ_SIZE,
        static_cast<int>(static_cast<uint32_t>(flags) & static_cast<uint32_t>(AVIO_FLAG_WRITE)),
        static_cast<void*>(ioContext),
        AVReadPacket, AVWritePacket, AVSeek);
    if (avioContext == nullptr) {
        MEDIA_LOG_E("Call avio_alloc_context failed");
        av_free(buffer);
        return nullptr;
    }
    avioContext->seekable = (seekable_ == Seekable::SEEKABLE) ? AVIO_SEEKABLE_NORMAL : 0;
    if (!(static_cast<uint32_t>(flags) & static_cast<uint32_t>(AVIO_FLAG_WRITE))) {
        avioContext->buf_ptr = avioContext->buf_end;
        avioContext->write_flag = 0;
    }
    return avioContext;
}

void FreeContext(AVFormatContext* formatContext, AVIOContext* avioContext)
{
    if (formatContext) {
        avformat_close_input(&formatContext);
    }
    if (avioContext) {
        if (avioContext->buffer) {
            av_freep(&(avioContext->buffer));
        }
        avio_context_free(&avioContext);
    }
}

int32_t ParseHeader(AVFormatContext* formatContext, std::shared_ptr<AVInputFormat> pluginImpl, AVDictionary **options)
{
    FALSE_RETURN_V_MSG_E(formatContext && pluginImpl, -1, "AVFormatContext is nullptr");
    MediaAVCodec::AVCodecTrace trace("ffmpeg_init");

    AVIOContext* avioContext = formatContext->pb;
    auto begin = std::chrono::steady_clock::now();
    int ret = avformat_open_input(&formatContext, nullptr, pluginImpl.get(), options);
    if (ret < 0) {
        FreeContext(formatContext, avioContext);
        MEDIA_LOG_E("Call avformat_open_input failed by " PUBLIC_LOG_S ", err:" PUBLIC_LOG_S,
            pluginImpl->name, AVStrError(ret).c_str());
        return ret;
    }

    const AVDictionaryEntry *type = av_dict_get(formatContext->metadata, "major_brand", NULL, 0);
    if (IsHeifFormat(type != nullptr ? type->value : nullptr)) {
        FreeContext(formatContext, avioContext);
        MEDIA_LOG_E("HEIF format is not supported");
        return -1;
    }

    auto open = std::chrono::steady_clock::now();
    if (FFmpegFormatHelper::GetFileTypeByName(*formatContext) == FileType::FLV) { // Fix init live-flv-source too slow
        formatContext->probesize = LIVE_FLV_PROBE_SIZE;
    }

    ret = avformat_find_stream_info(formatContext, NULL);
    auto parse = std::chrono::steady_clock::now();
    int64_t openSpend = static_cast<int64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(open - begin).count());
    int64_t parseSpend = static_cast<int64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(parse - open).count());
    if ((parseSpend < 0) || (openSpend > INT64_MAX - parseSpend) || (openSpend + parseSpend > INIT_TIME_THRESHOLD)) {
        MEDIA_LOG_W("Spend [" PUBLIC_LOG_D64 "/" PUBLIC_LOG_D64 "]", openSpend, parseSpend);
    }
    if (ret < 0) {
        FreeContext(formatContext, avioContext);
        MEDIA_LOG_E("Parse stream info failed by " PUBLIC_LOG_S ", err:" PUBLIC_LOG_S,
            pluginImpl->name, AVStrError(ret).c_str());
        return ret;
    }
    return 0;
}

std::shared_ptr<AVFormatContext> FFmpegDemuxerPlugin::InitAVFormatContext(IOContext *ioContext)
{
    AVFormatContext* formatContext = avformat_alloc_context();
    FALSE_RETURN_V_MSG_E(formatContext != nullptr, nullptr, "AVFormatContext is nullptr");

    formatContext->pb = AllocAVIOContext(AVIO_FLAG_READ, ioContext);
    if (formatContext->pb == nullptr) {
        FreeContext(formatContext, nullptr);
        return nullptr;
    }

    formatContext->flags = static_cast<uint32_t>(formatContext->flags) | static_cast<uint32_t>(AVFMT_FLAG_CUSTOM_IO);
    if (std::string(pluginImpl_->name) == PLUGIN_NAME_MP3) {
        formatContext->flags =
            static_cast<uint32_t>(formatContext->flags) | static_cast<uint32_t>(AVFMT_FLAG_FAST_SEEK);
    }
    AVDictionary *options = nullptr;
    if (ioContext_.dataSource != nullptr && ioContext_.dataSource->IsDash()) {
        av_dict_set(&options, "use_tfdt", "true", 0);
    }
    if (demuxerMode_ == Plugins::DemuxerMode::FAST_INIT) {
        av_dict_set_int(&formatContext->metadata, "fast_init", 1, 0);
    }
    int ret = ParseHeader(formatContext, pluginImpl_, &options);
    av_dict_free(&options);
    FALSE_RETURN_V_MSG_E(ret >= 0, nullptr, "ParseHeader failed");

    std::shared_ptr<AVFormatContext> retFormatContext =
        std::shared_ptr<AVFormatContext>(formatContext, [](AVFormatContext *ptr) {
            if (ptr) {
                auto ctx = ptr->pb;
                avformat_close_input(&ptr);
                if (ctx) {
                    ctx->opaque = nullptr;
                    av_freep(&(ctx->buffer));
                    av_opt_free(ctx);
                    avio_context_free(&ctx);
                    ctx = nullptr;
                }
            }
        });
    return retFormatContext;
}

void FFmpegDemuxerPlugin::NotifyInitializationCompleted()
{
    ioContext_.initCompleted = true;
    if (ioContext_.initDownloadDataSize >= INIT_DOWNLOADS_DATA_SIZE_THRESHOLD) {
        MEDIA_LOG_I("Large init size " PUBLIC_LOG_U64, ioContext_.initDownloadDataSize);
    }
}

void FFmpegDemuxerPlugin::InitIoContextInDemuxer(const std::shared_ptr<DataSource>& source)
{
    ioContext_.dataSource = source;
    ioContext_.offset = 0;
    ioContext_.eos = false;
    ioContext_.dumpMode = dumpMode_;
    seekable_ = ioContext_.dataSource->IsDash() ? Plugins::Seekable::UNSEEKABLE : source->GetSeekable();
    if (seekable_ == Plugins::Seekable::SEEKABLE) {
        ioContext_.dataSource->GetSize(ioContext_.fileSize);
    } else {
        ioContext_.fileSize = -1;
    }
    MEDIA_LOG_I("FileSize: " PUBLIC_LOG_U64 ", seekable: " PUBLIC_LOG_D32, ioContext_.fileSize, seekable_);
}

void FFmpegDemuxerPlugin::PrepareSetDataSourceContext()
{
    ioContext_.retry = false;
    ioContext_.initErrorAgain = false;
    if (ioContext_.readTimeoutMs > 0) {
        ioContext_.readStartTimeMs = 0;
    }
    if (ioContext_.invokerType != InvokerType::INIT) {
        std::lock_guard<std::mutex> initLock(ioContext_.invokerTypeMutex);
        ioContext_.invokerType = InvokerType::INIT;
    }
}

Status FFmpegDemuxerPlugin::InitInputFormatContext()
{
    {
        std::lock_guard<std::mutex> glock(g_mtx);
        auto inputFormat = av_find_input_format(ProcessPluginName(pluginName_).c_str());
        pluginImpl_ = std::shared_ptr<AVInputFormat>(const_cast<AVInputFormat*>(inputFormat), [](void*) {});
    }
    FALSE_RETURN_V_MSG_E(pluginImpl_ != nullptr, Status::ERROR_UNSUPPORTED_FORMAT, "No match inputformat");
    {
        std::lock_guard<std::mutex> selectedTrackLock(selectedTrackMutex_);
        formatContext_ = InitAVFormatContext(&ioContext_);
    }
    if (formatContext_ != nullptr) {
        return Status::OK;
    }
    if (ioContext_.retry) {
        MEDIA_LOG_E("SetDataSource failed cause not enough data");
        return Status::ERROR_NOT_ENOUGH_DATA;
    }
    MEDIA_LOG_E("AVFormatContext is nullptr");
    return Status::ERROR_UNKNOWN;
}

Status FFmpegDemuxerPlugin::SetDataSource(const std::shared_ptr<DataSource>& source,
    const std::shared_ptr<Media::Meta>& configs)
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    FALSE_RETURN_V_MSG_E(formatContext_ == nullptr, Status::ERROR_WRONG_STATE,
        "AVFormatContext has been initialized");
    FALSE_RETURN_V_MSG_E(source != nullptr, Status::ERROR_INVALID_PARAMETER, "DataSource is nullptr");
    if (configs != nullptr) {
        if (configs->Get<Tag::MEDIA_DEMUXER_MODE>(demuxerMode_)) {
            MEDIA_LOG_I("DemuxerMode: " PUBLIC_LOG_U32, static_cast<uint32_t>(demuxerMode_));
        }
    }
    PrepareSetDataSourceContext();
    if (!setLimitByUser) {
        cachelimitSize_ = DEFAULT_CACHE_LIMIT;
    }
    outOfLimit_ = false;
    auto id = HiviewDFX::XCollie::GetInstance().SetTimer("av_codec::demuxer_setdatasource", SETTIMER_TIMEOUT,
        nullptr, nullptr, HiviewDFX::XCOLLIE_FLAG_LOG);
    InitIoContextInDemuxer(source);
    Status ret = InitInputFormatContext();
    if (ret != Status::OK) {
        return ret;
    }
    fileType_ = FFmpegFormatHelper::GetFileTypeByName(*formatContext_);
    InitParser();

    SetAVReadFrameLimitDefault();

    // Create stream snapshots to avoid data race when accessing formatContext_->streams
    UpdateStreamSnapshots();

    // parse media info
    GetMediaInfo();
    ParserBoxInfo();

    SetAVReadFrameLimit();

    // check param
    if (ioContext_.retry && !HasCodecParameters()) {
        ResetParam();
        MEDIA_LOG_E("SetDataSource failed cause not enough data");
        return Status::ERROR_NOT_ENOUGH_DATA;
    }
    NotifyInitializationCompleted();
    MEDIA_LOG_I("Out");
    HiviewDFX::XCollie::GetInstance().CancelTimer(id);
    return Status::OK;
}

void FFmpegDemuxerPlugin::UpdateStreamSnapshots()
{
    streamSnapshots_.clear();
    if (formatContext_ == nullptr) {
        return;
    }
    streamSnapshots_.reserve(formatContext_->nb_streams);
    for (uint32_t i = 0; i < formatContext_->nb_streams; ++i) {
        AVStreamSnapshot snapshot;
        AVStream* stream = formatContext_->streams[i];
        if (stream != nullptr && stream->codecpar != nullptr) {
            snapshot.valid = true;
            snapshot.codecId = stream->codecpar->codec_id;
            snapshot.codecType = stream->codecpar->codec_type;
            snapshot.timeBase = stream->time_base;
            snapshot.sampleRate = stream->codecpar->sample_rate;
            snapshot.frameSize = stream->codecpar->frame_size;
            snapshot.channels = stream->codecpar->ch_layout.nb_channels;
            snapshot.blockAlign = stream->codecpar->block_align;
            snapshot.bitsPerCodedSample = stream->codecpar->bits_per_coded_sample;
            snapshot.bitRate = stream->codecpar->bit_rate;
            snapshot.codecTag = stream->codecpar->codec_tag;
            snapshot.extradataSize = stream->codecpar->extradata_size;
            snapshot.startTime = stream->start_time;
            snapshot.isVideo = FFmpegFormatHelper::IsVideoType(*stream);
            snapshot.isAudio = FFmpegFormatHelper::IsAudioType(*stream);
            snapshot.needCombineFrame =
                ((fileType_ == FileType::MPEGTS || fileType_ == FileType::MPEGPS) &&
                snapshot.codecId == AV_CODEC_ID_HEVC);
        }
        streamSnapshots_.emplace_back(snapshot);
    }
}

const FFmpegDemuxerPlugin::AVStreamSnapshot* FFmpegDemuxerPlugin::GetStreamSnapshot(uint32_t trackId) const
{
    if (trackId >= streamSnapshots_.size()) {
        return nullptr;
    }
    return &streamSnapshots_[trackId];
}

FFmpegDemuxerPlugin::AVStreamSnapshot* FFmpegDemuxerPlugin::GetStreamSnapshotForUpdate(uint32_t trackId)
{
    if (trackId >= streamSnapshots_.size()) {
        return nullptr;
    }
    return &streamSnapshots_[trackId];
}

static bool CheckProbScore(const std::string& pluginName, const int32_t probScore)
{
    if (probScore >= DEF_PROBE_SCORE_LIMIT) {
        return true;
    }

    std::string pluginType = pluginName.substr(std::string(PLUGIN_NAME_PREFIX).size());
    if (StartWith(pluginType.c_str(), PLUGIN_NAME_MP3) && probScore > MP3_PROBE_SCORE_LIMIT) {
        return true;
    }

    return false;
}

Status FFmpegDemuxerPlugin::SetDataSourceWithProbSize(const std::shared_ptr<DataSource>& source,
    const int32_t probSize)
{
    std::unique_lock<std::shared_mutex> lock(sharedMutex_);
    FALSE_RETURN_V_MSG_E(formatContext_ == nullptr, Status::ERROR_WRONG_STATE,
        "AVFormatContext has been initialized");
    FALSE_RETURN_V_MSG_E(source != nullptr, Status::ERROR_INVALID_PARAMETER, "DataSource is nullptr");
    FALSE_RETURN_V_MSG_E(probSize >= 0, Status::ERROR_INVALID_PARAMETER, "probSize is invalid");
    
    int32_t probScore = SniffWithSize(pluginName_, source, probSize);
    FALSE_RETURN_V_MSG_E(CheckProbScore(pluginName_, probScore), Status::ERROR_INVALID_PARAMETER,
        "source and inputformat mismatch");
    lock.unlock();

    return SetDataSource(source);
}

bool FFmpegDemuxerPlugin::HasCodecParameters()
{
    int32_t param;
    FALSE_RETURN_V_MSG_E(static_cast<size_t>(formatContext_->nb_streams) == mediaInfo_.tracks.size(), false,
        "mediaInfo is error");
    for (uint32_t i = 0; i < formatContext_->nb_streams; i++) {
        auto avStream = formatContext_->streams[i];
        FALSE_RETURN_V_MSG_E(avStream != nullptr && avStream->codecpar != nullptr, false, "AVStream is nullptr");
        Meta &format = mediaInfo_.tracks[i];
        bool flag = !HaveValidParser(avStream->codecpar->codec_id) ||
            (HaveValidParser(avStream->codecpar->codec_id) && streamParsers_ != nullptr);
        if (FFmpegFormatHelper::IsAudioType(*avStream)) {
            FALSE_RETURN_V_MSG_E(format.Get<Tag::AUDIO_CHANNEL_COUNT>(param), false,
                "unspecified channel_count");
            FALSE_RETURN_V_MSG_E(format.Get<Tag::AUDIO_SAMPLE_RATE>(param), false, "unspecified sample_rate");
        } else if (FFmpegFormatHelper::IsVideoType(*avStream)) {
            FALSE_RETURN_V_MSG_E(flag && format.Get<Tag::VIDEO_WIDTH>(param), false, "unspecified width");
            FALSE_RETURN_V_MSG_E(flag && format.Get<Tag::VIDEO_HEIGHT>(param), false, "unspecified height");
        }
    }
    return true;
}

void FFmpegDemuxerPlugin::InitParser()
{
    FALSE_RETURN_MSG(formatContext_ != nullptr, "AVFormatContext is nullptr");
    streamParsers_ = std::make_shared<MultiStreamParserManager>();
    for (uint32_t trackIndex = 0; trackIndex < formatContext_->nb_streams; ++trackIndex) {
        if (formatContext_->streams[trackIndex] == nullptr ||
            formatContext_->streams[trackIndex]->codecpar == nullptr) {
            MEDIA_LOG_W("Track " PUBLIC_LOG_U32 " info is nullptr", trackIndex);
            continue;
        }
        if (g_bitstreamFilterMap.count(formatContext_->streams[trackIndex]->codecpar->codec_id) != 0) {
            InitBitStreamContext(*(formatContext_->streams[trackIndex]));
            continue;
        }
        if (HaveValidParser(formatContext_->streams[trackIndex]->codecpar->codec_id) && streamParsers_ != nullptr) {
            Status ret = streamParsers_->Create(
                trackIndex, g_streamParserMap.at(formatContext_->streams[trackIndex]->codecpar->codec_id));
            if (ret != Status::OK) {
                MEDIA_LOG_W("Init failed");
            } else {
                MEDIA_LOG_D("Track " PUBLIC_LOG_D32 " will be converted", trackIndex);
            }
        }
    }
}

Status FFmpegDemuxerPlugin::GetMediaInfo(MediaInfo& mediaInfo)
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_NULL_POINTER, "AVFormatContext is nullptr");
    mediaInfo = mediaInfo_;
    return Status::OK;
}

void FFmpegDemuxerPlugin::SetAVReadFrameLimitDefault()
{
    if (!FFmpegFormatHelper::IsMpeg4File(fileType_)) {
        return;
    }
    ioContext_.isLimitType = true;
    ioContext_.sizeLimit = READ_SIZE_LIMIT_DEFAULT;
    for (uint32_t trackIndex = 0; trackIndex < formatContext_->nb_streams; ++trackIndex) {
        if (formatContext_->streams[trackIndex] == nullptr ||
            formatContext_->streams[trackIndex]->codecpar == nullptr) {
            MEDIA_LOG_W("Track " PUBLIC_LOG_U32 " info is nullptr", trackIndex);
            continue;
        }
        if (FFmpegFormatHelper::IsVideoType(*(formatContext_->streams[trackIndex]))) {
            auto codecpar = formatContext_->streams[trackIndex]->codecpar;
            auto limitSize = CheckedProductForInt32(codecpar->width, codecpar->height, DEFAULT_CHANNEL_CNT,
                                                    READ_SIZE_LIMIT_FACTOR);
            if (!limitSize) {
                MEDIA_LOG_W("Track " PUBLIC_LOG_U32 " limit size is overflow", trackIndex);
                continue;
            }
            ioContext_.sizeLimit = std::max(ioContext_.sizeLimit, *limitSize);
            MEDIA_LOG_D("Track " PUBLIC_LOG_U32 " hei:" PUBLIC_LOG_D32 ", wid:" PUBLIC_LOG_D32
                " limit " PUBLIC_LOG_D32, trackIndex, codecpar->height, codecpar->width, *limitSize);
        }
    }
    return;
}

Status FFmpegDemuxerPlugin::SetAVReadFrameLimit()
{
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_NULL_POINTER, "AVFormatContext is nullptr");
    if (fileType_ != FileType::FLV && !FFmpegFormatHelper::IsMpeg4File(fileType_)) {
        return Status::OK;
    }

    ioContext_.isLimitType = true;
    ioContext_.sizeLimit = READ_SIZE_LIMIT_DEFAULT;
    FALSE_RETURN_V_MSG_E(static_cast<size_t>(formatContext_->nb_streams) == mediaInfo_.tracks.size(), Status::OK,
        "mediaInfo size is error");
    for (uint32_t trackIndex = 0; trackIndex < formatContext_->nb_streams; ++trackIndex) {
        if (formatContext_->streams[trackIndex] == nullptr) {
            MEDIA_LOG_W("Track " PUBLIC_LOG_U32 " info is nullptr", trackIndex);
            continue;
        }
        if (!FFmpegFormatHelper::IsVideoType(*(formatContext_->streams[trackIndex]))) {
            continue;
        }
        int width = 0;
        int height = 0;
        Meta &format = mediaInfo_.tracks[trackIndex];
        format.Get<Tag::VIDEO_WIDTH>(width);
        format.Get<Tag::VIDEO_HEIGHT>(height);
        auto limitSize = CheckedProductForInt32(width, height, DEFAULT_CHANNEL_CNT, READ_SIZE_LIMIT_FACTOR);
        if (!limitSize || *limitSize < 0) {
            MEDIA_LOG_W("Track " PUBLIC_LOG_U32 " limit size is overflow or < 0", trackIndex);
            continue;
        }
        ioContext_.sizeLimit = std::max(ioContext_.sizeLimit, *limitSize);
        MEDIA_LOG_D("Track " PUBLIC_LOG_U32 " hei:" PUBLIC_LOG_D32 ", wid:" PUBLIC_LOG_D32
            " limit " PUBLIC_LOG_D32, trackIndex, height, width, *limitSize);
    }
    return Status::OK;
}

void FFmpegDemuxerPlugin::UpdateReferenceIds()
{
    for (uint32_t trackIndex = 0; trackIndex < formatContext_->nb_streams; ++trackIndex) {
        if (trackIndex >= mediaInfo_.tracks.size()) {
            break;
        }
        Meta meta = mediaInfo_.tracks[trackIndex];
        std::vector<int32_t> referenceIds;
        meta.Get<Tag::REFERENCE_TRACK_IDS>(referenceIds);
        for (auto id : referenceIds) {
            if (referenceIdsMap_.count(id) == 0) {
                referenceIdsMap_[id] = std::vector<int32_t>();
            }
            if (!std::any_of(referenceIdsMap_[id].begin(), referenceIdsMap_[id].end(),
                [trackIndex](int32_t i) { return static_cast<uint32_t>(i) == trackIndex; })) {
                referenceIdsMap_[id].push_back(trackIndex);
            }

            if (referenceIdsMap_.count(trackIndex) == 0) {
                referenceIdsMap_[trackIndex] = std::vector<int32_t>();
            }
            if (!std::any_of(referenceIdsMap_[trackIndex].begin(), referenceIdsMap_[trackIndex].end(),
                [id](int32_t i) { return i == id; })) {
                referenceIdsMap_[trackIndex].push_back(id);
            }
        }
    }
    for (auto item : referenceIdsMap_) {
        if (item.second.size() == 0 || static_cast<size_t>(item.first) >= mediaInfo_.tracks.size()) {
            continue;
        }
        for (auto id : item.second) {
            MEDIA_LOG_D("Track " PUBLIC_LOG_D32 " ref " PUBLIC_LOG_D32, item.first, id);
        }
        mediaInfo_.tracks[item.first].Set<Tag::REFERENCE_TRACK_IDS>(item.second);
    }
}

void FFmpegDemuxerPlugin::GetStreamInitialParams()
{
    FALSE_RETURN_MSG_W(formatContext_ != nullptr, "AVFormatContext is nullptr");
    for (uint32_t trackIndex = 0; trackIndex < formatContext_->nb_streams; ++trackIndex) {
        auto stream = formatContext_->streams[trackIndex];
        if (stream == nullptr || stream->codecpar == nullptr) {
            continue;
        }
        Meta format;
        int64_t bitRate = static_cast<int64_t>(stream->codecpar->bit_rate);
        if (bitRate > 0) {
            format.Set<Tag::MEDIA_BITRATE>(bitRate);
        } else {
            MEDIA_LOG_D("Track " PUBLIC_LOG_D32 " bitrate parse failed", trackIndex);
        }
        streamInitialParam_[trackIndex] = format;
    }
}

void FFmpegDemuxerPlugin::SetStreamInitialParams(uint32_t trackId, Meta &format)
{
    FALSE_RETURN_MSG_W(streamInitialParam_.count(trackId) > 0, "TrackId is invalid");
    int64_t bitRate = 0;
    bool ret = streamInitialParam_[trackId].Get<Tag::MEDIA_BITRATE>(bitRate);
    if (!ret || bitRate <= 0) {
        MEDIA_LOG_W("Track " PUBLIC_LOG_D32 " has no bitrate", trackId);
    } else {
        format.Set<Tag::MEDIA_BITRATE>(bitRate);
    }
}

void FFmpegDemuxerPlugin::ProcessHevcFirstFrame(uint32_t trackId, AVStream* avStream, bool parserReady,
    bool firstFrameReady, Meta &meta)
{
    if (!parserReady) {
        MEDIA_LOG_W("Parse hevc info failed: parser not ready");
        return;
    }
    if (!firstFrameReady) {
        MEDIA_LOG_W("Parse hevc info failed");
        return;
    }
    AVPacketWrapperPtr firstWrapper = videoFirstFrameMap_[trackId];
    AVPacket *firstFrame = (firstWrapper != nullptr) ? firstWrapper->GetAVPacket() : nullptr;
    if (firstFrame == nullptr) {
        MEDIA_LOG_W("First frame is nullptr");
        return;
    }

    // Parser only sends xps info when first call ConvertPacketToAnnexb
    // readSample will call ConvertPacketToAnnexb again, so rest here
    PacketConvertInfo convertInfo {nullptr, 0, false};
    streamParsers_->ConvertPacketToAnnexb(trackId, &(firstFrame->data), firstFrame->size, convertInfo);
    streamParsers_->ParseAnnexbExtraData(trackId, firstFrame->data, firstFrame->size);
    streamParsers_->ResetXPSSendStatus(trackId); // only send xps once
    ParseHEVCMetadataInfo(*avStream, meta);
}

void FFmpegDemuxerPlugin::BuildTrackMeta(uint32_t trackId, AVStream* avStream)
{
    Meta meta;
    if (avStream == nullptr) {
        MEDIA_LOG_W("Track " PUBLIC_LOG_D32 " info is nullptr", trackId);
        mediaInfo_.tracks.push_back(meta);
        return;
    }

    FFmpegFormatHelper::ParseTrackInfo(*avStream, meta, *formatContext_);
    bool isHevc = (avStream->codecpar->codec_id == AV_CODEC_ID_HEVC);
    bool isH264 = (avStream->codecpar->codec_id == AV_CODEC_ID_H264);
    bool isVvc = (avStream->codecpar->codec_id == AV_CODEC_ID_VVC);
    bool parserReady = streamParsers_ != nullptr && streamParsers_->ParserIsInited(trackId);
    bool firstFrameReady = parserReady && VideoFirstFrameValid(trackId);

    if (isHevc) {
        ProcessHevcFirstFrame(trackId, avStream, parserReady, firstFrameReady, meta);
    }
    if (isHevc || isH264 || isVvc) {
        ConvertCsdToAnnexb(*avStream, meta);
    }

    SetStreamInitialParams(trackId, meta);
    mediaInfo_.tracks.push_back(meta);
    DemuxerLogCompressor::StringifyMeta(meta, trackId);
}

Status FFmpegDemuxerPlugin::GetMediaInfo()
{
    MediaAVCodec::AVCodecTrace trace("GetMediaInfo");
    GetStreamInitialParams();
    Status ret = ParseVideoFirstFrames();
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Parse video info failed");
    for (uint32_t trackId = 0; trackId < formatContext_->nb_streams; ++trackId) {
        const auto cacheCount = cacheQueue_.GetCacheSize(trackId);
        if (cacheCount > 0) {
        MEDIA_LOG_I("Cache Info:track[" PUBLIC_LOG_U32 "] count[" PUBLIC_LOG_ZU "] size[" PUBLIC_LOG_U32 "]",
                trackId, cacheCount, cacheQueue_.GetCacheDataSize(trackId));
        }
    }
    ret = GetFileFirstPacket();
    FALSE_LOG_MSG_W(ret == Status::OK, "Get file first packet failed");

    FFmpegFormatHelper::ParseMediaInfo(*formatContext_, mediaInfo_.general);
    DemuxerLogCompressor::StringifyMeta(mediaInfo_.general, -1); // source meta
    for (uint32_t trackId = 0; trackId < formatContext_->nb_streams; ++trackId) {
        BuildTrackMeta(trackId, formatContext_->streams[trackId]);
    }
    UpdateReferenceIds();
    return Status::OK;
}

Status FFmpegDemuxerPlugin::GetUserMeta(std::shared_ptr<Meta> meta)
{
    MediaAVCodec::AVCodecTrace trace("GetUserMeta");
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_NULL_POINTER, "AVFormatContext is nullptr");
    FALSE_RETURN_V_MSG_E(meta != nullptr, Status::ERROR_NULL_POINTER, "Meta is nullptr");
    
    FFmpegFormatHelper::ParseUserMeta(*formatContext_, meta);
    return Status::OK;
}

void FFmpegDemuxerPlugin::ParseDrmInfo(const MetaDrmInfo *const metaDrmInfo, size_t drmInfoSize,
    std::multimap<std::string, std::vector<uint8_t>>& drmInfo)
{
    MEDIA_LOG_D("In");
    size_t infoCount = drmInfoSize / sizeof(MetaDrmInfo);
    for (size_t index = 0; index < infoCount; index++) {
        if ((metaDrmInfo[index].uuidLen > META_DRM_MAX_DRM_UUID_LEN) ||
            (metaDrmInfo[index].psshLen > META_DRM_MAX_DRM_PSSH_LEN)) {
            MEDIA_LOG_E("metaDrmInfo[index] is invalid, uuidLen: %u, psshLen: %u",
                metaDrmInfo[index].uuidLen, metaDrmInfo[index].psshLen);
            continue;
        }
        std::stringstream ssConverter;
        std::string uuid;
        for (uint32_t i = 0; i < metaDrmInfo[index].uuidLen; i++) {
            int32_t singleUuid = static_cast<int32_t>(metaDrmInfo[index].uuid[i]);
            ssConverter << std::hex << std::setfill('0') << std::setw(2) << singleUuid; // 2:w
            uuid = ssConverter.str();
        }
        drmInfo.insert({ uuid, std::vector<uint8_t>(metaDrmInfo[index].pssh,
            metaDrmInfo[index].pssh + metaDrmInfo[index].psshLen) });
    }
}

void FFmpegDemuxerPlugin::UpdateCachedDrmInfoFromStream(AVStream* avStream)
{
    FALSE_RETURN_MSG_W(avStream != nullptr, "AVStream is nullptr");
    size_t drmInfoSize = 0;
    MetaDrmInfo *tmpDrmInfo = (MetaDrmInfo *)av_stream_get_side_data(avStream,
        AV_PKT_DATA_ENCRYPTION_INIT_INFO, &drmInfoSize);
    if (tmpDrmInfo != nullptr && drmInfoSize != 0) {
        std::lock_guard<std::mutex> lock(cachedDrmInfoMutex_);
        ParseDrmInfo(tmpDrmInfo, drmInfoSize, cachedDrmInfo_);
        drmInfoCached_.store(true);
    }
}

Status FFmpegDemuxerPlugin::GetDrmInfo(std::multimap<std::string, std::vector<uint8_t>>& drmInfo)
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    MEDIA_LOG_D("In");
    // Only read from cache when async mode is confirmed and DRM info is cached
    // If ReadSample interface hasn't been called, readModeFlags_ cannot determine the mode, default to sync path
    bool isAsyncRead = (readModeFlags_.load(std::memory_order_acquire) & ReadModeToFlags(ReadMode::ASYNC)) != 0;
    {
        std::lock_guard<std::mutex> drmLock(cachedDrmInfoMutex_);
        if (isAsyncRead && drmInfoCached_.load()) {
            // Async mode and DRM info cached: read from cached member variable
            drmInfo = cachedDrmInfo_;
            return Status::OK;
        }
    }
    // Other cases (sync mode, readModeFlags_ not set, DRM info not cached): read from formatContext_
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_NULL_POINTER, "AVFormatContext is nullptr");

    for (uint32_t trackIndex = 0; trackIndex < formatContext_->nb_streams; ++trackIndex) {
        Meta meta;
        AVStream *avStream = formatContext_->streams[trackIndex];
        if (avStream == nullptr) {
            MEDIA_LOG_W("Track " PUBLIC_LOG_D32 " is nullptr", trackIndex);
            continue;
        }
        MEDIA_LOG_D("GetDrmInfo by stream side data");
        size_t drmInfoSize = 0;
        MetaDrmInfo *tmpDrmInfo = (MetaDrmInfo *)av_stream_get_side_data(avStream,
            AV_PKT_DATA_ENCRYPTION_INIT_INFO, &drmInfoSize);
        if (tmpDrmInfo != nullptr && drmInfoSize != 0) {
            ParseDrmInfo(tmpDrmInfo, drmInfoSize, drmInfo);
        }
    }
    return Status::OK;
}

void FFmpegDemuxerPlugin::ConvertCsdToAnnexb(const AVStream& avStream, Meta &format)
{
    uint8_t *extradata = avStream.codecpar->extradata;
    int32_t extradataSize = avStream.codecpar->extradata_size;
    if (HaveValidParser(avStream.codecpar->codec_id) && streamParsers_ != nullptr &&
        streamParsers_->ParserIsInited(avStream.index)) {
        PacketConvertInfo convertInfo {nullptr, 0, true};
        streamParsers_->ConvertPacketToAnnexb(avStream.index, &(extradata), extradataSize, convertInfo);
    } else if ((avStream.codecpar->codec_id == AV_CODEC_ID_H264 || avStream.codecpar->codec_id == AV_CODEC_ID_HEVC) &&
        avbsfContexts_.count(avStream.index) > 0 && avbsfContexts_[avStream.index] != nullptr &&
        avbsfContexts_[avStream.index]->par_out->extradata != nullptr &&
        avbsfContexts_[avStream.index]->par_out->extradata_size > 0) {
            extradata = avbsfContexts_[avStream.index]->par_out->extradata;
            extradataSize = avbsfContexts_[avStream.index]->par_out->extradata_size;
    }
    if (extradata != nullptr && extradataSize > 0) {
        std::vector<uint8_t> extra(extradataSize);
        extra.assign(extradata, extradata + extradataSize);
        format.Set<Tag::MEDIA_CODEC_CONFIG>(extra);
        AVStreamSnapshot* snapshot = GetStreamSnapshotForUpdate(avStream.index);
        if (snapshot != nullptr && snapshot->valid && extradataSize > snapshot->extradataSize) {
            snapshot->extradataSize = extradataSize;
        }
    }
}

Status FFmpegDemuxerPlugin::AddPacketToCacheQueue(AVPacketWrapperPtr pktWrapper, bool requireSelectedTrack,
    uint64_t expectedReadConfigEpoch, bool* packetAccepted)
{
    FALSE_RETURN_V_MSG_E(pktWrapper != nullptr && pktWrapper->GetAVPacket() != nullptr,
        Status::ERROR_NULL_POINTER, "Pkt is nullptr");
#ifdef BUILD_ENG_VERSION
    DumpParam dumpParam {DumpMode(DUMP_AVPACKET_OUTPUT & dumpMode_), pktWrapper->GetData(),
        pktWrapper->GetStreamIndex(), -1, pktWrapper->GetSize(), avpacketIndex_++, pktWrapper->GetPts(),
        pktWrapper->GetPos()};
    Dump(dumpParam);
#endif
    auto trackId = pktWrapper->GetStreamIndex();
    uint32_t cacheBytes = UINT32_MAX;
    std::unique_lock<std::mutex> lock(selectedTrackMutex_);
    if (packetAccepted != nullptr) {
        *packetAccepted = false;
    }
    const bool epochMatched = expectedReadConfigEpoch == INVALID_READ_CONFIG_EPOCH ||
        expectedReadConfigEpoch == readConfigEpoch_;
    const bool selected = TrackIsSelectedLocked(static_cast<uint32_t>(trackId));
    if (!epochMatched || (requireSelectedTrack &&
        (!selected || !cacheQueue_.HasTrackQueue(static_cast<uint32_t>(trackId))))) {
        MEDIA_LOG_D("Discard packet for track " PUBLIC_LOG_D32 ", epoch " PUBLIC_LOG_U64 "/" PUBLIC_LOG_U64,
            trackId, expectedReadConfigEpoch, readConfigEpoch_);
        av_packet_unref(pktWrapper->GetAVPacket());
        lock.unlock();
        AccumulateXpsPktRelease(trackId);
        return Status::OK;
    }
    Status ret = CachePacketLocked(pktWrapper, trackId, cacheBytes);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Cache packet failed");
    if (packetAccepted != nullptr) {
        *packetAccepted = true;
    }
    lock.unlock();
    if (cacheBytes < UINT32_MAX) { // The callback must run without selectedTrackMutex_.
        MaybeNotifyCachePressure(static_cast<uint32_t>(trackId), cacheBytes);
    }
    AccumulateXpsPktRelease(trackId);
    return ret;
}

Status FFmpegDemuxerPlugin::CachePacketLocked(AVPacketWrapperPtr pktWrapper, int32_t trackId, uint32_t& cacheBytes)
{
    FALSE_RETURN_V_MSG_E(pktWrapper != nullptr && pktWrapper->GetSize() >= 0,
        Status::ERROR_INVALID_DATA, "Packet size is invalid");
    uint32_t packetSize = static_cast<uint32_t>(pktWrapper->GetSize());
    uint32_t cacheDataSize = cacheQueue_.GetCacheDataSize(static_cast<uint32_t>(trackId));
    if (cachelimitSize_ > 0 && (cacheDataSize > cachelimitSize_ ||
        packetSize > cachelimitSize_ - cacheDataSize)) {
        if (!outOfLimit_) {
            MEDIA_LOG_W("Track " PUBLIC_LOG_D32 " cache out of limit: " PUBLIC_LOG_U32 "+" PUBLIC_LOG_U32 "/"
                PUBLIC_LOG_U32 ", by user " PUBLIC_LOG_D32, trackId, cacheDataSize, packetSize, cachelimitSize_,
                static_cast<int32_t>(setLimitByUser));
            outOfLimit_ = true;
        }
    }

    Status ret = Status::OK;
    if (NeedCombineFrame(trackId) && !IsBeginAsAnnexb(pktWrapper->GetData(), pktWrapper->GetSize()) &&
        cacheQueue_.HasCache(trackId)) {
        std::shared_ptr<SamplePacket> cacheSamplePacket = cacheQueue_.Back(static_cast<uint32_t>(trackId));
        if (cacheSamplePacket != nullptr) {
            FALSE_RETURN_V_MSG_E(cacheQueue_.ResetInfo(cacheSamplePacket), Status::ERROR_UNKNOWN,
                "Reset cache packet info failed");
            cacheSamplePacket->pkts.push_back(pktWrapper);
            FALSE_RETURN_V_MSG_E(cacheQueue_.SetInfo(cacheSamplePacket), Status::ERROR_UNKNOWN,
                "Set cache packet info failed");
            ret = CheckCacheDataLimit(static_cast<uint32_t>(trackId));
            cacheBytes = cacheQueue_.GetCacheDataSize(static_cast<uint32_t>(trackId));
        }
    } else {
        std::shared_ptr<SamplePacket> cacheSamplePacket = std::make_shared<SamplePacket>();
        if (cacheSamplePacket != nullptr) {
            cacheSamplePacket->pkts.push_back(pktWrapper);
            cacheSamplePacket->offset = 0;
            FALSE_RETURN_V_MSG_E(cacheQueue_.Push(static_cast<uint32_t>(trackId), cacheSamplePacket),
                Status::ERROR_UNKNOWN, "Push packet to cache failed");
            ret = CheckCacheDataLimit(static_cast<uint32_t>(trackId));
            cacheBytes = cacheQueue_.GetCacheDataSize(static_cast<uint32_t>(trackId));
        }
    }
    return ret;
}

Status FFmpegDemuxerPlugin::AccumulateXpsPkt(AVPacketWrapperPtr pkt)
{
    std::lock_guard<std::mutex> lock(accumulatePktMutex_);
    return AccumulateXpsPktLocked(pkt);
}

Status FFmpegDemuxerPlugin::AccumulateXpsPktLocked(AVPacketWrapperPtr pkt)
{
    FALSE_RETURN_V_MSG_E(pkt != nullptr && pkt->GetAVPacket() != nullptr, Status::ERROR_NULL_POINTER, "Pkt is nullptr");
    FALSE_RETURN_V_MSG_E(fileType_ == FileType::MPEGPS, Status::OK, "FileType is not MPEGPS");
    FALSE_RETURN_V_MSG_E(pkt->GetData() != nullptr && pkt->GetSize() >= 0,
        Status::ERROR_INVALID_DATA, "Invalid packet data or size " PUBLIC_LOG_D32, pkt->GetSize());
    int32_t trackIndex = pkt->GetStreamIndex();
    FALSE_RETURN_V_MSG_E(trackIndex >= 0, Status::ERROR_INVALID_DATA, "Invalid track index");
    int32_t ffRet = 0;
    auto pktIt = accumulatePktMap_.find(trackIndex);
    if (pktIt == accumulatePktMap_.end()) {
        accumulatePktMap_.emplace(trackIndex, pkt);
        accumulatePktFinishMap_.insert_or_assign(trackIndex, false);
    } else {
        FALSE_RETURN_V_MSG_E(pktIt->second != nullptr && pktIt->second->GetAVPacket() != nullptr,
            Status::ERROR_NULL_POINTER, "Accumulated packet is nullptr");
        AVPacket* dstPkt = pktIt->second->GetAVPacket();
        int pktSize = pkt->GetSize();
        auto releaseAndReturn = [this, trackIndex](Status status) {
            AccumulateXpsPktReleaseLocked(static_cast<uint32_t>(trackIndex));
            return status;
        };
        if (pktSize < 0 || dstPkt->size < 0 || pktSize > INT_MAX - dstPkt->size) {
            MEDIA_LOG_E("Invalid packet size for concatenation: dst=" PUBLIC_LOG_D32 ", src=" PUBLIC_LOG_D32,
                        dstPkt->size, pktSize);
            return releaseAndReturn(Status::ERROR_INVALID_DATA);
        }
        ffRet = av_grow_packet(dstPkt, pktSize);
        if (ffRet < 0) {
            MEDIA_LOG_E("Call av_grow_packet failed, ret:" PUBLIC_LOG_D32, ffRet);
            return releaseAndReturn(Status::ERROR_INVALID_DATA);
        }
        uint8_t* dstPos = dstPkt->data + (dstPkt->size - pktSize);
        const uint8_t* srcPos = pkt->GetData();
        if (dstPos < dstPkt->data || dstPos > dstPkt->data + dstPkt->size || srcPos == nullptr) {
            MEDIA_LOG_E("Invalid pointer for memcpy");
            return releaseAndReturn(Status::ERROR_INVALID_DATA);
        }
        auto ret = memcpy_s(dstPos, pktSize, srcPos, pktSize);
        if (ret != EOK) {
            MEDIA_LOG_E("Memcpy failed, ret:" PUBLIC_LOG_D32, ret);
            return releaseAndReturn(Status::ERROR_UNKNOWN);
        }
    }
    if (!IsPktOnlyParameterSets(pkt->GetData(), pkt->GetSize())) {
        accumulatePktFinishMap_.insert_or_assign(trackIndex, true);
    }
    return Status::OK;
}

void FFmpegDemuxerPlugin::AccumulateXpsPktRelease(uint32_t trackIndex)
{
    std::lock_guard<std::mutex> lock(accumulatePktMutex_);
    AccumulateXpsPktReleaseLocked(trackIndex);
}

void FFmpegDemuxerPlugin::AccumulateXpsPktReleaseLocked(uint32_t trackIndex)
{
    if (fileType_ != FileType::MPEGPS) {
        return;
    }
    auto pktIt = accumulatePktMap_.find(trackIndex);
    if (pktIt != accumulatePktMap_.end()) {
        pktIt->second.reset();
        accumulatePktMap_.erase(pktIt);
    }
    accumulatePktFinishMap_.erase(trackIndex);
}

void FFmpegDemuxerPlugin::AccumulateXpsPktReleaseAll()
{
    if (fileType_ != FileType::MPEGPS) {
        return;
    }
    std::lock_guard<std::mutex> lock(accumulatePktMutex_);
    for (auto& item : accumulatePktMap_) {
        item.second.reset();
    }
    accumulatePktMap_.clear();
    accumulatePktFinishMap_.clear();
}

FFmpegDemuxerPlugin::AccumulateAction FFmpegDemuxerPlugin::ProcessAccumulateXpsPkt(
    AVPacketWrapperPtr& pktWrapper, int ffmpegRet, Status& status)
{
    if (fileType_ != FileType::MPEGPS || ffmpegRet < 0) {
        return AccumulateAction::NOT_SUPPORT_TYPE;
    }
    if (pktWrapper == nullptr) {
        status = Status::ERROR_NULL_POINTER;
        return AccumulateAction::ERROR;
    }
    int32_t trackId = pktWrapper->GetStreamIndex();
    if (trackId < 0 || streamParsers_ == nullptr ||
        !streamParsers_->ParserIsCreated(static_cast<uint32_t>(trackId))) {
        return AccumulateAction::NOT_SUPPORT_TYPE;
    }
    std::lock_guard<std::mutex> lock(accumulatePktMutex_);
    status = AccumulateXpsPktLocked(pktWrapper);
    if (status != Status::OK) {
        MEDIA_LOG_E("PsAccumulateXpsPkt failed");
        return AccumulateAction::ERROR;
    }
    auto finishIt = accumulatePktFinishMap_.find(trackId);
    if (finishIt == accumulatePktFinishMap_.end() || !finishIt->second) {
        MEDIA_LOG_I("PsAccumulateXpsPkt not completed, skip");
        return AccumulateAction::ACCUMULATE_NOT_COMPLETED;
    }
    auto pktIt = accumulatePktMap_.find(trackId);
    if (pktIt == accumulatePktMap_.end() || pktIt->second == nullptr) {
        status = Status::ERROR_NULL_POINTER;
        MEDIA_LOG_E("Accumulated packet is nullptr");
        return AccumulateAction::ERROR;
    }
    pktWrapper = pktIt->second;
    return AccumulateAction::ACCUMULATE_COMPLETED;
}

Status FFmpegDemuxerPlugin::SetVideoFirstFrame(AVPacketWrapperPtr pktWrapper, bool isConvert)
{
    AVPacket *pkt = (pktWrapper != nullptr) ? pktWrapper->GetAVPacket() : nullptr;
    FALSE_RETURN_V_MSG_E(pkt != nullptr, Status::ERROR_NULL_POINTER, "Pkt is nullptr");

    AVPacketWrapperPtr firstWrapper = std::make_shared<AVPacketWrapper>();
    FALSE_RETURN_V_MSG_E(firstWrapper != nullptr && firstWrapper->GetAVPacket() != nullptr,
        Status::ERROR_NULL_POINTER, "Create AVPacketWrapper failed");
    AVPacket *firstFrameRaw = firstWrapper->GetAVPacket();
    int32_t avRet = av_new_packet(firstFrameRaw, pkt->size);
    FALSE_RETURN_V_MSG_E(avRet >= 0, Status::ERROR_INVALID_DATA, "Call av_new_packet failed");
    avRet = av_packet_copy_props(firstFrameRaw, pkt);
    FALSE_RETURN_V_MSG_E(avRet >= 0, Status::ERROR_INVALID_DATA, "Call av_packet_copy_props failed");
    auto ret = memcpy_s(firstFrameRaw->data, firstFrameRaw->size, pkt->data, pkt->size);
    if (ret != EOK) {
        MEDIA_LOG_E("Memcpy failed, ret:" PUBLIC_LOG_D32, ret);
        return Status::ERROR_INVALID_DATA;
    }
    FALSE_RETURN_V_MSG_E(firstFrameRaw->data != nullptr, Status::ERROR_INVALID_DATA, "Get first frame failed");
    if (isConvert) {
        bool convertRet = streamParsers_->ConvertExtraDataToAnnexb(pkt->stream_index,
            formatContext_->streams[pkt->stream_index]->codecpar->extradata,
            formatContext_->streams[pkt->stream_index]->codecpar->extradata_size);
        FALSE_RETURN_V_MSG_E(convertRet, Status::ERROR_INVALID_DATA, "ConvertExtraDataToAnnexb failed: " PUBLIC_LOG_D32,
            pkt->stream_index);
    }
    videoFirstFrameMap_[pkt->stream_index] = firstWrapper;
    if (pkt->pts != AV_NOPTS_VALUE && pkt->dts != AV_NOPTS_VALUE && pkt->pts >= 0 && pkt->dts >= 0) {
        seekCalibMap_[pkt->stream_index] = pkt->pts - pkt->dts;
    }
    return Status::OK;
}

static bool IsSyncFrameCheckNeeded(std::shared_ptr<AVFormatContext> formatContext)
{
    FALSE_RETURN_V_MSG_E(formatContext != nullptr, false, "AVFormatContext is nullptr");
    FileType fileType = FFmpegFormatHelper::GetFileTypeByName(*formatContext);

    return (std::find(g_streamCheckFileTypeVec.cbegin(), g_streamCheckFileTypeVec.cend(),
        fileType) == g_streamCheckFileTypeVec.cend());
}

bool FFmpegDemuxerPlugin::Mp4CheckKeyFrame(AVStream* stream)
{
    FALSE_RETURN_V_MSG_E(stream != nullptr, false, "AVStream is nullptr");
    const AVIndexEntry *entry = avformat_index_get_entry(stream, POS_0);
    FALSE_RETURN_V_MSG_E(entry != nullptr, false, "First AVIndexEntry is nullptr");
    auto item = mp4FirstKeyFrameIdx_.find(stream->index);
    if (item != mp4FirstKeyFrameIdx_.end()) {
        bool ret = item->second >= 0;
        return ret;
    }
    int keyIndex = av_index_search_timestamp(stream, entry->timestamp, AVINDEX_KEYFRAME);
    mp4FirstKeyFrameIdx_[stream->index] = keyIndex;
    FALSE_RETURN_V_MSG_E(keyIndex >= 0, false, "KeyIndex is invalid");
    return true;
}

bool FFmpegDemuxerPlugin::AllSupportTrackFramesReady()
{
    for (uint32_t trackIndex = 0; trackIndex < formatContext_->nb_streams; ++trackIndex) {
        AVStream* stream = formatContext_->streams[trackIndex];
        if (stream == nullptr || stream->codecpar == nullptr || !IsSupportedGetFirstFrame(*stream)) {
            continue;
        }
        if (FFmpegFormatHelper::IsMpeg4File(fileType_) && !Mp4CheckKeyFrame(stream)) {
            continue;
        }
        if (!TrackIsChecked(trackIndex)) {
            return false;
        }
    }
    return true;
}

bool FFmpegDemuxerPlugin::AllVideoFirstFramesReady()
{
    for (uint32_t trackIndex = 0; trackIndex < formatContext_->nb_streams; ++trackIndex) {
        AVStream* stream = formatContext_->streams[trackIndex];
        if (stream == nullptr || stream->codecpar == nullptr || !FFmpegFormatHelper::IsVideoType(*stream)) {
            continue;
        }
        if (!TrackIsChecked(trackIndex)) {
            return false;
        }
    }
    return true;
}

uint32_t FFmpegDemuxerPlugin::CalculateRelevantTrackCount() const
{
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, 0, "AVFormatContext is nullptr");
    uint32_t count = 0;
    for (uint32_t i = 0; i < formatContext_->nb_streams; ++i) {
        AVStream *stream = formatContext_->streams[i];
        if (stream == nullptr || stream->codecpar == nullptr) {
            continue;
        }
        if (FFmpegFormatHelper::IsVideoType(*stream) ||
            FFmpegFormatHelper::IsAudioType(*stream)) {
            if (count >= UINT32_MAX) {
                MEDIA_LOG_W("Track count overflow, return max value");
                return UINT32_MAX;
            }
            ++count;
        }
    }
    return count;
}

uint32_t FFmpegDemuxerPlugin::CalculateSoftLimit(uint32_t trackCount) const
{
    if (trackCount > UINT32_MAX / SOFT_LIMIT_MULTIPLIER) {
        MEDIA_LOG_W("Soft limit calculation overflow, trackCount: " PUBLIC_LOG_U32
            ", multiplier: " PUBLIC_LOG_U32, trackCount, SOFT_LIMIT_MULTIPLIER);
        return UINT32_MAX;
    }
    uint32_t base = trackCount * SOFT_LIMIT_MULTIPLIER;
    if (base < SOFT_LIMIT_MIN) {
        base = SOFT_LIMIT_MIN;
    }
    return base;
}

uint32_t FFmpegDemuxerPlugin::CalculateHardLimit(uint32_t trackCount) const
{
    if (trackCount > UINT32_MAX / HARD_LIMIT_MULTIPLIER) {
        MEDIA_LOG_W("Hard limit calculation overflow, trackCount: " PUBLIC_LOG_U32
            ", multiplier: " PUBLIC_LOG_U32, trackCount, HARD_LIMIT_MULTIPLIER);
        return UINT32_MAX;
    }
    uint32_t base = trackCount * HARD_LIMIT_MULTIPLIER;
    if (base < HARD_LIMIT_MIN) {
        base = HARD_LIMIT_MIN;
    }
    return base;
}

bool FFmpegDemuxerPlugin::HasVideoTrack() const
{
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, false, "AVFormatContext is nullptr");
    for (uint32_t i = 0; i < formatContext_->nb_streams; ++i) {
        AVStream *stream = formatContext_->streams[i];
        if (stream == nullptr || stream->codecpar == nullptr) {
            continue;
        }
        if (FFmpegFormatHelper::IsVideoType(*stream)) {
            return true;
        }
    }
    return false;
}

bool FFmpegDemuxerPlugin::HasAudioTrack() const
{
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, false, "AVFormatContext is nullptr");
    for (uint32_t i = 0; i < formatContext_->nb_streams; ++i) {
        AVStream *stream = formatContext_->streams[i];
        if (stream == nullptr || stream->codecpar == nullptr) {
            continue;
        }
        if (FFmpegFormatHelper::IsAudioType(*stream)) {
            return true;
        }
    }
    return false;
}

/*
return true:
  unsupport track
  support track:
    packet with key FLAG
    packet without key FLAG:
      HEVC + TS/PS file
      HEVC + IsHevcSyncFrame pass
return false:
  support track + without key FLAG + not hevc track
  support track + without key FLAG + hevc track + not ts/ps + IsHevcSyncFrame fail
*/
static bool IsSyncFrameStatic(AVStream *stream, AVPacket *pkt, std::shared_ptr<AVFormatContext> formatContext)
{
    FALSE_RETURN_V_MSG_E(stream != nullptr && stream->codecpar != nullptr, false, "stream is nullptr");
    FALSE_RETURN_V_MSG_E(pkt != nullptr, false, "pkt is nullptr");
    FALSE_RETURN_V_MSG_E(formatContext != nullptr, false, "AVFormatContext is nullptr");
    if (!FFmpegFormatHelper::IsValidCodecId(stream->codecpar->codec_id)) {
        return true;
    }
    return (static_cast<uint32_t>(pkt->flags) & static_cast<uint32_t>(AV_PKT_FLAG_KEY) ||
            (stream->codecpar->codec_id == AV_CODEC_ID_HEVC &&
                (!IsSyncFrameCheckNeeded(formatContext) || IsHevcSyncFrame(pkt->data, pkt->size))));
}

bool FFmpegDemuxerPlugin::IsSyncFrame(AVStream *stream, AVPacket *pkt) const
{
    return IsSyncFrameStatic(stream, pkt, formatContext_);
}

Status FFmpegDemuxerPlugin::ParseVideoFirstFrames()
{
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_NULL_POINTER,
        "AVFormatContext is nullptr");
    FALSE_RETURN_V_MSG_E(streamParsers_ != nullptr, Status::ERROR_NULL_POINTER,
        "StreamParser is nullptr");
    uint64_t fileSize = 0;
    bool useLimitedProbe = false;
    if (seekable_ == Seekable::SEEKABLE && ioContext_.dataSource != nullptr) {
        Status ret = ioContext_.dataSource->GetSize(fileSize);
        if (ret == Status::OK && fileSize >= FILE_SIZE_THRESHOLD) {
            useLimitedProbe = true;
            MEDIA_LOG_I("Use limited pre-read, fileSize: " PUBLIC_LOG_U64, fileSize);
        }
    }
    return useLimitedProbe ? ParseVideoFirstFramesLimited() : ParseVideoFirstFramesFull();
}

Status FFmpegDemuxerPlugin::ProcessFullPacketFirstFrame(AVPacketWrapperPtr& pktWrapper,
    int32_t ffmpegRet, bool extraType)
{
    Status ret = Status::OK;
    int32_t trackId = pktWrapper->GetStreamIndex();
    auto stream = formatContext_->streams[trackId];
    FALSE_RETURN_V_MSG_E(stream != nullptr && stream->codecpar != nullptr,
        Status::ERROR_NULL_POINTER, "Stream " PUBLIC_LOG_D32 " is invalid", trackId);
    Status accumulateStatus = Status::OK;
    auto action = ProcessAccumulateXpsPkt(pktWrapper, ffmpegRet, accumulateStatus);
    FALSE_RETURN_V_MSG_E(accumulateStatus == Status::OK, accumulateStatus, "PsAccumulateXpsPkt failed");
    ++initReadFrameCount_;
    if (action == AccumulateAction::ACCUMULATE_NOT_COMPLETED) {
        return Status::OK;
    }
    InitMinTsPacketInfo(pktWrapper->GetAVPacket());
    RecordTrackMinTs(pktWrapper->GetAVPacket());
    ret = AddPacketToCacheQueue(pktWrapper);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Add to cache failed");
    bool isVvc = (stream->codecpar->codec_id == AV_CODEC_ID_VVC);
    if (!isVvc && (TrackIsChecked(trackId) || !IsSyncFrame(stream, pktWrapper->GetAVPacket()))) {
        return Status::OK;
    }
    checkedTrackIds_.push_back(trackId);
    if (streamParsers_->ParserIsCreated(trackId) && !streamParsers_->ParserIsInited(trackId)) {
        ret = SetVideoFirstFrame(pktWrapper);
    } else if (extraType && FFmpegFormatHelper::IsVideoType(*stream)) {
        ret = SetVideoFirstFrame(pktWrapper, false);
    }
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Set first frame failed" PUBLIC_LOG_D32, trackId);
    return Status::OK;
}

Status FFmpegDemuxerPlugin::ParseVideoFirstFramesFull()
{
    AVPacketWrapperPtr pktWrapper = nullptr;
    Status ret = Status::OK;
    bool extraType = (fileType_ == FileType::MPEGTS || fileType_ == FileType::RM ||
        fileType_ == FileType::FLV || FFmpegFormatHelper::IsMpeg4File(fileType_));
    uint32_t trackCount = CalculateRelevantTrackCount();
    uint32_t hardLimit = CalculateHardLimit(trackCount);
    initReadFrameCount_ = 0;
    while ((extraType && !AllSupportTrackFramesReady()) || (!extraType && !AllVideoFirstFramesReady() &&
            !streamParsers_->AllParserInited())) {
        FALSE_RETURN_V_MSG_E(!isInterruptNeeded_.load(), Status::ERROR_WRONG_STATE, "ParseVideoFirstFrames interrupt");
        if (initReadFrameCount_ > hardLimit) {
            MEDIA_LOG_W("ParseVideoFirstFramesFull hard limit reached " PUBLIC_LOG_U32
                ", mark pending for first frame supplement", initReadFrameCount_);
            MarkPendingTracksForFirstFrame();
            break;
        }
        if (pktWrapper == nullptr) {
            pktWrapper = std::make_shared<AVPacketWrapper>();
            FALSE_RETURN_V_MSG_E(pktWrapper != nullptr && pktWrapper->GetAVPacket() != nullptr,
                Status::ERROR_NULL_POINTER, "Create AVPacketWrapper failed");
        }
        int32_t ffmpegRet = AVReadFrameLimit(pktWrapper->GetAVPacket());
        FALSE_RETURN_V_MSG_E(ffmpegRet >= 0, ret, "Call av_read_frame failed, ret:" PUBLIC_LOG_D32, ffmpegRet);
        ret = ProcessFullPacketFirstFrame(pktWrapper, ffmpegRet, extraType);
        FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Process full packet first frame failed");
        pktWrapper = nullptr;
    }
    return ret;
}

void FFmpegDemuxerPlugin::MarkPendingTracksForFirstFrame()
{
    for (uint32_t i = 0; i < formatContext_->nb_streams; ++i) {
        if (!TrackIsChecked(i)) {
            firstFramePendingTracks_.insert(i);
        }
    }
}

Status FFmpegDemuxerPlugin::ReadAndValidateLimitedPacket(AVPacketWrapperPtr& pktWrapper)
{
    if (pktWrapper == nullptr) {
        pktWrapper = std::make_shared<AVPacketWrapper>();
        FALSE_RETURN_V_MSG_E(pktWrapper != nullptr &&
            pktWrapper->GetAVPacket() != nullptr, Status::ERROR_NULL_POINTER,
            "Create AVPacketWrapper failed");
    }
    int32_t ffmpegRet = AVReadFrameLimit(pktWrapper->GetAVPacket());
    if (ffmpegRet < 0) {
        MEDIA_LOG_E("Call av_read_frame failed, ret:" PUBLIC_LOG_D32, ffmpegRet);
        pktWrapper.reset();
        return Status::ERROR_WRONG_STATE;
    }
    if (initReadFrameCount_ >= UINT32_MAX) {
        MEDIA_LOG_W("initReadFrameCount_ overflow, stop counting");
        return Status::ERROR_WRONG_STATE;
    }
    ++initReadFrameCount_;
    int32_t trackId = pktWrapper->GetStreamIndex();
    auto stream = formatContext_->streams[trackId];
    FALSE_RETURN_V_MSG_E(stream != nullptr && stream->codecpar != nullptr,
        Status::ERROR_NULL_POINTER, "Stream " PUBLIC_LOG_D32 " is invalid", trackId);
    Status accumulateStatus = Status::OK;
    auto action = ProcessAccumulateXpsPkt(pktWrapper, ffmpegRet, accumulateStatus);
    FALSE_RETURN_V_MSG_E(accumulateStatus == Status::OK, accumulateStatus, "PsAccumulateXpsPkt failed");
    if (action == AccumulateAction::ACCUMULATE_NOT_COMPLETED) {
        pktWrapper = nullptr;
        return Status::OK;
    }
    InitMinTsPacketInfo(pktWrapper->GetAVPacket());
    RecordTrackMinTs(pktWrapper->GetAVPacket());
    Status ret = AddPacketToCacheQueue(pktWrapper);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Add to cache failed");
    bool isVvc = (stream->codecpar->codec_id == AV_CODEC_ID_VVC);
    bool isSync = IsSyncFrame(stream, pktWrapper->GetAVPacket());
    if (!isVvc && (TrackIsChecked(trackId) || !isSync)) {
        pktWrapper = nullptr;
    }
    return Status::OK;
}

Status FFmpegDemuxerPlugin::ProcessLimitedPacketFirstFrame(AVPacketWrapperPtr& pktWrapper,
    bool extraType, int32_t trackId, AVStream *stream)
{
    checkedTrackIds_.push_back(trackId);
    if (FFmpegFormatHelper::IsVideoType(*stream)) {
        hasVideoFirstFrame_ = true;
    } else if (FFmpegFormatHelper::IsAudioType(*stream)) {
        hasAudioFirstFrame_ = true;
    }
    bool needFirstFrame = (streamParsers_->ParserIsCreated(trackId) &&
        !streamParsers_->ParserIsInited(trackId)) ||
        (extraType && FFmpegFormatHelper::IsVideoType(*stream));
    if (needFirstFrame && FFmpegFormatHelper::IsVideoType(*stream)) {
        Status ret = SetVideoFirstFrame(pktWrapper, false);
        FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Set first frame failed, track " PUBLIC_LOG_D32, trackId);
    }
    return Status::OK;
}

Status FFmpegDemuxerPlugin::ConvertVideoExtraDataForParsers()
{
    for (uint32_t trackId = 0; trackId < formatContext_->nb_streams; ++trackId) {
        AVStream *stream = formatContext_->streams[trackId];
        if (stream == nullptr || stream->codecpar == nullptr ||
            !FFmpegFormatHelper::IsVideoType(*stream)) {
            continue;
        }
        if (!streamParsers_->ParserIsCreated(trackId) || streamParsers_->ParserIsInited(trackId)) {
            continue;
        }
        bool convertRet = streamParsers_->ConvertExtraDataToAnnexb(trackId,
            stream->codecpar->extradata, stream->codecpar->extradata_size);
        FALSE_RETURN_V_MSG_E(convertRet, Status::ERROR_INVALID_DATA,
            "ConvertExtraDataToAnnexb failed: " PUBLIC_LOG_D32, trackId);
    }
    return Status::OK;
}

bool FFmpegDemuxerPlugin::CheckLimitedProbeExitConditions(bool hasVideoTrack, bool hasAudioTrack,
    uint32_t softLimit, uint32_t hardLimit)
{
    bool videoReady = !hasVideoTrack || hasVideoFirstFrame_;
    bool audioReady = !hasAudioTrack || hasAudioFirstFrame_;
    if (initReadFrameCount_ > softLimit && videoReady && audioReady) {
        MEDIA_LOG_I("Early exit ParseVideoFirstFramesLimited at frame "
            PUBLIC_LOG_U32, initReadFrameCount_);
        return true;
    }
    if (initReadFrameCount_ > hardLimit) {
        MEDIA_LOG_W("Hard limit reached " PUBLIC_LOG_U32
            ", some tracks may not have first frame", hardLimit);
        MarkPendingTracksForFirstFrame();
        return true;
    }
    return false;
}

void FFmpegDemuxerPlugin::SupplementFirstFrameIfPending(uint32_t trackId,
    const std::shared_ptr<SamplePacket>& samplePacket)
{
    if (formatContext_ == nullptr || trackId >= formatContext_->nb_streams) {
        MEDIA_LOG_W("Invalid track id " PUBLIC_LOG_U32 ", stream count " PUBLIC_LOG_U32,
            trackId, formatContext_ == nullptr ? 0 : formatContext_->nb_streams);
        return;
    }
    if (firstFramePendingTracks_.count(trackId) > 0 && !samplePacket->pkts.empty()) {
        AVPacketWrapperPtr pktWrapper = samplePacket->pkts[0];
        AVPacket *pkt = (pktWrapper != nullptr) ? pktWrapper->GetAVPacket() : nullptr;
        AVStream *stream = formatContext_->streams[trackId];
        if (pkt != nullptr && stream != nullptr && IsSyncFrame(stream, pkt)) {
            Status firstRet = SetVideoFirstFrame(pktWrapper, false);
            if (firstRet == Status::OK) {
                checkedTrackIds_.push_back(trackId);
                firstFramePendingTracks_.erase(trackId);
                MEDIA_LOG_I("Supplement first frame for track " PUBLIC_LOG_D32, trackId);
            }
        }
    }
}

void FFmpegDemuxerPlugin::MaybeInitSeekCalibAfterRead(uint32_t trackId, AVPacket *pkt)
{
    if (!IsEnableSeekTimeCalib(formatContext_) ||
        seekCalibMap_.count(trackId) > 0 || pkt == nullptr) {
        return;
    }
    if (pkt->pts == AV_NOPTS_VALUE || pkt->dts == AV_NOPTS_VALUE || pkt->pts < 0 || pkt->dts < 0) {
        return;
    }

    const AVStreamSnapshot* snapshot = GetStreamSnapshot(trackId);
    if (snapshot == nullptr || !snapshot->valid || snapshot->isVideo == false) {
        return;
    }

    bool isSyncFrame = true;
    if (FFmpegFormatHelper::IsValidCodecId(snapshot->codecId)) {
        isSyncFrame = (static_cast<uint32_t>(pkt->flags) & static_cast<uint32_t>(AV_PKT_FLAG_KEY)) != 0;
        if (!isSyncFrame && snapshot->codecId == AV_CODEC_ID_HEVC) {
            isSyncFrame = (!IsSyncFrameCheckNeeded(formatContext_) || IsHevcSyncFrame(pkt->data, pkt->size));
        }
    }
    if (!isSyncFrame) {
        return;
    }
    seekCalibMap_[trackId] = pkt->pts - pkt->dts;
}

Status FFmpegDemuxerPlugin::WaitForCacheReady(uint32_t trackId)
{
    if (NeedCombineFrame(trackId) && cacheQueue_.GetCacheSize(trackId) == 1) {
        Status ret = ReadPacketToCacheQueue(trackId);
        bool frameReady = FrameReady(ret);
        FALSE_RETURN_V_MSG_E(frameReady, ret, "Read from ffmpeg failed");
    }
    while (!cacheQueue_.HasCache(trackId)) {
        FALSE_RETURN_V_MSG_E(!isInterruptNeeded_.load(), Status::ERROR_WRONG_STATE,
            " ReadSample interrupt");
        Status ret = ReadPacketToCacheQueue(trackId);
        bool frameReady = FrameReady(ret);
        FALSE_RETURN_V_MSG_E(frameReady, ret, "Read from ffmpeg failed");
    }
    return Status::OK;
}

Status FFmpegDemuxerPlugin::ParseVideoFirstFramesLimited()
{
    AVPacketWrapperPtr pktWrapper = nullptr;
    Status ret = Status::OK;
    bool extraType = (fileType_ == FileType::MPEGTS || fileType_ == FileType::RM ||
        FFmpegFormatHelper::IsMpeg4File(fileType_) || fileType_ == FileType::FLV);
    uint32_t trackCount = CalculateRelevantTrackCount();
    uint32_t softLimit = CalculateSoftLimit(trackCount);
    uint32_t hardLimit = CalculateHardLimit(trackCount);
    bool hasVideoTrack = HasVideoTrack();
    bool hasAudioTrack = HasAudioTrack();
    initReadFrameCount_ = 0;
    hasVideoFirstFrame_ = false;
    hasAudioFirstFrame_ = false;
    ret = ConvertVideoExtraDataForParsers();
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Convert video extradata failed");
    MEDIA_LOG_I("trackCount: " PUBLIC_LOG_U32 ", softLimit: " PUBLIC_LOG_U32 ", hardLimit: " PUBLIC_LOG_U32
        ", hasVideoTrack: " PUBLIC_LOG_D32 ", hasAudioTrack: " PUBLIC_LOG_D32, trackCount, softLimit,
        hardLimit, hasVideoTrack, hasAudioTrack);
    while ((extraType && !AllSupportTrackFramesReady()) ||
           (!extraType && !AllVideoFirstFramesReady() &&
            !streamParsers_->AllParserInited())) {
        FALSE_RETURN_V_MSG_E(!isInterruptNeeded_.load(), Status::ERROR_WRONG_STATE, "ParseVideoFirstFrames interrupt");
        if (CheckLimitedProbeExitConditions(hasVideoTrack, hasAudioTrack, softLimit, hardLimit)) {
            break;
        }
        ret = ReadAndValidateLimitedPacket(pktWrapper);
        if (ret == Status::ERROR_WRONG_STATE) {
            break;
        }
        if (ret != Status::OK || pktWrapper == nullptr || pktWrapper->GetAVPacket() == nullptr) {
            continue;
        }
        int32_t trackId = pktWrapper->GetStreamIndex();
        auto stream = formatContext_->streams[trackId];
        ret = ProcessLimitedPacketFirstFrame(pktWrapper, extraType, trackId, stream);
        FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Process first frame failed");
        pktWrapper = nullptr;
    }
    MEDIA_LOG_I("initReadFrameCount_ : " PUBLIC_LOG_U32, initReadFrameCount_);
    return ret;
}

void FFmpegDemuxerPlugin::ParseHEVCMetadataInfo(const AVStream& avStream, Meta& format)
{
    HevcParseFormat parse;
    if (streamParsers_ != nullptr) {
        streamParsers_->ParseMetadataInfo(avStream.index, parse);
    }
    FFmpegFormatHelper::ParseHevcInfo(*formatContext_, avStream, parse, format);
}

bool FFmpegDemuxerPlugin::TrackIsSelected(const uint32_t trackId)
{
    std::lock_guard<std::mutex> lock(selectedTrackMutex_);
    return TrackIsSelectedLocked(trackId);
}

bool FFmpegDemuxerPlugin::TrackIsSelectedLocked(const uint32_t trackId) const
{
    return std::any_of(selectedTrackIds_.begin(), selectedTrackIds_.end(),
                       [trackId](uint32_t id) { return id == trackId; });
}

bool FFmpegDemuxerPlugin::TrackIsChecked(const uint32_t trackId)
{
    return std::any_of(checkedTrackIds_.begin(), checkedTrackIds_.end(),
                       [trackId](uint32_t id) { return id == trackId; });
}

Status FFmpegDemuxerPlugin::SelectTrack(uint32_t trackId)
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    MEDIA_LOG_I("Select " PUBLIC_LOG_D32, trackId);
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_NULL_POINTER, "AVFormatContext is nullptr");
    if (trackId >= static_cast<uint32_t>(formatContext_.get()->nb_streams)) {
        MEDIA_LOG_E("Track is invalid, just have " PUBLIC_LOG_D32 " tracks in file", formatContext_.get()->nb_streams);
        return Status::ERROR_INVALID_PARAMETER;
    }

    AVStream* avStream = formatContext_->streams[trackId];
    FALSE_RETURN_V_MSG_E(avStream != nullptr, Status::ERROR_NULL_POINTER, "AVStream is nullptr");
    if (!IsSupportedTrack(*avStream)) {
        MEDIA_LOG_E("Track type is unsupport");
        return Status::ERROR_INVALID_PARAMETER;
    }

    std::lock_guard<std::mutex> selectedTrackLock(selectedTrackMutex_);
    if (!TrackIsSelectedLocked(trackId)) {
        if (cachePhase_ == CachePhase::RUNTIME) {
            Status ret = cacheQueue_.RemoveTrackQueue(trackId);
            FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Remove stale track cache failed");
            trackMtx_[trackId] = std::make_shared<std::mutex>();
            trackDfxInfoMap_[trackId] = {0, -1, -1, -1, false};
        } else {
            if (trackMtx_.find(trackId) == trackMtx_.end()) {
                trackMtx_[trackId] = std::make_shared<std::mutex>();
            }
            if (trackDfxInfoMap_.find(trackId) == trackDfxInfoMap_.end()) {
                trackDfxInfoMap_[trackId] = {0, -1, -1, -1, false};
            }
        }
        Status ret = cacheQueue_.AddTrackQueue(trackId);
        FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Create track cache failed");
        selectedTrackIds_.push_back(trackId);
        ++readConfigEpoch_;
        return Status::OK;
    } else {
        MEDIA_LOG_W("Track " PUBLIC_LOG_U32 " has been selected", trackId);
    }
    return Status::OK;
}

Status FFmpegDemuxerPlugin::UnselectTrack(uint32_t trackId)
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    MEDIA_LOG_I("Unselect " PUBLIC_LOG_D32, trackId);
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_NULL_POINTER, "AVFormatContext is nullptr");
    std::lock_guard<std::mutex> selectedTrackLock(selectedTrackMutex_);
    auto index = std::find_if(selectedTrackIds_.begin(), selectedTrackIds_.end(),
                              [trackId](uint32_t selectedId) {return trackId == selectedId; });
    if (index != selectedTrackIds_.end()) {
        selectedTrackIds_.erase(index);
        if (cachePhase_ == CachePhase::RUNTIME) {
            trackMtx_.erase(trackId);
            trackDfxInfoMap_.erase(trackId);
            Status ret = cacheQueue_.RemoveTrackQueue(trackId);
            FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Remove track cache failed");
        }
        ++readConfigEpoch_;
        return Status::OK;
    } else {
        MEDIA_LOG_W("Track " PUBLIC_LOG_U32 " is not in selected list", trackId);
    }
    return Status::OK;
}

int FFmpegDemuxerPlugin::SelectSeekTrack() const
{
    int trackIndex = static_cast<int>(selectedTrackIds_[0]);
    for (size_t i = 1; i < selectedTrackIds_.size(); i++) {
        int idx = static_cast<int>(selectedTrackIds_[i]);
        if (formatContext_->streams[idx]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            return idx;
        }
    }
    return trackIndex;
}

Status FFmpegDemuxerPlugin::CheckSeekParams(int64_t seekTime, SeekMode mode) const
{
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_NULL_POINTER, "AVFormatContext is nullptr");
    FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track has been selected");
    FALSE_RETURN_V_MSG_E(seekTime >= 0 && seekTime <= INT64_MAX / MS_TO_NS, Status::ERROR_INVALID_PARAMETER,
        "Seek time " PUBLIC_LOG_D64 " is not supported", seekTime);
    FALSE_RETURN_V_MSG_E(g_seekModeToFFmpegSeekFlags.count(mode) != 0, Status::ERROR_INVALID_PARAMETER,
        "Seek mode " PUBLIC_LOG_U32 " is not supported", static_cast<uint32_t>(mode));
    return Status::OK;
}

bool FFmpegDemuxerPlugin::SyncSeekThread()
{
    ioContext_.retry = false;
    ioContext_.avReadPacketStopState.store(AVReadPacketStopState::FALSE);
    if (ioContext_.readTimeoutMs > 0) {
        ioContext_.readStartTimeMs = 0;
    }
    if (ioContext_.invokerType != InvokerType::SEEK) {
        std::lock_guard<std::mutex> seekLock(ioContext_.invokerTypeMutex);
        ioContext_.invokerType = InvokerType::SEEK;
    }
    if (readThread_ != nullptr && threadState_ == READING) {
        MEDIA_LOG_I("Seek notify read thread to stop");
        std::unique_lock<std::mutex> waitLock(seekWaitMutex_);
        {
            std::lock_guard<std::mutex> readLock(readPacketMutex_);
            ioContext_.readCbReady.store(true);
            readCbCv_.notify_all();
        }
        if (!seekWaitCv_.wait_for(waitLock, std::chrono::seconds(SETTIMER_TIMEOUT),
            [this] { return threadState_ == WAITING || threadState_ == NOT_STARTED; })) {
            MEDIA_LOG_E("Timed out waiting for read thread to stop before seek");
            return false;
        }
    }
    return true;
}

bool FFmpegDemuxerPlugin::IsUseFirstFrameDts(int trackIndex, int64_t seekTime)
{
    if (seekTime == 0 &&
        (fileType_ == FileType::MPEGTS || FFmpegFormatHelper::IsMpeg4File(fileType_) || fileType_ == FileType::RM) &&
        FFmpegFormatHelper::IsVideoType(*(formatContext_->streams[trackIndex])) &&
        VideoFirstFrameValid(trackIndex)) {
            return true;
    }
    return false;
}

Status FFmpegDemuxerPlugin::DoSeekInternal(int trackIndex, int64_t seekTime, int64_t ffTime,
    SeekMode mode, int64_t& realSeekTime)
{
    auto avStream = formatContext_->streams[trackIndex];
    FALSE_RETURN_V_MSG_E(avStream != nullptr, Status::ERROR_NULL_POINTER, "AVStream is nullptr");
    realSeekTime = ConvertTimeFromFFmpeg(ffTime, avStream->time_base);
    int flag = ConvertFlagsToFFmpeg(avStream, ffTime, mode, seekTime, fileType_);
    MEDIA_LOG_I("Time [" PUBLIC_LOG_U64 "/" PUBLIC_LOG_U64 "/" PUBLIC_LOG_D64 "] flag ["
                PUBLIC_LOG_D32 "/" PUBLIC_LOG_D32 "]",
                seekTime, ffTime, realSeekTime, static_cast<int32_t>(mode), flag);
    if (flag == AVSEEK_FLAG_FRAME && FFmpegFormatHelper::IsMpeg4File(fileType_)) {
        int keyFrameNext = av_index_search_timestamp(avStream, ffTime, AVSEEK_FLAG_FRAME);
        FALSE_RETURN_V_MSG_E(keyFrameNext >= 0, Status::ERROR_OUT_OF_RANGE,
            "Seek failed, err: Not next key frame");
    }
    std::unique_lock<std::mutex> sLock(syncMutex_);
    auto ret = av_seek_frame(formatContext_.get(), trackIndex, ffTime, flag);
    sLock.unlock();

    const bool isFlvEosCodec =
        fileType_ == FileType::FLV &&
        avStream->codecpar != nullptr &&
        (avStream->codecpar->codec_id == AV_CODEC_ID_H264 ||
        avStream->codecpar->codec_id == AV_CODEC_ID_HEVC);
    if (mode == SeekMode::SEEK_NEXT_SYNC && isFlvEosCodec) {
        int flvKeyFrame = av_index_search_timestamp(avStream, ffTime, AVSEEK_FLAG_FRAME);
        FALSE_RETURN_V_MSG_E(flvKeyFrame >= 0, Status::ERROR_UNKNOWN, "Not next key frame");
        const AVIndexEntry *entry = avformat_index_get_entry(avStream, flvKeyFrame);
        if (entry != nullptr && entry->size == FLV_EOS_TAG_SIZE) {
            return Status::ERROR_UNKNOWN;
        }
    }
    formatContext_->pb->error = 0;
    FALSE_RETURN_V_MSG_E(ret >= 0, Status::ERROR_UNKNOWN,
        "Call av_seek_frame failed, err: " PUBLIC_LOG_S, AVStrError(ret).c_str());
    return ResetAfterSeek(seekTime, flag == AVSEEK_FLAG_BACKWARD ? SeekMode::SEEK_PREVIOUS_SYNC : mode);
}

bool FFmpegDemuxerPlugin::GetVideoTrack(int &trackIndex) const
{
    for (size_t i = 0; i < selectedTrackIds_.size(); i++) {
        trackIndex = static_cast<int>(selectedTrackIds_[i]);
        if (formatContext_->streams[trackIndex]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            return true;
        }
    }
    return false;
}

bool FFmpegDemuxerPlugin::GetAudioTrack(int &trackIndex) const
{
    for (size_t i = 0; i < selectedTrackIds_.size(); i++) {
        trackIndex = static_cast<int>(selectedTrackIds_[i]);
        if (formatContext_->streams[trackIndex]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            return true;
        }
    }
    return false;
}

Status FFmpegDemuxerPlugin::ReadRmUntilPos(AVPacket *pkt, int64_t pos)
{
    int64_t lastPos = avio_tell(formatContext_->pb);
    TimeoutGuard timeoutGuard(RM_READ_TIMEOUT_MS);
    while (true) {
        FALSE_RETURN_V_MSG_E(!timeoutGuard.IsTimeout(), Status::ERROR_WAIT_TIMEOUT,
            "Timeout while reading rm frames");
        int32_t ffRet = AVReadFrameLimit(pkt);
        if (ffRet == AVERROR_EOF) {
            MEDIA_LOG_I("read eos");
            break;
        }
        FALSE_RETURN_V_MSG_E(ffRet >= 0, Status::ERROR_WRONG_STATE, "Call av_read_frame failed");
        int64_t currentPos = avio_tell(formatContext_->pb);
        if (currentPos >= pos) {
            break;
        }
        FALSE_RETURN_V_MSG_E(currentPos >= lastPos, Status::ERROR_WRONG_STATE,
            "RM read position moves backwards");
        lastPos = currentPos;
        av_packet_unref(pkt);
    }
    return Status::OK;
}

Status FFmpegDemuxerPlugin::SeekToRmKeyFrame(int trackIndex, int64_t seekTime, int64_t ffTime,
    SeekMode mode, int64_t& realSeekTime)
{
    Status ret = Status::OK;
    FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track has been selected");
    FALSE_RETURN_V_MSG_E(selectedTrackIds_[0] <= static_cast<uint32_t>(INT_MAX), Status::ERROR_INVALID_DATA,
        "Invalid track index: " PUBLIC_LOG_U32, selectedTrackIds_[0]);
    int videoTrackIndex = static_cast<int>(selectedTrackIds_[0]);
    int audioTrackIndex = static_cast<int>(selectedTrackIds_[0]);
    if (GetVideoTrack(videoTrackIndex) && GetAudioTrack(audioTrackIndex)) {
        AVPacketWrapperPtr pktWrapper = std::make_shared<AVPacketWrapper>();
        FALSE_RETURN_V_MSG_E(pktWrapper != nullptr && pktWrapper->GetAVPacket() != nullptr,
            Status::ERROR_NULL_POINTER, "Create AVPacketWrapper failed");
        int32_t ffRet = AVReadFrameLimit(pktWrapper->GetAVPacket());
        FALSE_RETURN_V_MSG_E(ffRet == 0, Status::ERROR_WRONG_STATE, "Call av_read_frame failed");
        int64_t videoPos = avio_tell(formatContext_->pb);
        int64_t timestamp = pktWrapper->GetPts();
        ffRet = AVSeekFrameLock(audioTrackIndex, timestamp, AVSEEK_FLAG_BACKWARD);
        FALSE_RETURN_V_MSG_E(ffRet >= 0, Status::ERROR_UNKNOWN,
            "Call av_seek_frame failed, err: " PUBLIC_LOG_S, AVStrError(ffRet).c_str());
        int64_t audioPos = avio_tell(formatContext_->pb);
        if (videoPos <= audioPos) {
            ret = DoSeekInternal(trackIndex, seekTime, ffTime, mode, realSeekTime);
            FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Seek rm video key frame failed");
        } else {
            ret = ReadRmUntilPos(pktWrapper->GetAVPacket(), videoPos);
            FALSE_RETURN_V_MSG_E(ret == Status::OK, Status::ERROR_WRONG_STATE, "Read rm frame until pos failed");
            timestamp = pktWrapper->GetPts();
            auto avStream = formatContext_->streams[videoTrackIndex];
            realSeekTime = ConvertTimeFromFFmpeg(timestamp, avStream->time_base);
            FALSE_RETURN_V_MSG_E(ret == Status::OK, ret,
                "Read frame failed, err: " PUBLIC_LOG_S, AVStrError(ffRet).c_str());
            ret = ResetAfterSeek(pktWrapper->GetDts(), mode);
            FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Reset cache after seek failed");
            ret = AddPacketToCacheQueue(pktWrapper);
            FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "AddPacketToCacheQueue failed");
        }
    }
    return ret;
}

Status FFmpegDemuxerPlugin::SeekTo(int32_t trackId, int64_t seekTime, SeekMode mode, int64_t& realSeekTime)
{
    (void) trackId;
    Status ret = Status::OK;
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    MediaAVCodec::AVCodecTrace trace("SeekTo");

    Status check = CheckSeekParams(seekTime, mode);
    FALSE_RETURN_V_MSG_E(check == Status::OK, check, "CheckSeekParams failed");
    FALSE_RETURN_V_MSG_E(SyncSeekThread(), Status::ERROR_WAIT_TIMEOUT,
        "Timed out waiting for read thread before seek");
    int trackIndex = SelectSeekTrack();
    MEDIA_LOG_D("Seek based on track " PUBLIC_LOG_D32, trackIndex);

    auto avStream = formatContext_->streams[trackIndex];
    FALSE_RETURN_V_MSG_E(avStream != nullptr, Status::ERROR_NULL_POINTER, "AVStream is nullptr");
    int64_t ffTime = ConvertTimeToFFmpeg(seekTime * MS_TO_NS, avStream->time_base);
    if (!CheckStartTime(formatContext_.get(), avStream, ffTime, seekTime)) {
        MEDIA_LOG_E("Get start time from track " PUBLIC_LOG_D32 " failed", trackIndex);
        return Status::ERROR_INVALID_OPERATION;
    }
    auto id = HiviewDFX::XCollie::GetInstance().SetTimer("av_codec::demuxer_seek", SETTIMER_TIMEOUT,
        nullptr, nullptr, HiviewDFX::XCOLLIE_FLAG_LOG);
    if (IsEnableSeekTimeCalib(formatContext_) && seekCalibMap_.count(trackIndex) > 0) {
        int64_t calibTime = ffTime - seekCalibMap_[trackIndex];
        ret = DoSeekInternal(trackIndex, seekTime, calibTime, mode, realSeekTime);
        if (ret == Status::OK) {
            return ret;
        }
        MEDIA_LOG_E("Seek using calibTime " PUBLIC_LOG_D64 " failed", calibTime);
    }
    
    if (IsUseFirstFrameDts(trackIndex, seekTime)) {
        ffTime = videoFirstFrameMap_[trackIndex]->GetDts();
    }
    ret = DoSeekInternal(trackIndex, seekTime, ffTime, mode, realSeekTime);
    if (fileType_ == FileType::RM && ret  == Status::OK) {
        ret = SeekToRmKeyFrame(trackIndex, seekTime, ffTime, mode, realSeekTime);
    }
    HiviewDFX::XCollie::GetInstance().CancelTimer(id);
    return ret;
}

int FFmpegDemuxerPlugin::AVSeekFrameLock(int idx, int64_t timestamp, int flags)
{
    FALSE_RETURN_V_MSG_E(formatContext_.get() != nullptr, -1, "AVFormatContext is nullptr");
    std::lock_guard<std::mutex> sLock(syncMutex_);
    return av_seek_frame(formatContext_.get(), idx, timestamp, flags);
}

Status FFmpegDemuxerPlugin::ReadUntilKeyFrame(AVPacketWrapperPtr pktWrapper, int trackIndex,
    TimeoutGuard &timeoutGuard, TimeRange &readRange)
{
    int readCnt = 0;
    int ffRet = 0;
    while ((ffRet = AVReadFrameLimit(pktWrapper->GetAVPacket())) >= 0) {
        FALSE_RETURN_V_MSG_E(!timeoutGuard.IsTimeout(), Status::ERROR_WAIT_TIMEOUT, "Timeout while reading frames");
        uint32_t fFlag = static_cast<uint32_t>(pktWrapper->GetFlags());
        if (pktWrapper->GetStreamIndex() != trackIndex || pktWrapper->GetDts() == AV_NOPTS_VALUE ||
            (fFlag & AV_PKT_FLAG_DISCARD)) {
            av_packet_unref(pktWrapper->GetAVPacket());
            continue;
        }
        if (readRange.start_ts == AV_NOPTS_VALUE) {
            readRange.start_ts = pktWrapper->GetDts();
        }
        readRange.end_ts = pktWrapper->GetDts();
        if (fFlag & AV_PKT_FLAG_KEY) {
            return Status::OK;
        }
        if (NeedCombineFrame(pktWrapper->GetStreamIndex()) && streamParsers_ != nullptr &&
            streamParsers_->IsSyncFrame(pktWrapper->GetStreamIndex(), pktWrapper->GetData(), pktWrapper->GetSize())) {
            return Status::OK;
        }
        ++readCnt;
        if (!(readCnt % RECHECK_TIMES)) {
            TimeRange timeRange;
            if (timeRangeManager_.IsInTimeRanges(pktWrapper->GetDts(), timeRange)) {
                ffRet = AVSeekFrameLock(trackIndex, timeRange.end_ts, AVSEEK_FLAG_FRAME);
                FALSE_RETURN_V_MSG_E(ffRet >= 0, Status::ERROR_UNKNOWN,
                    "Call av_seek_frame failed, err: " PUBLIC_LOG_S, AVStrError(ffRet).c_str());
            }
        }
        av_packet_unref(pktWrapper->GetAVPacket());
    }
    return ffRet == AVERROR_EOF ? Status::END_OF_STREAM : Status::ERROR_UNKNOWN;
}

Status FFmpegDemuxerPlugin::SeekToKeyFrameCheckParam(int64_t seekTime, SeekMode mode,
    int32_t &trackIndex, int64_t &ffTime, AVStream *&avStream)
{
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_NULL_POINTER, "AVFormatContext is nullptr");
    FALSE_RETURN_V_MSG_E(fileType_ == FileType::MPEGTS, Status::ERROR_INVALID_PARAMETER, "File type is not MPEGTS");
    FALSE_RETURN_V_MSG_E(mode == SeekMode::SEEK_NEXT_SYNC, Status::ERROR_INVALID_PARAMETER,
        "SeekMode is not SEEK_NEXT_SYNC");
    FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track has been selected");
    FALSE_RETURN_V_MSG_E(seekTime >= 0 && seekTime <= INT64_MAX / MS_TO_NS, Status::ERROR_INVALID_PARAMETER,
        "Seek time " PUBLIC_LOG_D64 " is not supported", seekTime);

    trackIndex = SelectSeekTrack();
    avStream = formatContext_->streams[trackIndex];
    FALSE_RETURN_V_MSG_E(avStream != nullptr, Status::ERROR_NULL_POINTER, "AVStream is nullptr");

    ffTime = ConvertTimeToFFmpeg(seekTime * MS_TO_NS, avStream->time_base);
    if (VideoFirstFrameValid(trackIndex)) {
        int64_t dts = videoFirstFrameMap_[trackIndex]->GetDts();
        bool addRet = SignedIntSafeAdd(ffTime, dts, ffTime);
        FALSE_RETURN_V_MSG_E(addRet, Status::ERROR_INVALID_OPERATION, "Add ffTime and dts failed");
    } else {
        if (!CheckStartTime(formatContext_.get(), avStream, ffTime, seekTime)) {
            MEDIA_LOG_E("Get start time from track " PUBLIC_LOG_D32 " failed", trackIndex);
            return Status::ERROR_INVALID_OPERATION;
        }
    }
    return Status::OK;
}

void FFmpegDemuxerPlugin::RetireBootstrapCachesLocked()
{
    if (cachePhase_ != CachePhase::BOOTSTRAP) {
        return;
    }
    cachePhase_ = CachePhase::RUNTIME;
    if (formatContext_ == nullptr) {
        return;
    }
    for (uint32_t trackId = 0; trackId < static_cast<uint32_t>(formatContext_->nb_streams); ++trackId) {
        if (TrackIsSelectedLocked(trackId)) {
            continue;
        }
        trackMtx_.erase(trackId);
        trackDfxInfoMap_.erase(trackId);
        if (cacheQueue_.RemoveTrackQueue(trackId) != Status::OK) {
            MEDIA_LOG_W("Retire bootstrap cache failed: " PUBLIC_LOG_U32, trackId);
        }
    }
}

void FFmpegDemuxerPlugin::RetireBootstrapCaches()
{
    std::lock_guard<std::mutex> lock(selectedTrackMutex_);
    RetireBootstrapCachesLocked();
}

Status FFmpegDemuxerPlugin::InvalidateCachesForDiscontinuity()
{
    std::lock_guard<std::mutex> lock(selectedTrackMutex_);
    ++readConfigEpoch_;
    cachePhase_ = CachePhase::RUNTIME;
    Status firstError = Status::OK;
    const uint32_t streamCount = formatContext_ == nullptr ? 0 : static_cast<uint32_t>(formatContext_->nb_streams);
    for (uint32_t trackId = 0; trackId < streamCount; ++trackId) {
        Status ret = cacheQueue_.RemoveTrackQueue(trackId);
        if (ret != Status::OK && firstError == Status::OK) {
            firstError = ret;
        }
        if (!TrackIsSelectedLocked(trackId)) {
            trackMtx_.erase(trackId);
            trackDfxInfoMap_.erase(trackId);
        }
    }
    for (uint32_t trackId : selectedTrackIds_) {
        Status ret = cacheQueue_.AddTrackQueue(trackId);
        if (ret != Status::OK && firstError == Status::OK) {
            firstError = ret;
        }
    }
    return firstError;
}

Status FFmpegDemuxerPlugin::ResetAfterSeek(int64_t seekTime, SeekMode mode)
{
    if (readLoopStatus_ != Status::OK) {
        MEDIA_LOG_E("Read loop status is not OK, release thread");
        ReleaseFFmpegReadLoop();
    }
    Status ret = InvalidateCachesForDiscontinuity();
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Invalidate caches after seek failed");
    seekTime_ = seekTime;
    seekMode_ = mode;
    AccumulateXpsPktReleaseAll();
    return Status::OK;
}

Status FFmpegDemuxerPlugin::SeekToKeyFrame(int32_t trackId, int64_t seekTime,
    SeekMode mode, int64_t& realSeekTime, uint32_t timeoutMs)
{
    MEDIA_LOG_D("in");
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    TimeoutGuard timeoutGuard(timeoutMs);
    MediaAVCodec::AVCodecTrace trace("SeekToKeyFrame");
    auto id = HiviewDFX::XCollie::GetInstance().SetTimer("av_codec::demuxer_seekToKeyFrame", SETTIMER_TIMEOUT,
        nullptr, nullptr, HiviewDFX::XCOLLIE_FLAG_LOG);
    int64_t ffTime = 0;
    AVStream *avStream = nullptr;
    auto ret = SeekToKeyFrameCheckParam(seekTime, mode, trackId, ffTime, avStream);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "SeekToKeyFrameCheckParam failed");
    if (!SyncSeekThread()) {
        HiviewDFX::XCollie::GetInstance().CancelTimer(id);
        MEDIA_LOG_E("Timed out waiting for read thread before seek");
        return Status::ERROR_WAIT_TIMEOUT;
    }
    TimeRange timeRange;
    if (timeRangeManager_.IsInTimeRanges(ffTime, timeRange)) {
        ffTime = timeRange.end_ts;
    }
    MEDIA_LOG_I("Time [" PUBLIC_LOG_U64 "/" PUBLIC_LOG_U64 "] flag ["
                PUBLIC_LOG_D32 "/" PUBLIC_LOG_D32 "]",
                seekTime, ffTime, static_cast<int32_t>(mode), AVSEEK_FLAG_FRAME);
    int ffRet = AVSeekFrameLock(trackId, ffTime, AVSEEK_FLAG_FRAME);
    FALSE_RETURN_V_MSG_E(ffRet >= 0, Status::ERROR_UNKNOWN,
        "Call av_seek_frame failed, err: " PUBLIC_LOG_S, AVStrError(ffRet).c_str());
    FALSE_RETURN_V_MSG_E(!timeoutGuard.IsTimeout(), Status::ERROR_WAIT_TIMEOUT, "Timeout after av_seek_frame");

    TimeRange readRange;
    AVPacketWrapperPtr pktWrapper = std::make_shared<AVPacketWrapper>();
    FALSE_RETURN_V_MSG_E(pktWrapper != nullptr && pktWrapper->GetAVPacket() != nullptr,
        Status::ERROR_NULL_POINTER, "Create AVPacketWrapper failed");
    ret = ReadUntilKeyFrame(pktWrapper, trackId, timeoutGuard, readRange);
    if (readRange.end_ts != AV_NOPTS_VALUE) {
        realSeekTime = ConvertTimeFromFFmpeg(readRange.end_ts, avStream->time_base);
        timeRangeManager_.AddTimeRange({std::min(ffTime, readRange.start_ts), readRange.end_ts});
    } else {
        realSeekTime = ConvertTimeFromFFmpeg(ffTime, avStream->time_base);
    }
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Read frame failed, err: " PUBLIC_LOG_S, AVStrError(ffRet).c_str());

    ret = ResetAfterSeek(pktWrapper->GetDts(), SeekMode::SEEK_NEXT_SYNC);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Reset cache after seek failed");
    ret = AddPacketToCacheQueue(pktWrapper);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "AddPacketToCacheQueue failed");
    HiviewDFX::XCollie::GetInstance().CancelTimer(id);
    return Status::OK;
}

Status FFmpegDemuxerPlugin::Flush()
{
    Status ret = Status::OK;
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    MEDIA_LOG_I("In");

    // Pause async read loop first, otherwise it may repopulate cacheQueue_ after we clear it.
    isPauseReadPacket_.store(true);

    // Avoid locking invokerTypeMutex_ here: async read thread may hold it while waiting.
    if (ioContext_.invokerType != InvokerType::FLUSH) {
        ioContext_.invokerType.store(InvokerType::FLUSH);
    }
    {
        std::unique_lock<std::mutex> readLock(readPacketMutex_);
        ioContext_.readCbReady.store(true);
        readCbCv_.notify_all();
    }

    if (readThread_ != nullptr && threadState_ == READING) {
        MEDIA_LOG_I("Flush wait async read thread");
        std::unique_lock<std::mutex> waitLock(seekWaitMutex_);
        seekWaitCv_.wait(waitLock, [this] { return threadState_ == WAITING || threadState_ == NOT_STARTED; });
    }

    ret = InvalidateCachesForDiscontinuity();
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Invalidate caches after flush failed");
    if (formatContext_) {
        std::unique_lock<std::mutex> sLock(syncMutex_);
        avio_flush(formatContext_.get()->pb);
        avformat_flush(formatContext_.get());
        sLock.unlock();
    }
    minTsPktInfo_.isUpd = true;
    AccumulateXpsPktReleaseAll();
    return ret;
}

void FFmpegDemuxerPlugin::ResetEosStatus()
{
    MEDIA_LOG_I("In");
    if (formatContext_ != nullptr && formatContext_->pb != nullptr) {
        formatContext_->pb->eof_reached = 0;
        formatContext_->pb->error = 0;
    }
}

void FFmpegDemuxerPlugin::DumpPacketInfo(int32_t trackId, Stage stage)
{
    if (trackDfxInfoMap_.count(trackId) <= 0) {
        return;
    }
    if (stage == Stage::FIRST_READ && !trackDfxInfoMap_[trackId].dumpFirstInfo) {
        AVCODEC_LOG_LIMIT_IN_TIME(AVCODEC_LOGI, LOG_INTERVAL_MS, LOG_MAX_COUNT,
            "Info Track[" PUBLIC_LOG_D32 "] [first] [" PUBLIC_LOG_D64 "/" PUBLIC_LOG_D64 "/" PUBLIC_LOG_D64 "]",
            trackId, trackDfxInfoMap_[trackId].lastPts,
            trackDfxInfoMap_[trackId].lastDuration, trackDfxInfoMap_[trackId].lastPos);
        trackDfxInfoMap_[trackId].dumpFirstInfo = true;
    } else if (stage == Stage::FILE_END) {
        AVCODEC_LOG_LIMIT_IN_TIME(AVCODEC_LOGI, LOG_INTERVAL_MS, LOG_MAX_COUNT,
            "Info Track[" PUBLIC_LOG_D32 "] [eos] [" PUBLIC_LOG_D64 "/" PUBLIC_LOG_D64 "/" PUBLIC_LOG_D64 "]",
            trackId, trackDfxInfoMap_[trackId].lastPts,
            trackDfxInfoMap_[trackId].lastDuration, trackDfxInfoMap_[trackId].lastPos);
    }
}

bool FFmpegDemuxerPlugin::FrameReady(Status ret)
{
    if (ret == Status::END_OF_STREAM) {
        MEDIA_LOG_D("Read to end");
        return true;
    }
    FALSE_RETURN_V_MSG_E(ret != Status::ERROR_UNKNOWN, false, "Read from ffmpeg failed");
    FALSE_RETURN_V_MSG_E(ret != Status::ERROR_AGAIN, false, "Read from ffmpeg failed, retry");
    FALSE_RETURN_V_MSG_E(ret != Status::ERROR_NO_MEMORY, false, "Cache size out of limit");
    FALSE_RETURN_V_MSG_E(ret != Status::ERROR_WRONG_STATE, false, "Read from ffmpeg failed interrupt");
    return true;
}

Status FFmpegDemuxerPlugin::ReadSample(uint32_t trackId, std::shared_ptr<AVBuffer> sample)
{
    std::shared_lock<std::shared_mutex> lock(sharedMutex_);
    MediaAVCodec::AVCodecTrace trace(std::string("ReadSample_") + std::to_string(trackId));
    MEDIA_LOG_D("In");
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_NULL_POINTER, "AVFormatContext is nullptr");
    FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track has been selected");
    FALSE_RETURN_V_MSG_E(TrackIsSelected(trackId), Status::ERROR_INVALID_PARAMETER, "Track has not been selected");
    FALSE_RETURN_V_MSG_E(sample != nullptr && sample->memory_ != nullptr, Status::ERROR_INVALID_PARAMETER,
        "AVBuffer or memory is nullptr");
    FALSE_RETURN_V_MSG_E((readModeFlags_.load(std::memory_order_acquire) & ReadModeToFlags(ReadMode::ASYNC)) == 0,
        Status::ERROR_INVALID_OPERATION,
        "Cannot use sync and async Read together");
    RetireBootstrapCaches();
    readModeFlags_.fetch_or(ReadModeToFlags(ReadMode::SYNC), std::memory_order_acq_rel);
    auto id = HiviewDFX::XCollie::GetInstance().SetTimer("av_codec::demuxer_read", SETTIMER_TIMEOUT,
        nullptr, nullptr, HiviewDFX::XCOLLIE_FLAG_LOG);
    Status ret = WaitForCacheReady(trackId);
    HiviewDFX::XCollie::GetInstance().CancelTimer(id);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Wait for cache failed");
    std::lock_guard<std::mutex> lockTrack(*trackMtx_[trackId].get());
    auto samplePacket = cacheQueue_.Front(trackId);
    FALSE_RETURN_V_MSG_E(samplePacket != nullptr, Status::ERROR_NULL_POINTER, "Cache packet is nullptr");
    if (samplePacket->isEOS) {
        ret = SetEosSample(sample, false);
        if (ret == Status::OK) {
            DumpPacketInfo(trackId, Stage::FILE_END);
            cacheQueue_.Pop(trackId);
        }
        return ret;
    }
    SupplementFirstFrameIfPending(trackId, samplePacket);
    ret = ConvertAVPacketToSample(sample, samplePacket);
    DumpPacketInfo(trackId, Stage::FIRST_READ);
    if (ret == Status::ERROR_NOT_ENOUGH_DATA) {
        return Status::OK;
    } else if (ret == Status::OK) {
        MEDIA_LOG_D("All partial sample has been copied");
        cacheQueue_.Pop(trackId);
    }
    return ret == Status::ERROR_PACKET_CONVERT_FAILED ?
        SkipPacketAfterPacketConvertError(trackId, samplePacket, true, true) : ret;
}

Status FFmpegDemuxerPlugin::GetNextSampleSize(uint32_t trackId, int32_t& size)
{
    std::shared_lock<std::shared_mutex> lock(sharedMutex_);
    MediaAVCodec::AVCodecTrace trace(std::string("GetNextSampleSize_") + std::to_string(trackId));
    MEDIA_LOG_D("In, track " PUBLIC_LOG_D32, trackId);
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_UNKNOWN, "AVFormatContext is nullptr");
    FALSE_RETURN_V_MSG_E(TrackIsSelected(trackId), Status::ERROR_UNKNOWN, "Track has not been selected");
    FALSE_RETURN_V_MSG_E((readModeFlags_.load(std::memory_order_acquire) & ReadModeToFlags(ReadMode::ASYNC)) == 0,
        Status::ERROR_INVALID_OPERATION,
        "Cannot use sync and async Read together");
    RetireBootstrapCaches();
    readModeFlags_.fetch_or(ReadModeToFlags(ReadMode::SYNC), std::memory_order_acq_rel);
    Status ret;
    if (NeedCombineFrame(trackId) && cacheQueue_.GetCacheSize(trackId) == 1) {
        ret = ReadPacketToCacheQueue(trackId);
    }
    while (!cacheQueue_.HasCache(trackId)) {
        ret = ReadPacketToCacheQueue(trackId);
        bool frameReady = FrameReady(ret);
        FALSE_RETURN_V_MSG_E(frameReady, ret, "Read from ffmpeg failed");
    }
    std::shared_ptr<SamplePacket> samplePacket = cacheQueue_.Front(trackId);
    FALSE_RETURN_V_MSG_E(samplePacket != nullptr, Status::ERROR_UNKNOWN, "Cache sample is nullptr");
    if (samplePacket->isEOS) {
        AVCODEC_LOG_LIMIT_IN_TIME(AVCODEC_LOGI, LOG_INTERVAL_MS, LOG_MAX_COUNT,
            "Track " PUBLIC_LOG_D32 " eos", trackId);
        return Status::END_OF_STREAM;
    }
    FALSE_RETURN_V_MSG_E(samplePacket->pkts.size() > 0, Status::ERROR_UNKNOWN, "Cache sample is empty");
    int totalSize = 0;
    for (const auto &pktWrapper : samplePacket->pkts) {
        FALSE_RETURN_V_MSG_E(pktWrapper != nullptr && pktWrapper->GetAVPacket() != nullptr, Status::ERROR_UNKNOWN,
            "Packet in sample is nullptr");
        int newTotalSize = 0;
        FALSE_RETURN_V_MSG_E(!__builtin_add_overflow(totalSize, pktWrapper->GetSize(), &newTotalSize),
            Status::ERROR_UNKNOWN, "TotalSize overflow");
        totalSize = newTotalSize;
    }

    const AVStreamSnapshot* snapshot = GetStreamSnapshot(trackId);
    FALSE_RETURN_V_MSG_E(snapshot != nullptr && snapshot->valid, Status::ERROR_UNKNOWN, "Track info invalid");
    if ((std::count(g_streamContainedXPS.begin(), g_streamContainedXPS.end(), snapshot->codecId) > 0) &&
        static_cast<uint32_t>(samplePacket->pkts[0]->GetFlags()) & static_cast<uint32_t>(AV_PKT_FLAG_KEY)) {
        int newTotalSize = 0;
        FALSE_RETURN_V_MSG_E(!__builtin_add_overflow(totalSize, snapshot->extradataSize, &newTotalSize),
            Status::ERROR_UNKNOWN, "TotalSize overflow");
        totalSize = newTotalSize;
    }
    size = totalSize;
    return Status::OK;
}

void FFmpegDemuxerPlugin::InitPTSandIndexConvert()
{
    indexToRelativePTSFrameCount_ = 0; // init IndexToRelativePTSFrameCount_
    relativePTSToIndexPosition_ = 0; // init RelativePTSToIndexPosition_
    indexToRelativePTSMaxHeap_ = std::priority_queue<int64_t>(); // init IndexToRelativePTSMaxHeap_
    relativePTSToIndexPTSMin_ = INT64_MAX;
    relativePTSToIndexPTSMax_ = INT64_MIN;
    relativePTSToIndexRightDiff_ = INT64_MAX;
    relativePTSToIndexLeftDiff_ = INT64_MAX;
    relativePTSToIndexTempDiff_ = INT64_MAX;
    absolutePTSIndexZero_ = INT64_MAX;
}

Status FFmpegDemuxerPlugin::GetIndexByRelativePresentationTimeUs(const uint32_t trackIndex,
    const uint64_t relativePresentationTimeUs, uint32_t &index)
{
    std::unique_lock<std::shared_mutex> lock(sharedMutex_);
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_NULL_POINTER, "AVFormatContext is nullptr");

    FALSE_RETURN_V_MSG_E(FFmpegFormatHelper::IsMpeg4File(fileType_),
        Status::ERROR_MISMATCHED_TYPE, "FileType is not MP4");

    FALSE_RETURN_V_MSG_E(trackIndex < formatContext_->nb_streams, Status::ERROR_INVALID_DATA, "Track is out of range");
    bool frameCheck = IsLessMaxReferenceParserFrames(trackIndex);
    FALSE_RETURN_V_MSG_E(frameCheck, Status::ERROR_INVALID_DATA, "Frame count exceeds limit");

    FALSE_RETURN_V_MSG_E(relativePresentationTimeUs <= static_cast<uint64_t>(INT64_MAX),
        Status::ERROR_INVALID_DATA, "Relative PTS is out of range");

    InitPTSandIndexConvert();

    auto avStream = formatContext_->streams[trackIndex];
    FALSE_RETURN_V_MSG_E(avStream != nullptr, Status::ERROR_NULL_POINTER, "AVStream is nullptr");

    Status ret = GetPresentationTimeUsFromFfmpegMOV(GET_FIRST_PTS, trackIndex,
        static_cast<int64_t>(relativePresentationTimeUs), index);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, Status::ERROR_UNKNOWN, "Get pts failed");

    FALSE_RETURN_V_MSG_E(absolutePTSIndexZero_ != INT64_MAX, Status::ERROR_INVALID_DATA,
        "Absolute PTS index zero is invalid");

    int64_t absolutePTS = 0;
    FALSE_RETURN_V_MSG_E(SignedIntSafeAdd(static_cast<int64_t>(relativePresentationTimeUs),
        absolutePTSIndexZero_, absolutePTS), Status::ERROR_INVALID_DATA, "Absolute PTS overflow");

    ret = GetPresentationTimeUsFromFfmpegMOV(RELATIVEPTS_TO_INDEX, trackIndex,
        absolutePTS, index);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, Status::ERROR_UNKNOWN, "Get pts failed");

    if (absolutePTS < relativePTSToIndexPTSMin_ || absolutePTS > relativePTSToIndexPTSMax_) {
        MEDIA_LOG_E("Pts is out of range");
        return Status::ERROR_INVALID_DATA;
    }

    if (relativePTSToIndexLeftDiff_ == 0 || relativePTSToIndexRightDiff_ == 0) {
        index = relativePTSToIndexPosition_;
    } else {
        index = (relativePTSToIndexLeftDiff_ < relativePTSToIndexRightDiff_ &&
            relativePTSToIndexPosition_ > 0) ? relativePTSToIndexPosition_ - 1 : relativePTSToIndexPosition_;
    }
    return Status::OK;
}

Status FFmpegDemuxerPlugin::GetRelativePresentationTimeUsByIndex(const uint32_t trackIndex,
    const uint32_t index, uint64_t &relativePresentationTimeUs)
{
    std::unique_lock<std::shared_mutex> lock(sharedMutex_);
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_NULL_POINTER, "AVFormatContext is nullptr");
    FALSE_RETURN_V_MSG_E(index < UINT32_MAX, Status::ERROR_INVALID_DATA, "Index is out of range");
    FALSE_RETURN_V_MSG_E(FFmpegFormatHelper::IsMpeg4File(fileType_),
        Status::ERROR_MISMATCHED_TYPE, "FileType is not MP4");

    FALSE_RETURN_V_MSG_E(trackIndex < formatContext_->nb_streams, Status::ERROR_INVALID_DATA, "Track is out of range");
    bool frameCheck = IsLessMaxReferenceParserFrames(trackIndex);
    FALSE_RETURN_V_MSG_E(frameCheck, Status::ERROR_INVALID_DATA, "Frame count exceeds limit");

    InitPTSandIndexConvert();

    auto avStream = formatContext_->streams[trackIndex];
    FALSE_RETURN_V_MSG_E(avStream != nullptr, Status::ERROR_NULL_POINTER, "AVStream is nullptr");

    Status ret = GetPresentationTimeUsFromFfmpegMOV(GET_FIRST_PTS, trackIndex,
        static_cast<int64_t>(relativePresentationTimeUs), index);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, Status::ERROR_UNKNOWN, "Get pts failed");

    ret = GetPresentationTimeUsFromFfmpegMOV(INDEX_TO_RELATIVEPTS, trackIndex,
        static_cast<int64_t>(relativePresentationTimeUs), index);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, Status::ERROR_UNKNOWN, "Get pts failed");

    if (index + 1 > indexToRelativePTSFrameCount_) {
        MEDIA_LOG_E("Index is out of range");
        return Status::ERROR_INVALID_DATA;
    }

    FALSE_RETURN_V_MSG_E(!indexToRelativePTSMaxHeap_.empty(), Status::ERROR_INVALID_DATA,
        "Index to relative pts conversion is empty");
    int64_t relativepts = 0;
    FALSE_RETURN_V_MSG_E(SignedIntSafeSub(indexToRelativePTSMaxHeap_.top(), absolutePTSIndexZero_, relativepts),
        Status::ERROR_INVALID_DATA, "Relative pts difference overflow");
    FALSE_RETURN_V_MSG_E(relativepts >= 0, Status::ERROR_INVALID_DATA, "Existence of calculation results less than 0");
    relativePresentationTimeUs = static_cast<uint64_t>(relativepts);

    return Status::OK;
}

Status FFmpegDemuxerPlugin::CalculatePtsAndDts(PtsAndDtsConvertParam& param)
{
    int64_t rawDts = 0;
    FALSE_RETURN_V_MSG_E(SignedIntSafeAdd(param.dts, param.globalOffset, rawDts),
        Status::ERROR_INVALID_DATA, "dts offset overflow");
    int64_t rawPts = 0;
    FALSE_RETURN_V_MSG_E(SignedIntSafeAdd(rawDts, param.cttsDuration, rawPts),
        Status::ERROR_INVALID_DATA, "pts offset overflow");
    FALSE_RETURN_V_MSG_E((rawPts / static_cast<int64_t>(param.avStream->time_scale)) <= (INT64_MAX / MS_TO_NS),
        Status::ERROR_INVALID_DATA, "pts overflow before convert to us");
    FALSE_RETURN_V_MSG_E((rawDts / static_cast<int64_t>(param.avStream->time_scale)) <= (INT64_MAX / MS_TO_NS),
        Status::ERROR_INVALID_DATA, "dts overflow before convert to us");
    param.pts = AvTime2Us(ConvertTimeFromFFmpeg(rawPts, param.avStream->time_base));
    param.finalDts = AvTime2Us(ConvertTimeFromFFmpeg(rawDts, param.avStream->time_base));
    return Status::OK;
}

Status FFmpegDemuxerPlugin::PTSAndIndexConvertSttsAndCttsProcess(IndexAndPTSConvertMode mode,
    const AVStream* avStream, int64_t absolutePTS, uint32_t index)
{
    uint32_t sttsIdx = 0;
    uint32_t cttsIdx = 0;
    int64_t dts = 0; // init dts
    ptsCnt_ = 0;
    int32_t sttsCurNum = static_cast<int32_t>(avStream->stts_data[sttsIdx].count);
    int32_t cttsCurNum = static_cast<int32_t>(avStream->ctts_data[cttsIdx].count);
    int64_t globalOffset = 0;
    Status ret = CalculateGlobalOffset(avStream,
        (avStream->ctts_count > 0) ? avStream->ctts_data[0].duration : 0, globalOffset);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Calculate global offset failed");
    while (sttsIdx < avStream->stts_count && cttsIdx < avStream->ctts_count && cttsCurNum >= 0 && sttsCurNum >= 0) {
        if (cttsCurNum == 0) {
            cttsIdx++;
            if (cttsIdx >= avStream->ctts_count) {
                break;
            }
            cttsCurNum = static_cast<int32_t>(avStream->ctts_data[cttsIdx].count);
        }
        cttsCurNum--;
        int64_t currentCttsDuration = static_cast<int64_t>(avStream->ctts_data[cttsIdx].duration);
        PtsAndDtsConvertParam param {avStream, dts, currentCttsDuration, globalOffset, 0, 0};
        ret = CalculatePtsAndDts(param);
        FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Calculate pts and dts failed");
        if (mode == GET_ALL_FRAME_PTS) {
            if (ptsCnt_ >= REFERENCE_PARSER_PTS_LIST_UPPER_LIMIT) {
                MEDIA_LOG_I("PTS cnt has reached the maximum limit");
                break;
            }
            ptsCnt_++;
        }
        PTSAndIndexConvertSwitchProcess(mode, param.pts, absolutePTS, index, param.finalDts);
        sttsCurNum--;
        FALSE_RETURN_V_MSG_E((INT64_MAX - dts) >= static_cast<int64_t>(avStream->stts_data[sttsIdx].duration),
            Status::ERROR_INVALID_DATA, "dts overflow");
        dts += static_cast<int64_t>(avStream->stts_data[sttsIdx].duration);
        if (sttsCurNum == 0) {
            sttsIdx++;
            sttsCurNum = sttsIdx < avStream->stts_count ?
                         static_cast<int32_t>(avStream->stts_data[sttsIdx].count) : 0;
        }
    }
    return Status::OK;
}

Status FFmpegDemuxerPlugin::PTSAndIndexConvertOnlySttsProcess(IndexAndPTSConvertMode mode,
    const AVStream* avStream, int64_t absolutePTS, uint32_t index)
{
    uint32_t sttsIdx = 0;
    int64_t pts = 0; // init pts
    int64_t dts = 0; // init dts
    ptsCnt_ = 0;
    int32_t sttsCurNum = static_cast<int32_t>(avStream->stts_data[sttsIdx].count);
    int64_t globalOffset = 0;
    Status ret = CalculateGlobalOffset(avStream, 0, globalOffset);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Calculate global offset failed");
    while (sttsIdx < avStream->stts_count && sttsCurNum >= 0) {
        int64_t rawPts = 0;
        FALSE_RETURN_V_MSG_E(SignedIntSafeAdd(dts, globalOffset, rawPts),
            Status::ERROR_INVALID_DATA, "pts offset overflow");
        FALSE_RETURN_V_MSG_E((rawPts / static_cast<int64_t>(avStream->time_scale)) <= (INT64_MAX / MS_TO_NS),
            Status::ERROR_INVALID_DATA, "pts overflow before convert to us");
        pts = AvTime2Us(ConvertTimeFromFFmpeg(rawPts, avStream->time_base));
        int64_t finalDts = pts;
        if (mode == GET_ALL_FRAME_PTS) {
            if (ptsCnt_ >= REFERENCE_PARSER_PTS_LIST_UPPER_LIMIT) {
                MEDIA_LOG_I("PTS cnt has reached the maximum limit");
                break;
            }
            ptsCnt_++;
        }
        PTSAndIndexConvertSwitchProcess(mode, pts, absolutePTS, index, finalDts);
        sttsCurNum--;
        FALSE_RETURN_V_MSG_E((INT64_MAX - dts) >= static_cast<int64_t>(avStream->stts_data[sttsIdx].duration),
            Status::ERROR_INVALID_DATA, "dts overflow");
        dts += static_cast<int64_t>(avStream->stts_data[sttsIdx].duration);
        if (sttsCurNum == 0) {
            sttsIdx++;
            sttsCurNum = sttsIdx < avStream->stts_count ?
                         static_cast<int32_t>(avStream->stts_data[sttsIdx].count) : 0;
        }
    }
    return Status::OK;
}

Status FFmpegDemuxerPlugin::GetPresentationTimeUsFromFfmpegMOV(IndexAndPTSConvertMode mode,
    uint32_t trackIndex, int64_t absolutePTS, uint32_t index)
{
    auto avStream = formatContext_->streams[trackIndex];
    FALSE_RETURN_V_MSG_E(avStream != nullptr, Status::ERROR_NULL_POINTER, "AVStream is nullptr");
    FALSE_RETURN_V_MSG_E(avStream->stts_data != nullptr && avStream->stts_count != 0,
        Status::ERROR_NULL_POINTER, "AVStream->stts_data is empty");
    FALSE_RETURN_V_MSG_E(avStream->time_scale != 0, Status::ERROR_INVALID_DATA, "AVStream->time_scale is zero");
    return avStream->ctts_data == nullptr ?
        PTSAndIndexConvertOnlySttsProcess(mode, avStream, absolutePTS, index) :
        PTSAndIndexConvertSttsAndCttsProcess(mode, avStream, absolutePTS, index);
}

void FFmpegDemuxerPlugin::PTSAndIndexConvertSwitchProcess(IndexAndPTSConvertMode mode,
    int64_t pts, int64_t absolutePTS, uint32_t index, int64_t dts)
{
    switch (mode) {
        case GET_FIRST_PTS:
            absolutePTSIndexZero_ = pts < absolutePTSIndexZero_ ? pts : absolutePTSIndexZero_;
            break;
        case INDEX_TO_RELATIVEPTS:
            IndexToRelativePTSProcess(pts, index);
            break;
        case RELATIVEPTS_TO_INDEX:
            RelativePTSToIndexProcess(pts, absolutePTS);
            break;
        case GET_ALL_FRAME_PTS:
            if (pts2DtsMap_.empty()) {
                minPts_ = pts;
                MEDIA_LOG_I("SwitchProcess first frame: pts=" PUBLIC_LOG_D64 ", dts=" PUBLIC_LOG_D64, pts, dts);
            }
            MEDIA_LOG_D("dts " PUBLIC_LOG_D64 ", pts " PUBLIC_LOG_D64 ", frameId " PUBLIC_LOG_ZU,
                dts, pts, pts2DtsMap_.size());
            pts2DtsMap_.emplace(pts, dts);
            break;
        default:
            MEDIA_LOG_E("Wrong mode");
            break;
    }
}

void FFmpegDemuxerPlugin::IndexToRelativePTSProcess(int64_t pts, uint32_t index)
{
    if (indexToRelativePTSMaxHeap_.size() < index + 1) {
        indexToRelativePTSMaxHeap_.push(pts);
    } else {
        if (pts < indexToRelativePTSMaxHeap_.top()) {
            indexToRelativePTSMaxHeap_.pop();
            indexToRelativePTSMaxHeap_.push(pts);
        }
    }
    indexToRelativePTSFrameCount_++;
}

void FFmpegDemuxerPlugin::RelativePTSToIndexProcess(int64_t pts, int64_t absolutePTS)
{
    if (relativePTSToIndexPTSMin_ > pts) {
        relativePTSToIndexPTSMin_ = pts;
    }
    if (relativePTSToIndexPTSMax_ < pts) {
        relativePTSToIndexPTSMax_ = pts;
    }
    int64_t diff = 0;
    if (!SignedIntSafeSub(pts, absolutePTS, diff)) {
        relativePTSToIndexTempDiff_ = INT64_MAX;
    } else {
        relativePTSToIndexTempDiff_ = (diff == INT64_MIN) ? INT64_MAX : ((diff > 0) ? diff : -diff);
    }
    if (pts < absolutePTS && relativePTSToIndexTempDiff_ < relativePTSToIndexLeftDiff_) {
        relativePTSToIndexLeftDiff_ = relativePTSToIndexTempDiff_;
    }
    if (pts >= absolutePTS && relativePTSToIndexTempDiff_ < relativePTSToIndexRightDiff_) {
        relativePTSToIndexRightDiff_ = relativePTSToIndexTempDiff_;
    }
    if (pts < absolutePTS) {
        relativePTSToIndexPosition_++;
    }
}

Status FFmpegDemuxerPlugin::CheckCacheDataLimit(uint32_t trackId)
{
    if (cachelimitSize_ <= 0) {
        return Status::OK;
    }
    if (!outOfLimit_) {
        auto cacheDataSize = cacheQueue_.GetCacheDataSize(trackId);
        if (cacheDataSize > cachelimitSize_) {
            MEDIA_LOG_W("Track " PUBLIC_LOG_U32 " cache out of limit: " PUBLIC_LOG_U32 "/" PUBLIC_LOG_U32 ", by user "
                PUBLIC_LOG_D32, trackId, cacheDataSize, cachelimitSize_, static_cast<int32_t>(setLimitByUser));
            outOfLimit_ = true;
        }
    }
    return Status::OK;
}

void FFmpegDemuxerPlugin::SetCacheLimit(uint32_t limitSize)
{
    setLimitByUser = true;
    cachelimitSize_ = limitSize;
}

Status FFmpegDemuxerPlugin::GetCurrentCacheSize(uint32_t trackId, uint32_t& size)
{
    MEDIA_LOG_D("TrackId " PUBLIC_LOG_U32, trackId);
    // Cache-pressure callbacks can query cache state while a read API holds sharedMutex_.
    std::lock_guard<std::mutex> lock(selectedTrackMutex_);
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_NULL_POINTER, "AVFormatContext is nullptr");
    FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track has been selected");
    FALSE_RETURN_V_MSG_E(TrackIsSelectedLocked(trackId), Status::ERROR_INVALID_PARAMETER,
        "Track has not been selected");
    uint32_t dataSize = cacheQueue_.GetCacheDataSize(trackId);
    FALSE_RETURN_V_MSG_E(dataSize < UINT32_MAX, Status::ERROR_WRONG_STATE, "CacheSize is invalid");
    size = dataSize;
    return Status::OK;
}

Status FFmpegDemuxerPlugin::GetCurrentCacheFrameCount(uint32_t trackId, uint32_t& frameCount)
{
    MEDIA_LOG_D("TrackId " PUBLIC_LOG_U32, trackId);
    std::lock_guard<std::mutex> lock(selectedTrackMutex_);
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_NULL_POINTER, "AVFormatContext is nullptr");
    FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track has been selected");
    FALSE_RETURN_V_MSG_E(TrackIsSelectedLocked(trackId), Status::ERROR_INVALID_PARAMETER,
        "Track has not been selected");

    uint32_t cachedFrames = cacheQueue_.GetCacheFrameCount(trackId); // 返回对应缓存的samplePacket个数
    FALSE_RETURN_V_MSG_E(cachedFrames <= UINT32_MAX, Status::ERROR_WRONG_STATE, "FrameCount is invalid");
    frameCount = cachedFrames;
    return Status::OK;
}

Status FFmpegDemuxerPlugin::SetCachePressureCallback(CachePressureCallback cb)
{
    std::lock_guard<std::mutex> lock(cachePressureMutex_);
    cachePressureCb_ = std::move(cb);
    return Status::OK;
}

Status FFmpegDemuxerPlugin::SetTrackCacheLimit(uint32_t trackId, uint32_t limitBytes, uint32_t windowMs)
{
    std::lock_guard<std::mutex> lock(cachePressureMutex_);
    if (limitBytes == 0) { // disable for this track
        trackCacheLimitMap_.erase(trackId);
        trackThrottleWindowMs_.erase(trackId);
        trackLastNotifyMs_.erase(trackId);
        return Status::OK;
    }
    uint32_t window = windowMs == 0 ? DEFAULT_CACHE_PRESSURE_WINDOW_MS : windowMs;
    trackCacheLimitMap_[trackId] = limitBytes;
    trackThrottleWindowMs_[trackId] = window;
    trackLastNotifyMs_.erase(trackId); // reset throttle
    return Status::OK;
}

int64_t FFmpegDemuxerPlugin::NowMs() const
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void FFmpegDemuxerPlugin::MaybeNotifyCachePressure(uint32_t trackId, uint32_t cacheBytes)
{
    CachePressureCallback callback;
    {
        std::lock_guard<std::mutex> lock(cachePressureMutex_);
        if (!cachePressureCb_) {
            return;
        }
        auto limitIt = trackCacheLimitMap_.find(trackId);
        if (limitIt == trackCacheLimitMap_.end() || limitIt->second == 0) {
            return;
        }
        if (cacheBytes < limitIt->second) {
            return;
        }
        uint32_t windowMs = DEFAULT_CACHE_PRESSURE_WINDOW_MS;
        auto windowIt = trackThrottleWindowMs_.find(trackId);
        if (windowIt != trackThrottleWindowMs_.end() && windowIt->second > 0) {
            windowMs = windowIt->second;
        }
        int64_t now = NowMs();
        auto lastIt = trackLastNotifyMs_.find(trackId);
        if (lastIt != trackLastNotifyMs_.end() && now - lastIt->second < static_cast<int64_t>(windowMs)) {
            return; // throttled
        }
        trackLastNotifyMs_[trackId] = now;
        callback = cachePressureCb_;
    }

    /**
     * Warning: The callback is executed in the read thread, which may cause lock contention
     * with other operations.
     * 1. If the callback directly invokes interfaces that require `sharedMutex_` such as
     *    `ReadSample` or `GetNextSampleSize`, it may lead to deadlocks with operations like
     *    `SeekTo` or `Flush` that hold the write lock (for example, `SeekTo` holds the write
     *    lock waiting for the read thread to enter the WAITING state, while the read thread
     *    is blocked in the callback trying to acquire `sharedMutex_`).
     * 2. The callback implementation must dispatch the actual work (especially calls to
     *    plugin interfaces) asynchronously to other threads, and avoid calling plugin
     *    interfaces directly in the read thread.
     * 3. The callback should remain lightweight, reentrant, and non-blocking. It should
     *    only mark or notify, and must not perform time-consuming operations.
     */
    callback(trackId, cacheBytes);
}

void FFmpegDemuxerPlugin::SetInterruptState(bool isInterruptNeeded)
{
    MEDIA_LOG_I("SetInterruptState %{public}d", isInterruptNeeded);
    isInterruptNeeded_ = isInterruptNeeded;
}

bool FFmpegDemuxerPlugin::IsSkipGetMinTsPktInfo()
{
    return std::find(g_fileSkipGetMinTsPktInfo.begin(), g_fileSkipGetMinTsPktInfo.end(), fileType_) !=
        g_fileSkipGetMinTsPktInfo.end();
}

Status FFmpegDemuxerPlugin::GetFileFirstPacket()
{
    bool isSkip = IsSkipGetMinTsPktInfo();
    FALSE_RETURN_V_MSG_D(!isSkip, Status::OK, "File skip get first packet info");
    if (formatContext_->nb_streams <= 0 || fileType_ == FileType::VTT) {
        MEDIA_LOG_E("FormatContext nb_streams is " PUBLIC_LOG_U32, formatContext_->nb_streams);
        return Status::OK;
    }
    Status ret = Status::OK;
    int readCnt = 0;
    while (!minTsPktInfo_.isInit && readCnt < MAX_READ_CNT) {
        AVPacketWrapperPtr pktWrapper = std::make_shared<AVPacketWrapper>();
        FALSE_RETURN_V_MSG_E(pktWrapper != nullptr && pktWrapper->GetAVPacket() != nullptr,
            Status::ERROR_NULL_POINTER, "Create AVPacketWrapper failed");
        int ffRet = AVReadFrameLimit(pktWrapper->GetAVPacket());
        FALSE_RETURN_V_MSG_E(ffRet == 0, Status::ERROR_WRONG_STATE, "Call av_read_frame failed");

        InitMinTsPacketInfo(pktWrapper->GetAVPacket());
        ret = AddPacketToCacheQueue(pktWrapper);
        FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "Add packet to cache failed");
        ++readCnt;
    }
    return Status::OK;
}

void FFmpegDemuxerPlugin::InitMinTsPacketInfo(AVPacket *pkt)
{
    bool isSkip = IsSkipGetMinTsPktInfo();
    FALSE_RETURN_MSG_D(!isSkip, "File skip init");
    FALSE_RETURN_MSG_D(pkt != nullptr, "AVPacket is nullptr");
    FALSE_RETURN_MSG_D(pkt->dts != AV_NOPTS_VALUE || pkt->pts != AV_NOPTS_VALUE,
        "pkt dts and pts is AV_NOPTS_VALUE");
    if (!minTsPktInfo_.isInit) {
        minTsPktInfo_.streamIndex = pkt->stream_index;
        minTsPktInfo_.minPts = pkt->pts;
        minTsPktInfo_.minDts = pkt->dts;
        minTsPktInfo_.isInit = true;
    } else {
        UpdMinTsPacketInfo(pkt);
        minTsPktInfo_.isUpd = false;
    }
}

void FFmpegDemuxerPlugin::UpdMinTsPacketInfo(AVPacket *pkt)
{
    minTsPktInfo_.isUpd = true;
    FALSE_RETURN_MSG_W(pkt != nullptr, "AVPacket is nullptr");
    FALSE_RETURN_MSG_D(minTsPktInfo_.isInit, "minTsPktInfo_ is not init");
    if ((static_cast<uint32_t>(pluginImpl_->flags) & AVFMT_SEEK_TO_PTS) &&
        !FFmpegFormatHelper::IsMpeg4File(fileType_) && pkt->pts != AV_NOPTS_VALUE && pkt->pts < minTsPktInfo_.minPts) {
        minTsPktInfo_.streamIndex = pkt->stream_index;
        minTsPktInfo_.minPts = pkt->pts;
    } else if (pkt->dts != AV_NOPTS_VALUE && pkt->dts < minTsPktInfo_.minDts) {
        minTsPktInfo_.streamIndex = pkt->stream_index;
        minTsPktInfo_.minDts = pkt->dts;
    }
}

int FFmpegDemuxerPlugin::RMSeekToStart()
{
    int ffRet = -1;
    FALSE_RETURN_V_MSG_E(fileType_ == FileType::RM, ffRet, "File type is not RM");
    int seekTrackIndex = -1;
    int64_t seekTs = AV_NOPTS_VALUE;
    int64_t minPos = INT64_MAX;
    for (uint32_t i = 0; i < formatContext_->nb_streams; i++) {
        auto stream = formatContext_->streams[i];
        const AVIndexEntry *entry = avformat_index_get_entry(stream, POS_0);
        if (entry == nullptr) {
            MEDIA_LOG_E("trackIndex " PUBLIC_LOG_U32 "avformat_index_get_entry failed", i);
            continue;
        }
        if (entry->pos < minPos) {
            minPos = entry->pos;
            seekTrackIndex = static_cast<int>(i);
            seekTs = entry->timestamp;
        }
    }
    
    if (seekTrackIndex >= 0) {
        ffRet = AVSeekFrameLock(seekTrackIndex, seekTs, AVSEEK_FLAG_ANY | AVSEEK_FLAG_BACKWARD);
    }
    return ffRet;
}

Status FFmpegDemuxerPlugin::SeekToStartInternal()
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    int64_t seekTs = AV_NOPTS_VALUE;
    int ffRet = -1;
    if (!minTsPktInfo_.isUpd) {
        MEDIA_LOG_I("minTsPktInfo_ is not upd, do not seek");
        return Status::OK;
    }
    FALSE_RETURN_V_MSG_E(SyncSeekThread(), Status::ERROR_WAIT_TIMEOUT,
        "Timed out waiting for read thread before seek");
    if (IsSkipGetMinTsPktInfo()) {
        if (fileType_ == FileType::MPEGPS || fileType_ == FileType::MPEGTS) {
            ffRet = AVSeekFrameLock(SEEK_TRACK_DEFAULT, POS_0, AVSEEK_FLAG_BYTE);
        } else if (fileType_ == FileType::RM) {
            ffRet = RMSeekToStart();
        } else {
            av_dict_set_int(&formatContext_->metadata, "seekToStart", 1, 0);
            ffRet = AVSeekFrameLock(SEEK_TRACK_DEFAULT, seekTs, AVSEEK_FLAG_ANY);
            av_dict_set_int(&formatContext_->metadata, "seekToStart", 0, 0);
        }
    } else if (minTsPktInfo_.isInit) {
        seekTs = (static_cast<uint32_t>(pluginImpl_->flags) & AVFMT_SEEK_TO_PTS) &&
            !FFmpegFormatHelper::IsMpeg4File(fileType_) ? minTsPktInfo_.minPts : minTsPktInfo_.minDts;
        int flags = seekTs == 0 ? AVSEEK_FLAG_BACKWARD : AVSEEK_FLAG_ANY | AVSEEK_FLAG_BACKWARD;
        ffRet = AVSeekFrameLock(minTsPktInfo_.streamIndex, seekTs, flags);
        MEDIA_LOG_I("av_seek_frame stream_index " PUBLIC_LOG_U32 " seekTs " PUBLIC_LOG_D64 " ffRet " PUBLIC_LOG_D32,
            minTsPktInfo_.streamIndex, seekTs, ffRet);
    }
    FALSE_RETURN_V_MSG_E(ffRet >= 0, Status::ERROR_UNKNOWN, "SeekToStartInternal failed");
    return ResetAfterSeek(AV_NOPTS_VALUE, SeekMode::SEEK_NEXT_SYNC);
}

Status FFmpegDemuxerPlugin::SeekToStart()
{
    MEDIA_LOG_D("in");
    MediaAVCodec::AVCodecTrace trace("SeekToStart");
    auto id = HiviewDFX::XCollie::GetInstance().SetTimer("av_codec::demuxer_seekToStart", SETTIMER_TIMEOUT,
        nullptr, nullptr, HiviewDFX::XCOLLIE_FLAG_LOG);
    auto ret = SeekToStartInternal();
    if (ret != Status::OK) {
        MEDIA_LOG_I("Use default seekto");
        int64_t realSeekTime = 0;
        ret = SeekTo(SEEK_TRACK_DEFAULT, 0, SeekMode::SEEK_PREVIOUS_SYNC, realSeekTime);
    }
    FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "SeekToStart failed");
    HiviewDFX::XCollie::GetInstance().CancelTimer(id);
    return Status::OK;
}

Status FFmpegDemuxerPlugin::SeekToFrameByDtsCheckParam(int32_t trackId, int64_t seekTime, SeekMode mode,
    SeekToFrameByDtsContext &ctx)
{
    FALSE_RETURN_V_MSG_E(formatContext_ != nullptr, Status::ERROR_NULL_POINTER, "AVFormatContext is nullptr");
    FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track has been selected");
    FALSE_RETURN_V_MSG_E(seekTime >= INT64_MIN / MS_TO_NS && seekTime <= INT64_MAX / MS_TO_NS,
        Status::ERROR_INVALID_PARAMETER, "Seek time " PUBLIC_LOG_D64 " is not supported", seekTime);
    FALSE_RETURN_V_MSG_E(mode == SeekMode::SEEK_CLOSEST, Status::ERROR_INVALID_PARAMETER,
        "Seek mode " PUBLIC_LOG_U32 " is not supported", static_cast<uint32_t>(mode));
    FALSE_RETURN_V_MSG_E(trackId >= 0 && trackId < static_cast<int32_t>(formatContext_->nb_streams),
        Status::ERROR_INVALID_PARAMETER, "Invalid trackId " PUBLIC_LOG_D32, trackId);
    FALSE_RETURN_V_MSG_E(TrackIsSelected(trackId), Status::ERROR_INVALID_OPERATION,
        "Track " PUBLIC_LOG_D32 " is not selected", trackId);

    ctx.trackIndex = trackId;
    ctx.avStream = formatContext_->streams[ctx.trackIndex];
    FALSE_RETURN_V_MSG_E(ctx.avStream != nullptr, Status::ERROR_NULL_POINTER, "AVStream is nullptr");
    ctx.ffDts = ConvertTimeToFFmpeg(seekTime * MS_TO_NS, ctx.avStream->time_base);
    return Status::OK;
}

Status FFmpegDemuxerPlugin::ReadUntilDtsReached(SeekToFrameByDtsContext &ctx, int64_t seekTime,
    int64_t &realSeekTime, TimeoutGuard &timeoutGuard)
{
    AVPacketWrapperPtr pktWrapper = std::make_shared<AVPacketWrapper>();
    FALSE_RETURN_V_MSG_E(pktWrapper != nullptr && pktWrapper->GetAVPacket() != nullptr,
        Status::ERROR_NULL_POINTER, "Create AVPacketWrapper failed");

    int ffRet = 0;
    while ((ffRet = AVReadFrameLimit(pktWrapper->GetAVPacket())) >= 0) {
        FALSE_RETURN_V_MSG_E(!timeoutGuard.IsTimeout(), Status::ERROR_WAIT_TIMEOUT,
            "Timeout while reading frames");
        if (pktWrapper->GetStreamIndex() != ctx.trackIndex || pktWrapper->GetDts() == AV_NOPTS_VALUE) {
            av_packet_unref(pktWrapper->GetAVPacket());
            continue;
        }
        if (pktWrapper->GetDts() < ctx.ffDts) {
            av_packet_unref(pktWrapper->GetAVPacket());
            continue;
        }
        realSeekTime = ConvertTimeFromFFmpeg(pktWrapper->GetDts(), ctx.avStream->time_base);
        Status ret = AddPacketToCacheQueue(pktWrapper);
        FALSE_RETURN_V_MSG_E(ret == Status::OK, ret, "AddPacketToCacheQueue failed");
        MEDIA_LOG_I("Seek by DTS succeeded: target=" PUBLIC_LOG_D64 " ms, real=" PUBLIC_LOG_D64 " (ns)",
            seekTime, realSeekTime);
        return Status::OK;
    }

    return (ffRet == AVERROR_EOF) ? Status::END_OF_STREAM : Status::ERROR_UNKNOWN;
}

Status FFmpegDemuxerPlugin::SeekToFrameByDts(int32_t trackId, int64_t seekTime,
    SeekMode mode, int64_t& realSeekTime, uint32_t timeoutMs)
{
    MEDIA_LOG_D("in");
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    TimeoutGuard timeoutGuard(timeoutMs);
    MediaAVCodec::AVCodecTrace trace("SeekToFrameByDts");
    auto id = HiviewDFX::XCollie::GetInstance().SetTimer("av_codec::demuxer_seekToFrameByDts", SETTIMER_TIMEOUT,
        nullptr, nullptr, HiviewDFX::XCOLLIE_FLAG_LOG);
    if (readThread_ != nullptr) {
        if (!SyncSeekThread()) {
            HiviewDFX::XCollie::GetInstance().CancelTimer(id);
            MEDIA_LOG_E("Timed out waiting for read thread before seek");
            return Status::ERROR_WAIT_TIMEOUT;
        }
    }
    SeekToFrameByDtsContext ctx;
    Status ret = SeekToFrameByDtsCheckParam(trackId, seekTime, mode, ctx);
    if (ret != Status::OK) {
        HiviewDFX::XCollie::GetInstance().CancelTimer(id);
        return ret;
    }
    MEDIA_LOG_D("Seek by DTS based on track " PUBLIC_LOG_D32, ctx.trackIndex);
    MEDIA_LOG_I("Seek DTS: " PUBLIC_LOG_D64 " ms -> " PUBLIC_LOG_D64 " (FFmpeg time_base)",
        seekTime, ctx.ffDts);
    int ffRet = AVSeekFrameLock(ctx.trackIndex, ctx.ffDts, AVSEEK_FLAG_BACKWARD);
    if (ffRet < 0) {
        MEDIA_LOG_E("Call av_seek_frame failed, err: " PUBLIC_LOG_S, AVStrError(ffRet).c_str());
        HiviewDFX::XCollie::GetInstance().CancelTimer(id);
        return Status::ERROR_UNKNOWN;
    }
    formatContext_->pb->error = 0;
    if (timeoutGuard.IsTimeout()) {
        MEDIA_LOG_E("Timeout after av_seek_frame");
        HiviewDFX::XCollie::GetInstance().CancelTimer(id);
        return Status::ERROR_WAIT_TIMEOUT;
    }
    ret = ResetAfterSeek(seekTime, mode);
    if (ret != Status::OK) {
        HiviewDFX::XCollie::GetInstance().CancelTimer(id);
        return ret;
    }
    ret = ReadUntilDtsReached(ctx, seekTime, realSeekTime, timeoutGuard);
    HiviewDFX::XCollie::GetInstance().CancelTimer(id);
    return ret;
}

namespace { // plugin set

constexpr int32_t PROBE_READ_RETRY_TIMES = 10;
constexpr useconds_t PROBE_READ_SLEEP_TIME_US = 10 * 1000;

Status ReadProbeData(const std::shared_ptr<DataSource>& dataSource, int64_t offset,
    std::shared_ptr<Buffer>& bufferInfo, size_t bufferSize, const std::string& traceName)
{
    Status ret = Status::ERROR_UNKNOWN;
    for (int32_t retryTimes = 0; retryTimes <= PROBE_READ_RETRY_TIMES; ++retryTimes) {
        MediaAVCodec::AVCodecTrace trace(traceName.c_str());
        ret = dataSource->ReadAt(offset, bufferInfo, bufferSize);
        auto memory = bufferInfo->GetMemory();
        size_t dataSize = memory != nullptr ? memory->GetSize() : 0;
        if (ret == Status::OK && dataSize > 0) {
            return Status::OK;
        }
        if (ret != Status::OK && ret != Status::ERROR_AGAIN) {
            return ret;
        }
        if (retryTimes == PROBE_READ_RETRY_TIMES) {
            return ret == Status::OK ? Status::ERROR_AGAIN : ret;
        }
        usleep(PROBE_READ_SLEEP_TIME_US);
    }
    return ret;
}

int IsStartWithID3(const uint8_t *buf, const char *tagName)
{
    return buf[POS_0] == tagName[POS_0] &&
           buf[POS_1] == tagName[POS_1] &&
           buf[POS_2] == tagName[POS_2] &&
           buf[POS_3] != POS_FF &&
           buf[POS_4] != POS_FF &&
           (buf[POS_6] & TAG_MASK) == 0 &&
           (buf[POS_7] & TAG_MASK) == 0 &&
           (buf[POS_8] & TAG_MASK) == 0 &&
           (buf[POS_9] & TAG_MASK) == 0;
}

int GetID3TagLen(const uint8_t *buf)
{
    int32_t len = ((buf[POS_6] & LEN_MASK) << POS_21) + ((buf[POS_7] & LEN_MASK) << POS_14) +
                  ((buf[POS_8] & LEN_MASK) << POS_7) + (buf[POS_9] & LEN_MASK) +
                  static_cast<int32_t>(ID3V2_HEADER_SIZE);
    if (buf[POS_5] & TAG_VERSION_MASK) {
        len += static_cast<int32_t>(ID3V2_HEADER_SIZE);
    }
    return len;
}

int32_t GetConfidence(std::shared_ptr<AVInputFormat> plugin, std::shared_ptr<FFInputFormat> ffPlugin,
    const std::string& pluginName, std::shared_ptr<DataSource> dataSource, size_t &getData, size_t bufferSize)
{
    uint64_t fileSize = 0;
    Status getFileSize = dataSource->GetSize(fileSize);
    if (getFileSize == Status::OK) {
        bufferSize = (bufferSize < fileSize) ? bufferSize : fileSize;
    }
    std::vector<uint8_t> buff(bufferSize + AVPROBE_PADDING_SIZE); // fix ffmpeg probe crash, refer to tools/probetest.c
    auto bufferInfo = std::make_shared<Buffer>();
    auto bufData = bufferInfo->WrapMemory(buff.data(), bufferSize, bufferSize);
    FALSE_RETURN_V_MSG_E(bufferInfo->GetMemory() != nullptr, -1,
        "Alloc buffer failed for " PUBLIC_LOG_S, pluginName.c_str());
    std::string traceName = "Sniff_" + pluginName + "_Readat";
    Status ret = ReadProbeData(dataSource, 0, bufferInfo, bufferSize, traceName);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, -1, "Read probe data failed for " PUBLIC_LOG_S, pluginName.c_str());
    getData = bufferInfo->GetMemory()->GetSize();
    FALSE_RETURN_V_MSG_E(getData > 0, -1, "No data for sniff " PUBLIC_LOG_S, pluginName.c_str());
    int32_t confidence = 0;
    if (pluginName.find("mp3") != std::string::npos) {
        AVProbeData firstProbeData{"", buff.data(), static_cast<int32_t>(getData), ""};
        confidence = ffPlugin->read_probe(&firstProbeData);
    }
    if (getFileSize == Status::OK && getData > ID3V2_HEADER_SIZE && IsStartWithID3(buff.data(), "ID3")) {
        int32_t id3Len = GetID3TagLen(buff.data());
        // id3 tag length is out of file, or file just contains id3 tag, no valid data.
        FALSE_RETURN_V_MSG_E(id3Len >= 0 && static_cast<uint64_t>(id3Len) < fileSize, -1,
            "File data error for " PUBLIC_LOG_S, pluginName.c_str());
        if (id3Len > 0) {
            uint64_t remainSize = fileSize - static_cast<uint64_t>(id3Len);
            bufferSize = (bufferSize < remainSize) ? bufferSize : remainSize;
            int resetRet = memset_s(buff.data(), bufferSize, 0, bufferSize);
            FALSE_RETURN_V_MSG_E(resetRet == EOK, -1, "Reset buff failed for " PUBLIC_LOG_S, pluginName.c_str());
            ret = ReadProbeData(dataSource, id3Len, bufferInfo, bufferSize, traceName);
            FALSE_RETURN_V_MSG_E(ret == Status::OK, -1, "Read probe data failed for " PUBLIC_LOG_S, pluginName.c_str());
            getData = bufferInfo->GetMemory()->GetSize();
            FALSE_RETURN_V_MSG_E(getData > 0, -1, "No data for sniff " PUBLIC_LOG_S, pluginName.c_str());
        }
    }
    AVProbeData probeData{"", buff.data(), static_cast<int32_t>(getData), ""};
    int32_t confidenceSec = ffPlugin->read_probe(&probeData);
    if (confidenceSec == 0 && confidence > 0) {
        return confidence;
    }
    return confidenceSec;
}

int Sniff(const std::string& pluginName, std::shared_ptr<DataSource> dataSource)
{
    FALSE_RETURN_V_MSG_E(!pluginName.empty(), 0, "Plugin name is empty");
    FALSE_RETURN_V_MSG_E(dataSource != nullptr, 0, "DataSource is nullptr");
    uint64_t sniffSize = dataSource->GetSniffSize();
    if (sniffSize) {
        return SniffWithSize(pluginName, dataSource, sniffSize);
    }
    return SniffWithSize(pluginName, dataSource, DEFAULT_SNIFF_SIZE);
}

int SniffWithSize(const std::string& pluginName, std::shared_ptr<DataSource> dataSource, int probSize)
{
    FALSE_RETURN_V_MSG_E(!pluginName.empty(), 0, "Plugin name is empty");
    FALSE_RETURN_V_MSG_E(dataSource != nullptr, 0, "DataSource is nullptr");
    std::shared_ptr<AVInputFormat> plugin;
    std::shared_ptr<FFInputFormat> ffPlugin;
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        auto inputFormat = av_find_input_format(ProcessPluginName(pluginName).c_str());
        const FFInputFormat* ffInputFormat = (const FFInputFormat*)inputFormat;
        plugin = std::shared_ptr<AVInputFormat>(const_cast<AVInputFormat*>(inputFormat), [](void*) {});
        // refer to ffmepg libavformat/demux.h ffifmt
        ffPlugin = std::shared_ptr<FFInputFormat>(const_cast<FFInputFormat*>(ffInputFormat), [](void*) {});
    }
    FALSE_RETURN_V_MSG_E((plugin != nullptr && ffPlugin->read_probe), 0,
        "Get plugin for " PUBLIC_LOG_S " failed", pluginName.c_str());
    size_t getData = 0;
    int confidence = GetConfidence(plugin, ffPlugin, pluginName, dataSource, getData, probSize);
    if (confidence < 0) {
        return 0;
    }
    if (StartWith(plugin->name, PLUGIN_NAME_AAC) && getData < DEFAULT_SNIFF_SIZE) {
        MEDIA_LOG_I("Sniff data [" PUBLIC_LOG_ZU "/" PUBLIC_LOG_D32 "]", getData, probSize);
    }
    if (StartWith(plugin->name, PLUGIN_NAME_MP3) && confidence > 0 && confidence <= MP3_PROBE_SCORE_LIMIT) {
        MEDIA_LOG_W("Score " PUBLIC_LOG_D32 " is too low", confidence);
        confidence = 0;
    }
    if (confidence > 0) {
        MEDIA_LOG_I(PUBLIC_LOG_S " [" PUBLIC_LOG_D32 "]", plugin->name, confidence);
    }
    return confidence;
}

bool CheckMPEGPSStartCode(std::shared_ptr<DataSource> &dataSource)
{
    FALSE_RETURN_V_MSG_E(dataSource != nullptr, false, "DataSource is nullptr");
    std::vector<uint8_t> buff(MPEGPS_START_CODE_SIZE);
    auto bufferInfo = std::make_shared<Buffer>();
    auto bufData = bufferInfo->WrapMemory(buff.data(), MPEGPS_START_CODE_SIZE, MPEGPS_START_CODE_SIZE);
    FALSE_RETURN_V_MSG_E(bufferInfo->GetMemory() != nullptr, false, "Alloc buffer failed");

    auto ret = dataSource->ReadAt(0, bufferInfo, MPEGPS_START_CODE_SIZE);
    FALSE_RETURN_V_MSG_E(ret == Status::OK, false, "Read data failed");
    for (int32_t i = 0; i < MPEGPS_START_CODE_SIZE; i++) {
        if (buff[i] != MPEGPS_START_CODE[i]) {
            return false;
        }
    }
    return true;
}

int SniffMPEGPS(const std::string& pluginName, std::shared_ptr<DataSource> dataSource)
{
    FALSE_RETURN_V_MSG_E(!pluginName.empty(), 0, "Plugin name is empty");
    FALSE_RETURN_V_MSG_E(dataSource != nullptr, 0, "DataSource is nullptr");
    int32_t psScore = SniffWithSize(pluginName, dataSource, DEFAULT_SNIFF_SIZE);
    if (psScore >= DEF_PROBE_SCORE_LIMIT) {
        std::string mp3PluginName = std::string(PLUGIN_NAME_PREFIX) + std::string(PLUGIN_NAME_MP3);
        int32_t mp3Score = SniffWithSize(mp3PluginName, dataSource, DEFAULT_SNIFF_SIZE);
        if (mp3Score >= DEF_PROBE_SCORE_LIMIT && !CheckMPEGPSStartCode(dataSource)) {
            return 0;
        }
    }
    return psScore;
}

inline static PluginSnifferFunc FindSniffer(const std::string& pluginName)
{
    return (pluginName == std::string(PLUGIN_NAME_MPEGPS)) ? SniffMPEGPS : Sniff;
}

Status RegisterPlugins(const std::shared_ptr<Register>& reg)
{
    MEDIA_LOG_I("In");
    FALSE_RETURN_V_MSG_E(reg != nullptr, Status::ERROR_INVALID_PARAMETER, "Register is nullptr");
    std::lock_guard<std::mutex> lock(g_mtx);
    const AVInputFormat* plugin = nullptr;
    void* i = nullptr;
    while ((plugin = av_demuxer_iterate(&i))) {
        if (plugin == nullptr) {
            continue;
        }
        MEDIA_LOG_D("Check ffmpeg demuxer " PUBLIC_LOG_S "[" PUBLIC_LOG_S "]", plugin->name, plugin->long_name);
        std::string pluginName = "avdemux_" + std::string(plugin->name);
        DemuxerPluginDef regInfo;
        regInfo.name = pluginName;
        regInfo.description = "ffmpeg demuxer plugin";
        regInfo.rank = RANK_MAX;
        regInfo.AddExtensions(SplitString(plugin->extensions, ','));
        auto func = [](const std::string& name) -> std::shared_ptr<DemuxerPlugin> {
            return std::make_shared<FFmpegDemuxerPlugin>(name);
        };
        regInfo.SetCreator(func);
        regInfo.SetSniffer(FindSniffer(plugin->name));
        auto ret = reg->AddPlugin(regInfo);
        if (ret != Status::OK) {
            MEDIA_LOG_E("Add plugin failed, err=" PUBLIC_LOG_D32, static_cast<int>(ret));
        } else {
            MEDIA_LOG_D("Add plugin " PUBLIC_LOG_S, pluginName.c_str());
        }
    }
    return Status::OK;
}
} // namespace
PLUGIN_DEFINITION(FFmpegDemuxer, LicenseType::LGPL, RegisterPlugins, [] {});
} // namespace Ffmpeg
} // namespace Plugins
} // namespace Media
} // namespace OHOS
