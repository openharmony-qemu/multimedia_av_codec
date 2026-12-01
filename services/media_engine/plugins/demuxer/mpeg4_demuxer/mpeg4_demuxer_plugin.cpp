/*
 * Copyright (C) 2026 Huawei Device Co., Ltd.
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
#define HST_LOG_TAG "MPEG4DemuxerPlugin"
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <string>
#include <sstream>
#include <iomanip>
#include <fstream>
#include <limits>
#include <deque>

#include "avcodec_trace.h"
#include "avc_parser_impl.h"
#include "demuxer_utils.h"
#include "securec.h"
#include "converter.h"
#include "mpeg4_sample_helper.h"
#include "mpeg4_demuxer_plugin.h"
#include "mpeg4_format_checker.h"
#include "mpeg4_utils.h"
#include "meta/mime_type.h"
#include "meta/video_types.h"
#include "demuxer_log_compressor.h"
#include "syspara/parameters.h"
#include "xcollie/xcollie.h"
#include "xcollie/xcollie_define.h"

constexpr uint32_t HEX_CHARS_PER_BYTE = 2;

namespace {
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = { LOG_CORE, LOG_DOMAIN_DEMUXER, "MPEG4DemuxerPlugin" };
}

namespace OHOS {
namespace Media {
namespace Plugins {
namespace MPEG4 {
using namespace detail;

const uint32_t SETTIMER_TIMEOUT = 5;
constexpr uint32_t DEFAULT_CACHE_LIMIT = 50 * 1024 * 1024;
constexpr int32_t DEF_PROBE_SCORE_LIMIT = 50;
constexpr uint32_t PROBE_SIZE = 5000000;
constexpr int32_t FIRST_LEVEL_RANK = 100;
constexpr int32_t SECOND_LEVEL_RANK = 95;
constexpr int32_t THIRD_LEVEL_RANK = 50;
constexpr int32_t RANK_MIN = 5;
constexpr int32_t RANK_MAX = 100 + 1; // 适配自研优先
constexpr int32_t READ_LEN = 8;
constexpr int32_t SNIFF_BRAND_SIZE = 4;
constexpr int32_t MIN_ATOM_SIZE = 16;
constexpr int64_t SNIFF_DATA_SIZE = 2048;
constexpr uint32_t H264_MACROBLOCK_ALIGN_SIZE = 16;
static_assert(MS_TO_NS > 0, "MS_TO_NS must be positive");
static_assert(SNIFF_BRAND_SIZE > 0, "SNIFF_BRAND_SIZE must be positive");

uint32_t AlignToH264MacroBlock(uint32_t value)
{
    return (value + H264_MACROBLOCK_ALIGN_SIZE - 1) / H264_MACROBLOCK_ALIGN_SIZE *
        H264_MACROBLOCK_ALIGN_SIZE;
}

static const std::set<SeekMode>  g_seekMode = {
    SeekMode::SEEK_PREVIOUS_SYNC,
    SeekMode::SEEK_NEXT_SYNC,
    SeekMode::SEEK_CLOSEST_SYNC,
};

static const std::map<std::string, VideoStreamType> g_streamParserMap = {
    { "video/avc",  VideoStreamType::AVC },
    { "video/hevc", VideoStreamType::HEVC },
    { "video/vvc",  VideoStreamType::VVC },
};

const char* GetOpenFailureReason(Status ret)
{
    switch (ret) {
        case Status::ERROR_NO_MEMORY:
            return "NO_MEMORY";
        case Status::ERROR_MPEG4_DEMUXER_UNSUPPORTED_FORMAT:
        case Status::ERROR_UNSUPPORTED_FORMAT:
            return "UNSUPPORTED_TYPE";
        case Status::ERROR_NOT_ENOUGH_DATA:
        case Status::ERROR_AGAIN:
            return "TRUNCATED_DATA";
        default:
            return "INVALID_DATA";
    }
}

void LogOpenFailed(const char* stage, Status internalRet, Status publicRet)
{
    MEDIA_LOG_E("Open failed: stage=" PUBLIC_LOG_S ", ret=" PUBLIC_LOG_D32 ", reason=" PUBLIC_LOG_S,
        stage, static_cast<int32_t>(publicRet), GetOpenFailureReason(internalRet));
}

bool HaveValidParser(const std::string mime)
{
    return g_streamParserMap.count(mime) != 0;
}

bool NeedReadPostProcessing(const std::string& mime)
{
    return mime == MimeType::VIDEO_AVC || mime == MimeType::VIDEO_HEVC || mime == MimeType::VIDEO_VVC ||
        mime == MimeType::TEXT_WEBVTT;
}

constexpr size_t MPEG_AUDIO_HEADER_SIZE = 4;
// MPEG audio frame constants (ISO/IEC 11172-3): frameSize = coefficient * bitrate / sampleRate + padding,
// with 384/1152/576 samples per frame for Layer I/II/III (MPEG2/2.5 Layer III halves the Layer II value).
constexpr uint32_t MPEG_AUDIO_COEFF_LAYER1 = 12;
constexpr uint32_t MPEG_AUDIO_COEFF_LAYER2 = 144;
constexpr uint32_t MPEG_AUDIO_COEFF_MPEG2_LAYER3 = 72;
constexpr uint32_t MPEG_AUDIO_SAMPLES_LAYER1 = 384;
constexpr uint32_t MPEG_AUDIO_SAMPLES_LAYER2 = 1152;
constexpr uint32_t MPEG_AUDIO_SAMPLES_MPEG2_LAYER3 = 576;
// FFmpeg treats an MP3 stts table as non-uniform when it contains many short runs: the entry count
// must exceed MIN_NON_UNIFORM_STTS_ENTRIES and outnumber 1/NON_UNIFORM_STTS_SAMPLE_RATIO of the samples.
constexpr uint32_t MIN_NON_UNIFORM_STTS_ENTRIES = 3;
constexpr uint32_t NON_UNIFORM_STTS_SAMPLE_RATIO = 10;
// FFmpeg compute_frame_duration derives video packet durations from the SPS codec framerate only when
// frameRateDen * CODEC_FRAME_RATE_PLAUSIBILITY_FACTOR > frameRateNum (a plausible rate below 1000 fps);
// bogus rates such as 90000/1 leave the duration at 0.
constexpr uint64_t CODEC_FRAME_RATE_PLAUSIBILITY_FACTOR = 1000;
// FFmpeg ff_rfps_calculate estimates r_frame_rate from the first RFPS_ANALYZE_FRAME_LIMIT sample
// timestamps (mov_build_index feeds ff_rfps_add_frame for the first 100 samples only), matching the
// container-derived standard frame rate list built by get_std_framerate (demux.c). H.264/HEVC are
// always considered to have an unreliable time base (tb_unreliable), so only these branches apply.
constexpr uint32_t RFPS_ANALYZE_FRAME_LIMIT = 100;
constexpr uint32_t RFPS_STD_RATE_FIRST_SEGMENT = 30 * 12; // 360 rates: (i + 1) * 1001
constexpr uint32_t RFPS_STD_RATE_SECOND_SEGMENT = 30; // 30 rates: (i + 31) * 1001 * 12
constexpr uint32_t RFPS_STD_RATE_SECOND_SEGMENT_START = 31; // FFmpeg get_std_framerate offset
constexpr uint32_t RFPS_STD_RATE_THIRD_SEGMENT = 3; // 3 rates: {80, 120, 240} * 1001 * 12
constexpr uint32_t RFPS_STD_RATE_FOURTH_SEGMENT = 6; // 6 rates: {24, 30, 60, 12, 15, 48} * 1000 * 12
constexpr std::array<uint32_t, RFPS_STD_RATE_THIRD_SEGMENT> RFPS_STD_RATE_THIRD_SEGMENT_FACTORS = {
    80, 120, 240,
};
constexpr std::array<uint32_t, RFPS_STD_RATE_FOURTH_SEGMENT> RFPS_STD_RATE_FOURTH_SEGMENT_FACTORS = {
    24, 30, 60, 12, 15, 48,
};
constexpr uint32_t RFPS_STD_RATE_ENTRY_COUNT = RFPS_STD_RATE_FIRST_SEGMENT + RFPS_STD_RATE_SECOND_SEGMENT +
    RFPS_STD_RATE_THIRD_SEGMENT + RFPS_STD_RATE_FOURTH_SEGMENT;
constexpr uint32_t RFPS_PHASE_COUNT = 2; // FFmpeg tracks two 1/2-tick phases per standard rate
constexpr uint32_t RFPS_STD_RATE_FINAL_SEGMENT_SCALE = 1000;
constexpr int64_t RFPS_STD_TIMEBASE_NUM = 1001;
constexpr int64_t RFPS_STD_TIMEBASE_DEN = 12;
constexpr int64_t RFPS_STD_TIMEBASE = RFPS_STD_TIMEBASE_NUM * RFPS_STD_TIMEBASE_DEN;
constexpr double RFPS_HALF_TICK_DOUBLE = 0.5;
constexpr double RFPS_INVALID_ERROR = 1e10; // duration_error entries above this are rejected
constexpr double RFPS_ERROR_REJECT_THRESHOLD = 0.04;
constexpr double RFPS_INITIAL_BEST_ERROR = 0.01;
constexpr double RFPS_BEST_ERROR_FLOOR = 1e-9;
constexpr uint32_t RFPS_ERROR_REFRESH_INTERVAL = 10;
constexpr uint32_t RFPS_GCD_MIN_GAP_COUNT = 3; // ignore the first 4 duration values (duration_count > 3)
constexpr uint32_t RFPS_GCD_MIN_FRAME_COUNT = 15; // duration_count > 15 for the gcd branch
constexpr uint32_t RFPS_STD_MIN_GAP_COUNT = 1; // duration_count > 1 for the standard-rate branch
constexpr int64_t RFPS_TIME_BASE_GRANULARITY = 500;
constexpr double RFPS_AVG_DURATION_MIN_RATIO = 0.8; // skip rates slower than 80% of the average duration
constexpr double RFPS_RATE_ACCEPT_RATIO = 1.01; // accept at most 1% above the reference rate
constexpr double RFPS_INVALID_ERROR_MARK = RFPS_INVALID_ERROR * RFPS_PHASE_COUNT;
constexpr uint64_t REDUCE_MAX_RATIONAL = std::numeric_limits<int>::max();
constexpr uint64_t REDUCE_MEDIAN_TERM = 2; // continued-fraction median check, mirrors FFmpeg av_reduce
// FFmpeg compute_frame_duration uses 2 ticks per frame for field-capable codecs (AV_CODEC_PROP_FIELDS,
// H.264) when deriving the duration from the SPS codec framerate.
constexpr uint32_t VIDEO_TICKS_PER_FIELD_FRAME = 2;

struct MpegAudioFrameInfo {
    int32_t size = 0;
    int64_t durationUs = 0;
};

bool IsValidMpegAudioHeader(uint32_t header, uint32_t& version, uint32_t& layer,
    uint32_t& bitrateIndex, uint32_t& rateIndex)
{
    constexpr uint32_t syncWord = 0x7FF;
    constexpr uint32_t syncWordShift = 21;
    constexpr uint32_t versionShift = 19;
    constexpr uint32_t layerShift = 17;
    constexpr uint32_t bitrateShift = 12;
    constexpr uint32_t rateShift = 10;
    constexpr uint32_t invalidIndex = 3;
    constexpr uint32_t invalidBitrate = 15;
    version = (header >> versionShift) & 0x03;
    layer = (header >> layerShift) & 0x03;
    bitrateIndex = (header >> bitrateShift) & 0x0F;
    rateIndex = (header >> rateShift) & 0x03;
    return (header >> syncWordShift) == syncWord && version != 1 && layer != 0 &&
        bitrateIndex != 0 && bitrateIndex != invalidBitrate && rateIndex != invalidIndex;
}

uint32_t GetMpegAudioSampleRate(uint32_t version, uint32_t rateIndex)
{
    constexpr uint32_t sampleRates[] = {44100, 48000, 32000};
    constexpr uint32_t mpegVersion1 = 3;
    constexpr uint32_t mpegVersion2 = 2;
    constexpr uint32_t mpeg2SampleRateShift = 1;
    constexpr uint32_t mpeg25SampleRateShift = 2;
    if (rateIndex >= sizeof(sampleRates) / sizeof(sampleRates[0])) {
        return 0;
    }
    uint32_t sampleRate = sampleRates[rateIndex];
    if (version == mpegVersion1) {
        return sampleRate;
    }
    if (version == mpegVersion2) {
        return sampleRate >> mpeg2SampleRateShift;
    }
    return sampleRate >> mpeg25SampleRateShift;
}

uint32_t GetMpegAudioBitrate(uint32_t version, uint32_t layer, uint32_t bitrateIndex)
{
    constexpr uint32_t mpegVersion1 = 3;
    constexpr uint32_t layer1 = 3;
    constexpr uint32_t bitrateEntryCount = 15;
    constexpr uint32_t bitratePerKiloBit = 1000;
    constexpr uint32_t bitrates[2][3][15] = {
        {{0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
            {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
            {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320}},
        {{0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},
            {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},
            {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}},
    };
    if (layer == 0 || layer > layer1 || bitrateIndex == 0 || bitrateIndex >= bitrateEntryCount) {
        return 0;
    }
    return bitrates[version == mpegVersion1 ? 0 : 1][layer1 - layer][bitrateIndex] * bitratePerKiloBit;
}

uint32_t GetMpegAudioFrameCoefficient(uint32_t version, uint32_t layer)
{
    constexpr uint32_t layer1 = 3;
    constexpr uint32_t layer3 = 1;
    constexpr uint32_t mpegVersion1 = 3;
    if (layer == layer1) {
        return MPEG_AUDIO_COEFF_LAYER1;
    }
    if (layer == layer3 && version != mpegVersion1) {
        return MPEG_AUDIO_COEFF_MPEG2_LAYER3;
    }
    return MPEG_AUDIO_COEFF_LAYER2;
}

uint32_t GetMpegAudioSamplesPerFrame(uint32_t version, uint32_t layer)
{
    constexpr uint32_t layer1 = 3;
    constexpr uint32_t layer3 = 1;
    constexpr uint32_t mpegVersion1 = 3;
    if (layer == layer1) {
        return MPEG_AUDIO_SAMPLES_LAYER1;
    }
    if (layer == layer3 && version != mpegVersion1) {
        return MPEG_AUDIO_SAMPLES_MPEG2_LAYER3;
    }
    return MPEG_AUDIO_SAMPLES_LAYER2;
}

bool GetMpegAudioFrameInfo(const uint8_t* data, size_t size, MpegAudioFrameInfo& frameInfo)
{
    constexpr uint32_t layer1 = 3;
    constexpr uint32_t layer1FrameSizeMultiplier = 4;
    constexpr uint32_t paddingBitShift = 9;
    if (data == nullptr || size < MPEG_AUDIO_HEADER_SIZE) {
        return false;
    }
    uint32_t header = GetU32Value(data);
    uint32_t version = 0;
    uint32_t layer = 0;
    uint32_t bitrateIndex = 0;
    uint32_t rateIndex = 0;
    if (!IsValidMpegAudioHeader(header, version, layer, bitrateIndex, rateIndex)) {
        return false;
    }
    uint32_t sampleRate = GetMpegAudioSampleRate(version, rateIndex);
    uint32_t bitrate = GetMpegAudioBitrate(version, layer, bitrateIndex);
    if (sampleRate == 0) {
        return false;
    }
    uint32_t coefficient = GetMpegAudioFrameCoefficient(version, layer);
    uint64_t sizeValue = static_cast<uint64_t>(coefficient) * bitrate / sampleRate +
        ((header >> paddingBitShift) & 0x01);
    if (layer == layer1) {
        sizeValue *= layer1FrameSizeMultiplier;
    }
    if (sizeValue < MPEG_AUDIO_HEADER_SIZE || sizeValue > static_cast<uint64_t>(INT32_MAX)) {
        return false;
    }
    uint32_t samplesPerFrame = GetMpegAudioSamplesPerFrame(version, layer);
    if (ConvertTimeScale(static_cast<int64_t>(samplesPerFrame), static_cast<int64_t>(S_TO_US), sampleRate,
        &frameInfo.durationUs) != Status::OK || frameInfo.durationUs <= 0) {
        return false;
    }
    frameInfo.size = static_cast<int32_t>(sizeValue);
    return true;
}

bool IsLegacyHandbrakeEncoder(const std::string& encoder)
{
    if (encoder.find("HandBrake") == std::string::npos) {
        return false;
    }
    size_t digitPos = encoder.find_first_of("0123456789");
    if (digitPos == std::string::npos) {
        return true;
    }
    int major = 0;
    int minor = 0;
    int patch = 0;
    size_t offset = digitPos;
    auto parseNumber = [&encoder, &offset](int& value) {
        constexpr int decimalRadix = 10;
        value = 0;
        bool found = false;
        while (offset < encoder.size() && encoder[offset] >= '0' && encoder[offset] <= '9') {
            int digit = encoder[offset] - '0';
            if (value > (std::numeric_limits<int>::max() - digit) / decimalRadix) {
                value = std::numeric_limits<int>::max();
            } else {
                value = value * decimalRadix + digit;
            }
            found = true;
            ++offset;
        }
        return found;
    };
    if (!parseNumber(major) || offset >= encoder.size() || encoder[offset] != '.') {
        return true;
    }
    ++offset;
    if (!parseNumber(minor) || offset >= encoder.size() || encoder[offset] != '.') {
        return true;
    }
    ++offset;
    (void)parseNumber(patch);
    // HandBrake <= 0.10.2 writes unreliable MP3 sample timing (FFmpeg mov.c).
    return major == 0 && (minor < 10 || (minor == 10 && patch <= 2));
}

struct MpegAudioParserSegment {
    std::shared_ptr<OHOS::Media::Plugins::MPEG4::Sample> sample = nullptr;
    size_t offset = 0;
};

struct MpegAudioParserState {
    std::deque<MpegAudioParserSegment> pendingSegments;
    size_t pendingSize = 0;
    size_t scanOffset = 0;
    size_t scanSegmentIndex = 0;
    size_t scanSegmentOffset = 0;
    bool needsParsing = false;
};

constexpr size_t MAX_MPEG_AUDIO_PENDING_SIZE = 64 * 1024;
constexpr size_t MAX_MPEG_AUDIO_PENDING_SEGMENTS = 128;

struct MpegAudioParserStates {
    std::unordered_map<uint32_t, MpegAudioParserState> tracks;
};

void ResetMpegAudioParserStates(MPEG4DemuxerPlugin& plugin);
void ResetMpegAudioParserTrack(MPEG4DemuxerPlugin& plugin, uint32_t trackId);
Status ProcessMpegAudioSampleToCache(MPEG4DemuxerPlugin& plugin, const std::shared_ptr<MPEG4Sample>& sample);
Status FlushMpegAudioSampleToCache(MPEG4DemuxerPlugin& plugin, uint32_t trackId);

constexpr int32_t PSSH_UUID_SIZE = 16;
constexpr int64_t US_TO_NS = 1000;
constexpr int64_t NS_TIME_BASE = 1000000000LL;
constexpr int64_t MS_TIME_SCALE = 1000LL;
constexpr uint32_t AAC_SAMPLES_PER_FRAME = 1024;
constexpr uint32_t SINGLE_SAMPLE_RUN_COUNT = 1;
constexpr uint32_t EDIT_LIST_ROUNDING_TOLERANCE_TICKS = 2;
constexpr uint32_t SHORT_TAIL_STTS_ENTRY_COUNT = 2;
constexpr uint32_t EDIT_START_DISCARD_STTS_ENTRY_COUNT = 3;
constexpr uint32_t MIN_TAIL_PACKET_COUNT = 2;
constexpr int64_t ROUND_HALF_DIVISOR = 2;
constexpr int32_t BOX_HEADER_SIZE = 8;
constexpr int32_t BOX_TYPE_OFFSET = 4;
constexpr uint8_t AVC_NAL_LENGTH_SIZE_OFFSET = 4;
constexpr uint8_t AVC_NAL_LENGTH_SIZE_MASK = 0x03;
constexpr uint8_t AVC_NAL_TYPE_MASK = 0x1F;
constexpr uint8_t AVC_IDR_NAL_TYPE = 5;
constexpr uint8_t AVC_SLICE_NAL_TYPE = 1;
constexpr uint8_t AVC_SEI_NAL_TYPE = 6;
// FFmpeg h264_sei.c: SEI payload type 6 signals an open-GOP recovery point.
constexpr uint8_t AVC_SEI_RECOVERY_POINT_TYPE = 6;
// FFmpeg h264_sei.c bounds recovery_frame_cnt below (1 << MAX_LOG2_MAX_FRAME_NUM), 1<<16 for H.264.
constexpr uint32_t AVC_MAX_RECOVERY_FRAME_CNT = 1 << 16;
constexpr uint8_t AVC_SEI_CONTINUATION_BYTE = 0xFF;
// SEI type/size fields use 0xFF continuation; cap the parse loop to avoid unbounded accumulation.
constexpr uint8_t AVC_SEI_TYPE_MAX_BYTES = 4;
// A SEI message needs at least a type byte and a size byte before its payload; FFmpeg
// ff_h264_sei_decode stops when fewer than two bytes remain (rbsp trailing bits).
constexpr size_t AVC_SEI_MIN_MESSAGE_BYTES = 2;
// AVC Prefix NALs can carry Annex-B units in malformed NALFF samples.
constexpr uint8_t AVC_PREFIX_NAL_TYPE = 14;
constexpr uint8_t AVC_MIN_NAL_LENGTH_SIZE = 1;
constexpr uint8_t AVC_MAX_NAL_LENGTH_SIZE = 4;
// HEVC hvcC stores lengthSizeMinusOne in the low 2 bits of byte 21 (numOfArrays at byte 22),
// the same bit layout FFmpeg reads in hevc_mp4toannexb.c: length_size = (byte & 3) + 1.
constexpr uint8_t HEVC_NAL_LENGTH_SIZE_OFFSET = 21;
constexpr uint8_t HEVC_NAL_LENGTH_SIZE_MASK = 0x03;
constexpr uint8_t HEVC_MIN_NAL_LENGTH_SIZE = 1;
constexpr uint8_t HEVC_MAX_NAL_LENGTH_SIZE = 4;
constexpr uint8_t ANNEXB_START_CODE_SIZE = 4;
constexpr size_t AVC_ANNEXB_SCAN_BUFFER_SIZE = 4 * 1024;
constexpr uint8_t AVC_ANNEXB_START_CODE_ZERO_COUNT = 2;
constexpr uint8_t BITS_PER_BYTE = 8;
constexpr uint32_t AVC_SLICE_TYPE_MODULUS = 5; // H.264 slice_type 0~9 mapped by %5: 0/5=P, 1/6=B, 2/7=I, 3/8=SP, 4/9=SI
constexpr uint32_t AVC_SLICE_TYPE_I = 2; // slice_type %% AVC_SLICE_TYPE_MODULUS == 2 maps to an I slice
constexpr uint32_t AVC_SLICE_HEADER_SCAN_SIZE = 64;
constexpr int64_t MAX_AVC_IDR_SCAN_SIZE = 64 * 1024 * 1024;

struct AvcSliceHeaderInfo {
    uint32_t ppsId = 0;
    uint32_t pictType = 0;
};

struct ReadSamplePacketAttr {
    int64_t ptsUs = 0;
    int64_t dtsUs = 0;
    int64_t durationUs = 0;
    uint32_t flag = 0;
    std::vector<uint8_t> skipSamplesInfo;
};

struct ReadSamplePacketContext {
    const MediaInfo& mediaInfo;
    const std::shared_ptr<MPEG4AtomParser::Track>& track;
    const MPEG4SampleHelper::SampleIndexView& currentSample;
    std::unordered_map<uint32_t, std::vector<int64_t>>& rawDtsPrefix;
    uint32_t sampleIndex = 0;
    int32_t trackTimeScale = 0;
    int32_t movieTimeScale = 1;
    bool hasPlayableVideoTrack = false;
};

struct ReadSampleEntryContext {
    const ReadSamplePacketContext& packet;
    const MPEG4SampleHelper::SampleIndexView& currentSample;
};

struct WebVttTailDurationContext {
    const MediaInfo& mediaInfo;
    const std::shared_ptr<MPEG4AtomParser::Track>& track;
    uint32_t trackId = 0;
    uint32_t nextSampleIndex = 0;
    int32_t movieTimeScale = 1;
};

bool SafeAddInt64(int64_t left, int64_t right, int64_t& result)
{
    return !__builtin_add_overflow(left, right, &result);
}

bool SafeSubInt64(int64_t left, int64_t right, int64_t& result)
{
    return !__builtin_sub_overflow(left, right, &result);
}

bool IsValidTrack(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    return track != nullptr && track->sampleHelper != nullptr;
}

bool IsValidMpeg4Sample(const std::shared_ptr<MPEG4Sample>& mpeg4Sample)
{
    return mpeg4Sample != nullptr && mpeg4Sample->sample != nullptr;
}

bool GetSampleView(const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t sampleIndex,
    MPEG4SampleHelper::SampleIndexView& view)
{
    return IsValidTrack(track) &&
        track->sampleHelper->GetSampleIndexView(sampleIndex, view) == Status::OK;
}

Status RescaleRoundNearest(int64_t value, int64_t multiplier, int64_t divisor, int64_t& result)
{
    if (divisor <= 0 || multiplier <= 0) {
        return Status::ERROR_INVALID_DATA;
    }
    bool negative = value < 0;
    uint64_t absValue = negative ? static_cast<uint64_t>(-(value + 1)) + 1 : static_cast<uint64_t>(value);
    uint64_t divisorAbs = static_cast<uint64_t>(divisor);
    uint64_t multiplierAbs = static_cast<uint64_t>(multiplier);
    uint64_t quotient = absValue / divisorAbs;
    uint64_t remainder = absValue % divisorAbs;
    FALSE_RETURN_V_NOLOG(quotient <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) / multiplierAbs,
        Status::ERROR_INVALID_DATA);
    // Scale quotient and remainder separately to avoid overflowing value * multiplier.
    uint64_t quotientScaled = quotient * multiplierAbs;
    uint64_t remainderScaled = remainder * multiplierAbs;
    uint64_t roundedRemainder = (remainderScaled + divisorAbs / static_cast<uint64_t>(ROUND_HALF_DIVISOR)) /
        divisorAbs;
    uint64_t total = quotientScaled + roundedRemainder;
    if (total < quotientScaled) {
        return Status::ERROR_INVALID_DATA;
    }
    constexpr uint64_t int64MinAbs = static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1;
    if ((!negative && total > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) ||
        (negative && total > int64MinAbs)) {
        return Status::ERROR_INVALID_DATA;
    }
    if (negative && total == int64MinAbs) {
        result = std::numeric_limits<int64_t>::min();
    } else {
        result = negative ? -static_cast<int64_t>(total) : static_cast<int64_t>(total);
    }
    return Status::OK;
}

Status RescaleTrackTimeToNsRoundNearest(int64_t value, int64_t timeScale, int64_t& result)
{
    FALSE_RETURN_V_NOLOG(timeScale > 0 && timeScale <= std::numeric_limits<int32_t>::max(),
        Status::ERROR_INVALID_DATA);
    return RescaleRoundNearest(value, NS_TIME_BASE, timeScale, result);
}

Status RescaleTrackTimeToUsRoundNearest(int64_t value, int64_t timeScale, int64_t& result)
{
    int64_t ns = 0;
    FALSE_RETURN_V_MSG_D(RescaleTrackTimeToNsRoundNearest(value, timeScale, ns) == Status::OK,
        Status::ERROR_INVALID_DATA, "Rescale to round-nearest ns failed");
    result = ns / US_TO_NS;
    return Status::OK;
}

bool IsVideoLikeTrackForDuration(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    FALSE_RETURN_V_NOLOG(IsValidTrack(track), false);
    return track->codecParms.trackType == VIDEO_TYPE ||
        (track->codecParms.trackType == AUXILIARY_TYPE && IsVideoMimeType(track->sampleHelper->mimeType_));
}

bool NeedsCttsFrameRateDuration(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    return IsVideoLikeTrackForDuration(track) && !track->sampleHelper->cttsEntry_.empty();
}

uint32_t GetStdFramerate(int32_t index)
{
    if (index < static_cast<int32_t>(RFPS_STD_RATE_FIRST_SEGMENT)) {
        return static_cast<uint32_t>(index + 1) * RFPS_STD_TIMEBASE_NUM;
    }
    index -= static_cast<int32_t>(RFPS_STD_RATE_FIRST_SEGMENT);
    if (index < static_cast<int32_t>(RFPS_STD_RATE_SECOND_SEGMENT)) {
        return static_cast<uint32_t>(index + RFPS_STD_RATE_SECOND_SEGMENT_START) * RFPS_STD_TIMEBASE;
    }
    index -= static_cast<int32_t>(RFPS_STD_RATE_SECOND_SEGMENT);
    if (index < static_cast<int32_t>(RFPS_STD_RATE_THIRD_SEGMENT)) {
        return RFPS_STD_RATE_THIRD_SEGMENT_FACTORS[index] * RFPS_STD_TIMEBASE;
    }
    index -= static_cast<int32_t>(RFPS_STD_RATE_THIRD_SEGMENT);
    return RFPS_STD_RATE_FOURTH_SEGMENT_FACTORS[index] * RFPS_STD_RATE_FINAL_SEGMENT_SCALE *
        RFPS_STD_TIMEBASE_DEN;
}

double DivideByTimeScale(int64_t value, int32_t timeScale)
{
    return timeScale > 0 ? static_cast<double>(value) / timeScale : 0.0;
}

bool ReduceRational(uint64_t num, uint64_t den, uint64_t max, uint32_t& outNum, uint32_t& outDen)
{
    FALSE_RETURN_V_NOLOG(num > 0 && den > 0 && max > 0, false);
    uint64_t gcd = std::gcd(num, den);
    FALSE_RETURN_V_NOLOG(gcd > 0, false);
    num /= gcd;
    den /= gcd;
    uint64_t a0Num = 0;
    uint64_t a0Den = 1;
    uint64_t a1Num = 1;
    uint64_t a1Den = 0;
    if (num <= max && den <= max) {
        a1Num = num;
        a1Den = den;
        den = 0;
    }
    while (den != 0) {
        uint64_t x = num / den;
        uint64_t nextDen = num - den * x;
        uint64_t a2Num = x * a1Num + a0Num;
        uint64_t a2Den = x * a1Den + a0Den;
        if (a2Num > max || a2Den > max) {
            if (a1Num != 0) {
                x = (max - a0Num) / a1Num;
            }
            if (a1Den != 0) {
                x = std::min(x, (max - a0Den) / a1Den);
            }
            if (den * (REDUCE_MEDIAN_TERM * x * a1Den + a0Den) > num * a1Den) {
                a1Num = x * a1Num + a0Num;
                a1Den = x * a1Den + a0Den;
            }
            break;
        }
        a0Num = a1Num;
        a0Den = a1Den;
        a1Num = a2Num;
        a1Den = a2Den;
        num = den;
        den = nextDen;
    }
    FALSE_RETURN_V_NOLOG(a1Num <= max && a1Den <= max, false);
    outNum = static_cast<uint32_t>(a1Num);
    outDen = static_cast<uint32_t>(a1Den);
    return true;
}

struct RfpsAnalyzer {
    std::array<std::array<double, RFPS_STD_RATE_ENTRY_COUNT>, RFPS_PHASE_COUNT> errorSum{};
    std::array<std::array<double, RFPS_STD_RATE_ENTRY_COUNT>, RFPS_PHASE_COUNT> errorSq{};
    int64_t durationSum = 0;
    uint32_t durationCount = 0;
    uint64_t durationGcd = 0;
};

void RfpsAddFrame(RfpsAnalyzer& analyzer, int64_t dts, int64_t lastDts, int32_t timeScale)
{
    if (timeScale <= 0) {
        return;
    }
    double dtsSeconds = DivideByTimeScale(dts, timeScale);
    uint64_t duration = static_cast<uint64_t>(dts - lastDts);
    for (uint32_t i = 0; i < RFPS_STD_RATE_ENTRY_COUNT; ++i) {
        if (analyzer.errorSq[0][i] >= RFPS_INVALID_ERROR) {
            continue;
        }
        double frameRate = static_cast<double>(GetStdFramerate(i));
        double sdts = dtsSeconds * frameRate / RFPS_STD_TIMEBASE;
        for (uint32_t j = 0; j < RFPS_PHASE_COUNT; ++j) {
            double halfTick = static_cast<double>(j) * RFPS_HALF_TICK_DOUBLE;
            int64_t ticks = static_cast<int64_t>(std::llrint(sdts + halfTick));
            double error = sdts - static_cast<double>(ticks) + halfTick;
            analyzer.errorSum[j][i] += error;
            analyzer.errorSq[j][i] += error * error;
        }
    }
    if (analyzer.durationSum <= std::numeric_limits<int64_t>::max() - static_cast<int64_t>(duration)) {
        ++analyzer.durationCount;
        analyzer.durationSum += static_cast<int64_t>(duration);
    }
    if (analyzer.durationCount % RFPS_ERROR_REFRESH_INTERVAL == 0) {
        double count = static_cast<double>(analyzer.durationCount);
        for (uint32_t i = 0; i < RFPS_STD_RATE_ENTRY_COUNT; ++i) {
            if (analyzer.errorSq[0][i] >= RFPS_INVALID_ERROR) {
                continue;
            }
            double mean0 = analyzer.errorSum[0][i] / count;
            double error0 = analyzer.errorSq[0][i] / count - mean0 * mean0;
            double mean1 = analyzer.errorSum[1][i] / count;
            double error1 = analyzer.errorSq[1][i] / count - mean1 * mean1;
            if (error0 > RFPS_ERROR_REJECT_THRESHOLD && error1 > RFPS_ERROR_REJECT_THRESHOLD) {
                analyzer.errorSq[0][i] = RFPS_INVALID_ERROR_MARK;
                analyzer.errorSq[1][i] = RFPS_INVALID_ERROR_MARK;
            }
        }
    }
    if (analyzer.durationCount > RFPS_GCD_MIN_GAP_COUNT) {
        analyzer.durationGcd = std::gcd(analyzer.durationGcd, duration);
    }
}

void RfpsEstimateFrameRate(const RfpsAnalyzer& analyzer, int32_t timeScale, uint32_t& rateNum,
    uint32_t& rateDen)
{
    rateNum = 0;
    rateDen = 0;
    if (timeScale <= 0) {
        return;
    }
    uint64_t timeScaleU = static_cast<uint64_t>(timeScale);
    if (analyzer.durationCount > RFPS_GCD_MIN_FRAME_COUNT &&
        analyzer.durationGcd > std::max<uint64_t>(1, timeScaleU / RFPS_TIME_BASE_GRANULARITY) &&
        analyzer.durationGcd < static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
        if (ReduceRational(timeScaleU, analyzer.durationGcd, REDUCE_MAX_RATIONAL, rateNum, rateDen) &&
            rateNum != 0) {
            return;
        }
    }
    if (analyzer.durationCount <= RFPS_STD_MIN_GAP_COUNT || rateNum != 0) {
        return;
    }
    double bestError = RFPS_INITIAL_BEST_ERROR;
    uint32_t bestRate = 0;
    double refRate = static_cast<double>(timeScale);
    double avgDuration = DivideByTimeScale(analyzer.durationSum, timeScale) /
        static_cast<double>(analyzer.durationCount);
    for (uint32_t i = 0; i < RFPS_STD_RATE_ENTRY_COUNT; ++i) {
        uint32_t rate = GetStdFramerate(i);
        if (rate == 0) {
            continue;
        }
        // FFmpeg runs the estimate at header time with codec_info_duration == 0, which skips
        // standard rates below 1001 * 12 (demux.c: "if (!codec_info_duration && framerate < 1001*12)").
        if (rate < RFPS_STD_TIMEBASE) {
            continue;
        }
        double minDuration = RFPS_STD_TIMEBASE * RFPS_AVG_DURATION_MIN_RATIO / rate;
        if (avgDuration < minDuration) {
            continue;
        }
        for (uint32_t j = 0; j < RFPS_PHASE_COUNT; ++j) {
            double count = static_cast<double>(analyzer.durationCount);
            double mean = analyzer.errorSum[j][i] / count;
            double error = analyzer.errorSq[j][i] / count - mean * mean;
            if (error < bestError && bestError > RFPS_BEST_ERROR_FLOOR) {
                bestError = error;
                bestRate = rate;
            }
        }
    }
    if (bestRate != 0 &&
        static_cast<double>(bestRate) / RFPS_STD_TIMEBASE < RFPS_RATE_ACCEPT_RATIO * refRate) {
        (void)ReduceRational(bestRate, RFPS_STD_TIMEBASE, REDUCE_MAX_RATIONAL, rateNum, rateDen);
    }
}

void CalculateTrackRFrameRate(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    if (track == nullptr || track->sampleHelper == nullptr || track->timeScale <= 0 ||
        track->codecParms.trackType != VIDEO_TYPE) {
        return;
    }
    const std::string& mime = track->sampleHelper->mimeType_;
    if (mime != MimeType::VIDEO_AVC && mime != MimeType::VIDEO_HEVC) {
        return;
    }
    uint32_t entryCount = track->sampleHelper->GetSttsEntryCount();
    if (entryCount == 0) {
        return;
    }
    // FFmpeg mov_build_index feeds ff_rfps_add_frame the first 100 sample timestamps (raw stts
    // accumulation with advanced_editlist keeping current_dts starting at 0).
    RfpsAnalyzer analyzer;
    int64_t dts = 0;
    int64_t lastDts = 0;
    bool hasLastDts = false;
    uint32_t frames = 0;
    bool limitReached = false;
    for (uint32_t i = 0; i < entryCount && !limitReached; ++i) {
        uint32_t count = track->sampleHelper->GetSampleCountOfSttsEntry(i);
        int64_t delta = static_cast<int64_t>(track->sampleHelper->GetSampleDeltaOfSttsEntry(i));
        for (uint32_t k = 0; k < count; ++k) {
            if (frames >= RFPS_ANALYZE_FRAME_LIMIT) {
                limitReached = true;
                break;
            }
            ++frames;
            int64_t sampleDts = dts;
            dts += delta;
            if (hasLastDts && sampleDts > lastDts &&
                sampleDts - lastDts < std::numeric_limits<int64_t>::max()) {
                RfpsAddFrame(analyzer, sampleDts, lastDts, track->timeScale);
            }
            lastDts = sampleDts;
            hasLastDts = true;
        }
    }
    uint32_t rateNum = 0;
    uint32_t rateDen = 0;
    RfpsEstimateFrameRate(analyzer, track->timeScale, rateNum, rateDen);
    track->rFrameRateNum = rateNum;
    track->rFrameRateDen = rateDen;
    track->rFrameRateParsed = rateNum != 0 && rateDen != 0;
}

bool GetVideoFrameDurationFraction(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    uint64_t& num, uint64_t& den)
{
    FALSE_RETURN_V_NOLOG(IsValidTrack(track), false);
    const std::string& mime = track->sampleHelper->mimeType_;
    if (mime == MimeType::VIDEO_HEVC) {
        // FFmpeg has no HEVC parser (pc == NULL), so compute_frame_duration branch 1
        // (r_frame_rate) applies whenever a rate was estimated.
        if (track->rFrameRateParsed) {
            num = track->rFrameRateDen;
            den = track->rFrameRateNum;
            return num > 0 && den > 0;
        }
        return false;
    }
    if (mime == MimeType::VIDEO_AVC) {
        // H.264 always has the h264 parser (pc != NULL): compute_frame_duration branch 1
        // (r_frame_rate) only applies when no SPS codec framerate exists; otherwise branch 4
        // derives the duration from the codec framerate with 2 ticks per frame
        // (AV_CODEC_PROP_FIELDS), and a bogus rate (frameRateDen * 1000 <= frameRateNum) leaves
        // the duration undefined instead of falling back to r_frame_rate.
        if (track->codecFrameRateParsed) {
            if (track->codecFrameRateNum > 0 && track->codecFrameRateDen > 0 &&
                track->codecFrameRateDen * CODEC_FRAME_RATE_PLAUSIBILITY_FACTOR > track->codecFrameRateNum) {
                num = track->codecFrameRateDen;
                den = static_cast<uint64_t>(track->codecFrameRateNum) * VIDEO_TICKS_PER_FIELD_FRAME;
                return true;
            }
            return false;
        }
        if (track->rFrameRateParsed) {
            num = track->rFrameRateDen;
            den = track->rFrameRateNum;
            return num > 0 && den > 0;
        }
    }
    return false;
}

bool GetVideoFrameRateDurationUs(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    int32_t trackTimeScale, int64_t& durationUs)
{
    FALSE_RETURN_V_NOLOG(trackTimeScale > 0, false);
    uint64_t num = 0;
    uint64_t den = 0;
    FALSE_RETURN_V_NOLOG(GetVideoFrameDurationFraction(track, num, den), false);
    // FFmpeg compute_pkt_fields: pkt->duration = av_rescale_rnd(1, num * tb_den, den * tb_num,
    // AV_ROUND_DOWN), i.e. the stream ticks rounded down, then the ffmpeg plugin converts the
    // ticks to us with round-nearest ns (AvTime2Us(ConvertTimeFromFFmpeg)).
    uint64_t durationTicks = static_cast<uint64_t>(trackTimeScale) * num / den;
    FALSE_RETURN_V_NOLOG(durationTicks > 0 &&
        durationTicks <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max()), false);
    return RescaleTrackTimeToUsRoundNearest(static_cast<int64_t>(durationTicks), trackTimeScale,
        durationUs) == Status::OK;
}

bool GetNominalSttsDuration(const std::shared_ptr<MPEG4AtomParser::Track>& track, int64_t& duration)
{
    FALSE_RETURN_V_NOLOG(IsValidTrack(track) && track->sampleHelper != nullptr, false);
    uint32_t entryCount = track->sampleHelper->GetSttsEntryCount();
    if (track->nominalSttsDurationParsed && track->nominalSttsEntryCount == entryCount) {
        duration = track->nominalSttsDuration;
        return duration > 0;
    }
    uint32_t bestCount = 0;
    duration = 0;
    for (uint32_t i = 0; i < entryCount; ++i) {
        uint32_t count = track->sampleHelper->GetSampleCountOfSttsEntry(i);
        uint32_t delta = track->sampleHelper->GetSampleDeltaOfSttsEntry(i);
        if (delta > 0 && count >= bestCount) {
            bestCount = count;
            duration = delta;
        }
    }
    track->nominalSttsDuration = static_cast<uint32_t>(duration);
    track->nominalSttsEntryCount = entryCount;
    track->nominalSttsDurationParsed = true;
    return duration > 0;
}

bool HasUntimedTrailingZeroAacSample(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    if (!IsValidTrack(track) || track->codecParms.trackType != AUDIO_TYPE ||
        track->sampleHelper->mimeType_ != MimeType::AUDIO_AAC ||
        track->sampleHelper->GetSampleCount() <= static_cast<size_t>(track->sampleHelper->GetRawSampleCount())) {
        return false;
    }
    MPEG4SampleHelper::SampleIndexView trailingSample;
    return GetSampleView(track, static_cast<uint32_t>(track->sampleHelper->GetSampleCount() - 1), trailingSample) &&
        trailingSample.size == 0 && trailingSample.duration == 0;
}

bool GetCttsFrameRateDurationUs(
    const MediaInfo& mediaInfo, uint32_t trackId, int32_t trackTimeScale, int64_t& durationUs)
{
    double frameRate = 0.0;
    FALSE_RETURN_V_NOLOG(mediaInfo.tracks[trackId].Get<Tag::VIDEO_FRAME_RATE>(frameRate) &&
        std::isfinite(frameRate) && frameRate > 0 && trackTimeScale > 0, false);

    // CTTS packet durations can be unavailable after sample table processing. Derive duration from r_frame_rate
    // and round down in stream time_base to keep ReadSample packet attributes stable.
    double durationTicks = static_cast<double>(trackTimeScale) / frameRate;
    FALSE_RETURN_V_NOLOG(std::isfinite(durationTicks) && durationTicks > 0 &&
        durationTicks <= static_cast<double>(std::numeric_limits<int64_t>::max()), false);
    int64_t fallbackDurationTicks = static_cast<int64_t>(durationTicks);
    FALSE_RETURN_V_NOLOG(fallbackDurationTicks > 0, false);
    return RescaleTrackTimeToUsRoundNearest(fallbackDurationTicks, trackTimeScale, durationUs) == Status::OK;
}

bool GetCttsPacketDurationUs(const MediaInfo& mediaInfo, const std::shared_ptr<MPEG4AtomParser::Track>& track,
    int32_t trackTimeScale, int64_t& durationUs)
{
    if (track->codecFrameRateParsed) {
        // FFmpeg compute_frame_duration derives the packet duration from the SPS codec framerate
        // (time_scale / (2 * num_units_in_tick)) when it is a plausible video frame rate
        // (frameRateDen * 1000 > frameRateNum); otherwise the duration stays 0, matching
        // HandBrake files whose SPS timing claims a bogus rate like 90000/1. FFmpeg emits these
        // packets with duration 0 as well, so consumers must rely on PTS deltas rather than the
        // per-packet duration for such streams.
        uint64_t frameRateNum = track->codecFrameRateNum;
        uint64_t frameRateDen = track->codecFrameRateDen;
        if (frameRateNum > 0 && frameRateDen > 0 &&
            frameRateDen * CODEC_FRAME_RATE_PLAUSIBILITY_FACTOR > frameRateNum) {
            uint64_t durationTicks = static_cast<uint64_t>(trackTimeScale) * frameRateDen / frameRateNum;
            if (durationTicks <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
                return RescaleTrackTimeToUsRoundNearest(static_cast<int64_t>(durationTicks),
                    trackTimeScale, durationUs) == Status::OK;
            }
        }
        durationUs = 0;
        return true;
    }
    // FFmpeg mov_finalize_packet leaves the packet duration 0 for ctts samples, so
    // compute_frame_duration derives it from the estimated r_frame_rate (branch 1) for H.264/HEVC
    // instead of the nominal stts delta.
    if (GetVideoFrameRateDurationUs(track, trackTimeScale, durationUs)) {
        return true;
    }
    int64_t nominalDuration = 0;
    if (GetNominalSttsDuration(track, nominalDuration)) {
        return RescaleTrackTimeToUsRoundNearest(nominalDuration, trackTimeScale, durationUs) == Status::OK;
    }
    return GetCttsFrameRateDurationUs(mediaInfo, track->trackIndex, trackTimeScale, durationUs);
}

int64_t GetEffectiveStreamDurationTicks(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, int32_t trackTimeScale, int32_t movieTimeScale)
{
    bool isVideoLikeTrack = IsVideoLikeTrackForDuration(track);
    bool hasInitialEmptyEdit = isVideoLikeTrack && !track->editListEntries.empty() &&
        track->editListEntries.front().mediaTime == -1;
    int64_t streamDuration = 0;
    if (track->duration > 0) {
        streamDuration = track->duration;
    }
    if (!HasUntimedTrailingZeroAacSample(track)) {
        int64_t sampleDuration = hasInitialEmptyEdit && track->sampleHelper->GetRawTotalDuration() > 0 ?
            track->sampleHelper->GetRawTotalDuration() : track->sampleHelper->totalDuration_;
        if (sampleDuration > 0) {
            streamDuration = streamDuration > 0 ? std::min(streamDuration, sampleDuration) : sampleDuration;
        }
        int64_t rawSampleDuration = track->sampleHelper->GetRawTotalDuration();
        if (rawSampleDuration > 0) {
            streamDuration = streamDuration > 0 ? std::min(streamDuration, rawSampleDuration) : rawSampleDuration;
        }
    }
    // Initial empty edit shifts the visible video range; remove it from packet tail duration.
    if (streamDuration > 0 && isVideoLikeTrack && !hasInitialEmptyEdit && track->elstInitEmptyEdit > 0) {
        int64_t emptyEditDuration = 0;
        // LCOV_EXCL_START
        if (!track->editListEntries.empty() && track->editListEntries.front().mediaTime == -1 &&
            movieTimeScale > 0) {
            (void)ConvertTimeScale(track->editListEntries.front().duration, trackTimeScale, movieTimeScale,
                &emptyEditDuration);
        }
        if (emptyEditDuration <= 0) {
            (void)ConvertTimeScale(track->elstInitEmptyEdit, trackTimeScale, MS_TIME_SCALE, &emptyEditDuration);
        }
        if (emptyEditDuration > 0 && streamDuration > emptyEditDuration) {
            streamDuration -= emptyEditDuration;
        }
        // LCOV_EXCL_STOP
    }
    return streamDuration;
}

bool GetPacketDurationUs(const ReadSamplePacketContext& context, int64_t& durationUs)
{
    const auto& track = context.track;
    uint32_t sampleIndex = context.sampleIndex;
    int32_t trackTimeScale = context.trackTimeScale;
    FALSE_RETURN_V_NOLOG(IsValidTrack(track), false);
    size_t sampleCount = track->sampleHelper->GetSampleCount();
    const auto& currentSample = context.currentSample;
    FALSE_RETURN_V_NOLOG(sampleCount > 0, false);
    if (NeedsCttsFrameRateDuration(track)) {
        return GetCttsPacketDurationUs(context.mediaInfo, track, trackTimeScale, durationUs);
    }
    int64_t duration = 0;
    if (sampleIndex + 1 < sampleCount) {
        // For normal packets, duration follows the distance to the next decode timestamp.
        MPEG4SampleHelper::SampleIndexView nextSample;
        FALSE_RETURN_V_NOLOG(GetSampleView(track, sampleIndex + 1, nextSample), false);
        FALSE_RETURN_V_NOLOG(SafeSubInt64(nextSample.dts, currentSample.dts, duration), false);
        if (duration <= 0) {
            // FFmpeg mov_finalize_packet keeps the packet duration only when the next index
            // timestamp is strictly ahead; otherwise (broken edit list / zeroed timeline) the
            // duration stays 0 and compute_frame_duration derives it from the estimated
            // r_frame_rate / SPS codec framerate instead of the nominal stts delta.
            if (GetVideoFrameRateDurationUs(track, trackTimeScale, durationUs)) {
                return true;
            }
            (void)GetNominalSttsDuration(track, duration);
        }
    } else {
        // The final packet has no next DTS, so close it against the effective stream duration.
        int64_t streamDuration = GetEffectiveStreamDurationTicks(track, trackTimeScale, context.movieTimeScale);
        if (streamDuration <= currentSample.dts) {
            // FFmpeg mov_finalize_packet: a tail at or past the stream end keeps the native
            // duration 0 (next_dts - dts <= 0). The caller (UpdatePacketDurationUs) backfills a
            // 0 result from the AAC frame size (GetAacFrameDurationUs) or leaves it 0 for codecs
            // without a backfill path (MP3 with a zero-length tail, PCM), matching FFmpeg
            // compute_pkt_fields instead of borrowing the previous sample spacing. This also
            // covers single-sample streams (sampleIndex == 0): FFmpeg closes that packet against
            // the stream duration the same way. Codec-specific tail entries (MP3 frame duration,
            // video tail, edit-list AAC entries) run before this branch and keep their values.
            durationUs = 0;
            return true;
        }
        FALSE_RETURN_V_NOLOG(SafeSubInt64(streamDuration, currentSample.dts, duration), false);
    }
    if (duration > 0) {
        return RescaleTrackTimeToUsRoundNearest(duration, trackTimeScale, durationUs) == Status::OK;
    }
    return NeedsCttsFrameRateDuration(track) &&
        GetCttsFrameRateDurationUs(context.mediaInfo, track->trackIndex, trackTimeScale, durationUs);
}

bool GetMpegAudioTailDurationUs(const ReadSamplePacketContext& context, int64_t& durationUs)
{
    const auto& track = context.track;
    if (track == nullptr || track->sampleHelper == nullptr || context.trackTimeScale <= 0 ||
        context.movieTimeScale <= 0) {
        return false;
    }
    size_t sampleCount = track->sampleHelper->GetSampleCount();
    if (sampleCount == 0 || context.sampleIndex + 1 != sampleCount) {
        return false;
    }
    // FFmpeg mov_fix_index() bounds the stream duration by the edit-list end (sum of the converted
    // segment durations, st->duration = min(mdhd duration, edit_list_dts_entry_end - start_dts));
    // mov_finalize_packet() then closes the last packet against st->duration - dts.
    int64_t streamEndTicks = track->duration > 0 ? track->duration : 0;
    if (!track->editListEntries.empty()) {
        int64_t editEndTicks = 0;
        bool editEndValid = true;
        for (const auto& edit : track->editListEntries) {
            int64_t editDurationTicks = 0;
            if (ConvertTimeScale(edit.duration, context.trackTimeScale, context.movieTimeScale,
                &editDurationTicks) != Status::OK || editDurationTicks < 0 ||
                __builtin_add_overflow(editEndTicks, editDurationTicks, &editEndTicks)) {
                editEndValid = false;
                break;
            }
        }
        if (editEndValid && editEndTicks > 0) {
            streamEndTicks = streamEndTicks > 0 ? std::min(streamEndTicks, editEndTicks) : editEndTicks;
        }
    }
    if (streamEndTicks <= 0) {
        return false;
    }
    int64_t durationTicks = 0;
    if (__builtin_sub_overflow(streamEndTicks, context.currentSample.dts, &durationTicks) || durationTicks <= 0) {
        return false;
    }
    return RescaleTrackTimeToUsRoundNearest(durationTicks, context.trackTimeScale, durationUs) == Status::OK &&
        durationUs > 0;
}

bool GetMpegAudioFrameDurationUs(const ReadSamplePacketContext& context, int64_t& durationUs)
{
    const auto& mediaInfo = context.mediaInfo;
    const auto& track = context.track;
    uint32_t trackId = track == nullptr ? 0 : track->trackIndex;
    if (track == nullptr || track->codecParms.trackType != AUDIO_TYPE ||
        track->sampleHelper == nullptr || track->sampleHelper->mimeType_ != MimeType::AUDIO_MPEG ||
        trackId >= mediaInfo.tracks.size()) {
        return false;
    }
    int32_t sampleRate = 0;
    int32_t samplesPerFrame = 0;
    if (!mediaInfo.tracks[trackId].Get<Tag::AUDIO_SAMPLE_RATE>(sampleRate) || sampleRate <= 0 ||
        !mediaInfo.tracks[trackId].Get<Tag::AUDIO_SAMPLE_PER_FRAME>(samplesPerFrame) || samplesPerFrame <= 0) {
        return false;
    }
    size_t sampleCount = track->sampleHelper->GetSampleCount();
    FALSE_RETURN_V_NOLOG(sampleCount > 0, false);
    if (context.sampleIndex + 1 == sampleCount) {
        // FFmpeg mov_finalize_packet: the last packet closes against the stream end minus its dts
        // instead of the fixed MP3 frame duration, so stts short tails and edit-list tails match.
        return GetMpegAudioTailDurationUs(context, durationUs);
    }
    return ConvertTimeScale(samplesPerFrame, static_cast<int64_t>(S_TO_US), sampleRate, &durationUs) == Status::OK;
}

bool GetAacFrameDurationUs(const ReadSamplePacketContext& context, int64_t& durationUs)
{
    const auto& track = context.track;
    uint32_t trackId = track == nullptr ? 0 : track->trackIndex;
    if (track == nullptr || track->codecParms.trackType != AUDIO_TYPE || track->sampleHelper == nullptr ||
        track->sampleHelper->mimeType_ != MimeType::AUDIO_AAC || trackId >= context.mediaInfo.tracks.size() ||
        context.trackTimeScale <= 0) {
        return false;
    }
    int32_t sampleRate = 0;
    int32_t samplesPerFrame = 0;
    if (!context.mediaInfo.tracks[trackId].Get<Tag::AUDIO_SAMPLE_RATE>(sampleRate) || sampleRate <= 0 ||
        !context.mediaInfo.tracks[trackId].Get<Tag::AUDIO_SAMPLE_PER_FRAME>(samplesPerFrame) ||
        samplesPerFrame <= 0) {
        return false;
    }

    // Match the stream time base first, then use the packet timestamp conversion used by other durations.
    int64_t durationTicks = 0;
    FALSE_RETURN_V_NOLOG(ConvertTimeScale(samplesPerFrame, context.trackTimeScale, sampleRate, &durationTicks) ==
        Status::OK && durationTicks > 0, false);
    return RescaleTrackTimeToUsRoundNearest(durationTicks, context.trackTimeScale, durationUs) == Status::OK &&
        durationUs > 0;
}

bool IsSingleEditShortTailAudio(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    FALSE_RETURN_V_NOLOG(IsValidTrack(track) && track->codecParms.trackType == AUDIO_TYPE &&
        track->editListEntries.size() == 1 &&
        track->editListEntries.front().mediaTime > 0 &&
        track->sampleHelper->GetSttsEntryCount() == SHORT_TAIL_STTS_ENTRY_COUNT, false);
    uint32_t firstCount = track->sampleHelper->GetSampleCountOfSttsEntry(0);
    uint32_t secondCount = track->sampleHelper->GetSampleCountOfSttsEntry(1);
    uint32_t firstDelta = track->sampleHelper->GetSampleDeltaOfSttsEntry(0);
    uint32_t secondDelta = track->sampleHelper->GetSampleDeltaOfSttsEntry(1);
    FALSE_RETURN_V_NOLOG(secondCount == SINGLE_SAMPLE_RUN_COUNT && firstDelta > secondDelta &&
        firstDelta - secondDelta <= EDIT_LIST_ROUNDING_TOLERANCE_TICKS, false);
    int64_t rawSampleCount = track->sampleHelper->GetRawSampleCount();
    uint64_t totalCount = static_cast<uint64_t>(firstCount) + static_cast<uint64_t>(secondCount);
    return rawSampleCount > 0 && totalCount == static_cast<uint64_t>(rawSampleCount);
}

bool HasAacShortTailStts(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    if (track == nullptr || track->codecParms.trackType != AUDIO_TYPE || track->sampleHelper == nullptr ||
        track->sampleHelper->GetSttsEntryCount() != SHORT_TAIL_STTS_ENTRY_COUNT) {
        return false;
    }
    uint32_t firstCount = track->sampleHelper->GetSampleCountOfSttsEntry(0);
    uint32_t secondCount = track->sampleHelper->GetSampleCountOfSttsEntry(1);
    uint32_t firstDelta = track->sampleHelper->GetSampleDeltaOfSttsEntry(0);
    uint32_t secondDelta = track->sampleHelper->GetSampleDeltaOfSttsEntry(1);
    if (secondCount != SINGLE_SAMPLE_RUN_COUNT || firstDelta != AAC_SAMPLES_PER_FRAME || firstDelta <= secondDelta ||
        firstDelta - secondDelta > EDIT_LIST_ROUNDING_TOLERANCE_TICKS) {
        return false;
    }
    int64_t rawSampleCount = track->sampleHelper->GetRawSampleCount();
    uint64_t totalCount = static_cast<uint64_t>(firstCount) + static_cast<uint64_t>(secondCount);
    return rawSampleCount > 0 && totalCount == static_cast<uint64_t>(rawSampleCount);
}

bool HasEditStartDiscardAudioStts(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    FALSE_RETURN_V_NOLOG(!HasAacShortTailStts(track), true);
    if (track == nullptr || track->codecParms.trackType != AUDIO_TYPE || track->sampleHelper == nullptr ||
        track->sampleHelper->GetSttsEntryCount() != EDIT_START_DISCARD_STTS_ENTRY_COUNT) {
        return false;
    }
    uint32_t firstCount = track->sampleHelper->GetSampleCountOfSttsEntry(0);
    uint32_t secondCount = track->sampleHelper->GetSampleCountOfSttsEntry(1);
    uint32_t thirdCount = track->sampleHelper->GetSampleCountOfSttsEntry(2);
    uint32_t firstDelta = track->sampleHelper->GetSampleDeltaOfSttsEntry(0);
    uint32_t secondDelta = track->sampleHelper->GetSampleDeltaOfSttsEntry(1);
    uint32_t thirdDelta = track->sampleHelper->GetSampleDeltaOfSttsEntry(2);
    if (firstCount != SINGLE_SAMPLE_RUN_COUNT || secondCount != SINGLE_SAMPLE_RUN_COUNT ||
        firstDelta != AAC_SAMPLES_PER_FRAME || thirdDelta != AAC_SAMPLES_PER_FRAME || secondDelta <= firstDelta) {
        return false;
    }
    int64_t rawSampleCount = track->sampleHelper->GetRawSampleCount();
    uint64_t totalCount = static_cast<uint64_t>(firstCount) + static_cast<uint64_t>(secondCount) +
        static_cast<uint64_t>(thirdCount);
    return rawSampleCount > 0 && totalCount == static_cast<uint64_t>(rawSampleCount);
}

bool IsWebVttCueSample(const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t sampleIndex)
{
    FALSE_RETURN_V_NOLOG(IsValidTrack(track) &&
        track->sampleHelper->mimeType_ == MimeType::TEXT_WEBVTT && track->sampleHelper->dataReader_ != nullptr, false);
    int64_t samplePos = 0;
    int32_t sampleSize = 0;
    FALSE_RETURN_V_NOLOG(track->sampleHelper->GetSampleRange(sampleIndex, samplePos, sampleSize) == Status::OK &&
        sampleSize >= BOX_HEADER_SIZE, false);
    // WebVTT sample payload starts with an ISO BMFF box header; cue samples use vttc.
    uint8_t header[BOX_HEADER_SIZE] = {0};
    if (track->sampleHelper->dataReader_->ReadUintData(samplePos, header, sizeof(header)) !=
        Status::OK) {
        return false;
    }
    return GetU32Value(header + BOX_TYPE_OFFSET) == static_cast<uint32_t>(FourccType("vttc"));
}

bool HasFutureWebVttCueSample(const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t startIndex)
{
    FALSE_RETURN_V_NOLOG(IsValidTrack(track) &&
        track->sampleHelper->mimeType_ == MimeType::TEXT_WEBVTT, false);
    for (uint32_t index = startIndex; index < track->sampleHelper->GetSampleCount(); ++index) {
        FALSE_RETURN_V_NOLOG(!IsWebVttCueSample(track, index), true);
    }
    return false;
}

bool TryUpdateWebVttTailDurationFromMedia(const WebVttTailDurationContext& context,
    const std::shared_ptr<Sample>& sample)
{
    int64_t mediaDurationUs = 0;
    if (context.mediaInfo.general.Get<Tag::MEDIA_DURATION>(mediaDurationUs) && mediaDurationUs > sample->pts) {
        int64_t tailDuration = mediaDurationUs - sample->pts;
        if (tailDuration > sample->duration) {
            sample->duration = tailDuration;
            return true;
        }
    }
    return false;
}

bool TryUpdateWebVttTailDurationFromTrack(const WebVttTailDurationContext& context,
    const std::shared_ptr<Sample>& sample)
{
    const auto& track = context.track;
    int32_t trackTimeScale = track->timeScale;
    FALSE_RETURN_V_NOLOG(context.trackId < context.mediaInfo.tracks.size() && trackTimeScale > 0, false);
    int64_t trackDuration = GetEffectiveStreamDurationTicks(track, trackTimeScale, context.movieTimeScale);
    int64_t trackDurationUs = 0;
    FALSE_RETURN_V_NOLOG(trackDuration > 0 &&
        RescaleTrackTimeToUsRoundNearest(trackDuration, trackTimeScale, trackDurationUs) == Status::OK &&
        trackDurationUs > sample->pts, false);
    int64_t tailDuration = trackDurationUs - sample->pts;
    if (tailDuration > sample->duration) {
        sample->duration = tailDuration;
        return true;
    }
    return false;
}

bool UpdateWebVttTailDurationFromStream(const WebVttTailDurationContext& context, const std::shared_ptr<Sample>& sample)
{
    const auto& track = context.track;
    if (track == nullptr || track->sampleHelper == nullptr || sample == nullptr ||
        track->sampleHelper->mimeType_ != MimeType::TEXT_WEBVTT ||
        HasFutureWebVttCueSample(track, context.nextSampleIndex)) {
        return false;
    }
    return TryUpdateWebVttTailDurationFromMedia(context, sample) ||
        TryUpdateWebVttTailDurationFromTrack(context, sample);
}

void UpdateWebVttFinalPacketDurationFromMedia(const MediaInfo& mediaInfo,
    const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t sampleIndex, ReadSamplePacketAttr& attr)
{
    if (track == nullptr || track->sampleHelper == nullptr ||
        track->sampleHelper->mimeType_ != MimeType::TEXT_WEBVTT ||
        sampleIndex + 1 != track->sampleHelper->GetSampleCount()) {
        return;
    }
    int64_t mediaDurationUs = 0;
    FALSE_RETURN_NOLOG(mediaInfo.general.Get<Tag::MEDIA_DURATION>(mediaDurationUs) && mediaDurationUs > attr.ptsUs);

    // MOV/MP4's WebVTT stream duration is expressed in the text stream timebase (1 ms here).
    mediaDurationUs = ((mediaDurationUs + MS_TO_US / ROUND_HALF_DIVISOR) / MS_TO_US) * MS_TO_US;
    int64_t tailDuration = mediaDurationUs - attr.ptsUs;
    if (tailDuration > attr.durationUs) {
        attr.durationUs = tailDuration;
    }
}

bool GetSingleEditShortTailAudioDurationUs(const ReadSamplePacketContext& context, int64_t& durationUs)
{
    const auto& track = context.track;
    if (!IsSingleEditShortTailAudio(track)) {
        return false;
    }
    size_t sampleCount = track->sampleHelper->GetSampleCount();
    uint32_t sampleIndex = context.sampleIndex;
    if (sampleCount < MIN_TAIL_PACKET_COUNT || sampleIndex + 1 != sampleCount) {
        return false;
    }
    MPEG4SampleHelper::SampleIndexView previousSample;
    FALSE_RETURN_V_NOLOG(GetSampleView(track, sampleIndex - 1, previousSample), false);
    const auto& currentSample = context.currentSample;
    int64_t previousDuration = currentSample.dts - previousSample.dts;
    FALSE_RETURN_V_NOLOG(currentSample.duration > 0 && previousDuration > 0, false);
    int64_t duration = context.hasPlayableVideoTrack ? currentSample.duration :
        currentSample.duration + previousDuration;
    return RescaleTrackTimeToUsRoundNearest(duration, context.trackTimeScale, durationUs) == Status::OK;
}

bool GetTrailingZeroEditedAudioDurationUs(const ReadSampleEntryContext& context, int64_t& durationUs)
{
    const auto& packet = context.packet;
    const auto& track = packet.track;
    const auto& currentSample = context.currentSample;
    uint32_t sampleIndex = packet.sampleIndex;
    if (!track->sampleHelper->HasTrailingZeroSttsDuration() || sampleIndex == 0) {
        return false;
    }
    // FFmpeg mov_finalize_packet closes the last packet against the stream end: duration =
    // st->duration - dts when positive, otherwise native 0 (compute_pkt_fields may then backfill
    // the AAC frame size). A trailing zero STTS delta does not borrow the previous spacing; fall
    // through to the generic chain (GetPacketDurationUs / AAC frame-size backfill) when the stream
    // end is at or before this dts; the backfill itself is gated by whether the probe reached the
    // track (AUDIO_SAMPLE_PER_FRAME kept by NormalizeAudioAttributes), see UpdatePacketDurationUs.
    int64_t streamDuration = GetEffectiveStreamDurationTicks(track, packet.trackTimeScale, packet.movieTimeScale);
    int64_t tailDuration = 0;
    FALSE_RETURN_V_NOLOG(SafeSubInt64(streamDuration, currentSample.dts, tailDuration), false);
    if (tailDuration <= 0) {
        return false;
    }
    return RescaleTrackTimeToUsRoundNearest(tailDuration, packet.trackTimeScale, durationUs) == Status::OK;
}

bool GetSkipInfoEditedAudioDurationUs(
    const ReadSampleEntryContext& context, int64_t rawTailDuration, int64_t& durationUs)
{
    const auto& currentSample = context.currentSample;
    const auto& track = context.packet.track;
    uint32_t sampleIndex = context.packet.sampleIndex;
    // Edit-list audio with skip samples may need to merge the previous packet spacing into the tail.
    if (rawTailDuration != currentSample.duration || track == nullptr || track->sampleHelper == nullptr ||
        !track->sampleHelper->HasSkipSamplesInfo(0) || sampleIndex == 0) {
        return false;
    }
    MPEG4SampleHelper::SampleIndexView previousSample;
    FALSE_RETURN_V_NOLOG(GetSampleView(track, sampleIndex - 1, previousSample), false);
    int64_t previousDuration = 0;
    FALSE_RETURN_V_NOLOG(SafeSubInt64(currentSample.dts, previousSample.dts, previousDuration), false);
    FALSE_RETURN_V_NOLOG(previousDuration > 0, false);
    int64_t duration = 0;
    FALSE_RETURN_V_NOLOG(SafeAddInt64(currentSample.duration, previousDuration, duration), false);
    return RescaleTrackTimeToUsRoundNearest(duration, context.packet.trackTimeScale, durationUs) == Status::OK;
}

// Only resolves edit-list tails carrying skip/trailing-zero sample information. The plain edit-list
// tail (no skip info) falls through to GetPacketDurationUs, which closes the last packet against
// the stream duration (native 0 at the stream end); the caller (UpdatePacketDurationUs) then
// backfills the AAC frame size when the native result is 0, matching FFmpeg mov_finalize_packet +
// compute_pkt_fields. Kept as a named entry so the per-codec priority stays explicit.
bool GetEditedAudioTailDurationUs(const ReadSamplePacketContext& context, int64_t& durationUs)
{
    const auto& track = context.track;
    if (track == nullptr || track->codecParms.trackType != AUDIO_TYPE || track->sampleHelper == nullptr ||
        track->sampleHelper->mimeType_ == MimeType::AUDIO_MPEG || track->elstInitEmptyEdit <= 0) {
        return false;
    }
    size_t sampleCount = track->sampleHelper->GetSampleCount();
    if (sampleCount == 0 || context.sampleIndex + 1 != sampleCount) {
        return false;
    }

    const auto& currentSample = context.currentSample;
    ReadSampleEntryContext entryContext { context, currentSample };
    FALSE_RETURN_V_NOLOG(!(GetTrailingZeroEditedAudioDurationUs(entryContext, durationUs)), true);
    FALSE_RETURN_V_NOLOG(currentSample.duration > 0, false);
    int64_t rawTotalDuration = track->sampleHelper->GetRawTotalDuration();
    int64_t rawTailDuration = 0;
    FALSE_RETURN_V_NOLOG(SafeSubInt64(rawTotalDuration, currentSample.dts, rawTailDuration), false);
    FALSE_RETURN_V_NOLOG(!(GetSkipInfoEditedAudioDurationUs(entryContext, rawTailDuration, durationUs)), true);
    // FFmpeg mov_finalize_packet closes the last packet against the stream duration (native
    // duration = st->duration - dts when positive, otherwise 0), and compute_pkt_fields only
    // backfills the AAC frame duration when the native duration is <= 0. The generic chain
    // (GetPacketDurationUs then GetAacFrameDurationUs) reproduces both cases, so an edit-list
    // tail is not borrowed from the previous sample spacing or the stts delta.
    return false;
}

bool GetTimedMetaTailDurationUs(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t sampleIndex, int64_t& durationUs)
{
    if (track == nullptr || track->codecParms.trackType != TIMEDMETA_TYPE || track->sampleHelper == nullptr ||
        track->sampleHelper->mimeType_ == MimeType::TEXT_WEBVTT) {
        return false;
    }
    size_t sampleCount = track->sampleHelper->GetSampleCount();
    if (sampleCount == 0 || sampleIndex + 1 != sampleCount ||
        !track->sampleHelper->HasTrailingZeroSttsDuration()) {
        return false;
    }
    int64_t rawDuration = track->sampleHelper->GetRawTotalDuration();
    FALSE_RETURN_V_NOLOG(rawDuration <= 0 || track->duration <= 0 || rawDuration <= track->duration, false);
    durationUs = 0;
    return true;
}

bool HasImplausibleCodecFrameRate(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    // FFmpeg compute_frame_duration branch 4 accepts an SPS codec framerate only when
    // frameRateDen * 1000 > frameRateNum; a bogus rate (e.g. HandBrake 1000000/1) leaves the
    // duration undefined and also blocks the r_frame_rate branch (the H.264 parser is present).
    return track != nullptr && track->codecFrameRateParsed &&
        track->codecFrameRateNum > 0 && track->codecFrameRateDen > 0 &&
        static_cast<uint64_t>(track->codecFrameRateDen) * CODEC_FRAME_RATE_PLAUSIBILITY_FACTOR <=
            track->codecFrameRateNum;
}

bool GetNominalSttsFrameDurationUs(const std::shared_ptr<MPEG4AtomParser::Track>& track, int32_t trackTimeScale,
    int64_t& durationUs)
{
    if (track == nullptr || track->sampleHelper == nullptr || trackTimeScale <= 0 ||
        !track->sampleHelper->HasTrailingZeroSttsDuration()) {
        return false;
    }

    // Use the smallest non-zero STTS delta as the nominal frame spacing for zero-duration tails.
    int64_t minDeltaTicks = 0;
    uint32_t entryCount = track->sampleHelper->GetSttsEntryCount();
    for (uint32_t i = 0; i < entryCount; ++i) {
        int64_t deltaTicks = static_cast<int64_t>(track->sampleHelper->GetSampleDeltaOfSttsEntry(i));
        if (deltaTicks == 0) {
            continue;
        }
        minDeltaTicks = minDeltaTicks == 0 ? deltaTicks : std::min(minDeltaTicks, deltaTicks);
    }
    FALSE_RETURN_V_NOLOG(minDeltaTicks != 0, false);

    int64_t timeScale = static_cast<int64_t>(trackTimeScale);
    int64_t frameRate = (timeScale + minDeltaTicks / ROUND_HALF_DIVISOR) / minDeltaTicks;
    FALSE_RETURN_V_NOLOG(frameRate != 0, false);
    int64_t nominalDuration = timeScale / frameRate;
    FALSE_RETURN_V_NOLOG(nominalDuration > 0, false);
    return RescaleTrackTimeToUsRoundNearest(nominalDuration, timeScale, durationUs) == Status::OK;
}

bool GetVideoTailDurationUs(const ReadSamplePacketContext& context, int64_t& durationUs)
{
    const auto& track = context.track;
    if (!IsVideoLikeTrackForDuration(track) || !track->sampleHelper->cttsEntry_.empty()) {
        return false;
    }
    size_t sampleCount = track->sampleHelper->GetSampleCount();
    uint32_t sampleIndex = context.sampleIndex;
    if (sampleCount < MIN_TAIL_PACKET_COUNT || sampleIndex + 1 != sampleCount) {
        return false;
    }

    const auto& currentSample = context.currentSample;
    int64_t streamDuration = GetEffectiveStreamDurationTicks(track, context.trackTimeScale, context.movieTimeScale);
    if (streamDuration > currentSample.dts) {
        // FFmpeg mov_finalize_packet closes the last packet against the stream end: native
        // duration = st->duration - dts.
        int64_t tailDuration = 0;
        FALSE_RETURN_V_NOLOG(SafeSubInt64(streamDuration, currentSample.dts, tailDuration), false);
        return RescaleTrackTimeToUsRoundNearest(tailDuration, context.trackTimeScale, durationUs) == Status::OK;
    }
    // Tail at/past the stream end: FFmpeg's native duration is 0 and compute_frame_duration
    // backfills it from r_frame_rate / SPS codec framerate. An implausible SPS rate (e.g.
    // HandBrake 1000000/1) keeps 0; otherwise the backfill equals the stream frame spacing for
    // constant-rate tracks (and the H.264 parser repeat_pict quirk also yields the spacing), so
    // the nominal STTS spacing matches FFmpeg without replicating the parser.
    if (HasImplausibleCodecFrameRate(track)) {
        durationUs = 0;
        return true;
    }
    if (GetNominalSttsFrameDurationUs(track, context.trackTimeScale, durationUs)) {
        return true;
    }
    MPEG4SampleHelper::SampleIndexView previousSample;
    FALSE_RETURN_V_NOLOG(GetSampleView(track, sampleIndex - 1, previousSample), false);
    int64_t duration = currentSample.dts - previousSample.dts;
    FALSE_RETURN_V_NOLOG(duration > 0, false);
    return RescaleTrackTimeToUsRoundNearest(duration, context.trackTimeScale, durationUs) == Status::OK;
}

uint32_t ReadNalLength(const uint8_t* data, uint8_t nalLengthSize)
{
    uint32_t nalLength = 0;
    for (uint8_t i = 0; i < nalLengthSize; ++i) {
        nalLength = (nalLength << BITS_PER_BYTE) | data[i];
    }
    return nalLength;
}

bool ProcessAvcAnnexbScanByte(uint8_t value, uint32_t& zeroCount, bool& expectNalHeader)
{
    if (!expectNalHeader) {
        if (value == 0) {
            ++zeroCount;
        } else {
            expectNalHeader = value == 1 && zeroCount >= AVC_ANNEXB_START_CODE_ZERO_COUNT;
            zeroCount = 0;
        }
        return false;
    }
    expectNalHeader = false;
    zeroCount = value == 0 ? 1 : 0;
    return (value & AVC_NAL_TYPE_MASK) == AVC_IDR_NAL_TYPE;
}

bool AvcPrefixNalPayloadContainsAnnexbIdr(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    int64_t payloadOffset, int64_t payloadEnd)
{
    if (track == nullptr || track->sampleHelper == nullptr || track->sampleHelper->dataReader_ == nullptr ||
        payloadOffset < 0 || payloadEnd <= payloadOffset) {
        return false;
    }
    std::array<uint8_t, AVC_ANNEXB_SCAN_BUFFER_SIZE> buffer = {};
    uint32_t zeroCount = 0;
    bool expectNalHeader = false;
    while (payloadOffset < payloadEnd) {
        int64_t remaining = payloadEnd - payloadOffset;
        size_t readSize = static_cast<size_t>(std::min<int64_t>(remaining, buffer.size()));
        if (track->sampleHelper->dataReader_->ReadUintData(payloadOffset, buffer.data(), readSize) != Status::OK) {
            return false;
        }
        for (size_t index = 0; index < readSize; ++index) {
            if (ProcessAvcAnnexbScanByte(buffer[index], zeroCount, expectNalHeader)) {
                return true;
            }
        }
        if (!SafeAddInt64(payloadOffset, static_cast<int64_t>(readSize), payloadOffset)) {
            return false;
        }
    }
    return false;
}

uint8_t GetAvcNalLengthSize(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    FALSE_RETURN_V_NOLOG(track != nullptr && track->codecParms.data != nullptr &&
        track->codecParms.extradataSize > AVC_NAL_LENGTH_SIZE_OFFSET, 0);
    uint8_t nalLengthSize = (track->codecParms.data[AVC_NAL_LENGTH_SIZE_OFFSET] & AVC_NAL_LENGTH_SIZE_MASK) + 1;
    return nalLengthSize >= AVC_MIN_NAL_LENGTH_SIZE && nalLengthSize <= AVC_MAX_NAL_LENGTH_SIZE ? nalLengthSize : 0;
}

uint8_t GetHevcNalLengthSize(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    FALSE_RETURN_V_NOLOG(track != nullptr && track->codecParms.data != nullptr &&
        track->codecParms.extradataSize > HEVC_NAL_LENGTH_SIZE_OFFSET, 0);
    uint8_t nalLengthSize =
        (track->codecParms.data[HEVC_NAL_LENGTH_SIZE_OFFSET] & HEVC_NAL_LENGTH_SIZE_MASK) + 1;
    return nalLengthSize >= HEVC_MIN_NAL_LENGTH_SIZE && nalLengthSize <= HEVC_MAX_NAL_LENGTH_SIZE
        ? nalLengthSize : 0;
}

int32_t CountLengthPrefixedNalUnits(const std::shared_ptr<Sample>& sample, uint8_t nalLengthSize)
{
    if (sample == nullptr || sample->data == nullptr || sample->size <= 0 ||
        nalLengthSize < HEVC_MIN_NAL_LENGTH_SIZE || nalLengthSize > HEVC_MAX_NAL_LENGTH_SIZE) {
        return 0;
    }
    const int64_t sampleSize = sample->size;
    const uint8_t* data = sample->data.get();
    int64_t offset = 0;
    int32_t nalCount = 0;
    while (offset + nalLengthSize <= sampleSize) {
        const uint32_t nalLength = ReadNalLength(data + offset, nalLengthSize);
        offset += nalLengthSize;
        // A zero-length NAL (including trailing zero padding) is counted rather than stopping the
        // scan so the Annex-B growth estimate never under-runs; if the converter skips zero-length
        // NALs the buffer is only conservatively larger, which is safe. Truncated lengths (beyond
        // the sample) terminate the count conservatively.
        if (nalLength > static_cast<uint64_t>(sampleSize - offset)) {
            break;
        }
        ++nalCount;
        offset += static_cast<int64_t>(nalLength);
    }
    return nalCount;
}

void EnsureAvcKeyHeuristicParsed(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    if (track == nullptr || track->avcKeyHeuristicParsed) {
        return;
    }
    track->avcKeyHeuristicParsed = true;
    const uint8_t* ext = track->codecParms.data.get();
    const int64_t extSize = track->codecParms.extradataSize;
    if (ext == nullptr || extSize <= 0 || extSize > std::numeric_limits<int32_t>::max()) {
        return;
    }
    AvcParserImpl::ParseAvcConfigRefCounts(ext, static_cast<int32_t>(extSize),
        track->avcSpsRefFrameCounts, track->avcPpsSpsIds, track->avcPpsRefCountsL0);
}

bool AvcSliceHeaderHasPpsAndType(const std::shared_ptr<MPEG4AtomParser::Track>& track, int64_t nalOffset,
    uint32_t nalLength, uint8_t nalLengthSize, AvcSliceHeaderInfo& sliceHeader)
{
    if (track == nullptr || nalLength <= nalLengthSize) {
        return false;
    }
    const uint32_t readSize = std::min<uint32_t>(nalLength, AVC_SLICE_HEADER_SCAN_SIZE);
    uint8_t prefix[AVC_SLICE_HEADER_SCAN_SIZE] = {0};
    FALSE_RETURN_V_NOLOG(track->sampleHelper->dataReader_->ReadUintData(nalOffset, prefix, readSize) ==
        Status::OK, false);
    uint32_t firstMbInSlice = 0;
    uint32_t sliceType = 0;
    FALSE_RETURN_V_NOLOG(AvcParserImpl::ParseSliceHeaderInfo(prefix, readSize, firstMbInSlice, sliceType,
        sliceHeader.ppsId), false);
    sliceHeader.pictType = sliceType % AVC_SLICE_TYPE_MODULUS;
    return true;
}

bool AvcSampleContainsLowRefISlice(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    const MPEG4SampleHelper::SampleIndexView& sample)
{
    if (track == nullptr || track->sampleHelper == nullptr || track->sampleHelper->dataReader_ == nullptr ||
        track->sampleHelper->mimeType_ != MimeType::VIDEO_AVC || sample.pos < 0 || sample.size <= 0 ||
        sample.size > MAX_AVC_IDR_SCAN_SIZE) {
        return false;
    }
    EnsureAvcKeyHeuristicParsed(track);
    if (track->avcPpsRefCountsL0.empty() || track->avcSpsRefFrameCounts.empty()) {
        return false;
    }
    uint8_t nalLengthSize = GetAvcNalLengthSize(track);
    FALSE_RETURN_V_NOLOG(nalLengthSize != 0 && sample.size >= nalLengthSize, false);
    int64_t sampleEnd = 0;
    FALSE_RETURN_V_NOLOG(SafeAddInt64(sample.pos, sample.size, sampleEnd), false);
    int64_t offset = sample.pos;
    uint8_t lengthData[AVC_MAX_NAL_LENGTH_SIZE] = {0};
    uint8_t nalHeader = 0;
    while (offset <= sampleEnd - nalLengthSize) {
        FALSE_RETURN_V_NOLOG(
            track->sampleHelper->dataReader_->ReadUintData(offset, lengthData, nalLengthSize) == Status::OK,
            false);
        const uint32_t nalLength = ReadNalLength(lengthData, nalLengthSize);
        FALSE_RETURN_V_NOLOG(SafeAddInt64(offset, nalLengthSize, offset), false);
        FALSE_RETURN_V_NOLOG(nalLength != 0 && nalLength <= static_cast<uint64_t>(sampleEnd - offset), false);
        FALSE_RETURN_V_NOLOG(
            track->sampleHelper->dataReader_->ReadUintData(offset, &nalHeader, sizeof(nalHeader)) == Status::OK,
            false);
        const uint8_t nalType = nalHeader & AVC_NAL_TYPE_MASK;
        if (nalType == AVC_SLICE_NAL_TYPE || nalType == AVC_IDR_NAL_TYPE) {
            AvcSliceHeaderInfo sliceHeader;
            if (AvcSliceHeaderHasPpsAndType(track, offset, nalLength, nalLengthSize, sliceHeader) &&
                sliceHeader.pictType == AVC_SLICE_TYPE_I &&
                sliceHeader.ppsId < track->avcPpsRefCountsL0.size() &&
                track->avcPpsRefCountsL0[sliceHeader.ppsId] <= 1 &&
                track->avcPpsSpsIds[sliceHeader.ppsId] < track->avcSpsRefFrameCounts.size() &&
                track->avcSpsRefFrameCounts[track->avcPpsSpsIds[sliceHeader.ppsId]] <= 1) {
                return true;
            }
        }
        FALSE_RETURN_V_NOLOG(SafeAddInt64(offset, static_cast<int64_t>(nalLength), offset), false);
    }
    return false;
}

bool AvcSampleContainsIdr(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    const MPEG4SampleHelper::SampleIndexView& sample)
{
    if (track == nullptr || track->sampleHelper == nullptr || track->sampleHelper->dataReader_ == nullptr ||
        track->sampleHelper->mimeType_ != MimeType::VIDEO_AVC || sample.pos < 0 || sample.size <= 0 ||
        sample.size > MAX_AVC_IDR_SCAN_SIZE) {
        return false;
    }
    uint8_t nalLengthSize = GetAvcNalLengthSize(track);
    FALSE_RETURN_V_NOLOG(nalLengthSize != 0 && sample.size >= nalLengthSize, false);
    int64_t sampleEnd = 0;
    FALSE_RETURN_V_NOLOG(SafeAddInt64(sample.pos, sample.size, sampleEnd), false);
    // AVC samples are length-prefixed; read only NAL size and header to avoid keeping large samples in memory.
    int64_t offset = sample.pos;
    uint8_t lengthData[AVC_MAX_NAL_LENGTH_SIZE] = {0};
    uint8_t nalHeader = 0;
    while (offset <= sampleEnd - nalLengthSize) {
        FALSE_RETURN_V_NOLOG(
            track->sampleHelper->dataReader_->ReadUintData(offset, lengthData, nalLengthSize) == Status::OK, false);
        uint32_t nalLength = ReadNalLength(lengthData, nalLengthSize);
        FALSE_RETURN_V_NOLOG(SafeAddInt64(offset, nalLengthSize, offset), false);
        FALSE_RETURN_V_NOLOG(nalLength != 0 && nalLength <= static_cast<uint64_t>(sampleEnd - offset), false);
        FALSE_RETURN_V_NOLOG(
            track->sampleHelper->dataReader_->ReadUintData(offset, &nalHeader, sizeof(nalHeader)) == Status::OK, false);
        const uint8_t nalType = nalHeader & AVC_NAL_TYPE_MASK;
        FALSE_RETURN_V_NOLOG(nalType != AVC_IDR_NAL_TYPE, true);
        if (nalType == AVC_PREFIX_NAL_TYPE && nalLength > sizeof(nalHeader)) {
            int64_t payloadOffset = 0;
            int64_t payloadEnd = 0;
            FALSE_RETURN_V_NOLOG(SafeAddInt64(offset, static_cast<int64_t>(sizeof(nalHeader)), payloadOffset) &&
                SafeAddInt64(offset, static_cast<int64_t>(nalLength), payloadEnd), false);
            // FFmpeg's H.264 parser scans the Prefix NAL's NALFF payload and consumes empty Prefix NALs.
            FALSE_RETURN_V_NOLOG(!AvcPrefixNalPayloadContainsAnnexbIdr(track, payloadOffset, payloadEnd), true);
        }
        FALSE_RETURN_V_NOLOG(SafeAddInt64(offset, static_cast<int64_t>(nalLength), offset), false);
    }
    return false;
}

bool ReadAvcExpGolombUe(const uint8_t* data, size_t size, size_t& bitPos, uint32_t& value)
{
    if (data == nullptr || size == 0 || bitPos >= size * BITS_PER_BYTE) {
        return false;
    }
    size_t pos = bitPos;
    uint32_t leadingZeros = 0;
    while (pos < size * BITS_PER_BYTE &&
        ((data[pos / BITS_PER_BYTE] >> ((BITS_PER_BYTE - 1) - pos % BITS_PER_BYTE)) & 1U) == 0U) {
        ++leadingZeros;
        ++pos;
    }
    if (leadingZeros >= std::numeric_limits<uint32_t>::digits || pos >= size * BITS_PER_BYTE) {
        return false;
    }
    ++pos; // Skip the terminating 1 bit.
    uint64_t decoded = 1;
    for (uint32_t i = 0; i < leadingZeros; ++i) {
        if (pos >= size * BITS_PER_BYTE) {
            return false;
        }
        decoded = (decoded << 1) | ((data[pos / BITS_PER_BYTE] >> ((BITS_PER_BYTE - 1) - pos % BITS_PER_BYTE)) & 1U);
        ++pos;
    }
    // leadingZeros < 32 is enforced above (>= 32 returns false), so decoded <= 2^32 - 1 and
    // decoded - 1 always fits in uint32_t; the cast below needs no overflow guard.
    value = static_cast<uint32_t>(decoded - 1);
    bitPos = pos;
    return true;
}

// Parses one sei_message header at *pos inside the scan window: [0xFF-continuation type][0xFF
// continuation size], advancing *pos past the header. Returns false when the window is truncated.
bool ReadAvcSeiMessageHeader(const uint8_t* data, size_t size, size_t& pos,
    uint32_t& payloadType, uint32_t& payloadLength)
{
    payloadType = 0;
    bool typeDone = false;
    for (uint8_t i = 0; i < AVC_SEI_TYPE_MAX_BYTES && pos < size; ++i) {
        const uint8_t typeByte = data[pos++];
        payloadType += typeByte;
        if (typeByte != AVC_SEI_CONTINUATION_BYTE) {
            typeDone = true;
            break;
        }
        if (i + 1 == AVC_SEI_TYPE_MAX_BYTES) {
            return false;
        }
    }
    if (!typeDone || pos >= size) {
        return false;
    }
    payloadLength = 0;
    bool sizeDone = false;
    for (uint8_t i = 0; i < AVC_SEI_TYPE_MAX_BYTES && pos < size; ++i) {
        const uint8_t sizeByte = data[pos++];
        payloadLength += sizeByte;
        if (sizeByte != AVC_SEI_CONTINUATION_BYTE) {
            sizeDone = true;
            break;
        }
        if (i + 1 == AVC_SEI_TYPE_MAX_BYTES) {
            return false;
        }
    }
    return sizeDone;
}

bool AvcSeiPayloadContainsRecoveryPoint(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    int64_t payloadOffset, uint32_t payloadSize)
{
    if (track == nullptr || payloadOffset < 0 || payloadSize == 0) {
        return false;
    }
    const uint32_t readSize = std::min(payloadSize, AVC_SLICE_HEADER_SCAN_SIZE);
    uint8_t seiBuffer[AVC_SLICE_HEADER_SCAN_SIZE] = {0};
    FALSE_RETURN_V_NOLOG(track->sampleHelper->dataReader_->ReadUintData(payloadOffset, seiBuffer, readSize) ==
        Status::OK, false);
    // FFmpeg ff_h264_sei_decode iterates every sei_message in a SEI NAL until fewer than two
    // bytes remain or the trailing bits are reached; the recovery_point message may follow
    // other messages such as pic_timing, so scan the whole window instead of only the first one.
    size_t pos = 0;
    while (readSize - pos >= AVC_SEI_MIN_MESSAGE_BYTES &&
        !(seiBuffer[pos] == 0x00 && seiBuffer[pos + 1] == 0x00)) {
        uint32_t payloadType = 0;
        uint32_t payloadLength = 0;
        if (!ReadAvcSeiMessageHeader(seiBuffer, readSize, pos, payloadType, payloadLength) ||
            payloadLength > readSize - pos) {
            return false;
        }
        if (payloadType == AVC_SEI_RECOVERY_POINT_TYPE && payloadLength > 0) {
            size_t bitPos = pos * BITS_PER_BYTE;
            uint32_t recoveryFrameCnt = 0;
            if (ReadAvcExpGolombUe(seiBuffer, readSize, bitPos, recoveryFrameCnt) &&
                recoveryFrameCnt < AVC_MAX_RECOVERY_FRAME_CNT) {
                return true;
            }
            // Like FFmpeg decode_recovery_point, an invalid/out-of-range count aborts the scan.
            return false;
        }
        pos += payloadLength;
    }
    return false;
}

bool AvcSampleContainsRecoveryPointSei(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    const MPEG4SampleHelper::SampleIndexView& sample)
{
    if (track == nullptr || track->sampleHelper == nullptr || track->sampleHelper->dataReader_ == nullptr ||
        track->sampleHelper->mimeType_ != MimeType::VIDEO_AVC || sample.pos < 0 || sample.size <= 0 ||
        sample.size > MAX_AVC_IDR_SCAN_SIZE) {
        return false;
    }
    uint8_t nalLengthSize = GetAvcNalLengthSize(track);
    FALSE_RETURN_V_NOLOG(nalLengthSize != 0 && sample.size >= nalLengthSize, false);
    int64_t sampleEnd = 0;
    FALSE_RETURN_V_NOLOG(SafeAddInt64(sample.pos, sample.size, sampleEnd), false);
    // FFmpeg h264_parser.c marks a sample as key when a recovery_point SEI (payload type 6,
    // recovery_frame_cnt in [0, 1<<16)) precedes a slice in the same access unit; open-GOP
    // sources rely on this for random access even though the frame is not an IDR.
    bool sawRecoveryPointSei = false;
    int64_t offset = sample.pos;
    uint8_t lengthData[AVC_MAX_NAL_LENGTH_SIZE] = {0};
    uint8_t nalHeader = 0;
    while (offset <= sampleEnd - nalLengthSize) {
        FALSE_RETURN_V_NOLOG(
            track->sampleHelper->dataReader_->ReadUintData(offset, lengthData, nalLengthSize) == Status::OK, false);
        const uint32_t nalLength = ReadNalLength(lengthData, nalLengthSize);
        FALSE_RETURN_V_NOLOG(SafeAddInt64(offset, nalLengthSize, offset), false);
        FALSE_RETURN_V_NOLOG(nalLength != 0 && nalLength <= static_cast<uint64_t>(sampleEnd - offset), false);
        FALSE_RETURN_V_NOLOG(
            track->sampleHelper->dataReader_->ReadUintData(offset, &nalHeader, sizeof(nalHeader)) == Status::OK,
            false);
        const uint8_t nalType = nalHeader & AVC_NAL_TYPE_MASK;
        if (nalType == AVC_SLICE_NAL_TYPE || nalType == AVC_IDR_NAL_TYPE) {
            return sawRecoveryPointSei;
        }
        if (nalType == AVC_SEI_NAL_TYPE && nalLength > sizeof(nalHeader)) {
            int64_t payloadOffset = 0;
            FALSE_RETURN_V_NOLOG(SafeAddInt64(offset, static_cast<int64_t>(sizeof(nalHeader)), payloadOffset), false);
            if (AvcSeiPayloadContainsRecoveryPoint(track, payloadOffset,
                static_cast<uint32_t>(nalLength - sizeof(nalHeader)))) {
                sawRecoveryPointSei = true;
            }
        }
        FALSE_RETURN_V_NOLOG(SafeAddInt64(offset, static_cast<int64_t>(nalLength), offset), false);
    }
    return false;
}

bool ShouldApplyMovEditTimelineOffset(const std::shared_ptr<MPEG4AtomParser::Track>& track);

bool IsAvcVideoTrack(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    return track != nullptr && track->sampleHelper != nullptr &&
        track->sampleHelper->mimeType_ == MimeType::VIDEO_AVC &&
        (track->codecParms.trackType == VIDEO_TYPE ||
         (track->codecParms.trackType == AUXILIARY_TYPE &&
          IsVideoMimeType(track->sampleHelper->mimeType_)));
}

bool ShouldMarkAvcSampleKey(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    const MPEG4SampleHelper::SampleIndexView& currentSample)
{
    if (!IsAvcVideoTrack(track)) {
        return false;
    }
    return AvcSampleContainsIdr(track, currentSample) ||
        AvcSampleContainsLowRefISlice(track, currentSample) ||
        AvcSampleContainsRecoveryPointSei(track, currentSample);
}

uint32_t GetSkipSamplesFromInfo(const std::vector<uint8_t>& skipSamplesInfo)
{
    FALSE_RETURN_V_NOLOG(skipSamplesInfo.size() >= sizeof(uint32_t), 0);
    uint32_t skipSamples = 0;
    for (size_t i = 0; i < sizeof(uint32_t); ++i) {
        // Skip samples side data is stored as little-endian 32-bit sample count.
        skipSamples |= static_cast<uint32_t>(skipSamplesInfo[i]) << (i * BITS_PER_BYTE);
    }
    return skipSamples;
}

bool ShouldClearAudioDiscardForSkipPacket(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t sampleIndex,
    const MPEG4SampleHelper::SampleIndexView& currentSample, bool hasPlayableVideoTrack)
{
    const auto* skipSamplesInfo = IsValidTrack(track) ?
        track->sampleHelper->GetSkipSamplesInfo(sampleIndex) : nullptr;
    if (track == nullptr || track->codecParms.trackType != AUDIO_TYPE || track->sampleHelper == nullptr ||
        skipSamplesInfo == nullptr) {
        return false;
    }
    uint32_t skipSamples = GetSkipSamplesFromInfo(*skipSamplesInfo);
    FALSE_RETURN_V_NOLOG((skipSamples != 0 && currentSample.duration > 0), false);
    if (sampleIndex == 0 && skipSamples >= static_cast<uint64_t>(currentSample.duration) &&
        IsSingleEditShortTailAudio(track) && !hasPlayableVideoTrack) {
        return true;
    }
    if (sampleIndex == 0 && skipSamples < static_cast<uint64_t>(currentSample.duration)) {
        // FFmpeg mov_fix_index keeps an audio frame that straddles the edit-list
        // start (curr_cts < media_time < curr_cts + frame_duration) with skip_samples
        // side data instead of marking it DISCARD; the index build records such a
        // first frame with skipSamplesInfo whose skip count is below the frame
        // duration, so the DISCARD set by GetPacketSampleFlag must be cleared here.
        return true;
    }
    if (skipSamples >= static_cast<uint64_t>(currentSample.duration)) {
        return false;
    }
    return sampleIndex > 0;
}

void RemoveZeroChannelKeys(Meta& meta)
{
    // Aligned with FFmpeg ParseAudioTrackInfo: the count keys are exported only when
    // ch_layout.nb_channels > 0, while the layout keys are exported unconditionally.
    // For a zero-count track FFmpeg still derives the layout (mask lookup with a
    // GetDefaultChannelLayout(channels) fallback, e.g. MONO for channels=0) and keeps it, so
    // a declared count <= 0 drops only the count keys and keeps the existing layout keys.
    // AUDIO_OUTPUT_CHANNELS is dropped independently when it is 0 (the channel count may be
    // absent or positive); a declared count <= 0 drops it too because FFmpeg exports neither
    // count key for a zero-count track.
    int32_t channelCount = 0;
    const bool hasChannelCount = meta.Get<Tag::AUDIO_CHANNEL_COUNT>(channelCount);
    int32_t outputChannels = 0;
    const bool hasOutputChannels = meta.Get<Tag::AUDIO_OUTPUT_CHANNELS>(outputChannels);
    if (hasOutputChannels && outputChannels <= 0) {
        meta.Remove(Tag::AUDIO_OUTPUT_CHANNELS);
    }
    if (hasChannelCount && channelCount <= 0) {
        meta.Remove(Tag::AUDIO_CHANNEL_COUNT);
        meta.Remove(Tag::AUDIO_OUTPUT_CHANNELS);
    }
}

uint32_t GetPacketSampleFlag(const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t sampleIndex,
    const MPEG4SampleHelper::SampleIndexView& currentSample, bool hasPlayableVideoTrack)
{
    uint32_t flag = currentSample.flag;
    if (ShouldMarkAvcSampleKey(track, currentSample)) {
        flag |= static_cast<uint32_t>(Sample::SampleFlag::SYNC_FRAME);
    } else if (IsAvcVideoTrack(track)) {
        // FFmpeg always runs the H.264 parser for MP4 video tracks (AVSTREAM_PARSE_HEADERS set in
        // ff_mov_read_stsd_entries, regardless of track type). The parser derives key frames from
        // slice content (IDR or a low-ref-count I-slice) and overrides the container sync marks
        // (stss / absent stss), so a high-ref-count non-IDR I-slice stays non-sync even when the
        // container marks it as sync.
        flag &= ~static_cast<uint32_t>(Sample::SampleFlag::SYNC_FRAME);
    }
    if (sampleIndex == 0 && IsValidTrack(track) && track->codecParms.trackType == AUDIO_TYPE &&
        track->editListEntries.size() == 1 &&
        track->editListEntries.front().mediaTime > 0) {
        if (track->sampleHelper->mimeType_ == MimeType::AUDIO_MPEG &&
            !ShouldApplyMovEditTimelineOffset(track) && !HasEditStartDiscardAudioStts(track)) {
            flag &= ~static_cast<uint32_t>(Sample::SampleFlag::DISCARD);
        } else {
            flag |= static_cast<uint32_t>(Sample::SampleFlag::DISCARD);
        }
    }
    if (ShouldClearAudioDiscardForSkipPacket(track, sampleIndex, currentSample, hasPlayableVideoTrack)) {
        flag &= ~static_cast<uint32_t>(Sample::SampleFlag::DISCARD);
    }
    if (IsValidTrack(track) && track->codecParms.trackType == AUDIO_TYPE &&
        ShouldApplyMovEditTimelineOffset(track) && sampleIndex + 1 == track->sampleHelper->GetSampleCount()) {
        flag &= ~static_cast<uint32_t>(Sample::SampleFlag::DISCARD);
    }
    return flag;
}

// LCOV_EXCL_START
bool GetMovEditTimelineOffsetTicks(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    int32_t trackTimeScale, int32_t movieTimeScale, int64_t& timeOffset)
{
    timeOffset = 0;
    FALSE_RETURN_V_NOLOG(track != nullptr && !(track->editListEntries.empty()) && trackTimeScale > 0, true);
    FALSE_RETURN_V_NOLOG(movieTimeScale > 0, false);

    int64_t emptyDuration = 0;
    int64_t startTime = 0;
    bool foundStart = false;
    // Translate edit-list empty edit plus media start into a track-time timeline offset.
    for (size_t i = 0; i < track->editListEntries.size(); ++i) {
        const auto& edit = track->editListEntries[i];
        if (i == 0 && edit.mediaTime == -1) {
            FALSE_RETURN_V_NOLOG(
                ConvertTimeScale(edit.duration, trackTimeScale, movieTimeScale, &emptyDuration) == Status::OK, false);
            continue;
        }
        if (!foundStart && edit.mediaTime >= 0) {
            startTime = edit.mediaTime;
            foundStart = true;
        }
    }
    FALSE_RETURN_V_NOLOG(SafeSubInt64(startTime, emptyDuration, timeOffset), false);
    return true;
}
// LCOV_EXCL_STOP

bool ShouldApplyMovEditTimelineOffset(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    if (track == nullptr || track->codecParms.trackType != AUDIO_TYPE || track->sampleHelper == nullptr ||
        track->editListEntries.empty()) {
        return false;
    }
    int64_t rawDuration = track->sampleHelper->GetRawTotalDuration();
    return rawDuration > 0 && track->editListEntries.front().mediaTime > rawDuration;
}

// LCOV_EXCL_START
bool GetRawAudioDtsTicks(std::unordered_map<uint32_t, std::vector<int64_t>>& rawDtsPrefix,
    const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t sampleIndex, int64_t& rawDts)
{
    FALSE_RETURN_V_NOLOG(IsValidTrack(track), false);
    uint32_t trackIndex = track->trackIndex;
    auto iter = rawDtsPrefix.find(trackIndex);
    if (iter == rawDtsPrefix.end()) {
        size_t sampleCount = track->sampleHelper->GetSampleCount();
        std::vector<int64_t> prefix(sampleCount + 1, 0);
        // Prefix sums keep raw decode timestamps available in O(1) without repeated scans.
        for (uint32_t i = 0; i < sampleCount; ++i) {
            uint32_t duration = 0;
            FALSE_RETURN_V_NOLOG(track->sampleHelper->GetSampleDuration(i, duration) == Status::OK &&
                SafeAddInt64(prefix[i], static_cast<int64_t>(duration), prefix[i + 1]), false);
        }
        iter = rawDtsPrefix.emplace(trackIndex, std::move(prefix)).first;
    }
    FALSE_RETURN_V_NOLOG(sampleIndex < iter->second.size(), false);
    rawDts = iter->second[sampleIndex];
    return true;
}
// LCOV_EXCL_STOP

Status SetPacketTimelineUs(const ReadSamplePacketContext& context, int64_t& dts, ReadSamplePacketAttr& attr)
{
    const auto& track = context.track;
    uint32_t sampleIndex = context.sampleIndex;
    const auto& currentSample = context.currentSample;
    int64_t timelineOffset = 0;
    if (ShouldApplyMovEditTimelineOffset(track)) {
        FALSE_RETURN_V_MSG_D(GetMovEditTimelineOffsetTicks(track, context.trackTimeScale, context.movieTimeScale,
            timelineOffset),
            Status::ERROR_INVALID_DATA, "Get MOV edit-list time offset failed");
    }
    int64_t pts = 0;
    FALSE_RETURN_V_MSG_D(SafeSubInt64(currentSample.pts, timelineOffset, pts),
        Status::ERROR_INVALID_DATA, "Calculate packet pts failed");
    FALSE_RETURN_V_MSG_D(SafeSubInt64(currentSample.dts, timelineOffset, dts),
        Status::ERROR_INVALID_DATA, "Calculate packet dts failed");
    if (ShouldApplyMovEditTimelineOffset(track)) {
        // For edit lists beyond raw media duration, packet PTS/DTS follows the raw decode timeline.
        int64_t rawDts = 0;
        FALSE_RETURN_V_MSG_D(GetRawAudioDtsTicks(context.rawDtsPrefix, track, sampleIndex, rawDts),
            Status::ERROR_INVALID_DATA, "Get raw audio dts failed");
        FALSE_RETURN_V_MSG_D(SafeSubInt64(rawDts, timelineOffset, pts),
            Status::ERROR_INVALID_DATA, "Calculate raw packet pts failed");
        FALSE_RETURN_V_MSG_D(SafeSubInt64(rawDts, timelineOffset, dts),
            Status::ERROR_INVALID_DATA, "Calculate raw packet dts failed");
    }
    FALSE_RETURN_V_MSG_D(RescaleTrackTimeToUsRoundNearest(pts, context.trackTimeScale, attr.ptsUs) == Status::OK,
        Status::ERROR_INVALID_DATA, "Convert pts to read sample packet us failed");
    FALSE_RETURN_V_MSG_D(RescaleTrackTimeToUsRoundNearest(dts, context.trackTimeScale, attr.dtsUs) == Status::OK,
        Status::ERROR_INVALID_DATA, "Convert dts to read sample packet us failed");
    return Status::OK;
}

bool UpdatePacketDurationUs(const ReadSamplePacketContext& context, ReadSamplePacketAttr& attr)
{
    const auto& track = context.track;
    uint32_t sampleIndex = context.sampleIndex;
    int32_t trackTimeScale = context.trackTimeScale;
    const auto& currentSample = context.currentSample;
    // Duration sources are ordered from container-specific corrections to generic sample-table fallback.
    bool hasDuration = GetSingleEditShortTailAudioDurationUs(context, attr.durationUs) ||
        GetMpegAudioFrameDurationUs(context, attr.durationUs) ||
        GetEditedAudioTailDurationUs(context, attr.durationUs) ||
        GetTimedMetaTailDurationUs(track, sampleIndex, attr.durationUs) ||
        GetVideoTailDurationUs(context, attr.durationUs) ||
        GetPacketDurationUs(context, attr.durationUs);
    if (!hasDuration && NeedsCttsFrameRateDuration(track)) {
        hasDuration = GetCttsFrameRateDurationUs(context.mediaInfo, track->trackIndex, trackTimeScale,
            attr.durationUs);
    }
    if (!hasDuration) {
        hasDuration = RescaleTrackTimeToUsRoundNearest(currentSample.duration, trackTimeScale, attr.durationUs) ==
            Status::OK;
    }
    // FFmpeg mov_finalize_packet closes the last AAC packet against the stream end: when a
    // trailing-zero STTS delta leaves the last sample's dts at or past st->duration, the native
    // duration stays 0, then compute_pkt_fields backfills the AAC frame size (av_get_audio_frame_duration)
    // only when the stream-info probe opened the AAC decoder (avctx->frame_size == 1024).
    // NormalizeAudioAttributes mirrors that probe window: it removes AUDIO_SAMPLE_PER_FRAME for
    // tracks the interleaved probe never reached, and
    // keeps it for reached tracks, so GetAacFrameDurationUs itself is the probe gate here.
    if (attr.durationUs == 0 && GetAacFrameDurationUs(context, attr.durationUs)) {
        hasDuration = true;
    }
    return hasDuration;
}

void UpdateMovEditTailDurationUs(const ReadSamplePacketContext& context, int64_t dts, ReadSamplePacketAttr& attr)
{
    const auto& track = context.track;
    if (!ShouldApplyMovEditTimelineOffset(track) ||
        context.sampleIndex + 1 != track->sampleHelper->GetSampleCount()) {
        return;
    }
    int64_t streamDuration = GetEffectiveStreamDurationTicks(track, context.trackTimeScale, context.movieTimeScale);
    int64_t duration = streamDuration - dts;
    if (duration > 0) {
        (void)RescaleTrackTimeToUsRoundNearest(duration, context.trackTimeScale, attr.durationUs);
    }
}

Status BuildReadSamplePacketAttr(const ReadSamplePacketContext& context, ReadSamplePacketAttr& attr)
{
    const auto& track = context.track;
    FALSE_RETURN_V_NOLOG(IsValidTrack(track), Status::ERROR_NULL_POINTER);
    FALSE_RETURN_V_NOLOG(!track->sampleHelper->IsSampleIndexEmpty() &&
        context.sampleIndex < track->sampleHelper->GetSampleCount(), Status::ERROR_INVALID_PARAMETER);
    int64_t dts = 0;
    FALSE_RETURN_V_MSG_D(SetPacketTimelineUs(context, dts, attr) == Status::OK,
        Status::ERROR_INVALID_DATA, "Set read sample packet timeline failed");
    FALSE_RETURN_V_MSG_D(UpdatePacketDurationUs(context, attr),
        Status::ERROR_INVALID_DATA, "Set read sample packet duration failed");
    UpdateMovEditTailDurationUs(context, dts, attr);
    UpdateWebVttFinalPacketDurationFromMedia(context.mediaInfo, track, context.sampleIndex, attr);

    attr.flag = GetPacketSampleFlag(track, context.sampleIndex, context.currentSample,
        context.hasPlayableVideoTrack);
    const auto* skipSamplesInfo = IsValidTrack(track) ?
        track->sampleHelper->GetSkipSamplesInfo(context.sampleIndex) : nullptr;
    if (skipSamplesInfo != nullptr && !skipSamplesInfo->empty()) {
        attr.skipSamplesInfo = *skipSamplesInfo;
    }
    return Status::OK;
}

bool HasPlayableVideoTrack(const std::shared_ptr<MPEG4AtomParser::Track>& firstTrack)
{
    for (auto track = firstTrack; track != nullptr; track = track->next) {
        if (track->codecParms.trackType == VIDEO_TYPE && track->sampleHelper != nullptr &&
            !track->sampleHelper->IsSampleIndexEmpty()) {
            return true;
        }
    }
    return false;
}

Status MPEG4DemuxerPlugin::BuildTrackSamplePacketAttr(
    const std::shared_ptr<MPEG4AtomParser::Track>& track,
    const MPEG4SampleHelper::SampleIndexView& sampleView, uint32_t sampleIndex, ReadSamplePacketAttr& attr)
{
    FALSE_RETURN_V_NOLOG(track != nullptr, Status::ERROR_NULL_POINTER);
    ReadSamplePacketContext context { mediaInfo_, track, sampleView, rawDtsPrefix_, sampleIndex,
        track->timeScale, movieTimeScale_, HasPlayableVideoTrack(firstTrack_) };
    return BuildReadSamplePacketAttr(context, attr);
}

bool CheckSeekTimeInFileDuration(const MediaInfo& mediaInfo, int64_t seekTime)
{
    int64_t fileDuration = 0;
    FALSE_RETURN_V_NOLOG(mediaInfo.general.Get<Tag::MEDIA_DURATION>(fileDuration) && fileDuration > 0, true);
    int64_t fileDurationMs = fileDuration / MS_TO_US; // MEDIA_DURATION is us, seekTime is ms.
    if (seekTime > fileDurationMs) {
        MEDIA_LOG_D("Seek time exceeds duration: seekTimeMs=" PUBLIC_LOG_D64 ", durationMs=" PUBLIC_LOG_D64,
            seekTime, fileDurationMs);
        return false;
    }
    return true;
}


enum AtomLevel {
    LEVEL_0 = 0,
    LEVEL_1 = 1,
    LEVEL_2 = 2,
    LEVEL_3 = 3,
    LEVEL_4 = 4,
    LEVEL_DEFAULT = -1
};

struct AtomInfo {
    uint64_t size = 0;
    uint32_t type = 0;
};

struct MoovInfo {
    bool found = false;
    int64_t endOffset = -1;
    int64_t offset = -1;
};

namespace {
std::mutex g_mtx;

int Sniff(const std::string& pluginName, std::shared_ptr<DataSource> dataSource);

Status RegisterMpeg4Plugin(const std::shared_ptr<Register>& reg);

static const std::vector<TrackType> g_streamMediaTypeVec = {
    AUDIO_TYPE,
    VIDEO_TYPE,
    SUBTITLE_TYPE,
    TIMEDMETA_TYPE,
    AUXILIARY_TYPE,
};

bool IsSupportedTrackType(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    return (std::find(g_streamMediaTypeVec.cbegin(), g_streamMediaTypeVec.cend(),
        track->codecParms.trackType) != g_streamMediaTypeVec.cend());
}

bool IsSupportedTrack(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    FALSE_RETURN_V_NOLOG(track != nullptr, false);
    if (!IsSupportedTrackType(track)) {
        return false;
    }
    if (track->codecParms.trackType == VIDEO_TYPE) {
        FALSE_RETURN_V_NOLOG(track->sampleHelper != nullptr && !IsImageMimeType(track->sampleHelper->mimeType_),
            false);
    }
    return true;
}
} // namespace

std::atomic<int> MPEG4DemuxerPlugin::readatIndex_ = 0;

MPEG4DemuxerPlugin::MPEG4DemuxerPlugin(std::string name)
    : DemuxerPlugin(std::move(name)),
      firstTrack_(nullptr),
      lastTrack_(nullptr),
      seekable_(Seekable::SEEKABLE),
      selectedTrackIds_()
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
#ifdef BUILD_ENG_VERSION
    std::string dumpModeStr = OHOS::system::GetParameter("Mpeg4DemuxerPlugin.dump", "0");
    dumpState_.mode = static_cast<DumpMode>(strtoul(dumpModeStr.c_str(), nullptr, 2)); // 2 is binary
    MEDIA_LOG_D("Dump mode = %s(%lu)", dumpModeStr.c_str(), dumpState_.mode);
#endif
}

MPEG4DemuxerPlugin::~MPEG4DemuxerPlugin()
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    ResetMpegAudioParserStates(*this);
    avReadPacketStopState_.store(AVReadPacketStopState::TRUE, std::memory_order_release);
    ReleaseReadLoop();
    ResetReadLogStates();

    streamParsers_ = nullptr;
    firstTrack_ = nullptr;
    lastTrack_ = nullptr;
    userformat_ = nullptr;
    dataSource_ = nullptr;
    dataReader_ = nullptr;
    {
        // Every writer of selectedTrackIds_ holds readConfigMutex_, so the destructor keeps that
        // invariant instead of clearing the vector behind a concurrent read.
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        ClearSelectedTracks();
    }
    trackMtx_.clear();
    fragmentEntry_.clear();
    firstFrameMap_.clear();
    cacheSamples_.clear();
    pendingWebVttSamples_.clear();
    rawDtsPrefix_.clear();
    avTrackIds_.clear();
    trackDfxInfoMap_.clear();
    inited_ = false;
    readModeFlags_.store(0, std::memory_order_release);
}

bool MPEG4DemuxerPlugin::IsValidBuffer(const std::shared_ptr<AVBuffer>& outBuffer, bool replaceMemory)
{
    bool outBufferValid = outBuffer != nullptr && outBuffer->meta_ != nullptr;
    FALSE_RETURN_V_NOLOG(!replaceMemory, outBufferValid);
    return outBufferValid && outBuffer->memory_ != nullptr &&
        outBuffer->memory_->GetCapacity() >= 0 && outBuffer->memory_->GetAddr() != nullptr;
}

// LCOV_EXCL_START
void MPEG4DemuxerPlugin::Dump(const DumpParam &dumpParam)
{
    std::string path;
    switch (dumpParam.mode) {
        case DumpMode::DUMP_READAT_INPUT:
            path = "Readat_index." + std::to_string(dumpParam.index) + "_offset." +
                std::to_string(dumpParam.offset) + "_size." + std::to_string(dumpParam.size);
            break;
        case DumpMode::DUMP_AVPACKET_OUTPUT:
            path = "AVPacket_index." + std::to_string(dumpParam.index) + "_track." +
                std::to_string(dumpParam.trackId) + "_pts." + std::to_string(dumpParam.pts) + "_pos." +
                std::to_string(dumpParam.pos);
            break;
        case DumpMode::DUMP_AVBUFFER_OUTPUT:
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
// LCOV_EXCL_STOP

void MPEG4DemuxerPlugin::ReleaseReferenceParserState()
{
    // Detach the state under the lock and destroy the old objects after unlocking: the parser and the
    // containers own external destructors (the .so loader) and must not run inside the critical section.
    std::shared_ptr<ReferenceParserManager> oldParser;
    std::shared_ptr<MPEG4AtomParser::Track> oldTrack;
    std::vector<uint32_t> oldPtsOrder;
    std::vector<uint32_t> oldSyncSamples;
    std::list<uint32_t> oldProcessingSyncSamples;
    {
        std::unique_lock<std::shared_mutex> lock(refStateMutex_);
        oldParser = std::move(referenceParser_);
        oldTrack = std::move(trackOfRefParser_);
        oldPtsOrder = std::move(refPtsOrder_);
        oldSyncSamples = std::move(syncSamplesIndex_);
        oldProcessingSyncSamples = std::move(processingSyncSamplesIndex_);
        isInit_ = false;
        refPrepareAttempted_ = false;
        refPrepareStatus_ = Status::OK;
        refPtsOrderReady_ = false;
        refParserTrackIdx_ = -1;
        refParserStartTime_ = -1;
        refParserPendingSeekMsTime_ = -1;
        refParserCurGopId_ = 0;
        refParserIsForward_ = true;
        refParserTerminalError_.store(false, std::memory_order_release);
        mimeTypeOfVideoStream_ = MimeType::INVALID_TYPE;
        startPts_ = 0;
        updatePosIsForward_ = true;
        isSdtpExist_ = false;
        refParserState_.store(true, std::memory_order_release);
    }
}

void MPEG4DemuxerPlugin::ResetParam()
{
    ReleaseReadLoop();
    ResetReadLogStates();
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        InvalidateTrackCachesLocked(true, true);
        ClearSelectedTracks();
        trackMtx_.clear();
    }
    firstTrack_.reset();
    lastTrack_.reset();
    fragmentEntry_.clear();
    streamParsers_.reset();
    dataSource_.reset();
    readCache_->Invalidate();
    dataReader_.reset();
    userformat_.reset();
    firstFrameMap_.clear();
    avTrackIds_.clear();
    trackDfxInfoMap_.clear();
    cacheSamples_.clear();
    pendingWebVttSamples_.clear();
    ResetMpegAudioParserStates(*this);
    rawDtsPrefix_.clear();
    ReleaseReferenceParserState();
    
    containerFormat_.hasMoofBox = false;
    containerFormat_.isIsom = false;
    containerFormat_.hasQtBrand = false;
    readToEnd_ = false;
    currentFragment_ = 0;
    minElstInitEmptyEdit_ = INT64_MAX;
    relativeEndPts_ = 0;
    
    mediaInfo_ = MediaInfo();
    movieTimeScale_ = 1;
    readatIndex_ = 0;
    dumpState_.avpacketIndex = 0;
    inited_ = false;
    readModeFlags_.store(0, std::memory_order_release);
    readLoopStatus_.store(Status::OK, std::memory_order_release);
}

Status MPEG4DemuxerPlugin::Reset()
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    ResetParam();
    return Status::OK;
}

Status MPEG4DemuxerPlugin::SeekToKeyFrame(int32_t trackId, int64_t seekTime,
    SeekMode mode, int64_t& realSeekTime, uint32_t timeoutMs)
{
    (void)trackId;
    (void)seekTime;
    (void)mode;
    (void)realSeekTime;
    (void)timeoutMs;
    MEDIA_LOG_D("SeekToKeyFrame is not supported for MPEG4");
    return Status::ERROR_INVALID_PARAMETER;
}

Status MPEG4DemuxerPlugin::Flush()
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    ReleaseReadLoop();
    ResetReadLogStates();
    readCache_->Invalidate();
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        InvalidateTrackCachesLocked(false, false);
    }
    MEDIA_LOG_I("Flush result: ret=0");
    return Status::OK;
}

void MPEG4DemuxerPlugin::InitBaseInfoByAtomParser(std::shared_ptr<MPEG4AtomParser> parser)
{
    mediaInfo_ = parser->GetMediaInfo();
    containerFormat_.isIsom = parser->IsIsom();
    containerFormat_.hasQtBrand = parser->HasCompatibleBrand(static_cast<uint32_t>(FourccType("qt  ")));
    movieTimeScale_ = parser->GetMovieTimeScale();
    firstTrack_ = parser->GetFirstTrack();
    userformat_ = parser->GetUserFormat();
    containerFormat_.hasMoofBox = parser->GetHasMoof();
    fragmentEntry_.clear();
    parser->GetFragmentEntry(fragmentEntry_);
    mediaInfo_.general.Set<Tag::MEDIA_TRACK_COUNT>(CountTracks());
    // Estimate r_frame_rate like FFmpeg ff_rfps_calculate from the first 100 sample timestamps;
    // packet durations for H.264/HEVC video derive from this rate (compute_frame_duration).
    for (auto track = firstTrack_; track != nullptr; track = track->next) {
        CalculateTrackRFrameRate(track);
    }
}

void MPEG4DemuxerPlugin::InitDrmInfoCacheByAtomParser(std::shared_ptr<MPEG4AtomParser> parser)
{
    std::lock_guard<std::mutex> drmLock(cachedDrmInfoMutex_);
    cachedDrmInfo_.clear();
    const auto& psshList = parser->GetPsshList();
    for (const auto& pssh : psshList) {
        if (pssh.uuidLen == PSSH_UUID_SIZE) {
            std::stringstream ss;
            for (uint32_t i = 0; i < pssh.uuidLen; ++i) {
                ss << std::hex << std::setfill('0') << std::setw(HEX_CHARS_PER_BYTE)
                << static_cast<int32_t>(pssh.uuid[i]);
            }
            //ss.str() is uuid
            cachedDrmInfo_.emplace(ss.str(), pssh.psshData);
        }
    }
    drmInfoCached_.store(!cachedDrmInfo_.empty());
}

Status MPEG4DemuxerPlugin::PrepareTrackMetadata()
{
    if (firstTrack_ == nullptr) {
        // FFmpeg accepts a valid MP4 container without tracks and exposes an empty track list.
        return Status::OK;
    }
    InitStreamParsers();
    GetMediaInfo();
    if (avTrackIds_.empty()) {
        // A track without playable AV samples does not require first-frame codec parameters.
        return Status::OK;
    }
    Status ret = ConvertElstTimescaleToMs();
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "ConvertElstTimescaleToMs failed");
    if (HasCodecParameters() != Status::OK) {
        ResetParam();
        return Status::ERROR_NOT_ENOUGH_DATA;
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::SetDataSource(const std::shared_ptr<DataSource>& source,
    const std::shared_ptr<Media::Meta>& configs)
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    FALSE_RETURN_V_MSG_E(!inited_, Status::ERROR_WRONG_STATE, "Already initialized");
    FALSE_RETURN_V_MSG_E(source != nullptr, Status::ERROR_INVALID_PARAMETER, "DataSource is nullptr");
    outOfLimit_ = false;

    seekable_ = source->IsDash() ? Seekable::UNSEEKABLE : source->GetSeekable();
    uint64_t fileSize = UINT64_MAX;
    if (seekable_ == Seekable::SEEKABLE) {
        uint64_t sourceSize = 0;
        if (source->GetSize(sourceSize) == Status::OK) {
            fileSize = sourceSize;
        }
    }
    MEDIA_LOG_I("FileSize: " PUBLIC_LOG_U64 ", seekable: " PUBLIC_LOG_D32,
        fileSize, static_cast<int32_t>(seekable_));
    dataSource_ = source;
    readCache_->SetDataSource(source);
    demuxerMode_ = Plugins::DemuxerMode::FULL_PARSE;
    if (configs != nullptr) {
        static_cast<void>(configs->Get<Tag::MEDIA_DEMUXER_MODE>(demuxerMode_));
    }
    auto atomParser = std::make_shared<MPEG4AtomParser>();
    if (atomParser == nullptr) {
        LogOpenFailed("DATA_SOURCE", Status::ERROR_NO_MEMORY, Status::ERROR_NO_MEMORY);
        return Status::ERROR_NO_MEMORY;
    }
    const Status ret = ParseOpenHeader(source, atomParser);
    FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);

    InitBaseInfoByAtomParser(atomParser);
    InitDrmInfoCacheByAtomParser(atomParser);
    const Status metadataRet = PrepareTrackMetadata();
    if (metadataRet != Status::OK) {
        const char* stage = metadataRet == Status::ERROR_NOT_ENOUGH_DATA ? "CODEC_CONFIG" : "TRACK_METADATA";
        LogOpenFailed(stage, metadataRet, metadataRet);
        return metadataRet;
    }

    cachelimitSize_.store(DEFAULT_CACHE_LIMIT, std::memory_order_relaxed);
    inited_ = true;
    return Status::OK;
}

Status MPEG4DemuxerPlugin::ParseOpenHeader(const std::shared_ptr<DataSource>& source,
    const std::shared_ptr<MPEG4AtomParser>& atomParser)
{
    auto id = HiviewDFX::XCollie::GetInstance().SetTimer("av_codec::demuxer_setdatasource", SETTIMER_TIMEOUT,
        nullptr, nullptr, HiviewDFX::XCOLLIE_FLAG_LOG);
    const Status ret = atomParser->MPEG4ParseHeader(
        source, seekable_, readTimeoutMs_.load(std::memory_order_acquire), demuxerMode_);
    atomParser->NotifyInitializationCompleted();
    HiviewDFX::XCollie::GetInstance().CancelTimer(id);
    if (ret == Status::ERROR_MPEG4_DEMUXER_UNSUPPORTED_FORMAT) {
        LogOpenFailed("BOX_PARSE", ret, ret);
        return ret;
    }
    if (ret != Status::OK) {
        LogOpenFailed("BOX_PARSE", ret, Status::ERROR_UNKNOWN);
        return Status::ERROR_UNKNOWN;
    }
    return Status::OK;
}

bool MPEG4DemuxerPlugin::FirstFrameValid(uint32_t trackIndex)
{
    return firstFrameMap_.count(trackIndex) > 0 && firstFrameMap_[trackIndex] != nullptr;
}

Status MPEG4DemuxerPlugin::ConvertElstTimescaleToMs()
{
    auto track = firstTrack_;
    if (track == nullptr) {
        return Status::OK;
    }
    int32_t fileTimeScale = movieTimeScale_;
    FALSE_RETURN_V_MSG_D(fileTimeScale > 0, Status::ERROR_INVALID_DATA, "Get mvhd timescale failed");
    int32_t trackTimeScale;
    for (uint32_t trackIndex = 0; track != nullptr; ++trackIndex) {
        if (track->codecParms.trackType == VIDEO_TYPE &&
            (track->sampleHelper == nullptr || IsImageMimeType(track->sampleHelper->mimeType_))) {
            MEDIA_LOG_D("Skip cover track " PUBLIC_LOG_U32, trackIndex);
            track = track->next;
            continue;
        }
        trackTimeScale = track->timeScale;
        if (trackTimeScale > 0) {
            int64_t tempEmptyEdit = 0;
            FALSE_RETURN_V_MSG_D(
                ConvertTimeScale(track->elstInitEmptyEdit, 1000LL, fileTimeScale, &tempEmptyEdit) == Status::OK,
                Status::ERROR_INVALID_PARAMETER, "mul overflow");
            track->elstInitEmptyEdit = tempEmptyEdit;
        } else {
            MEDIA_LOG_D("Get mdhd timescale failed");
            return Status::ERROR_INVALID_PARAMETER;
        }
        track = track->next;
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::HasCodecParameters()
{
    int32_t param;
    int32_t trackCount;
    auto track = firstTrack_;
    FALSE_RETURN_V_MSG_D(mediaInfo_.general.Get<Tag::MEDIA_TRACK_COUNT>(trackCount), Status::ERROR_INVALID_DATA,
        "GetData is failed");
    FALSE_RETURN_V_MSG_D(trackCount == static_cast<int32_t>(mediaInfo_.tracks.size()), Status::ERROR_INVALID_DATA,
        "mediaInfo is error");

    for (int32_t trackIndex = 0; trackIndex < trackCount; ++trackIndex) {
        FALSE_RETURN_V_MSG_D(track != nullptr, Status::ERROR_NULL_POINTER, "track is nullptr");
        Meta &format = mediaInfo_.tracks[trackIndex];
        std::string mime;
        FALSE_RETURN_V_MSG_D(format.Get<Tag::MIME_TYPE>(mime), Status::ERROR_INVALID_DATA,
            "Get mime type failed");
        bool flag = !HaveValidParser(mime) || (HaveValidParser(mime) && streamParsers_ != nullptr);
        if (IsAudioType(*track)) {
            // FFmpeg ParseAudioTrackInfo exports channel_count only when ch_layout.nb_channels > 0;
            // a sample entry declaring channelcount == 0 leaves the key absent, so do not require
            // it here either; AUDIO_SAMPLE_RATE stays mandatory.
            bool channelCountRequired = track->audioSampleEntryChannelCount > 0;
            FALSE_RETURN_V_MSG_D(!channelCountRequired || format.Get<Tag::AUDIO_CHANNEL_COUNT>(param),
                Status::ERROR_INVALID_DATA, "unspecified channel_count");
            FALSE_RETURN_V_MSG_D(format.Get<Tag::AUDIO_SAMPLE_RATE>(param), Status::ERROR_INVALID_DATA,
                "unspecified sample_rate");
        } else if (IsVideoType(*track)) {
            FALSE_RETURN_V_MSG_D(flag && format.Get<Tag::VIDEO_WIDTH>(param), Status::ERROR_INVALID_DATA,
                "unspecified width");
            FALSE_RETURN_V_MSG_D(flag && format.Get<Tag::VIDEO_HEIGHT>(param), Status::ERROR_INVALID_DATA,
                "unspecified height");
        }
        track = track->next;
    }
    return Status::OK;
}

void MPEG4DemuxerPlugin::InitStreamParsers()
{
    auto track = firstTrack_;
    FALSE_RETURN_MSG_D(track != nullptr, "track is nullptr");
    streamParsers_ = std::make_shared<MultiStreamParserManager>();
    for (uint32_t trackIndex = 0; track != nullptr; ++trackIndex) {
        std::string mime;
        mediaInfo_.tracks[trackIndex].Get<Tag::MIME_TYPE>(mime);
        if (HaveValidParser(mime) && streamParsers_ != nullptr) {
            Status ret = streamParsers_->Create(trackIndex, g_streamParserMap.at(mime));
            if (ret != Status::OK) {
                MEDIA_LOG_D("Init parser failed, track " PUBLIC_LOG_U32 ", ret=" PUBLIC_LOG_D32,
                    trackIndex, static_cast<int32_t>(ret));
            } else {
                MEDIA_LOG_D("Track " PUBLIC_LOG_D32 " will be converted", trackIndex);
            }
        }
        track = track->next;
    }
}

void MPEG4DemuxerPlugin::GetAVTrackIds()
{
    avTrackIds_.clear();
    auto track = firstTrack_;
    while (track) {
        if ((IsAudioType(*track) || IsVideoType(*track))
            && !track->sampleHelper->IsSampleIndexEmpty()) {
            avTrackIds_.emplace_back(track->trackIndex);
            if (seekable_ == Seekable::UNSEEKABLE) {
                trackMtx_[track->trackIndex] = std::make_shared<std::mutex>();
            }
        }
        track = track->next;
    }
}

Status MPEG4DemuxerPlugin::ParseAVFirstFrames()
{
    int32_t trackCount;
    FALSE_RETURN_V_MSG_D(mediaInfo_.general.Get<Tag::MEDIA_TRACK_COUNT>(trackCount), Status::ERROR_INVALID_DATA,
        "Get track count failed");
    GetAVTrackIds();
    for (const auto& avTrackId : avTrackIds_) {
        Status ret = ParseAVFirstFrameForTrack(avTrackId);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Parse AV first frame failed");
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::ParseAVFirstFrameForTrack(uint32_t trackId)
{
    auto currentTrack = FindTrackById(trackId);
    FALSE_RETURN_V_MSG_D(currentTrack != nullptr, Status::ERROR_NULL_POINTER, "Track is nullptr");
    FALSE_RETURN_V_MSG_D(!isInterruptNeeded_.load(), Status::ERROR_WRONG_STATE, "ParseAVFirstFrames interrupt");
    const uint32_t originalSampleIndex = currentTrack->currentSampleIndex;
    auto mpeg4Sample = std::make_shared<MPEG4Sample>();
    FALSE_RETURN_V_MSG_D(mpeg4Sample != nullptr, Status::ERROR_NO_MEMORY, "Failed to allocate mpeg4Sample");
    mpeg4Sample->trackId = trackId;

    Status ret = Status::OK;
    if (IsAudioType(*currentTrack) && seekable_ == Seekable::SEEKABLE) {
        bool sampleReady = false;
        ret = ReadAudioMetadataProbeSample(currentTrack, trackId, mpeg4Sample, sampleReady);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Read AAC metadata probe sample failed");
        if (!sampleReady) {
            // No playable sample: the implicit-SBR decision still belongs to the leading access units.
            ProbeAacInbandSbrWindow(currentTrack, trackId, 0, false);
            return Status::OK;
        }
    } else {
        // 保持视频及不可 seek 音频的原有首帧读取路径。
        ret = GetSeekableVideoOrUnseekableFirstFrame(currentTrack, trackId, mpeg4Sample, originalSampleIndex);
        FALSE_RETURN_V_MSG_D(ret == Status::OK && mpeg4Sample->sample != nullptr &&
            mpeg4Sample->sample->data != nullptr, Status::OK, "Failed to get first frame for track:"
            PUBLIC_LOG_U32, trackId);
    }

    FALSE_RETURN_V_MSG_D(ProcessVideoFirstFrame(currentTrack, trackId, mpeg4Sample), Status::OK,
        "ConvertExtraDataToAnnexb failed in track:" PUBLIC_LOG_U32, trackId);
    if (IsAudioType(*currentTrack)) {
        auto audioParser = std::make_shared<MPEG4AudioParser>();
        FALSE_RETURN_V_MSG_D(audioParser != nullptr, Status::ERROR_NO_MEMORY, "Failed create audioParser");
        ret = audioParser->ParseAudioFrame(mpeg4Sample->sample->data.get(), mpeg4Sample->sample->size,
            currentTrack->sampleHelper->mimeType_, trackId, mediaInfo_);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, Status::OK, "Parse audio failed in track:"
            PUBLIC_LOG_U32, trackId);
        ProbeAacInbandSbrWindow(currentTrack, trackId, mpeg4Sample->sampleIndex, true);
    }
    if (seekable_ == Seekable::SEEKABLE) {
        currentTrack->currentSampleIndex = originalSampleIndex;
        if (currentTrack->sampleHelper != nullptr &&
            currentTrack->sampleHelper->mimeType_ == MimeType::AUDIO_MPEG) {
            ClearTrackCache(trackId);
            ResetMpegAudioParserTrack(*this, trackId);
        }
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::GetSeekableVideoOrUnseekableFirstFrame(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t trackId,
    std::shared_ptr<MPEG4Sample>& mpeg4Sample, uint32_t originalSampleIndex)
{
    // Seekable video probes the first stss sync sample; the unseekable branch intentionally
    // passes through GetSampleBySeekableStatus, whose GetUnseekableSample caches the read frame
    // so the following ReadSample consumes it from the cache queue (no cursor restore needed).
    // Unseekable sources cannot jump to an stss sync sample, so probing sample 0 matches FFmpeg's
    // sequential first-packet read for non-seekable streams.
    if (track != nullptr && seekable_ == Seekable::SEEKABLE && IsVideoType(*track)) {
        // Aligned with FFmpeg ParseVideoFirstFramesFull: the metadata-probe frame is the first stss
        // sync sample; sample 0 is kept when stss is absent/empty or out of range.
        track->currentSampleIndex = GetFirstSyncSampleIndex(track);
    }
    // FindTrackById returns the same Track instance held by this function (shared_ptr from the
    // track list), so the cursor set above is visible to GetSeekableSample's internal lookup.
    Status ret = GetSampleBySeekableStatus(trackId, mpeg4Sample, nullptr);
    // GetSeekableSample reads the sample without advancing currentSampleIndex or the read cursor
    // (those happen in FinalizeReadSample for delivered packets), so restoring the index alone
    // fully rewinds the probe; ReadSampleData itself has no track-state side effects, and a
    // non-OK probe result also leaves the cursor restored, so ReadSample resumes at sample 0.
    if (track != nullptr && seekable_ == Seekable::SEEKABLE) {
        // Restore the cursor immediately so early-return failure paths never leave the stss probe
        // index; ReadSample must start from the first sample, matching FFmpeg cached-packet order.
        track->currentSampleIndex = originalSampleIndex;
    }
    return ret;
}

uint32_t MPEG4DemuxerPlugin::GetFirstSyncSampleIndex(
    const std::shared_ptr<MPEG4AtomParser::Track>& track) const
{
    if (track == nullptr || track->sampleHelper == nullptr) {
        return 0;
    }
    const auto& syncSamples = track->sampleHelper->GetSyncSamplesIndexFromStssEntry();
    const uint32_t sampleCount = static_cast<uint32_t>(track->sampleHelper->GetSampleCount());
    // stssEntry_ is already 0-based: ParseStss/AppendStssEntry store sampleNumber - 1, so the
    // entries returned here are zero-based sample indexes aligned with currentSampleIndex.
    // Aligned with FFmpeg ParseVideoFirstFramesFull / Mp4CheckKeyFrame: probe the first stss sync
    // sample; keyframe_absent (absent/empty stss) and an out-of-range first entry (dropped by
    // FinalizeSampleTables) keep the first sample, matching mov_build_index video fallback.
    if (syncSamples.empty() || syncSamples[0] >= sampleCount) {
        return 0;
    }
    return syncSamples[0];
}

Status MPEG4DemuxerPlugin::ReadAudioMetadataProbeSample(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t trackId,
    const std::shared_ptr<MPEG4Sample>& mpeg4Sample, bool& sampleReady)
{
    sampleReady = false;
    uint32_t sampleIndex = track->currentSampleIndex;
    MPEG4SampleHelper::SampleIndexView sampleView;
    bool foundPlayableSample = false;
    const size_t sampleCount = track->sampleHelper->GetSampleCount();
    const bool hasPlayableVideoTrack = HasPlayableVideoTrack(firstTrack_);
    for (uint32_t index = 0; index < sampleCount; ++index) {
        MPEG4SampleHelper::SampleIndexView candidateView;
        FALSE_RETURN_V_MSG_D(GetSampleView(track, index, candidateView), Status::ERROR_INVALID_DATA,
            "Get AAC probe sample view failed");
        if (candidateView.size <= 0 ||
            (GetPacketSampleFlag(track, index, candidateView, hasPlayableVideoTrack) &
            Sample::SampleFlag::DISCARD) != 0) {
            continue;
        }
        sampleIndex = index;
        sampleView = candidateView;
        foundPlayableSample = true;
        break;
    }
    FALSE_RETURN_V_MSG_D(foundPlayableSample, Status::OK,
        "No playable AAC sample available for metadata probe in track:" PUBLIC_LOG_U32, trackId);
    FALSE_RETURN_V_MSG_D(sampleView.pos >= 0 && sampleView.size > 0, Status::ERROR_INVALID_DATA,
        "Invalid AAC probe sample range");
    mpeg4Sample->sample = std::make_shared<Sample>();
    FALSE_RETURN_V_MSG_D(mpeg4Sample->sample != nullptr, Status::ERROR_NO_MEMORY,
        "Failed to allocate AAC probe sample");
    mpeg4Sample->sampleIndex = sampleIndex;
    mpeg4Sample->sample->size = sampleView.size;
    Status ret = CheckReadSampleDataState(sampleView.size);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, Status::OK, "AAC metadata probe read state is not ready");
    ret = ReadSampleDataToBuffer(mpeg4Sample->sample, static_cast<uint64_t>(sampleView.pos), sampleView.size);
    FALSE_RETURN_V_MSG_D(ret == Status::OK && mpeg4Sample->sample->data != nullptr, Status::OK,
        "Failed to read AAC metadata probe sample in track:" PUBLIC_LOG_U32, trackId);
    sampleReady = true;
    return Status::OK;
}

bool MPEG4DemuxerPlugin::ProbeAacInbandSbrSample(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t sampleIndex,
    uint32_t& probedBytes, bool& hasSbr)
{
    hasSbr = false;
    MPEG4SampleHelper::SampleIndexView sampleView;
    if (!GetSampleView(track, sampleIndex, sampleView) || sampleView.size <= 0 || sampleView.pos < 0) {
        return false;
    }
    constexpr uint32_t maxProbeBytes = 64 * 1024;
    const uint32_t sampleSize = static_cast<uint32_t>(sampleView.size);
    if (sampleSize > maxProbeBytes - probedBytes) {
        return false;
    }
    auto probeSample = std::make_shared<Sample>();
    if (probeSample == nullptr) {
        return false;
    }
    probeSample->size = sampleView.size;
    if (CheckReadSampleDataState(sampleView.size) != Status::OK ||
        ReadSampleDataToBuffer(probeSample, static_cast<uint64_t>(sampleView.pos), sampleView.size) != Status::OK ||
        probeSample->data == nullptr) {
        MEDIA_LOG_D("Read AAC SBR probe sample failed in track:" PUBLIC_LOG_U32
            ", index:" PUBLIC_LOG_U32, track->trackIndex, sampleIndex);
        return false;
    }
    probedBytes += sampleSize;
    hasSbr = MPEG4AudioParser::HasAacInbandSbr(probeSample->data.get(), sampleSize);
    return true;
}

void MPEG4DemuxerPlugin::ProbeAacInbandSbrWindow(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t trackId,
    uint32_t firstPlayableIndex, bool hasPlayableSample)
{
    if (seekable_ != Seekable::SEEKABLE || track == nullptr || track->sampleHelper == nullptr ||
        track->sampleHelper->mimeType_ != MimeType::AUDIO_AAC) {
        return;
    }
    // Scan the pre-roll access units (plus the first playable one) like FFmpeg's stream-info probe.
    constexpr uint32_t maxProbeSampleCount = 4;
    const uint32_t sampleCount = static_cast<uint32_t>(track->sampleHelper->GetSampleCount());
    if (sampleCount == 0) {
        return;
    }
    uint32_t windowEnd = hasPlayableSample ? firstPlayableIndex : maxProbeSampleCount - 1;
    if (windowEnd >= sampleCount) {
        windowEnd = sampleCount - 1;
    }
    auto audioParser = std::make_shared<MPEG4AudioParser>();
    if (audioParser == nullptr) {
        return;
    }
    uint32_t probedBytes = 0;
    for (uint32_t index = 0; index <= windowEnd && index < maxProbeSampleCount; ++index) {
        bool hasSbr = false;
        if (!ProbeAacInbandSbrSample(track, index, probedBytes, hasSbr)) {
            return;
        }
        if (!hasSbr) {
            continue;
        }
        audioParser->ApplyImplicitAacSbr(mediaInfo_, trackId);
        return;
    }
}

bool MPEG4DemuxerPlugin::ProcessVideoFirstFrame(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    uint32_t trackId, const std::shared_ptr<MPEG4Sample>& mpeg4Sample)
{
    if (!IsVideoType(*track) || streamParsers_ == nullptr) {
        return true;
    }
    if (track->hasMultipleCodecConfigs &&
        !UpdateCodecConfigForSample(track, mpeg4Sample->sampleIndex)) {
        return false;
    }
    if (streamParsers_->ParserIsCreated(trackId) && !streamParsers_->ParserIsInited(trackId)) {
        const auto& codecParms = track->codecParms;
        if (codecParms.data != nullptr && codecParms.extradataSize > 0) {
            bool convertRet = streamParsers_->ConvertExtraDataToAnnexb(trackId, codecParms.data.get(),
                codecParms.extradataSize);
            if (!convertRet) {
                return false;
            }
        }
    }
    firstFrameMap_[trackId] = mpeg4Sample->sample;
    return true;
}

bool MPEG4DemuxerPlugin::UpdateCodecConfigForSample(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t sampleIndex)
{
    if (track == nullptr || track->sampleHelper == nullptr || !track->hasMultipleCodecConfigs) {
        return true;
    }
    if (streamParsers_ == nullptr || !streamParsers_->ParserIsCreated(track->trackIndex)) {
        return true;
    }
    uint32_t descriptionIndex = track->sampleHelper->GetSampleDescriptionIndex(sampleIndex);
    if (descriptionIndex == 0 || descriptionIndex > track->codecConfigs.size()) {
        LogInvalidCodecConfig(track, descriptionIndex, sampleIndex);
        return true;
    }
    uint32_t configIndex = descriptionIndex - 1;
    if (configIndex == track->currentCodecConfigIndex) {
        return true;
    }
    const auto& config = track->codecConfigs[configIndex];
    if (config.empty()) {
        LogInvalidCodecConfig(track, descriptionIndex, sampleIndex);
        return true;
    }
    std::vector<uint8_t> mutableConfig(config);
    auto currentConfig = std::make_unique<uint8_t[]>(config.size());
    if (currentConfig == nullptr) {
        return false;
    }
    std::copy(config.begin(), config.end(), currentConfig.get());
    bool ret = streamParsers_->ConvertExtraDataToAnnexb(track->trackIndex, mutableConfig.data(),
        static_cast<int32_t>(mutableConfig.size()));
    if (ret) {
        track->codecParms.data = std::move(currentConfig);
        track->codecParms.extradataSize = static_cast<int64_t>(config.size());
        track->codecParms.hasValidExtradata = false;
        track->codecParms.annexbExtradataSize = 0;
        track->currentCodecConfigIndex = configIndex;
    }
    return ret;
}

void MPEG4DemuxerPlugin::LogInvalidCodecConfig(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    uint32_t descriptionIndex, uint32_t sampleIndex) const
{
    if (track->invalidCodecConfigLogged) {
        return;
    }
    MEDIA_LOG_D("Codec config fallback: trackId=" PUBLIC_LOG_U32 ", stage=UPDATE_CONFIG"
        ", reason=INVALID_CODEC_CONFIG, descIndex=" PUBLIC_LOG_U32 ", configCount=" PUBLIC_LOG_ZU
        ", sampleIndex=" PUBLIC_LOG_U32 ", fallback=KEEP_CURRENT_CONFIG",
        static_cast<uint32_t>(track->trackIndex), descriptionIndex, track->codecConfigs.size(), sampleIndex);
    track->invalidCodecConfigLogged = true;
}

Status MPEG4DemuxerPlugin::GetMediaInfo(MediaInfo& mediaInfo)
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    FALSE_RETURN_V_MSG_E(inited_, Status::ERROR_NULL_POINTER, "Not initialized");
    mediaInfo = mediaInfo_;
    return Status::OK;
}

int32_t MPEG4DemuxerPlugin::CountTracks()
{
    int32_t count = 0;
    auto track = firstTrack_;
    while (track) {
        ++count;
        track = track->next;
    }
    return count;
}

void MPEG4DemuxerPlugin::ParseAVCMetadataInfo(const MPEG4AtomParser::Track& track, Meta &format)
{
    uint32_t trackIndex = track.trackIndex;
    uint32_t w = streamParsers_->GetPicWidInLumaSamples(trackIndex);
    uint32_t h = streamParsers_->GetPicHetInLumaSamples(trackIndex);
    double sar = streamParsers_->GetSar(trackIndex);
    int32_t containerWidth = 0;
    int32_t containerHeight = 0;
    bool hasValidContainerWidth = format.Get<Tag::VIDEO_WIDTH>(containerWidth) && containerWidth > 0;
    bool hasValidContainerHeight = format.Get<Tag::VIDEO_HEIGHT>(containerHeight) && containerHeight > 0;
    // Aligned with FFmpeg h264 decoder init_dimensions (h264_slice.c): the container stsd dims
    // are kept only when the SPS has no top/left crop, the container fits within the SPS cropped
    // frame and shares its 16-px macroblock alignment. FFmpeg uses that FFALIGN consistency in
    // place of an exact crop_right/crop_bottom match, so a container slightly smaller than the
    // cropped frame (e.g. 2161 vs 2176) is intentionally kept; otherwise the SPS cropped dims
    // overwrite both fields.
    bool keepContainerDims = hasValidContainerWidth && hasValidContainerHeight && w > 0 && h > 0 &&
        streamParsers_->GetSpsCropLeftOffset(trackIndex) == 0 &&
        streamParsers_->GetSpsCropTopOffset(trackIndex) == 0 &&
        AlignToH264MacroBlock(static_cast<uint32_t>(containerWidth)) == AlignToH264MacroBlock(w) &&
        AlignToH264MacroBlock(static_cast<uint32_t>(containerHeight)) == AlignToH264MacroBlock(h) &&
        static_cast<uint32_t>(containerWidth) <= w && static_cast<uint32_t>(containerHeight) <= h;
    if (!keepContainerDims) {
        if (w > 0) {
            format.Set<Tag::VIDEO_WIDTH>(w);
        }
        if (h > 0) {
            format.Set<Tag::VIDEO_HEIGHT>(h);
        }
    }
    // Aligned with FFmpeg av_guess_sample_aspect_ratio: container-derived SAR (pasp /
    // tkhd-stsd difference) takes precedence; SPS VUI SAR is only a fallback when the
    // container does not provide one.
    double containerSar = 0.0;
    if (!format.Get<Tag::VIDEO_SAR>(containerSar) && sar > 0) {
        format.Set<Tag::VIDEO_SAR>(sar);
    }
}

void MPEG4DemuxerPlugin::GetSingleTrackInfo(MPEG4AtomParser::Track& track, const uint32_t trackIndex)
{
    Meta meta = mediaInfo_.tracks[trackIndex];
    std::string mime;
    bool videoMetadataParsedFromFirstFrame = false;
    mediaInfo_.tracks[trackIndex].Get<Tag::MIME_TYPE>(mime);
    if (mime == "video/hevc" || mime == "video/avc") {
        if (streamParsers_ != nullptr && streamParsers_->ParserIsInited(trackIndex) &&
            FirstFrameValid(trackIndex)) {
            // The probe frame may be the first stss sync sample rather than sample 0; it is used
            // only to extract SPS/PPS metadata here (avcC remains the fallback), never as a
            // timeline base or seek anchor, so the stss-first probe keeps this path valid.
            auto firstFrame = firstFrameMap_[trackIndex];
            uint8_t* dataPtr = firstFrame->data.get();
            int32_t dataSize = firstFrame->size;
            PacketConvertInfo convertInfo {nullptr, 0, false};
            streamParsers_->ConvertPacketToAnnexb(trackIndex, &dataPtr, dataSize, convertInfo);
            streamParsers_->ParseAnnexbExtraData(trackIndex, dataPtr, dataSize);
            // Parser only sends xps info when first call ConvertPacketToAnnexb
            // readSample will call ConvertPacketToAnnexb again, so rest here
            streamParsers_->ResetXPSSendStatus(trackIndex);
            if (mime == "video/hevc") {
                ParseHEVCMetadataInfo(track, meta);
                videoMetadataParsedFromFirstFrame = true;
            } else if (mime == "video/avc") {
                ParseAVCMetadataInfo(track, meta);
                videoMetadataParsedFromFirstFrame = true;
            }
        } else {
            MEDIA_LOG_D("Parse avc/hevc info failed, trackId=" PUBLIC_LOG_U32, trackIndex);
        }
    }
    if (HaveValidParser(mime)) {
        ConvertCsdToAnnexb(track, meta, trackIndex, !videoMetadataParsedFromFirstFrame);
    }
    if (IsAudioType(track)) {
        RemoveZeroChannelKeys(meta);
    }
    mediaInfo_.tracks[trackIndex] = meta;
    DemuxerLogCompressor::StringifyMeta(meta, trackIndex);
}

Status MPEG4DemuxerPlugin::GetMediaInfo()
{
    MEDIA_LOG_D("In");
    MediaAVCodec::AVCodecTrace trace("GetMediaInfo");
    
    Status ret = ParseAVFirstFrames();
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Parse first frames failed");
    DemuxerLogCompressor::StringifyMeta(mediaInfo_.general, -1);
    auto track = firstTrack_;
    for (uint32_t trackIndex = 0; track != nullptr; ++trackIndex, track = track->next) {
        GetSingleTrackInfo(*track, trackIndex);
    }
    UpdateReferenceIds();
    return Status::OK;
}

void MPEG4DemuxerPlugin::UpdateReferenceIds()
{
    auto track = firstTrack_;
    for (uint32_t trackIndex = 0; track != nullptr; ++trackIndex, track = track->next) {
        if (trackIndex >= mediaInfo_.tracks.size()) {
            break;
        }
        std::vector<int32_t> referenceIds;
        mediaInfo_.tracks[trackIndex].Get<Tag::REFERENCE_TRACK_IDS>(referenceIds);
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
            MEDIA_LOG_D("UpdateReferenceIds Track " PUBLIC_LOG_D32 " ref " PUBLIC_LOG_D32, item.first, id);
        }
        mediaInfo_.tracks[item.first].Set<Tag::REFERENCE_TRACK_IDS>(item.second);
    }
}

Status MPEG4DemuxerPlugin::GetUserMeta(std::shared_ptr<Meta> userformat)
{
    MediaAVCodec::AVCodecTrace trace("GetUserMeta");
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    FALSE_RETURN_V_MSG_E(inited_, Status::ERROR_NULL_POINTER, "Not initialized");
    FALSE_RETURN_V_MSG_E(userformat != nullptr, Status::ERROR_NULL_POINTER, "userformat is nullptr");
    *userformat = *userformat_;
    return Status::OK;
}

Status MPEG4DemuxerPlugin::GetDrmInfo(std::multimap<std::string, std::vector<uint8_t>>& drmInfo)
{
    MEDIA_LOG_D("In");
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    FALSE_RETURN_V_MSG_E(inited_, Status::ERROR_NULL_POINTER, "Not initialized");
    std::lock_guard<std::mutex> drmLock(cachedDrmInfoMutex_);
    drmInfo = cachedDrmInfo_;
    return Status::OK;
}

Status MPEG4DemuxerPlugin::SetDrmCencInfo(uint32_t trackId, std::shared_ptr<AVBuffer> sample, int32_t sampleSize,
    int32_t oldSampleSize, uint32_t sampleIndex)
{
    FALSE_RETURN_V_MSG_D(sample != nullptr, Status::ERROR_INVALID_OPERATION, "Sample is nullptr");
    FALSE_RETURN_V_MSG_D(sample->memory_ != nullptr, Status::ERROR_INVALID_OPERATION, "Memory is nullptr");
    auto track = FindTrackById(trackId);
    FALSE_RETURN_V_MSG_D(track != nullptr, Status::ERROR_NULL_POINTER, "Track is nullptr");
    if (!track->drmInfo.isEncrypted) {
        return Status::OK;
    }
    // LCOV_EXCL_START
    uint32_t localSampleIndex = (sampleIndex != UINT32_MAX) ? sampleIndex : track->currentSampleIndex;
    if (localSampleIndex >= track->drmInfo.sampleEncryptionEntries.size()) {
        if (track->drmInfo.defaultCencInfo.keyIdLen == 0) {
            return Status::OK;
        }
    }
    MetaDrmCencInfo cencInfo;
    errno_t err = memset_s(&cencInfo, sizeof(MetaDrmCencInfo), 0, sizeof(MetaDrmCencInfo));
    FALSE_RETURN_V_MSG_D(err == EOK, Status::ERROR_INVALID_OPERATION, "memset cencInfo failed");

    Status ret = BuildDrmCencBaseInfo(track, cencInfo);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Build DRM CENC base info failed");

    ret = FillDrmSampleEncryption(track, cencInfo, localSampleIndex, sampleSize, oldSampleSize);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Fill DRM sample encryption failed");

    std::vector<uint8_t> drmCencVec(reinterpret_cast<uint8_t*>(&cencInfo),
        reinterpret_cast<uint8_t*>(&cencInfo) + sizeof(MetaDrmCencInfo));
    sample->meta_->SetData(Media::Tag::DRM_CENC_INFO, std::move(drmCencVec));
    return Status::OK;
}

Status MPEG4DemuxerPlugin::BuildDrmCencBaseInfo(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    MetaDrmCencInfo& cencInfo)
{
    switch (track->drmInfo.schemeType) {
        case FourccType("cenc"):
        case FourccType("cens"):
            cencInfo.algo = MetaDrmCencAlgorithm::META_DRM_ALG_CENC_AES_CTR;
            break;
        case FourccType("cbc1"):
        case FourccType("cbcs"):
            cencInfo.algo = MetaDrmCencAlgorithm::META_DRM_ALG_CENC_AES_CBC;
            break;
        case FourccType("sm4c"):
        case FourccType("sm4s"):
            cencInfo.algo = MetaDrmCencAlgorithm::META_DRM_ALG_CENC_SM4_CBC;
            break;
        default:
            cencInfo.algo = MetaDrmCencAlgorithm::META_DRM_ALG_CENC_UNENCRYPTED;
            break;
    }
    if (track->drmInfo.defaultCencInfo.keyIdLen > 0) {
        errno_t err = memcpy_s(cencInfo.keyId, sizeof(cencInfo.keyId),
            track->drmInfo.defaultCencInfo.keyId, track->drmInfo.defaultCencInfo.keyIdLen);
        FALSE_RETURN_V_MSG_D(err == EOK, Status::ERROR_INVALID_OPERATION, "Copy keyId failed");
        cencInfo.keyIdLen = track->drmInfo.defaultCencInfo.keyIdLen;
    }
    cencInfo.encryptBlocks = track->drmInfo.defaultCencInfo.encryptBlocks;
    cencInfo.skipBlocks = track->drmInfo.defaultCencInfo.skipBlocks;
    cencInfo.mode = MetaDrmCencInfoMode::META_DRM_CENC_INFO_KEY_IV_SUBSAMPLES_SET;
    return Status::OK;
}

Status MPEG4DemuxerPlugin::FillDrmSampleEncryption(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    MetaDrmCencInfo& cencInfo, uint32_t localSampleIndex, int32_t sampleSize, int32_t oldSampleSize)
{
    if (localSampleIndex >= track->drmInfo.sampleEncryptionEntries.size()) {
        cencInfo.subSampleNum = 1;
        cencInfo.subSamples[0].clearHeaderLen = 0;
        cencInfo.subSamples[0].payLoadLen = static_cast<uint32_t>(sampleSize);
        return Status::OK;
    }
    const auto& entry = track->drmInfo.sampleEncryptionEntries[localSampleIndex];
    if (!entry.iv.empty() && entry.iv.size() <= sizeof(cencInfo.iv)) {
        errno_t err = memcpy_s(cencInfo.iv, sizeof(cencInfo.iv), entry.iv.data(), entry.iv.size());
        FALSE_RETURN_V_MSG_D(err == EOK, Status::ERROR_INVALID_OPERATION, "Copy iv failed");
        cencInfo.ivLen = static_cast<uint32_t>(entry.iv.size());
    } else if (track->drmInfo.defaultCencInfo.ivLen > 0) {
        errno_t err = memcpy_s(cencInfo.iv, sizeof(cencInfo.iv),
            track->drmInfo.defaultCencInfo.iv, track->drmInfo.defaultCencInfo.ivLen);
        FALSE_RETURN_V_MSG_D(err == EOK, Status::ERROR_INVALID_OPERATION, "Copy default iv failed");
        cencInfo.ivLen = track->drmInfo.defaultCencInfo.ivLen;
    }
    return FillDrmSubsamples(cencInfo, entry, sampleSize, oldSampleSize);
}

Status MPEG4DemuxerPlugin::FillDrmSubsamples(MetaDrmCencInfo& cencInfo,
    const MPEG4AtomParser::Mpeg4SampleEncryptionEntry& entry, int32_t sampleSize, int32_t oldSampleSize)
{
    if (entry.subSamples.empty()) {
        cencInfo.subSampleNum = 1;
        cencInfo.subSamples[0].clearHeaderLen = 0;
        cencInfo.subSamples[0].payLoadLen = static_cast<uint32_t>(sampleSize);
        return Status::OK;
    }
    uint32_t subsampleCount = static_cast<uint32_t>(entry.subSamples.size());
    constexpr uint32_t maxSubsampleNum = 64;
    subsampleCount = std::min(subsampleCount, maxSubsampleNum);
    cencInfo.subSampleNum = subsampleCount;
    for (uint32_t i = 0; i < subsampleCount; ++i) {
        cencInfo.subSamples[i].clearHeaderLen = entry.subSamples[i].clearHeaderLen;
        cencInfo.subSamples[i].payLoadLen = entry.subSamples[i].payLoadLen;
    }
    if (oldSampleSize <= 0 || oldSampleSize == sampleSize) {
        return Status::OK;
    }
    int32_t diff = sampleSize - oldSampleSize;
    if (diff > 0) {
        cencInfo.subSamples[0].clearHeaderLen += static_cast<uint32_t>(diff);
        return Status::OK;
    }
    uint32_t diffAbs = static_cast<uint32_t>(-diff);
    for (uint32_t i = 0; i < subsampleCount; ++i) {
        if (cencInfo.subSamples[i].clearHeaderLen < diffAbs) {
            continue;
        }
        cencInfo.subSamples[i].clearHeaderLen -= diffAbs;
        break;
    }
    return Status::OK;
}
// LCOV_EXCL_STOP

void MPEG4DemuxerPlugin::ConvertCsdToAnnexb(MPEG4AtomParser::Track& track, Meta &format, uint32_t trackIndex,
    bool parseVideoMetadataFromCsd)
{
    track.codecParms.hasValidExtradata = false;
    track.codecParms.annexbExtradataSize = 0;
    uint8_t *extradata = track.codecParms.data.get();
    int32_t extradataSize = track.codecParms.extradataSize;
    std::string mime;
    bool annexbReady = false;
    mediaInfo_.tracks[trackIndex].Get<Tag::MIME_TYPE>(mime);
    // FFmpegDemuxer converts an AVC track's container avcC into Annex-B at bitstream-filter
    // init (h264_mp4toannexb_init) even when the track has no readable samples, while HEVC/VVC
    // keep the container hvcC/vvcC (their parser path only converts packets). Mirror that here:
    // allow the CSD conversion for AVC regardless of the sample table; keep the sample guard
    // for HEVC/VVC so an empty track keeps the container CSD, matching FFmpegDemuxer.
    bool hasSamples = track.sampleHelper != nullptr && !track.sampleHelper->IsSampleIndexEmpty();
    bool allowEmptyTrackCsdConvert = mime == MimeType::VIDEO_AVC;
    if ((hasSamples || allowEmptyTrackCsdConvert) && HaveValidParser(mime) && streamParsers_ != nullptr &&
        streamParsers_->ParserIsCreated(trackIndex) && !streamParsers_->ParserIsInited(trackIndex)) {
        if (extradata == nullptr || extradataSize <= 0 ||
            !streamParsers_->ConvertExtraDataToAnnexb(trackIndex, extradata, extradataSize)) {
            MEDIA_LOG_D("Initialize stream parser from CSD failed, track " PUBLIC_LOG_U32, trackIndex);
        }
    }
    if (HaveValidParser(mime) && streamParsers_ != nullptr &&
        streamParsers_->ParserIsInited(trackIndex)) {
        PacketConvertInfo convertInfo {nullptr, 0, true};
        annexbReady = streamParsers_->ConvertPacketToAnnexb(trackIndex, &extradata, extradataSize, convertInfo);
    }
    if (extradata != nullptr && extradataSize > 0) {
        std::vector<uint8_t> extra(extradataSize);
        extra.assign(extradata, extradata + extradataSize);
        format.Set<Tag::MEDIA_CODEC_CONFIG>(extra);
        track.codecParms.annexbExtradataSize = extradataSize;
        track.codecParms.hasValidExtradata = true;
        if (parseVideoMetadataFromCsd && annexbReady) {
            // 与 FFmpeg 对齐：SPS 解析出的尺寸/SAR 仅在真正解析到首帧后生效；空轨/首帧
            // 不可用时 FF 只用 stsd 容器信息（无首帧就不会用 SPS 更新 codecpar），CSD-only
            // 路径同样跳过，避免上报 FF 不存在的 SPS 派生字段。首帧路径（GetSingleTrackInfo）
            // 已在调用前校验 FirstFrameValid，这里只补 CSD-only 路径的门禁。
            if (mime == MimeType::VIDEO_AVC && FirstFrameValid(trackIndex)) {
                ParseAVCMetadataInfo(track, format);
            } else if (mime == MimeType::VIDEO_HEVC) {
                ParseHEVCMetadataInfo(track, format);
            }
        }
    }
}

void MPEG4DemuxerPlugin::ParseHEVCMetadataInfo(const MPEG4AtomParser::Track& track, Meta& format)
{
    HevcParseFormat parse;
    uint32_t trackIndex = track.trackIndex;
    if (streamParsers_ != nullptr) {
        streamParsers_->ParseMetadataInfo(trackIndex, parse);
    }
    if (parse.isHdrVivid) {
        format.Set<Tag::VIDEO_IS_HDR_VIVID>(true);
    }
    Converter::ParseColorBoxInfo(parse, format);
    HEVCProfile profile = Converter::ConvertToOHHEVCProfile(static_cast<int>(parse.profile));
    if (profile != HEVCProfile::HEVC_PROFILE_UNKNOW) {
        format.Set<Tag::VIDEO_H265_PROFILE>(profile);
        format.Set<Tag::MEDIA_PROFILE>(profile);
    } else {
        MEDIA_LOG_D("Parse hevc profile failed: " PUBLIC_LOG_D32, profile);
    }
    HEVCLevel level = Converter::ConvertToOHHEVCLevel(static_cast<int>(parse.level));
    if (level != HEVCLevel::HEVC_LEVEL_UNKNOW) {
        format.Set<Tag::VIDEO_H265_LEVEL>(level);
        format.Set<Tag::MEDIA_LEVEL>(level);
    } else {
        MEDIA_LOG_D("Parse hevc level failed: " PUBLIC_LOG_D32, level);
    }
    Converter::ParseHdrTypeInfo(track.codecParms.hdrBoxInfo, format, parse);
}

bool MPEG4DemuxerPlugin::TrackIsSelected(const uint32_t trackId)
{
    // The cache-pressure callback queries selection without sharedMutex_ or readConfigMutex_, so the
    // lookup needs the innermost selection lock.
    std::lock_guard<std::mutex> lock(selectedTrackMutex_);
    return TrackIsSelectedLocked(trackId);
}

bool MPEG4DemuxerPlugin::AppendSelectedTrack(uint32_t trackId)
{
    std::lock_guard<std::mutex> lock(selectedTrackMutex_);
    selectedTrackIds_.emplace_back(trackId);
    return selectedTrackIds_.size() == 1;
}

bool MPEG4DemuxerPlugin::RemoveSelectedTrack(uint32_t trackId)
{
    std::lock_guard<std::mutex> lock(selectedTrackMutex_);
    auto index = std::find(selectedTrackIds_.begin(), selectedTrackIds_.end(), trackId);
    if (index == selectedTrackIds_.end()) {
        return false;
    }
    selectedTrackIds_.erase(index);
    return true;
}

bool MPEG4DemuxerPlugin::GetFirstSelectedTrack(uint32_t& firstTrackId)
{
    std::lock_guard<std::mutex> lock(selectedTrackMutex_);
    if (selectedTrackIds_.empty()) {
        return false;
    }
    firstTrackId = selectedTrackIds_.front();
    return true;
}

void MPEG4DemuxerPlugin::ClearSelectedTracks()
{
    std::lock_guard<std::mutex> lock(selectedTrackMutex_);
    selectedTrackIds_.clear();
}

bool MPEG4DemuxerPlugin::TrackIsSelectedLocked(const uint32_t trackId) const
{
    return std::find(selectedTrackIds_.begin(), selectedTrackIds_.end(), trackId) != selectedTrackIds_.end();
}

bool MPEG4DemuxerPlugin::IsReadConfigCurrentLocked(uint32_t trackId, uint64_t expectedReadConfigEpoch) const
{
    return expectedReadConfigEpoch == readConfigEpoch_ && TrackIsSelectedLocked(trackId) &&
        trackMtx_.find(trackId) != trackMtx_.end();
}

void MPEG4DemuxerPlugin::EnterRuntimeLocked()
{
    if (cachePhase_ == CachePhase::RUNTIME) {
        return;
    }
    cachePhase_ = CachePhase::RUNTIME;
    ++readConfigEpoch_;
    for (auto track = firstTrack_; track != nullptr; track = track->next) {
        // Bootstrap queues contain packets already consumed from the shared demux cursor.
        // Preserve the furthest queued packet as the runtime cursor before retiring stale queues.
        auto backSample = BackTrackCache(track->trackIndex);
        if (backSample != nullptr && backSample->sample != nullptr &&
            (backSample->sample->flag & Sample::SampleFlag::EOS) == 0) {
            SampleReadInfo sampleInfo;
            sampleInfo.trackId = track->trackIndex;
            sampleInfo.sampleIndex = backSample->sampleIndex;
            sampleInfo.view.pos = backSample->sample->pos;
            UpdateReadCursorLocked(sampleInfo, backSample->sample->dts);
        }
    }
    if (!readCursor_.valid) {
        // Treat each track's initial packet as part of the bootstrap read frontier. FFmpeg may
        // already have consumed and discarded an unselected stream's bootstrap packet.
        for (auto track = firstTrack_; track != nullptr; track = track->next) {
            if (!IsSupportedTrack(track) || track->sampleHelper == nullptr ||
                track->currentSampleIndex >= track->sampleHelper->GetSampleCount()) {
                continue;
            }
            uint32_t sampleIndex = track->currentSampleIndex;
            MPEG4SampleHelper::SampleIndexView view;
            if (track->sampleHelper->GetSampleIndexView(sampleIndex, view) != Status::OK) {
                continue;
            }
            ReadSamplePacketAttr attr;
            if (BuildTrackSamplePacketAttr(track, view, sampleIndex, attr) != Status::OK) {
                continue;
            }
            SampleReadInfo sampleInfo;
            sampleInfo.trackId = track->trackIndex;
            sampleInfo.sampleIndex = sampleIndex;
            sampleInfo.view = view;
            UpdateReadCursorLocked(sampleInfo, attr.dtsUs);
        }
    }
    for (auto track = firstTrack_; track != nullptr; track = track->next) {
        if (TrackIsSelectedLocked(track->trackIndex)) {
            continue;
        }
        ClearTrackCache(track->trackIndex);
        pendingWebVttSamples_.erase(track->trackIndex);
        trackMtx_.erase(track->trackIndex);
    }
}

void MPEG4DemuxerPlugin::InvalidateTrackCachesLocked(bool resetCursor, bool resetPhase)
{
    ++readConfigEpoch_;
    for (auto track = firstTrack_; track != nullptr; track = track->next) {
        ClearTrackCache(track->trackIndex);
    }
    cacheSamples_.clear();
    pendingWebVttSamples_.clear();
    ResetMpegAudioParserStates(*this);
    readToEnd_ = false;
    hasInFlightSample_ = false;
    inFlightSampleInfo_ = SampleReadInfo {};
    inFlightSampleDtsUs_ = 0;
    if (resetCursor) {
        readCursor_ = ReadCursor {};
    }
    if (resetPhase) {
        cachePhase_ = CachePhase::BOOTSTRAP;
    } else {
        cachePhase_ = CachePhase::RUNTIME;
    }
}

void MPEG4DemuxerPlugin::UpdateReadCursorLocked(const SampleReadInfo& sampleInfo, int64_t dtsUs)
{
    if (cachePhase_ != CachePhase::RUNTIME) {
        return;
    }
    if (readCursor_.valid && !readCursor_.usePresentationTime &&
        (dtsUs < readCursor_.dtsUs ||
        (dtsUs == readCursor_.dtsUs && sampleInfo.view.pos <= readCursor_.pos))) {
        return;
    }
    readCursor_.valid = true;
    readCursor_.dtsUs = dtsUs;
    readCursor_.pos = sampleInfo.view.pos;
    readCursor_.usePresentationTime = false;
}

void MPEG4DemuxerPlugin::ClearInFlightSampleLocked(
    const SampleReadInfo& sampleInfo, uint64_t expectedReadConfigEpoch)
{
    if (hasInFlightSample_ && inFlightReadConfigEpoch_ == expectedReadConfigEpoch &&
        inFlightSampleInfo_.trackId == sampleInfo.trackId &&
        inFlightSampleInfo_.sampleIndex == sampleInfo.sampleIndex &&
        inFlightSampleInfo_.view.pos == sampleInfo.view.pos) {
        hasInFlightSample_ = false;
        inFlightSampleInfo_ = SampleReadInfo {};
        inFlightSampleDtsUs_ = 0;
    }
}

Status MPEG4DemuxerPlugin::SetInFlightSample(
    const SampleReadInfo& sampleInfo, uint64_t expectedReadConfigEpoch)
{
    std::lock_guard<std::mutex> configLock(readConfigMutex_);
    if (expectedReadConfigEpoch != readConfigEpoch_ || !TrackIsSelectedLocked(sampleInfo.trackId) ||
        trackMtx_.find(sampleInfo.trackId) == trackMtx_.end()) {
        return Status::ERROR_AGAIN;
    }
    auto track = FindTrackById(static_cast<int32_t>(sampleInfo.trackId));
    FALSE_RETURN_V_MSG_D(track != nullptr, Status::ERROR_NULL_POINTER, "In-flight sample track is nullptr");
    ReadSamplePacketAttr attr;
    Status ret = BuildTrackSamplePacketAttr(track, sampleInfo.view, sampleInfo.sampleIndex, attr);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Build in-flight sample timeline failed");
    hasInFlightSample_ = true;
    inFlightReadConfigEpoch_ = expectedReadConfigEpoch;
    inFlightSampleInfo_ = sampleInfo;
    inFlightSampleDtsUs_ = attr.dtsUs;
    return Status::OK;
}

Status MPEG4DemuxerPlugin::UpdateReadCursor(const SampleReadInfo& sampleInfo)
{
    auto track = FindTrackById(static_cast<int32_t>(sampleInfo.trackId));
    FALSE_RETURN_V_MSG_D(track != nullptr && track->sampleHelper != nullptr, Status::ERROR_NULL_POINTER,
        "Track is nullptr while updating read cursor");
    ReadSamplePacketAttr attr;
    Status ret = BuildTrackSamplePacketAttr(track, sampleInfo.view, sampleInfo.sampleIndex, attr);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Build sample timeline for read cursor failed");
    std::lock_guard<std::mutex> lock(readConfigMutex_);
    UpdateReadCursorLocked(sampleInfo, attr.dtsUs);
    return Status::OK;
}

Status MPEG4DemuxerPlugin::UpdateReadCursor(const std::shared_ptr<MPEG4Sample>& sample, bool onlyIfUnset)
{
    FALSE_RETURN_V_MSG_D(sample != nullptr && sample->sample != nullptr, Status::ERROR_NULL_POINTER,
        "Sample is nullptr while updating read cursor");
    auto track = FindTrackById(static_cast<int32_t>(sample->trackId));
    FALSE_RETURN_V_MSG_D(track != nullptr && track->sampleHelper != nullptr, Status::ERROR_NULL_POINTER,
        "Track is nullptr while updating read cursor");
    SampleReadInfo sampleInfo;
    sampleInfo.trackId = sample->trackId;
    sampleInfo.sampleIndex = sample->sampleIndex;
    sampleInfo.view.pos = sample->sample->pos;
    sampleInfo.view.size = sample->sample->size;
    sampleInfo.found = true;
    std::lock_guard<std::mutex> lock(readConfigMutex_);
    if (onlyIfUnset && readCursor_.valid && !readCursor_.usePresentationTime) {
        return Status::OK;
    }
    UpdateReadCursorLocked(sampleInfo, sample->sample->dts);
    return Status::OK;
}

Status MPEG4DemuxerPlugin::AlignTrackToReadCursorLocked(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, const ReadCursor* cursor)
{
    FALSE_RETURN_V_MSG_D(track != nullptr && track->sampleHelper != nullptr, Status::ERROR_NULL_POINTER,
        "Track or sample helper is nullptr while aligning track cursor");
    const ReadCursor& alignmentCursor = cursor == nullptr ? readCursor_ : *cursor;
    if (cachePhase_ != CachePhase::RUNTIME || !alignmentCursor.valid) {
        return Status::OK;
    }

    const size_t sampleCount = track->sampleHelper->GetSampleCount();
    uint32_t alignedIndex = 0;
    if (alignmentCursor.dtsUs == INT64_MAX) {
        alignedIndex = sampleCount;
    } else if (alignmentCursor.dtsUs == INT64_MIN) {
        Status ret = AlignTrackToPositionCursorLocked(track, sampleCount, alignedIndex, &alignmentCursor);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Align sample to read cursor position failed");
    } else if (alignmentCursor.usePresentationTime) {
        if (IsVideoType(*track)) {
            Status ret = AlignVideoTrackToPresentationCursorLocked(track, sampleCount, alignedIndex);
            FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Align video sample to presentation cursor failed");
        } else {
            Status ret = AlignAudioTrackToPresentationCursorLocked(track, sampleCount, alignedIndex);
            FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Align audio sample to presentation cursor failed");
        }
    } else {
        Status ret = AlignTrackToDecodeCursorLocked(track, sampleCount, alignedIndex, &alignmentCursor);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Align sample to decode cursor failed");
    }
    track->currentSampleIndex = alignedIndex;
    track->currentSamplePos = 0;
    return Status::OK;
}

Status MPEG4DemuxerPlugin::AlignTrackToPositionCursorLocked(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, size_t sampleCount, uint32_t& sampleIndex,
    const ReadCursor* cursor)
{
    const ReadCursor& alignmentCursor = cursor == nullptr ? readCursor_ : *cursor;
    if (alignmentCursor.pos < 0) {
        return Status::OK;
    }
    Status ret = track->sampleHelper->FindFirstSampleAfterPosition(alignmentCursor.pos, sampleIndex);
    if (ret == Status::OK) {
        return Status::OK;
    }
    MPEG4SampleHelper::SampleIndexView lastView;
    FALSE_RETURN_V_MSG_D(sampleCount > 0 &&
        track->sampleHelper->GetSampleIndexView(static_cast<uint32_t>(sampleCount - 1), lastView) == Status::OK &&
        alignmentCursor.pos >= lastView.pos, ret, "Find sample after read cursor position failed");
    sampleIndex = static_cast<uint32_t>(sampleCount);
    return Status::OK;
}

Status MPEG4DemuxerPlugin::FindSampleAtOrAfterPts(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, int64_t targetPtsUs,
    SampleReadInfo& sampleInfo, int64_t& sampleDtsUs)
{
    const size_t sampleCount = track->sampleHelper->GetSampleCount();
    int64_t closestPts = INT64_MAX;
    for (uint32_t index = 0; index < sampleCount; ++index) {
        MPEG4SampleHelper::SampleIndexView view;
        FALSE_RETURN_V_MSG_D(track->sampleHelper->GetSampleIndexView(index, view) == Status::OK,
            Status::ERROR_INVALID_DATA, "Get sample view while finding presentation time failed");
        ReadSamplePacketAttr attr;
        FALSE_RETURN_V_MSG_D(BuildTrackSamplePacketAttr(track, view, index, attr) == Status::OK,
            Status::ERROR_INVALID_DATA, "Build sample timeline while finding presentation time failed");
        if (attr.ptsUs == targetPtsUs || (attr.ptsUs > targetPtsUs && attr.ptsUs < closestPts)) {
            sampleInfo.sampleIndex = index;
            sampleInfo.view = view;
            sampleInfo.found = true;
            sampleDtsUs = attr.dtsUs;
            closestPts = attr.ptsUs;
            if (attr.ptsUs == targetPtsUs) {
                break;
            }
        }
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::AlignVideoTrackToPresentationCursorLocked(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, size_t sampleCount, uint32_t& sampleIndex)
{
    SampleReadInfo sampleInfo;
    int64_t sampleDtsUs = 0;
    Status ret = FindSampleAtOrAfterPts(track, readCursor_.ptsUs, sampleInfo, sampleDtsUs);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Find video sample by presentation cursor failed");
    sampleIndex = sampleInfo.found ? sampleInfo.sampleIndex : static_cast<uint32_t>(sampleCount);
    return Status::OK;
}

Status MPEG4DemuxerPlugin::AlignAudioTrackToPresentationCursorLocked(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, size_t sampleCount, uint32_t& sampleIndex)
{
    int64_t adjustedSeekTimeMs = readCursor_.dtsUs / MS_TO_US;
    bool editListApplied = track->sampleHelper->HasAppliedEditList();
    if (!editListApplied) {
        FALSE_RETURN_V_MSG_D(!__builtin_sub_overflow(adjustedSeekTimeMs, track->elstInitEmptyEdit,
            &adjustedSeekTimeMs), Status::ERROR_INVALID_DATA, "Subtract edit-list start from seek cursor failed");
    }
    int64_t targetPts = 0;
    FALSE_RETURN_V_MSG_D(ConvertTimeScale(adjustedSeekTimeMs, static_cast<int64_t>(track->timeScale), MS_TIME_SCALE,
        &targetPts) == Status::OK, Status::ERROR_INVALID_DATA, "Convert seek cursor DTS to track time failed");
    if (!editListApplied) {
        FALSE_RETURN_V_MSG_D(!__builtin_add_overflow(targetPts, track->elstShiftStartTime, &targetPts),
            Status::ERROR_INVALID_DATA, "Add edit-list shift to seek cursor failed");
    }
    Status ret = track->sampleHelper->FindSyncSampleByPts(targetPts, false, readCursor_.seekMode, sampleIndex);
    if (ret == Status::END_OF_STREAM) {
        sampleIndex = static_cast<uint32_t>(sampleCount);
        return Status::OK;
    }
    return ret;
}

Status MPEG4DemuxerPlugin::AlignTrackToDecodeCursorLocked(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    size_t sampleCount, uint32_t& sampleIndex, const ReadCursor* cursor)
{
    const ReadCursor& alignmentCursor = cursor == nullptr ? readCursor_ : *cursor;
    int64_t targetDts = 0;
    FALSE_RETURN_V_MSG_D(ConvertTimeScale(alignmentCursor.dtsUs, static_cast<int64_t>(track->timeScale),
        static_cast<int64_t>(S_TO_US), &targetDts) == Status::OK, Status::ERROR_INVALID_PARAMETER,
        "Convert read cursor DTS failed");
    if (ShouldApplyMovEditTimelineOffset(track)) {
        int64_t editOffset = 0;
        FALSE_RETURN_V_MSG_D(GetMovEditTimelineOffsetTicks(track, track->timeScale, movieTimeScale_, editOffset),
            Status::ERROR_INVALID_DATA, "Get edit-list offset for read cursor failed");
        FALSE_RETURN_V_MSG_D(!__builtin_add_overflow(targetDts, editOffset, &targetDts),
            Status::ERROR_INVALID_DATA, "Read cursor DTS overflow");
    }
    Status ret = track->sampleHelper->FindFirstSampleByDts(targetDts, sampleIndex);
    if (ret == Status::END_OF_STREAM) {
        sampleIndex = static_cast<uint32_t>(sampleCount);
        return Status::OK;
    }
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Find sample by read cursor DTS failed");
    while (sampleIndex < sampleCount) {
        MPEG4SampleHelper::SampleIndexView view;
        FALSE_RETURN_V_MSG_D(track->sampleHelper->GetSampleIndexView(sampleIndex, view) == Status::OK,
            Status::ERROR_INVALID_DATA, "Get sample view while aligning cursor failed");
        ReadSamplePacketAttr attr;
        FALSE_RETURN_V_MSG_D(BuildTrackSamplePacketAttr(track, view, sampleIndex, attr) == Status::OK,
            Status::ERROR_INVALID_DATA, "Build sample timeline while aligning cursor failed");
        if (attr.dtsUs > alignmentCursor.dtsUs ||
            (attr.dtsUs == alignmentCursor.dtsUs && view.pos > alignmentCursor.pos)) {
            break;
        }
        ++sampleIndex;
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::SetReadCursorFromSeek(
    uint32_t trackId, uint32_t sampleIndex, SeekMode mode, bool usePresentationTime)
{
    auto track = FindTrackById(static_cast<int32_t>(trackId));
    FALSE_RETURN_V_MSG_D(track != nullptr && track->sampleHelper != nullptr, Status::ERROR_NULL_POINTER,
        "Track or sample helper is nullptr while setting seek cursor");
    const size_t sampleCount = track->sampleHelper->GetSampleCount();
    FALSE_RETURN_V_MSG_D(sampleIndex <= sampleCount, Status::ERROR_INVALID_PARAMETER,
        "Seek sample index is out of range");
    int64_t samplePos = -1;
    if (sampleIndex < sampleCount) {
        MPEG4SampleHelper::SampleIndexView view;
        FALSE_RETURN_V_MSG_D(track->sampleHelper->GetSampleIndexView(sampleIndex, view) == Status::OK,
            Status::ERROR_INVALID_DATA, "Get sample view for seek cursor failed");
        samplePos = view.pos;
        ReadSamplePacketAttr attr;
        FALSE_RETURN_V_MSG_D(BuildTrackSamplePacketAttr(track, view, sampleIndex, attr) == Status::OK,
            Status::ERROR_INVALID_DATA, "Build seek cursor timestamp failed");
        int64_t cursorDtsUs = attr.dtsUs;
        int64_t cursorPos = samplePos;
        if (usePresentationTime) {
            Status ret = AdjustSeekCursorForSelectedVideoTracks(trackId, attr.ptsUs, cursorDtsUs, cursorPos);
            FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Align seek cursor to selected video tracks failed");
        }
        std::lock_guard<std::mutex> lock(readConfigMutex_);
        cachePhase_ = CachePhase::RUNTIME;
        readCursor_.valid = true;
        readCursor_.dtsUs = cursorDtsUs;
        readCursor_.ptsUs = attr.ptsUs;
        readCursor_.pos = cursorPos;
        readCursor_.usePresentationTime = usePresentationTime;
        readCursor_.seekMode = mode;
        return Status::OK;
    }
    std::lock_guard<std::mutex> lock(readConfigMutex_);
    cachePhase_ = CachePhase::RUNTIME;
    readCursor_.valid = true;
    readCursor_.dtsUs = sampleIndex < sampleCount ? INT64_MIN : INT64_MAX;
    readCursor_.pos = samplePos;
    readCursor_.usePresentationTime = false;
    readCursor_.seekMode = mode;
    return Status::OK;
}

Status MPEG4DemuxerPlugin::AdjustSeekCursorForSelectedVideoTracks(
    uint32_t seekTrackId, int64_t targetPtsUs, int64_t& cursorDtsUs, int64_t& cursorPos)
{
    // Use a selected video's decode time as the shared frontier so audio preroll remains readable.
    for (uint32_t selectedId : selectedTrackIds_) {
        if (selectedId == seekTrackId) {
            continue;
        }
        auto selectedTrack = FindTrackById(static_cast<int32_t>(selectedId));
        if (selectedTrack == nullptr || selectedTrack->sampleHelper == nullptr || !IsVideoType(*selectedTrack)) {
            continue;
        }
        SampleReadInfo sampleInfo;
        int64_t selectedDtsUs = 0;
        Status ret = FindSampleAtOrAfterPts(selectedTrack, targetPtsUs, sampleInfo, selectedDtsUs);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Find selected video sample by seek PTS failed");
        if (sampleInfo.found && selectedDtsUs < cursorDtsUs) {
            cursorDtsUs = selectedDtsUs;
            cursorPos = sampleInfo.view.pos;
        }
    }
    return Status::OK;
}

std::shared_ptr<MPEG4AtomParser::Track> MPEG4DemuxerPlugin::FindTrackById(int32_t trackId)
{
    auto track = firstTrack_;
    while (track && static_cast<int32_t>(track->trackIndex) != trackId) {
        track = track->next;
    }
    return track;
}

Status MPEG4DemuxerPlugin::SelectTrack(uint32_t trackId)
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    FALSE_RETURN_V_MSG_E(inited_, Status::ERROR_NULL_POINTER, "Not initialized");
    int32_t trackCount;
    FALSE_RETURN_V_MSG_E(mediaInfo_.general.Get<Tag::MEDIA_TRACK_COUNT>(trackCount),
        Status::ERROR_INVALID_DATA, "Get track count failed");
    FALSE_RETURN_V_MSG_E(trackId < static_cast<uint32_t>(trackCount), Status::ERROR_INVALID_PARAMETER,
        "Invalid trackId=" PUBLIC_LOG_U32 ", trackCount=" PUBLIC_LOG_D32, trackId, trackCount);

    auto currentTrack = FindTrackById(trackId);
    FALSE_RETURN_V_MSG_E(currentTrack != nullptr, Status::ERROR_NULL_POINTER,
        "Track not found: trackId=" PUBLIC_LOG_U32, trackId);
    if (!IsSupportedTrack(currentTrack)) {
        return Status::ERROR_INVALID_PARAMETER;
    }
    MEDIA_LOG_I("trackId=" PUBLIC_LOG_U32, trackId);

    Status ret = PrepareTrackForSelection(currentTrack);
    if (ret != Status::OK) {
        return ret;
    }
    return CommitTrackSelection(trackId, currentTrack);
}

Status MPEG4DemuxerPlugin::PrepareTrackForSelection(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    bool alignBySeekPts = false;
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        alignBySeekPts = cachePhase_ == CachePhase::RUNTIME && readCursor_.usePresentationTime;
    }
    if (!alignBySeekPts) {
        return Status::OK;
    }

    // Seek stops the async reader. Build a dense index lazily for the newly selected track,
    // since seek synchronization previously indexed only tracks that were selected then.
    ReleaseReadLoop();
    Status ret = track->sampleHelper->EnsureDenseIndex();
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Build sample index for seek-aligned track failed");
    return Status::OK;
}

Status MPEG4DemuxerPlugin::CommitTrackSelection(uint32_t trackId,
    const std::shared_ptr<MPEG4AtomParser::Track>& currentTrack)
{
    std::lock_guard<std::mutex> configLock(readConfigMutex_);
    FALSE_RETURN_V_MSG_D(!TrackIsSelectedLocked(trackId), Status::OK,
        "Track " PUBLIC_LOG_U32 " has been selected", trackId);
    if (cachePhase_ == CachePhase::RUNTIME) {
        ClearTrackCache(trackId);
        pendingWebVttSamples_.erase(trackId);
        ReadCursor inFlightCursor;
        const ReadCursor* alignmentCursor = nullptr;
        if (hasInFlightSample_ && (!readCursor_.valid ||
            inFlightSampleDtsUs_ > readCursor_.dtsUs ||
            (inFlightSampleDtsUs_ == readCursor_.dtsUs && inFlightSampleInfo_.view.pos > readCursor_.pos))) {
            // The worker has already chosen this packet and may have advanced the shared demux
            // position, but the epoch change will reject its cache commit. Use its position only
            // as this track's start boundary; do not publish it as the committed read cursor.
            inFlightCursor = readCursor_;
            inFlightCursor.valid = true;
            inFlightCursor.dtsUs = inFlightSampleDtsUs_;
            inFlightCursor.pos = inFlightSampleInfo_.view.pos;
            inFlightCursor.usePresentationTime = false;
            alignmentCursor = &inFlightCursor;
        }
        Status ret = AlignTrackToReadCursorLocked(currentTrack, alignmentCursor);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Align selected track to read cursor failed");
        trackMtx_[trackId] = std::make_shared<std::mutex>();
    } else if (trackMtx_.find(trackId) == trackMtx_.end()) {
        trackMtx_[trackId] = std::make_shared<std::mutex>();
    }
    bool firstSelected = AppendSelectedTrack(trackId);
    ++readConfigEpoch_;
    if (firstSelected) {
        trackId_.store(trackId, std::memory_order_release);
        isPauseReadPacket_.store(false, std::memory_order_release);
        readLoopCv_.notify_all();
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::UnselectTrack(uint32_t trackId)
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    FALSE_RETURN_V_MSG_E(inited_, Status::ERROR_NULL_POINTER, "Not initialized");
    int32_t trackCount;
    FALSE_RETURN_V_MSG_E(mediaInfo_.general.Get<Tag::MEDIA_TRACK_COUNT>(trackCount),
        Status::ERROR_INVALID_DATA, "Get track count failed");
    FALSE_RETURN_V_MSG_E(trackId < static_cast<uint32_t>(trackCount), Status::ERROR_INVALID_PARAMETER,
        "Invalid trackId=" PUBLIC_LOG_U32 ", trackCount=" PUBLIC_LOG_D32, trackId, trackCount);

    std::lock_guard<std::mutex> configLock(readConfigMutex_);
    FALSE_RETURN_V_MSG_D(RemoveSelectedTrack(trackId), Status::OK,
        "Track " PUBLIC_LOG_U32 " is not in selected list", trackId);
    if (cachePhase_ == CachePhase::RUNTIME) {
        trackMtx_.erase(trackId);
        pendingWebVttSamples_.erase(trackId);
        ClearTrackCache(trackId);
    }
    ++readConfigEpoch_;
    uint32_t firstSelectedTrackId = 0;
    bool hasSelectedTrack = GetFirstSelectedTrack(firstSelectedTrackId);
    if (trackId_.load(std::memory_order_acquire) == trackId) {
        if (hasSelectedTrack) {
            trackId_.store(firstSelectedTrackId, std::memory_order_release);
            isPauseReadPacket_.store(false, std::memory_order_release);
        } else {
            isPauseReadPacket_.store(true, std::memory_order_release);
        }
        readLoopCv_.notify_all();
    }
    ResetMpegAudioParserTrack(*this, trackId);
    MEDIA_LOG_I("trackId=" PUBLIC_LOG_U32, trackId);
    return Status::OK;
}

Status MPEG4DemuxerPlugin::DynamicBaseTrackSelect(int64_t seekTime, int64_t &maxPts, int32_t &baseTrackIndex)
{
    int64_t minPts = INT64_MAX;
    int32_t baseTrackTimeBase = 0;
    bool baseTrackIsVideo = false;
    for (const auto& currentTrackId : selectedTrackIds_) {
        auto track = FindTrackById(currentTrackId);
        FALSE_RETURN_V_MSG_D(IsValidTrack(track), Status::ERROR_NULL_POINTER, "Track is nullptr");
        int32_t trackTimeBase = track->timeScale;
        FALSE_RETURN_V_NOLOG(trackTimeBase > 0, Status::ERROR_INVALID_PARAMETER);
        bool editListApplied = track->sampleHelper->HasAppliedEditList();
        int64_t timeDelay = 0;
        FALSE_RETURN_V_MSG_D(editListApplied ||
            !__builtin_sub_overflow(track->elstInitEmptyEdit, minElstInitEmptyEdit_, &timeDelay),
            Status::ERROR_INVALID_PARAMETER, "Seek time overflow");
        int64_t timeDelayToPts = 0;
        FALSE_RETURN_V_MSG_D(ConvertTimeScale(timeDelay, static_cast<int64_t>(trackTimeBase), 1000LL,
            &timeDelayToPts) == Status::OK, Status::ERROR_INVALID_PARAMETER, "mul overflow");
        int64_t seekTimeWithStart = seekTime;
        FALSE_RETURN_V_MSG_D(!editListApplied ||
            !__builtin_add_overflow(seekTime, track->elstInitEmptyEdit, &seekTimeWithStart),
            Status::ERROR_INVALID_PARAMETER, "Seek time overflow");
        FALSE_RETURN_V_MSG_D(!__builtin_sub_overflow(seekTimeWithStart, timeDelay, &seekTimeWithStart),
            Status::ERROR_INVALID_PARAMETER, "Seek time overflow");
        int64_t seekTimeToPts;
        FALSE_RETURN_V_MSG_D(ConvertTimeScale(seekTimeWithStart, static_cast<int64_t>(trackTimeBase),
            1000LL, &seekTimeToPts) == Status::OK, Status::ERROR_INVALID_PARAMETER, "mul overflow");
        FALSE_RETURN_V_MSG_D(editListApplied ||
            !__builtin_add_overflow(seekTimeToPts, track->elstShiftStartTime, &seekTimeToPts),
            Status::ERROR_INVALID_PARAMETER, "Seek time overflow");

        FALSE_RETURN_V_MSG_D(!track->sampleHelper->IsSampleIndexEmpty(), Status::ERROR_NULL_POINTER,
            "sampleIndexEntry_ is empty");
        int64_t firstPts = 0;
        FALSE_RETURN_V_MSG_D(track->sampleHelper->GetSamplePts(0, firstPts) == Status::OK,
            Status::ERROR_INVALID_DATA, "Get first sample pts failed");
        if (seekTimeToPts >= firstPts && seekTimeToPts < track->sampleHelper->lastPTS_) {
            DynamicBaseTrackState state {minPts, baseTrackTimeBase, baseTrackIsVideo, baseTrackIndex};
            Status ret = UpdateDynamicBaseTrack(track, currentTrackId, timeDelayToPts, state);
            FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Update dynamic base track failed");
        }
        int64_t lastPtsWithDelay = 0;
        FALSE_RETURN_V_MSG_D(!__builtin_add_overflow(track->sampleHelper->lastPTS_, timeDelayToPts,
            &lastPtsWithDelay),
            Status::ERROR_INVALID_PARAMETER, "Seek time overflow");
        FALSE_RETURN_V_MSG_D(ConvertTimeScale(lastPtsWithDelay, 1000LL, static_cast<int64_t>(trackTimeBase),
            &lastPtsWithDelay) == Status::OK, Status::ERROR_INVALID_PARAMETER, "mul overflow");
        maxPts = std::max(maxPts, lastPtsWithDelay);
    }
    MEDIA_LOG_D("Selected track " PUBLIC_LOG_D32 " with smallest PTS:" PUBLIC_LOG_D64, baseTrackIndex, minPts);
    return Status::OK;
}

Status MPEG4DemuxerPlugin::UpdateDynamicBaseTrack(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    uint32_t trackId, int64_t timeDelayToPts, DynamicBaseTrackState& state)
{
    int32_t trackTimeBase = track->timeScale;
    FALSE_RETURN_V_MSG_D(trackTimeBase > 0, Status::ERROR_INVALID_PARAMETER, "Get track time scale failed");
    int64_t convertedMinPts = INT64_MAX;
    if (state.minPts != INT64_MAX) {
        FALSE_RETURN_V_MSG_D(ConvertTimeScale(state.minPts, static_cast<int64_t>(trackTimeBase),
            static_cast<int64_t>(state.baseTrackTimeBase), &convertedMinPts) == Status::OK,
            Status::ERROR_INVALID_PARAMETER, "mul overflow");
    }
    bool isVideoTrack = IsVideoType(*track);
    int64_t firstPts = 0;
    FALSE_RETURN_V_MSG_D(track->sampleHelper->GetSamplePts(0, firstPts) == Status::OK,
        Status::ERROR_INVALID_DATA, "Get first sample pts failed");
    int64_t trackPtsWithDelay = 0;
    FALSE_RETURN_V_MSG_D(!__builtin_add_overflow(firstPts, timeDelayToPts, &trackPtsWithDelay),
        Status::ERROR_INVALID_PARAMETER, "Seek time overflow");
    bool shouldUpdate = isVideoTrack ? (!state.baseTrackIsVideo || trackPtsWithDelay < convertedMinPts) :
        (!state.baseTrackIsVideo && trackPtsWithDelay < convertedMinPts);
    if (shouldUpdate) {
        state.baseTrackIndex = static_cast<int32_t>(trackId);
        state.minPts = trackPtsWithDelay;
        state.baseTrackTimeBase = trackTimeBase;
        state.baseTrackIsVideo = isVideoTrack;
    }
    return Status::OK;
}

// find base track & calculate absolute delay time
Status MPEG4DemuxerPlugin::FindBaseTrackAndCalcDelay(int64_t seekTime, SeekMode mode, int32_t &baseTrackIndex)
{
    for (const auto& currentTrackId : selectedTrackIds_) {
        auto track = FindTrackById(currentTrackId);
        FALSE_RETURN_V_MSG_D(track != nullptr, Status::ERROR_NULL_POINTER, "Track is nullptr");
        if (track->sampleHelper != nullptr && track->sampleHelper->HasAppliedEditList()) {
            continue;
        }
        // calculate the absolute delay time of selected tracks
        minElstInitEmptyEdit_ = (track->elstInitEmptyEdit > 0) ?
            std::min(minElstInitEmptyEdit_, track->elstInitEmptyEdit) : 0;
    }
    if (minElstInitEmptyEdit_ == INT64_MAX) {
        minElstInitEmptyEdit_ = 0;
    }

    int64_t maxPts = 0; // ms
    FALSE_RETURN_V_MSG_D(DynamicBaseTrackSelect(seekTime, maxPts, baseTrackIndex) == Status::OK,
        Status::ERROR_INVALID_PARAMETER, "Find base track failed");
    relativeEndPts_ = static_cast<uint64_t>(maxPts);
    if (seekTime > static_cast<int64_t>(relativeEndPts_) && mode == SeekMode::SEEK_NEXT_SYNC) {
        MEDIA_LOG_D("Seek time " PUBLIC_LOG_D64 " exceeds stream end " PUBLIC_LOG_U64
            ", clamp to stream duration", seekTime, relativeEndPts_);
    }
    MEDIA_LOG_D("Find base track ID: " PUBLIC_LOG_D32 ", minElstInitEmptyEdit_=" PUBLIC_LOG_D64,
        baseTrackIndex, minElstInitEmptyEdit_);
    return Status::OK;
}

// LCOV_EXCL_START
Status MPEG4DemuxerPlugin::FindFragmentSyncSample(uint32_t fragmentIndex, std::shared_ptr<MPEG4AtomParser::Track> track)
{
    int64_t moofOffset = fragmentEntry_[fragmentIndex].moofOffset;
    for (const auto& selectedTrackId : selectedTrackIds_) {
        uint32_t currentTrackId = selectedTrackId;
        auto currentTrack = FindTrackById(currentTrackId);
        FALSE_RETURN_V_MSG_D(currentTrack != nullptr, Status::ERROR_NULL_POINTER, "Track is nullptr");
        uint32_t sampleIndex = 0;
        FALSE_RETURN_V_MSG_D(currentTrack->sampleHelper->FindFirstSampleAfterPosition(moofOffset, sampleIndex) ==
            Status::OK, Status::ERROR_INVALID_DATA, "Find fragment sample failed");
        FALSE_RETURN_V_NOLOG(sampleIndex + 1 < currentTrack->sampleHelper->GetSampleCount(), Status::ERROR_UNKNOWN);
        currentTrack->currentSampleIndex = sampleIndex;
        currentTrack->currentSamplePos = 0;
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::FindFragmentAtTime(int64_t fragmentSeekTime, SeekMode flag,
    std::shared_ptr<MPEG4AtomParser::Track> track, bool &findFragmentSync)
{
    FALSE_RETURN_V_NOLOG(fragmentSeekTime >= fragmentEntry_.front().firstDts, Status::OK);
    FALSE_RETURN_V_NOLOG(fragmentSeekTime <= fragmentEntry_.back().firstDts + fragmentEntry_.back().duration,
        Status::ERROR_INVALID_PARAMETER);

    auto& entry = fragmentEntry_;
    auto it = std::lower_bound(entry.begin(), entry.end(), fragmentSeekTime,
        [](const MPEG4AtomParser::FragmentEntry& a, int64_t b) { return a.firstDts < b; });
    if (it == entry.end()) {
        it = entry.end() - 1;
    }
    uint32_t fragmentIndex = static_cast<uint32_t>(std::distance(entry.begin(), it));
    if (fragmentSeekTime != fragmentEntry_[fragmentIndex].firstDts) {
        fragmentIndex = fragmentIndex ? fragmentIndex - 1 : 0;
    }
    currentFragment_ = fragmentIndex;
    MEDIA_LOG_D("Find fragment " PUBLIC_LOG_U32, fragmentIndex);
    if (!entry[fragmentIndex].hasRead) {
        int64_t moofOffset = entry[fragmentIndex].moofOffset;
        FALSE_RETURN_V_MSG_D(ParseMoof(moofOffset) == Status::OK, Status::ERROR_INVALID_PARAMETER, "ParseMoof failed");
    }
    bool hasVideoTrack = false;
    mediaInfo_.general.Get<Tag::MEDIA_HAS_VIDEO>(hasVideoTrack);
    if (hasVideoTrack && FindFragmentSyncSample(fragmentIndex, track) == Status::OK) {
        findFragmentSync = true;
    }
    return Status::OK;
}
// LCOV_EXCL_STOP

Status MPEG4DemuxerPlugin::FragmentSeek(int64_t seekTime, SeekMode mode, int32_t trackIndex, bool &findFragmentSync)
{
    Status ret = Status::OK;
    auto track = FindTrackById(trackIndex);
    FALSE_RETURN_V_MSG_D(track != nullptr, Status::ERROR_NULL_POINTER, "Track is nullptr");
    if (!fragmentEntry_.empty()) {
        ret = FindFragmentAtTime(seekTime, mode, track, findFragmentSync);
    }
    return ret;
}

Status MPEG4DemuxerPlugin::CalculateRealSeekTime(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    int64_t seekTime, int64_t& realSeekTime)
{
    FALSE_RETURN_V_MSG_D(track->trackIndex < mediaInfo_.tracks.size(), Status::ERROR_INVALID_DATA,
        "Invalid track index");
    int64_t trackStartTimeUs = 0;
    FALSE_RETURN_V_MSG_D(mediaInfo_.tracks[track->trackIndex].Get<Tag::MEDIA_START_TIME>(trackStartTimeUs),
        Status::ERROR_INVALID_DATA, "Get track start time failed");
    int64_t seekTimeNs = 0;
    int64_t trackStartTimeNs = 0;
    FALSE_RETURN_V_MSG_D(!__builtin_mul_overflow(seekTime, static_cast<int64_t>(MS_TO_NS), &seekTimeNs) &&
        !__builtin_mul_overflow(trackStartTimeUs, US_TO_NS, &trackStartTimeNs) &&
        !__builtin_add_overflow(seekTimeNs, trackStartTimeNs, &realSeekTime),
        Status::ERROR_INVALID_PARAMETER, "Real seek time overflow");
    return Status::OK;
}

Status MPEG4DemuxerPlugin::ValidateElstShiftStartTimeScale(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    const SeekTimeContext& context) const
{
    FALSE_RETURN_V_NOLOG(!context.editListApplied, Status::OK);
    int64_t startTime = 0;
    FALSE_RETURN_V_MSG_D(ConvertTimeScale(track->elstShiftStartTime, 1000LL, context.baseTrackTimeScale,
        &startTime) == Status::OK, Status::ERROR_INVALID_PARAMETER, "mul overflow");
    return Status::OK;
}

Status MPEG4DemuxerPlugin::ClampSeekTimeToStreamDuration(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    SeekTimeContext& context)
{
    int64_t streamDuration = track->duration;
    if (context.editListApplied && track->sampleHelper != nullptr) {
        streamDuration = std::max(track->sampleHelper->totalDuration_, track->sampleHelper->lastPTS_);
    }
    // Align with MOV/MP4: when timestamp is out of stream duration but inside file duration, seek to end of stream.
    if (streamDuration <= 0 || context.trackSeekTime <= streamDuration) {
        return Status::OK;
    }
    MEDIA_LOG_D("Out of stream, seek to " PUBLIC_LOG_D64, context.trackSeekTime);
    context.trackSeekTime = streamDuration;
    int64_t syncTrackTime = context.trackSeekTime;
    if (!context.editListApplied) {
        syncTrackTime -= track->elstShiftStartTime;
        if (syncTrackTime < 0) {
            MEDIA_LOG_D("Clamp negative sync track time " PUBLIC_LOG_D64 " to 0", syncTrackTime);
            syncTrackTime = 0;
        }
    }
    FALSE_RETURN_V_MSG_D(ConvertTimeScale(syncTrackTime, 1000LL, context.baseTrackTimeScale,
        &context.syncSeekTime) == Status::OK, Status::ERROR_INVALID_PARAMETER, "mul overflow");
    if (!context.editListApplied) {
        FALSE_RETURN_V_MSG_D(!__builtin_add_overflow(context.syncSeekTime, track->elstInitEmptyEdit,
            &context.syncSeekTime), Status::ERROR_INVALID_PARAMETER, "Seek time overflow");
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::PrepareSeekTime(const std::shared_ptr<MPEG4AtomParser::Track>& track, int64_t seekTime,
    int64_t& realSeekTime, SeekTimeContext& context)
{
    FALSE_RETURN_V_MSG_D(track != nullptr, Status::ERROR_NULL_POINTER, "Track is nullptr");
    context.syncSeekTime = seekTime;
    context.editListApplied = track->sampleHelper != nullptr && track->sampleHelper->HasAppliedEditList();
    if (context.editListApplied) {
        FALSE_RETURN_V_MSG_D(!__builtin_add_overflow(seekTime, track->elstInitEmptyEdit, &context.relativeSeekTime),
            Status::ERROR_INVALID_PARAMETER, "Seek time overflow");
    } else {
        context.relativeSeekTime = seekTime - (track->elstInitEmptyEdit - minElstInitEmptyEdit_);
    }
    context.baseTrackTimeScale = track->timeScale;
    FALSE_RETURN_V_NOLOG(context.baseTrackTimeScale > 0, Status::ERROR_INVALID_PARAMETER);
    Status ret = ValidateElstShiftStartTimeScale(track, context);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Validate elst shift start time scale failed");
    ret = CalculateRealSeekTime(track, seekTime, realSeekTime);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Calculate real seek time failed");

    FALSE_RETURN_V_MSG_D(ConvertTimeScale(context.relativeSeekTime, static_cast<int64_t>(context.baseTrackTimeScale),
        1000LL, &context.trackSeekTime) == Status::OK, Status::ERROR_INVALID_PARAMETER, "mul overflow");
    if (!context.editListApplied) {
        context.trackSeekTime += track->elstShiftStartTime;
    }
    return ClampSeekTimeToStreamDuration(track, context);
}

Status MPEG4DemuxerPlugin::FindSeekSampleIndex(const std::shared_ptr<MPEG4AtomParser::Track>& track,
    SeekSampleIndexContext& context)
{
    size_t sampleCount = track->sampleHelper->GetSampleCount();
    Status ret = track->sampleHelper->FindSyncSampleByPts(
        context.trackSeekTime, context.isBaseTrack, context.mode, context.sampleIndex);
    // If seektime > last I-frame and within the track range, and the SeekMode is SEEK_NEXT_SYNC, seek to the EOS frame
    context.sampleIndex = (ret != Status::OK && context.mode == SeekMode::SEEK_NEXT_SYNC) ?
        sampleCount : context.sampleIndex;
    bool isVideo = IsVideoType(*track);
    if (isVideo && context.seekTime - minElstInitEmptyEdit_ < static_cast<int64_t>(relativeEndPts_) &&
        context.sampleIndex == sampleCount) {
        context.isBaseTrack = false;
    }
    MEDIA_LOG_D("Find sync sample " PUBLIC_LOG_D32 " in track " PUBLIC_LOG_D32,
        context.sampleIndex, track->trackIndex);
    return ret;
}

Status MPEG4DemuxerPlugin::DoSeekInternal(int32_t trackIndex, int64_t seekTime, SeekMode mode, int64_t& realSeekTime)
{
    auto track = FindTrackById(trackIndex);
    FALSE_RETURN_V_MSG_D(track != nullptr, Status::ERROR_NULL_POINTER, "Track is nullptr");
    SeekTimeContext seekContext;
    Status ret = PrepareSeekTime(track, seekTime, realSeekTime, seekContext);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Prepare seek time failed");
    MEDIA_LOG_D("Time [" PUBLIC_LOG_D64 "/" PUBLIC_LOG_D64 "] mode [" PUBLIC_LOG_D32 "]", seekTime,
        realSeekTime, static_cast<int32_t>(mode));

    bool findFragmentSync = false;
    ret = FragmentSeek(seekContext.trackSeekTime, mode, trackIndex, findFragmentSync);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "FindFragmentAtTime failed");
    FALSE_RETURN_V_NOLOG(!findFragmentSync, ret);

    bool isVideo = IsVideoType(*track);
    SeekSampleIndexContext sampleContext {seekContext.syncSeekTime, seekContext.trackSeekTime, mode};
    ret = FindSeekSampleIndex(track, sampleContext);
    if (isVideo && mode == SeekMode::SEEK_NEXT_SYNC && ret != Status::OK) {
        MEDIA_LOG_D("Seek failed, err: Not next key frame");
        return Status::ERROR_OUT_OF_RANGE;
    }

    int64_t syncSeekTime = seekContext.syncSeekTime;
    if (isVideo) {
        VideoSyncSeekContext context {
            sampleContext.sampleIndex, sampleContext.isBaseTrack, seekContext.editListApplied,
            seekContext.baseTrackTimeScale, syncSeekTime
        };
        ret = GetVideoSyncSeekTime(track, context);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Get video sync seek time failed");
    }
    SeekMode multiTrackMode = mode;
    // Keep exact closest hits in NEXT mode to match current MOV/MP4-parity count expectations.
    if (mode == SeekMode::SEEK_CLOSEST_SYNC && syncSeekTime < seekTime) {
        multiTrackMode = SeekMode::SEEK_PREVIOUS_SYNC;
    } else if (mode == SeekMode::SEEK_CLOSEST_SYNC) {
        multiTrackMode = SeekMode::SEEK_NEXT_SYNC;
    }
    ret = MultiTrackSync(trackIndex, !sampleContext.isBaseTrack, syncSeekTime, multiTrackMode);  // 多轨同步
    if (ret == Status::OK) {
        track->currentSampleIndex = sampleContext.sampleIndex;
        track->currentSamplePos = 0;
        readCache_->Invalidate();
    }
    return ret;
}

Status MPEG4DemuxerPlugin::GetVideoSyncSeekTime(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, VideoSyncSeekContext& context)
{
    size_t sampleCount = track->sampleHelper->GetSampleCount();
    int64_t syncPts = 0;
    if (!context.isBaseTrack) {
        FALSE_RETURN_V_MSG_D(sampleCount > 0, Status::ERROR_INVALID_DATA, "Sample index entry is empty");
        FALSE_RETURN_V_MSG_D(track->sampleHelper->GetSamplePts(static_cast<uint32_t>(sampleCount - 1), syncPts) ==
            Status::OK, Status::ERROR_INVALID_DATA, "Get last sample pts failed");
    } else {
        FALSE_RETURN_V_MSG_D(context.sampleIndex < sampleCount, Status::ERROR_INVALID_DATA,
            "Invalid sync sample index");
        FALSE_RETURN_V_MSG_D(track->sampleHelper->GetSamplePts(context.sampleIndex, syncPts) == Status::OK,
            Status::ERROR_INVALID_DATA, "Get sync sample pts failed");
    }
    if (!context.editListApplied) {
        syncPts -= track->elstShiftStartTime;
    }
    FALSE_RETURN_V_MSG_D(ConvertTimeScale(syncPts, 1000LL, context.baseTrackTimeScale,
        &context.syncSeekTime) == Status::OK, Status::ERROR_INVALID_PARAMETER, "mul overflow");
    if (!context.editListApplied) {
        context.syncSeekTime += track->elstInitEmptyEdit;
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::MultiTrackSync(int32_t trackIndex, bool isBaseTrack, int64_t syncSeekTime, SeekMode mode)
{
    for (const auto& selectedTrackId : selectedTrackIds_) {
        int32_t currentTrackId = static_cast<int32_t>(selectedTrackId);
        if (currentTrackId == trackIndex) {
            continue;
        }
        auto otherTrack = FindTrackById(currentTrackId);
        FALSE_RETURN_V_MSG_D(otherTrack != nullptr, Status::ERROR_NULL_POINTER, "Track is nullptr");

        int64_t adjustSeekTime = 0;
        uint32_t otherSampleIndex = 0;
        adjustSeekTime = syncSeekTime - otherTrack->elstInitEmptyEdit;
        int32_t otherTrackTimeScale = otherTrack->timeScale;
        FALSE_RETURN_V_NOLOG(otherTrackTimeScale > 0, Status::ERROR_INVALID_PARAMETER);

        int64_t otherTrackSeekTime = 0;
        bool editListApplied = otherTrack->sampleHelper != nullptr && otherTrack->sampleHelper->HasAppliedEditList();
        if (editListApplied) {
            adjustSeekTime = syncSeekTime;
        }
        FALSE_RETURN_V_MSG_D(ConvertTimeScale(adjustSeekTime, static_cast<int64_t>(otherTrackTimeScale), 1000LL,
            &otherTrackSeekTime) == Status::OK, Status::ERROR_INVALID_PARAMETER, "mul overflow");
        if (!editListApplied) {
            otherTrackSeekTime += otherTrack->elstShiftStartTime;
        }
        Status syncRet = otherTrack->sampleHelper->FindSyncSampleByPts(
            otherTrackSeekTime, isBaseTrack, mode, otherSampleIndex);
        if (syncRet == Status::OK) {
            otherTrack->currentSampleIndex = otherSampleIndex;
            otherTrack->currentSamplePos = 0;
            MEDIA_LOG_D("Sync track " PUBLIC_LOG_D32 " to sample " PUBLIC_LOG_D32 " at time " PUBLIC_LOG_D64
                ", mode " PUBLIC_LOG_D32,
                currentTrackId, otherSampleIndex, adjustSeekTime, static_cast<int32_t>(mode));
        } else {
            MEDIA_LOG_D("Failed to sync track " PUBLIC_LOG_D32 " to time " PUBLIC_LOG_D64,
                currentTrackId, adjustSeekTime);
        }
    }
    // FFmpeg seeks the container by the selected video stream and does not fail the seek solely because an
    // auxiliary track has no sample at that RAP timestamp. Keep the resolved primary-track position playable.
    return Status::OK;
}

int MPEG4DemuxerPlugin::SelectSeekTrack()
{
    int trackIndex = static_cast<int>(selectedTrackIds_[0]);
    for (size_t i = 1; i < selectedTrackIds_.size(); i++) {
        int idx = static_cast<int>(selectedTrackIds_[i]);
        auto track = FindTrackById(idx);
        if (track == nullptr) {
            continue;
        }
        if (IsVideoType(*track)) {
            return idx;
        }
    }
    return trackIndex;
}

Status MPEG4DemuxerPlugin::CheckSeekParams(int64_t seekTime, SeekMode mode) const
{
    FALSE_RETURN_V_MSG_E(inited_, Status::ERROR_NULL_POINTER, "Not initialized");
    FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track selected");
    FALSE_RETURN_V_MSG_D(seekTime >= 0 && seekTime <= INT64_MAX / MS_TO_NS, Status::ERROR_INVALID_PARAMETER,
        "Seek time " PUBLIC_LOG_D64 " is not supported", seekTime);
    FALSE_RETURN_V_MSG_E(g_seekMode.find(mode) != g_seekMode.end(), Status::ERROR_INVALID_PARAMETER,
        "Unsupported seek mode=" PUBLIC_LOG_U32, static_cast<uint32_t>(mode));
    return Status::OK;
}

Status MPEG4DemuxerPlugin::SeekTo(int32_t trackId, int64_t seekTime, SeekMode mode, int64_t &realSeekTime)
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    MediaAVCodec::AVCodecTrace trace("SeekTo");

    Status check = CheckSeekParams(seekTime, mode);
    FALSE_RETURN_V_NOLOG(check == Status::OK, check);
    if (!CheckSeekTimeInFileDuration(mediaInfo_, seekTime)) {
        return LogSeekBoundaryResult(seekTime, mode, Status::ERROR_INVALID_OPERATION);
    }

    Status denseRet = EnsureSelectedTracksDense();
    if (denseRet != Status::OK) {
        return LogSeekBoundaryResult(seekTime, mode, denseRet);
    }
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        InvalidateTrackCachesLocked(false, false);
        readCursor_ = ReadCursor {};
    }

    trackId = SelectSeekTrack();
    Status ret = FindBaseTrackAndCalcDelay(seekTime, mode, trackId); // find base track
    if (ret != Status::OK) {
        return LogSeekBoundaryResult(seekTime, mode, ret);
    }
    ret = DoSeekInternal(trackId, seekTime, mode, realSeekTime);
    if (ret == Status::OK) {
        auto seekTrack = FindTrackById(trackId);
        if (seekTrack == nullptr) {
            return LogSeekBoundaryResult(seekTime, mode, Status::ERROR_NULL_POINTER);
        }
        ret = SetReadCursorFromSeek(static_cast<uint32_t>(trackId), seekTrack->currentSampleIndex, mode);
    }
    return LogSeekBoundaryResult(seekTime, mode, ret);
}

Status MPEG4DemuxerPlugin::EnsureSelectedTracksDense()
{
    // Dense index construction mutates sample-helper state, so no async reader may access it concurrently.
    // Caller must hold sharedMutex_ exclusively: the read loop itself never takes that mutex, so the
    // join inside ReleaseReadLoop is what actually stops it.
    ReleaseReadLoop();
    for (uint32_t trackId : selectedTrackIds_) {
        auto track = FindTrackById(static_cast<int32_t>(trackId));
        FALSE_RETURN_V_NOLOG(track != nullptr && track->sampleHelper != nullptr, Status::ERROR_INVALID_DATA);
        Status ret = track->sampleHelper->EnsureDenseIndex();
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Build dense index failed for track " PUBLIC_LOG_U32,
            trackId);
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::SeekToStart()
{
    MEDIA_LOG_D("In");
    MediaAVCodec::AVCodecTrace trace("SeekToStart");
    {
        // The dense index build and the reset both mutate track state, so one exclusive scope covers
        // them. The async read loop never takes this mutex; the join inside ReleaseReadLoop stops it,
        // and the mutex keeps a concurrent ReadSample from restarting it meanwhile.
        std::lock_guard<std::shared_mutex> lock(sharedMutex_);
        auto denseRet = EnsureSelectedTracksDense();
        FALSE_RETURN_V_MSG_D(denseRet == Status::OK, denseRet, "Build dense sample index failed");
        if (SeekToStartInternal() == Status::OK) {
            return Status::OK;
        }
    }
    MEDIA_LOG_D("Use default seekto");
    int64_t realSeekTime = 0;
    auto ret = SeekTo(-1, 0, SeekMode::SEEK_PREVIOUS_SYNC, realSeekTime);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "SeekToStart failed");
    return Status::OK;
}

// LCOV_EXCL_START
Status MPEG4DemuxerPlugin::ParseMoof(int64_t offset)
{
    auto parser = std::make_shared<MPEG4AtomParser>();
    FALSE_RETURN_V_MSG_D(parser != nullptr, Status::ERROR_NO_MEMORY, "parser allocation failed");
    auto dataReader = std::make_shared<DemuxerDataReader>();
    FALSE_RETURN_V_MSG_D(dataReader != nullptr, Status::ERROR_NO_MEMORY, "dataReader allocation failed");
    dataReader->SetDataReader(dataSource_);
    int64_t timeoutMs = readTimeoutMs_.load(std::memory_order_acquire);
    if (timeoutMs >= 0) {
        dataReader->SetReadTimeoutForInitSeek(timeoutMs);
    }
    parser->SetDataReader(dataReader);
    parser->SetSeekable(seekable_);
    parser->GetFragmentEntry(fragmentEntry_);
    Status ret = parser->ParseMoof(firstTrack_, offset);
    parser->GetFragmentEntry(fragmentEntry_);

    return ret;
}
// LCOV_EXCL_STOP

Status MPEG4DemuxerPlugin::FindValidSample(SampleReadInfo& sampleInfo)
{
    std::lock_guard<std::mutex> configLock(readConfigMutex_);
    const std::vector<uint32_t> trackIds = selectedTrackIds_.empty() ? avTrackIds_ : selectedTrackIds_;
    for (const auto& trackId : trackIds) {
        auto currentTrack = FindTrackById(trackId);
        FALSE_RETURN_V_MSG_D(currentTrack != nullptr && currentTrack->sampleHelper != nullptr,
            Status::ERROR_NULL_POINTER, "Track is nullptr");

        uint32_t index = currentTrack->currentSampleIndex;
        uint32_t numSamples = static_cast<uint32_t>(currentTrack->sampleHelper->GetSampleCount());
        if (index >= numSamples) {
            continue;
        }
        MPEG4SampleHelper::SampleIndexView currentView;
        FALSE_RETURN_V_MSG_D(GetSampleView(currentTrack, index, currentView), Status::ERROR_INVALID_DATA,
            "Get sample view failed");
        if (!sampleInfo.found || currentView.pos < sampleInfo.view.pos) {
            sampleInfo.trackId = currentTrack->trackIndex;
            sampleInfo.sampleIndex = index;
            sampleInfo.view = currentView;
            sampleInfo.found = true;
        }
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::GetUnseekableSampleInfo(SampleReadInfo& sampleInfo)
{
    FALSE_RETURN_V_MSG_D(!isInterruptNeeded_.load(), Status::ERROR_WRONG_STATE, "ReadSample interrupt");
    bool hasFoundSample = false;
    bool tryNextMoof = false;
    while (!hasFoundSample) {
        sampleInfo = SampleReadInfo {};
        FALSE_RETURN_V_NOLOG(FindValidSample(sampleInfo) == Status::OK, Status::ERROR_NULL_POINTER);
        if (!sampleInfo.found && !fragmentEntry_.empty() && !tryNextMoof && !readToEnd_) {
            // All moof should be parsed during initialization now
            // If still no sample, we've reached end of all fragments
            return Status::END_OF_STREAM;
        } else if (!sampleInfo.found) {
            return Status::END_OF_STREAM;
        }

        MEDIA_LOG_D("Sample: pos=" PUBLIC_LOG_D64 ", size=" PUBLIC_LOG_D32 ", trackId=" PUBLIC_LOG_U32,
            sampleInfo.view.pos, sampleInfo.view.size, sampleInfo.trackId);
        hasFoundSample = true;
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::GetSeekableSampleInfo(uint32_t trackId, SampleReadInfo& sampleInfo)
{
    FALSE_RETURN_V_MSG_D(!isInterruptNeeded_.load(), Status::ERROR_WRONG_STATE, "ReadSample interrupt");
    auto track = FindTrackById(trackId);
    FALSE_RETURN_V_MSG_D(track != nullptr, Status::ERROR_NULL_POINTER, "Track is nullptr");
    bool hasFoundSample = false;
    bool checkedFragment = false;

    while (!hasFoundSample) {
        uint32_t numSamples = static_cast<uint32_t>(track->sampleHelper->GetSampleCount());
        uint32_t index = track->currentSampleIndex;
        MPEG4SampleHelper::SampleIndexView sample;
        if (index < numSamples) {
            FALSE_RETURN_V_MSG_D(GetSampleView(track, index, sample), Status::ERROR_INVALID_DATA,
                "Get sample view failed");
        }
        if (containerFormat_.hasMoofBox && !checkedFragment) {
            int64_t nextMoofOffset = (currentFragment_ < fragmentEntry_.size() - 1) ?
                fragmentEntry_[currentFragment_ + 1].moofOffset : -1;
            checkedFragment = true;
            if (index >= numSamples || (sample.pos > nextMoofOffset && nextMoofOffset != -1)) {
                Status ret = ParseMoof(nextMoofOffset);
                FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "ParseMoof failed");
                track = FindTrackById(trackId);
                FALSE_RETURN_V_MSG_D(track != nullptr, Status::ERROR_NULL_POINTER, "Track is nullptr");
                numSamples = static_cast<uint32_t>(track->sampleHelper->GetSampleCount());
                FALSE_RETURN_V_MSG_D(index < numSamples, Status::ERROR_INVALID_DATA,
                    "ParseMoof did not produce enough samples");
                FALSE_RETURN_V_MSG_D(GetSampleView(track, index, sample), Status::ERROR_INVALID_DATA,
                    "Get sample view failed");
                ++currentFragment_;
            } else if (index >= numSamples && nextMoofOffset == -1) {
                return Status::END_OF_STREAM;
            }
        } else {
            if (index < numSamples) {
                sampleInfo.trackId = trackId;
                sampleInfo.sampleIndex = index;
                sampleInfo.view = sample;
                sampleInfo.found = true;
                MEDIA_LOG_D("next sample pos=" PUBLIC_LOG_D64 ", size=" PUBLIC_LOG_D32,
                    sampleInfo.view.pos, sampleInfo.view.size);
                hasFoundSample = true;
            } else {
                return Status::END_OF_STREAM;
            }
        }
    }

    return Status::OK;
}

Status MPEG4DemuxerPlugin::WriteSampleAttr(const SampleReadInfo& sampleInfo, std::shared_ptr<Sample> sample)
{
    auto track = FindTrackById(sampleInfo.trackId);
    FALSE_RETURN_V_MSG_D(track != nullptr, Status::ERROR_NULL_POINTER, "Track is nullptr");
    const auto& currentSample = sampleInfo.view;
    int32_t trackTimeScale = track->timeScale;
    FALSE_RETURN_V_NOLOG(trackTimeScale > 0, Status::ERROR_INVALID_PARAMETER);

    ReadSamplePacketAttr attr;
    Status ret = BuildTrackSamplePacketAttr(track, currentSample, sampleInfo.sampleIndex, attr);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Build read sample packet attr failed");
    sample->pts = attr.ptsUs;
    sample->dts = attr.dtsUs;
    sample->duration = attr.durationUs;
    sample->pos = currentSample.pos;
    sample->flag = attr.flag;
    sample->size = currentSample.size;
    sample->skipSamplesInfo = std::move(attr.skipSamplesInfo);
    // When the sample is copied in the seekable case, add it up again
    if (seekable_ == Seekable::UNSEEKABLE) {
        ++track->currentSampleIndex;
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::ProcessWebVTTSample(std::shared_ptr<MPEG4Sample> mpeg4Sample)
{
    FALSE_RETURN_V_MSG_D(mpeg4Sample != nullptr, Status::ERROR_NULL_POINTER, "Mpeg4Sample is nullptr");
    std::shared_ptr<Sample> sample = mpeg4Sample->sample;
    FALSE_RETURN_V_MSG_D(sample != nullptr && sample->data != nullptr, Status::ERROR_NULL_POINTER, "Sample is nullptr");
    FALSE_RETURN_V_NOLOG(sample->size >= BOX_HEADER_SIZE, Status::OK);

    uint8_t* data = sample->data.get();
    uint32_t boxType = GetU32Value(data + BOX_TYPE_OFFSET);
    // vtte box and other box
    if (boxType != static_cast<uint32_t>(FourccType("vttc"))) {
        return Status::OK;
    }
    // vttc box
    mpeg4Sample->isVttc = true;
    int32_t payloadSize = sample->size - BOX_HEADER_SIZE;
    uint8_t* payloadData = data + BOX_HEADER_SIZE;
    while (payloadSize >= BOX_HEADER_SIZE) {
        uint32_t tempSize = GetU32Value(payloadData);
        if (tempSize < BOX_HEADER_SIZE || tempSize > static_cast<uint32_t>(payloadSize)) {
            break;
        }
        uint32_t tempType = GetU32Value(payloadData + BOX_TYPE_OFFSET);
        if (tempType == static_cast<uint32_t>(FourccType("payl"))) {
            payloadData += BOX_HEADER_SIZE;
            payloadSize -= BOX_HEADER_SIZE;
            if (payloadSize > 0) {
                int32_t moveSize = (sample->size < payloadSize) ? sample->size : payloadSize;
                errno_t res = memmove_s(data, moveSize, payloadData, moveSize);
                FALSE_RETURN_V_MSG_D(res == EOK, Status::OK, "memmove data err");
                sample->size = payloadSize;
                data[sample->size] = '\0';
            } else {
                sample->size = 0;
            }
            break;
        } else {
            payloadData += tempSize;
            if (tempSize <= INT32_MAX && payloadSize >= INT32_MIN + static_cast<int32_t>(tempSize)) {
                payloadSize -= static_cast<int32_t>(tempSize);
            }
        }
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::ReadSampleData(
    std::shared_ptr<MPEG4Sample>& mpeg4Sample, const SampleReadInfo& sampleInfo)
{
    bool cached = false;
    {
        std::lock_guard<std::mutex> cacheLock(cacheSamplesMutex_);
        auto it = cacheSamples_.find(sampleInfo.trackId);
        if (it != cacheSamples_.end()) {
            mpeg4Sample = it->second;
            cached = true;
        }
    }
    if (cached) {
        return Status::OK;
    }
    auto sample = std::make_shared<Sample>();
    FALSE_RETURN_V_MSG_D(sample != nullptr, Status::ERROR_NO_MEMORY, "Failed to allocate sample");
    mpeg4Sample->sample = sample;

    return ReadSampleData(sample, sampleInfo);
}

class MpegAudioPacketParser {
public:
    static bool IsTrack(const std::shared_ptr<MPEG4AtomParser::Track>& track)
    {
        return track != nullptr && track->sampleHelper != nullptr &&
            track->sampleHelper->mimeType_ == MimeType::AUDIO_MPEG;
    }

    // FFmpeg mov_parse_stsd_audio: an MP3 sample entry that cannot be treated as a fixed-size
    // audio unit (a plain version 0 entry, or version 1 without a QT compression id) needs a parser.
    static bool NeedsStsdAudioParser(MPEG4DemuxerPlugin& plugin,
        const std::shared_ptr<MPEG4AtomParser::Track>& track)
    {
        const uint32_t entryVersion = track->audioSampleEntryVersion;
        const uint32_t stsdVersion = track->stsdVersion;
        bool isQtAudioUnit = plugin.containerFormat_.isIsom && !plugin.containerFormat_.hasQtBrand &&
            !(stsdVersion == 0 && entryVersion > 0);
        if (!track->stsdParsed || isQtAudioUnit) {
            return false;
        }
        return entryVersion == 0 || (entryVersion == 1 && track->audioSampleEntryCid != 0xFFFE);
    }

    // FFmpeg mov_read_header: many short stts runs whose time scale matches the sample rate
    // imply non-uniform MP3 frame durations that need a parser.
    static bool NeedsSttsReassembly(MPEG4DemuxerPlugin& plugin,
        const std::shared_ptr<MPEG4AtomParser::Track>& track)
    {
        const uint32_t sttsCount = track->sampleHelper->GetSttsEntryCount();
        const uint32_t sampleCount = static_cast<uint32_t>(track->sampleHelper->GetSampleCount());
        int32_t sampleRate = 0;
        if (sttsCount <= MIN_NON_UNIFORM_STTS_ENTRIES || sampleCount == 0 ||
            static_cast<uint64_t>(sttsCount) * NON_UNIFORM_STTS_SAMPLE_RATIO <= sampleCount ||
            track->timeScale <= 0 || track->trackIndex >= plugin.mediaInfo_.tracks.size() ||
            !plugin.mediaInfo_.tracks[track->trackIndex].Get<Tag::AUDIO_SAMPLE_RATE>(sampleRate) ||
            sampleRate <= 0 || static_cast<uint32_t>(track->timeScale) != static_cast<uint32_t>(sampleRate)) {
            return false;
        }
        return true;
    }

    static bool NeedsFrameReassembly(MPEG4DemuxerPlugin& plugin, uint32_t trackId)
    {
        auto track = plugin.FindTrackById(static_cast<int32_t>(trackId));
        if (!IsTrack(track) || track->sampleHelper == nullptr) {
            return false;
        }
        // All inputs (stsd/stts tables, time scale, container flags, encoder tag) are fixed once the
        // header is parsed, so the decision is memoized per track instead of re-run on every sample.
        if (track->frameReassemblyChecked) {
            return track->frameReassemblyNeeded;
        }
        bool needed = false;
        if (NeedsStsdAudioParser(plugin, track)) {
            needed = true;
        } else if (NeedsSttsReassembly(plugin, track)) {
            needed = true;
        } else {
            // FFmpeg mov_read_header: legacy HandBrake muxers write unreliable MP3 sample timing.
            std::string encoder;
            if (plugin.mediaInfo_.general.GetData(Tag::MEDIA_ENCODER, encoder) &&
                IsLegacyHandbrakeEncoder(encoder)) {
                needed = true;
            }
        }
        track->frameReassemblyChecked = true;
        track->frameReassemblyNeeded = needed;
        return needed;
    }

    static void Reset(MPEG4DemuxerPlugin& plugin)
    {
        std::lock_guard<std::mutex> lock(plugin.mpegAudioParserMutex_);
        plugin.mpegAudioParserStates_.reset();
    }

    static void ResetTrack(MPEG4DemuxerPlugin& plugin, uint32_t trackId)
    {
        std::lock_guard<std::mutex> lock(plugin.mpegAudioParserMutex_);
        if (plugin.mpegAudioParserStates_ != nullptr) {
            plugin.mpegAudioParserStates_->tracks.erase(trackId);
        }
    }

    static Status Flush(MPEG4DemuxerPlugin& plugin, uint32_t trackId,
        std::vector<std::shared_ptr<Sample>>& packets)
    {
        std::lock_guard<std::mutex> lock(plugin.mpegAudioParserMutex_);
        if (plugin.mpegAudioParserStates_ == nullptr) {
            return Status::OK;
        }
        auto stateIt = plugin.mpegAudioParserStates_->tracks.find(trackId);
        if (stateIt == plugin.mpegAudioParserStates_->tracks.end() || stateIt->second.pendingSize == 0) {
            return Status::OK;
        }
        auto& state = stateIt->second;
        auto packet = CopyPendingPacket(state, state.pendingSize);
        FALSE_RETURN_V_NOLOG(packet != nullptr, Status::ERROR_NO_MEMORY);
        auto timingSample = FindTimingSample(state, 0);
        if (timingSample != nullptr) {
            uint8_t header[MPEG_AUDIO_HEADER_SIZE] = {};
            MpegAudioFrameInfo frameInfo;
            if (ReadPendingHeader(state, 0, header) &&
                GetMpegAudioFrameInfo(header, sizeof(header), frameInfo)) {
                CopyFrameTiming(timingSample, *packet, frameInfo.durationUs);
            } else {
                CopyFrameTiming(timingSample, *packet, timingSample->duration);
            }
        }
        packets.emplace_back(std::move(packet));
        plugin.mpegAudioParserStates_->tracks.erase(stateIt);
        return Status::OK;
    }

    static bool IsLastSample(MPEG4DemuxerPlugin& plugin, uint32_t trackId, uint32_t sampleIndex)
    {
        auto track = plugin.FindTrackById(static_cast<int32_t>(trackId));
        return track != nullptr && track->sampleHelper != nullptr &&
            sampleIndex + 1 == track->sampleHelper->GetSampleCount();
    }

    // FFmpeg mov_finalize_packet: a passed-through sample that spans several MP3 frames keeps the
    // container (stts) duration; single-frame and partial samples keep the header-derived duration.
    static int64_t GetPassThroughDurationUs(MPEG4DemuxerPlugin& plugin, uint32_t trackId, uint32_t sampleIndex,
        const MpegAudioFrameInfo& frameInfo, size_t size)
    {
        if (size <= static_cast<size_t>(frameInfo.size)) {
            return frameInfo.durationUs;
        }
        auto track = plugin.FindTrackById(static_cast<int32_t>(trackId));
        if (track == nullptr || track->timeScale <= 0) {
            return frameInfo.durationUs;
        }
        MPEG4SampleHelper::SampleIndexView sampleView;
        if (!GetSampleView(track, sampleIndex, sampleView)) {
            return frameInfo.durationUs;
        }
        int64_t containerDurationUs = 0;
        if (RescaleTrackTimeToUsRoundNearest(sampleView.duration, track->timeScale, containerDurationUs) !=
            Status::OK || containerDurationUs <= 0) {
            return frameInfo.durationUs;
        }
        return containerDurationUs;
    }

    static Status Process(MPEG4DemuxerPlugin& plugin, uint32_t trackId, uint32_t sampleIndex,
        const std::shared_ptr<Sample>& input, std::vector<std::shared_ptr<Sample>>& packets)
    {
        FALSE_RETURN_V_NOLOG(input != nullptr && input->data != nullptr && input->size >= 0,
            Status::ERROR_INVALID_DATA);
        std::lock_guard<std::mutex> lock(plugin.mpegAudioParserMutex_);
        size_t size = static_cast<size_t>(input->size);
        if (size == 0) {
            return Status::OK;
        }
        MpegAudioParserState* parserState = FindState(plugin, trackId);
        auto& state = parserState == nullptr ? GetState(plugin, trackId) : *parserState;
        MpegAudioFrameInfo frameInfo;
        if (!NeedsFrameReassembly(plugin, trackId) && !state.needsParsing &&
            (parserState == nullptr || parserState->pendingSize == 0) &&
            GetMpegAudioFrameInfo(input->data.get(), size, frameInfo)) {
            // FFmpeg mov_read_packet with need_parsing == 0: any sample whose head is a valid MP3
            // frame header is delivered as-is (partial frames included). A single-frame sample keeps
            // the header-derived duration; a sample spanning several frames keeps the container (stts)
            // duration. The last sample keeps the FFmpeg mov_finalize_packet() stream-end duration
            // (st->duration - dts) already computed for the sample instead.
            if (!IsLastSample(plugin, trackId, sampleIndex)) {
                input->duration = GetPassThroughDurationUs(plugin, trackId, sampleIndex, frameInfo, size);
            }
            packets.emplace_back(input);
            return Status::OK;
        }
        if (!state.needsParsing && size > MPEG_AUDIO_HEADER_SIZE) {
            MpegAudioFrameInfo headerInfo;
            if (!GetMpegAudioFrameInfo(input->data.get(), MPEG_AUDIO_HEADER_SIZE, headerInfo)) {
                // FFmpeg mov_read_packet: the first sample whose head is not a valid MP3 frame
                // header switches the whole stream to full parsing (need_parsing = AVSTREAM_PARSE_FULL).
                state.needsParsing = true;
            }
        }
        FALSE_RETURN_V_NOLOG(size <= MAX_MPEG_AUDIO_PENDING_SIZE - state.pendingSize,
            Status::ERROR_INVALID_DATA);
        state.pendingSegments.emplace_back(MpegAudioParserSegment {input, 0});
        state.pendingSize += size;
        Status ret = CoalescePendingSegments(state);
        FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
        return ExtractPackets(state, packets);
    }

    static bool CanDirectRead(MPEG4DemuxerPlugin& plugin, uint32_t trackId)
    {
        int32_t sampleSize = 0;
        return GetDirectSize(plugin, trackId, sampleSize);
    }

    static bool GetDirectSize(MPEG4DemuxerPlugin& plugin, uint32_t trackId, int32_t& sampleSize)
    {
        if (NeedsFrameReassembly(plugin, trackId)) {
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(plugin.mpegAudioParserMutex_);
            if (plugin.mpegAudioParserStates_ != nullptr) {
                auto trackState = plugin.mpegAudioParserStates_->tracks.find(trackId);
                if (trackState != plugin.mpegAudioParserStates_->tracks.end() &&
                    (trackState->second.needsParsing || trackState->second.pendingSize != 0)) {
                    return false;
                }
            }
        }
        auto track = plugin.FindTrackById(static_cast<int32_t>(trackId));
        if (track == nullptr || track->currentSamplePos != 0) {
            return false;
        }
        SampleReadInfo sampleInfo;
        if (plugin.GetSeekableSampleInfo(trackId, sampleInfo) != Status::OK ||
            sampleInfo.view.size < static_cast<int32_t>(MPEG_AUDIO_HEADER_SIZE)) {
            return false;
        }
        uint8_t header[MPEG_AUDIO_HEADER_SIZE] = {};
        auto buffer = std::make_shared<Buffer>();
        if (plugin.dataSource_ == nullptr || buffer == nullptr ||
            buffer->WrapMemory(header, sizeof(header), 0) == nullptr ||
            plugin.dataSource_->ReadAt(sampleInfo.view.pos, buffer, sizeof(header)) != Status::OK ||
            buffer->GetMemory() == nullptr || buffer->GetMemory()->GetSize() < sizeof(header)) {
            return false;
        }
        MpegAudioFrameInfo frameInfo;
        if (GetMpegAudioFrameInfo(header, sizeof(header), frameInfo)) {
            // FFmpeg passes a sample through unchanged once its head is a valid MP3 frame header,
            // even when the sample size is smaller than the declared frame size.
            sampleSize = sampleInfo.view.size;
            return true;
        }
        {
            std::lock_guard<std::mutex> lock(plugin.mpegAudioParserMutex_);
            GetState(plugin, trackId).needsParsing = true;
        }
        return false;
    }

    static Status Read(MPEG4DemuxerPlugin& plugin, uint32_t trackId, std::shared_ptr<MPEG4Sample>& output,
        const std::shared_ptr<AVBuffer>& outBuffer)
    {
        auto track = plugin.FindTrackById(static_cast<int32_t>(trackId));
        FALSE_RETURN_V_NOLOG(track != nullptr, Status::ERROR_NULL_POINTER);
        while (!plugin.HasTrackCache(trackId)) {
            SampleReadInfo sampleInfo;
            Status ret = plugin.GetSeekableSampleInfo(trackId, sampleInfo);
            std::vector<std::shared_ptr<Sample>> packets;
            bool isEos = ret == Status::END_OF_STREAM;
            if (isEos) {
                ret = Flush(plugin, trackId, packets);
                FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
                FALSE_RETURN_V_NOLOG(!packets.empty(),
                    outBuffer != nullptr ? plugin.SetEosSample(outBuffer) : Status::END_OF_STREAM);
            } else {
                FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
                ret = ReadAndProcess(plugin, trackId, sampleInfo, packets);
                FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
                ++track->currentSampleIndex;
            }
            ret = CachePackets(plugin, trackId, isEos ? UINT32_MAX : sampleInfo.sampleIndex, packets);
            FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
        }
        output = plugin.FrontTrackCache(trackId);
        return output == nullptr ? Status::ERROR_NULL_POINTER : Status::OK;
    }

    static Status GetNextSize(MPEG4DemuxerPlugin& plugin, uint32_t trackId, int32_t& sampleSize)
    {
        if (!plugin.HasTrackCache(trackId)) {
            int32_t directSize = 0;
            if (GetDirectSize(plugin, trackId, directSize)) {
                sampleSize = directSize;
                return Status::OK;
            }
            auto output = std::make_shared<MPEG4Sample>();
            FALSE_RETURN_V_NOLOG(output != nullptr, Status::ERROR_NO_MEMORY);
            Status ret = plugin.GetSampleBySeekableStatus(trackId, output, nullptr);
            FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
        }
        auto output = plugin.FrontTrackCache(trackId);
        FALSE_RETURN_V_NOLOG(output != nullptr && output->sample != nullptr, Status::ERROR_NULL_POINTER);
        sampleSize = plugin.GetSampleSizeWithCodecConfig(output->sample, trackId);
        return Status::OK;
    }

    static Status ProcessToCache(MPEG4DemuxerPlugin& plugin, const std::shared_ptr<MPEG4Sample>& input)
    {
        FALSE_RETURN_V_NOLOG(input != nullptr && input->sample != nullptr, Status::ERROR_NULL_POINTER);
        std::vector<std::shared_ptr<Sample>> packets;
        Status ret = Process(plugin, input->trackId, input->sampleIndex, input->sample, packets);
        return ret == Status::OK ? CachePackets(plugin, input->trackId, input->sampleIndex, packets) : ret;
    }

    static Status FlushToCache(MPEG4DemuxerPlugin& plugin, uint32_t trackId)
    {
        std::vector<std::shared_ptr<Sample>> packets;
        Status ret = Flush(plugin, trackId, packets);
        return ret == Status::OK ? CachePackets(plugin, trackId, UINT32_MAX, packets) : ret;
    }

private:
    static Status ReadAndProcess(MPEG4DemuxerPlugin& plugin, uint32_t trackId,
        const SampleReadInfo& sampleInfo, std::vector<std::shared_ptr<Sample>>& packets)
    {
        auto input = std::make_shared<MPEG4Sample>();
        FALSE_RETURN_V_NOLOG(input != nullptr, Status::ERROR_NO_MEMORY);
        input->trackId = trackId;
        input->sampleIndex = sampleInfo.sampleIndex;
        std::unique_lock<std::mutex> lock(plugin.syncMutex_);
        Status ret = plugin.ReadSampleData(input, sampleInfo);
        lock.unlock();
        FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
        return Process(plugin, trackId, input->sampleIndex, input->sample, packets);
    }

    static Status CachePackets(MPEG4DemuxerPlugin& plugin, uint32_t trackId, uint32_t sampleIndex,
        const std::vector<std::shared_ptr<Sample>>& packets)
    {
        for (const auto& packet : packets) {
            Status ret = plugin.AddSampleToCacheQueue(packet, trackId, sampleIndex);
            FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
        }
        return Status::OK;
    }

    static Status ExtractPackets(MpegAudioParserState& state, std::vector<std::shared_ptr<Sample>>& packets)
    {
        while (state.scanOffset < state.pendingSize) {
            MpegAudioFrameInfo frameInfo;
            size_t available = state.pendingSize - state.scanOffset;
            uint8_t header[4] = {};
            if (available < sizeof(header)) {
                break;
            }
            if (!ReadPendingHeader(state, state.scanOffset, header) ||
                !GetMpegAudioFrameInfo(header, sizeof(header), frameInfo)) {
                FALSE_RETURN_V_NOLOG(AdvanceScanCursor(state), Status::ERROR_INVALID_DATA);
                continue;
            }
            size_t frameSizeValue = static_cast<size_t>(frameInfo.size);
            if (frameSizeValue > state.pendingSize - state.scanOffset) {
                break;
            }
            size_t packetSize = state.scanOffset + frameSizeValue;
            auto packet = CopyPendingPacket(state, packetSize);
            FALSE_RETURN_V_NOLOG(packet != nullptr, Status::ERROR_NO_MEMORY);
            auto timingSample = FindTimingSample(state, state.scanOffset);
            FALSE_RETURN_V_NOLOG(timingSample != nullptr, Status::ERROR_INVALID_DATA);
            CopyFrameTiming(timingSample, *packet, frameInfo.durationUs);
            packets.emplace_back(std::move(packet));
            ConsumePending(state, packetSize);
            ResetScanCursor(state);
        }
        return Status::OK;
    }

    static MpegAudioParserState& GetState(MPEG4DemuxerPlugin& plugin, uint32_t trackId)
    {
        if (plugin.mpegAudioParserStates_ == nullptr) {
            plugin.mpegAudioParserStates_ = std::make_unique<MpegAudioParserStates>();
        }
        return plugin.mpegAudioParserStates_->tracks[trackId];
    }

    static MpegAudioParserState* FindState(MPEG4DemuxerPlugin& plugin, uint32_t trackId)
    {
        if (plugin.mpegAudioParserStates_ == nullptr) {
            return nullptr;
        }
        auto it = plugin.mpegAudioParserStates_->tracks.find(trackId);
        return it == plugin.mpegAudioParserStates_->tracks.end() ? nullptr : &it->second;
    }

    static Status CoalescePendingSegments(MpegAudioParserState& state)
    {
        if (state.pendingSegments.size() <= MAX_MPEG_AUDIO_PENDING_SEGMENTS) {
            return Status::OK;
        }
        FALSE_RETURN_V_NOLOG(state.scanOffset <= state.pendingSize, Status::ERROR_INVALID_DATA);
        auto timingSample = FindTimingSample(state, 0);
        auto merged = CopyPendingPacket(state, state.pendingSize);
        FALSE_RETURN_V_NOLOG(merged != nullptr, Status::ERROR_NO_MEMORY);
        if (timingSample != nullptr) {
            CopyFrameTiming(timingSample, *merged, timingSample->duration);
        }
        state.pendingSegments.clear();
        state.pendingSegments.emplace_back(MpegAudioParserSegment {std::move(merged), 0});
        state.scanSegmentIndex = 0;
        state.scanSegmentOffset = state.scanOffset;
        return Status::OK;
    }

    static bool ReadPendingHeader(const MpegAudioParserState& state, size_t startPos, uint8_t* header)
    {
        constexpr size_t headerSize = MPEG_AUDIO_HEADER_SIZE;
        if (header == nullptr || startPos > state.pendingSize ||
            state.pendingSize - startPos < headerSize) {
            return false;
        }
        size_t copied = 0;
        size_t accumulated = 0;
        for (const auto& segment : state.pendingSegments) {
            if (segment.sample == nullptr || segment.sample->data == nullptr || segment.sample->size < 0) {
                return false;
            }
            size_t segmentSize = static_cast<size_t>(segment.sample->size);
            if (segment.offset > segmentSize) {
                return false;
            }
            size_t available = segmentSize - segment.offset;
            if (startPos >= accumulated + available) {
                accumulated += available;
                continue;
            }
            size_t inSegment = startPos > accumulated ? startPos - accumulated : 0;
            size_t copyFrom = segment.offset + inSegment;
            size_t copySize = std::min(segmentSize - copyFrom, headerSize - copied);
            if (copySize == 0 || memcpy_s(header + copied, headerSize - copied,
                segment.sample->data.get() + copyFrom, copySize) != EOK) {
                return false;
            }
            copied += copySize;
            if (copied == headerSize) {
                return true;
            }
            accumulated += available;
        }
        return false;
    }

    static std::shared_ptr<Sample> FindTimingSample(const MpegAudioParserState& state, size_t pos)
    {
        if (state.pendingSegments.empty() || pos >= state.pendingSize) {
            return nullptr;
        }
        size_t accumulated = 0;
        std::shared_ptr<Sample> lastSegmentSample = nullptr;
        for (const auto& segment : state.pendingSegments) {
            if (segment.sample == nullptr || segment.sample->size < 0) {
                continue;
            }
            size_t segmentSize = static_cast<size_t>(segment.sample->size);
            if (segment.offset > segmentSize) {
                continue;
            }
            size_t available = segmentSize - segment.offset;
            if (pos < accumulated + available) {
                return segment.sample;
            }
            lastSegmentSample = segment.sample;
            accumulated += available;
        }
        return lastSegmentSample;
    }

    static bool AdvanceScanCursor(MpegAudioParserState& state)
    {
        if (state.scanOffset >= state.pendingSize) {
            return false;
        }
        while (state.scanSegmentIndex < state.pendingSegments.size()) {
            auto& segment = state.pendingSegments[state.scanSegmentIndex];
            if (segment.sample == nullptr || segment.sample->size < 0) {
                return false;
            }
            size_t size = static_cast<size_t>(segment.sample->size);
            if (state.scanSegmentOffset < segment.offset || state.scanSegmentOffset > size) {
                return false;
            }
            if (state.scanSegmentOffset < size) {
                ++state.scanSegmentOffset;
                ++state.scanOffset;
                return true;
            }
            ++state.scanSegmentIndex;
            if (state.scanSegmentIndex < state.pendingSegments.size()) {
                state.scanSegmentOffset = state.pendingSegments[state.scanSegmentIndex].offset;
            }
        }
        return false;
    }

    static void ResetScanCursor(MpegAudioParserState& state)
    {
        state.scanOffset = 0;
        state.scanSegmentIndex = 0;
        state.scanSegmentOffset = state.pendingSegments.empty() ? 0 : state.pendingSegments.front().offset;
    }

    static std::shared_ptr<Sample> CopyPendingPacket(const MpegAudioParserState& state, size_t size)
    {
        if (size == 0 || size > state.pendingSize || size > static_cast<size_t>(INT32_MAX)) {
            return nullptr;
        }
        auto packet = std::make_shared<Sample>();
        if (packet == nullptr) {
            return nullptr;
        }
        packet->data = std::make_unique<uint8_t[]>(size);
        if (packet->data == nullptr || !CopyPendingData(state, packet->data.get(), size)) {
            return nullptr;
        }
        packet->size = static_cast<int32_t>(size);
        return packet;
    }

    static bool CopyPendingData(const MpegAudioParserState& state, uint8_t* output, size_t size)
    {
        size_t copied = 0;
        for (const auto& segment : state.pendingSegments) {
            if (segment.sample == nullptr || segment.sample->data == nullptr || segment.sample->size < 0) {
                return false;
            }
            size_t segmentSize = static_cast<size_t>(segment.sample->size);
            if (segment.offset > segmentSize) {
                return false;
            }
            size_t copySize = std::min(segmentSize - segment.offset, size - copied);
            if (memcpy_s(output + copied, size - copied,
                segment.sample->data.get() + segment.offset, copySize) != EOK) {
                return false;
            }
            copied += copySize;
            if (copied == size) {
                return true;
            }
        }
        return false;
    }

    static void CopyFrameTiming(const std::shared_ptr<Sample>& source, Sample& target, int64_t durationUs)
    {
        if (source == nullptr) {
            return;
        }
        target.pts = source->pts;
        target.dts = source->dts;
        target.duration = durationUs;
        target.pos = source->pos;
        target.flag = source->flag;
        target.skipSamplesInfo = source->skipSamplesInfo;
    }

    static void ConsumePending(MpegAudioParserState& state, size_t size)
    {
        while (size > 0 && !state.pendingSegments.empty()) {
            auto& segment = state.pendingSegments.front();
            size_t available = static_cast<size_t>(segment.sample->size) - segment.offset;
            size_t consumeSize = std::min(available, size);
            segment.offset += consumeSize;
            state.pendingSize -= consumeSize;
            size -= consumeSize;
            if (segment.offset == static_cast<size_t>(segment.sample->size)) {
                state.pendingSegments.pop_front();
            }
        }
    }
};

void ResetMpegAudioParserStates(MPEG4DemuxerPlugin& plugin)
{
    MpegAudioPacketParser::Reset(plugin);
}

void ResetMpegAudioParserTrack(MPEG4DemuxerPlugin& plugin, uint32_t trackId)
{
    MpegAudioPacketParser::ResetTrack(plugin, trackId);
}

Status ProcessMpegAudioSampleToCache(MPEG4DemuxerPlugin& plugin, const std::shared_ptr<MPEG4Sample>& sample)
{
    return MpegAudioPacketParser::ProcessToCache(plugin, sample);
}

Status FlushMpegAudioSampleToCache(MPEG4DemuxerPlugin& plugin, uint32_t trackId)
{
    return MpegAudioPacketParser::FlushToCache(plugin, trackId);
}

void MPEG4DemuxerPlugin::ClearTrackCache(uint32_t trackId)
{
    auto track = FindTrackById(static_cast<int32_t>(trackId));
    if (track != nullptr && track->cache != nullptr) {
        track->cache->Clear();
    }
}

bool MPEG4DemuxerPlugin::HasTrackCache(uint32_t trackId)
{
    auto track = FindTrackById(static_cast<int32_t>(trackId));
    return HasTrackCache(track);
}

bool MPEG4DemuxerPlugin::HasTrackCache(const std::shared_ptr<MPEG4AtomParser::Track>& track) const
{
    return track != nullptr && track->cache != nullptr && track->cache->HasCache();
}

uint32_t MPEG4DemuxerPlugin::GetTrackCacheDataSize(uint32_t trackId)
{
    auto track = FindTrackById(static_cast<int32_t>(trackId));
    return track != nullptr && track->cache != nullptr ? track->cache->GetCacheDataSize() : 0;
}

uint32_t MPEG4DemuxerPlugin::GetTrackCacheFrameCount(uint32_t trackId)
{
    auto track = FindTrackById(static_cast<int32_t>(trackId));
    return track != nullptr && track->cache != nullptr ? track->cache->GetCacheFrameCount() : 0;
}

bool MPEG4DemuxerPlugin::ResetTrackCacheInfo(const std::shared_ptr<MPEG4Sample>& mpeg4Sample)
{
    FALSE_RETURN_V_MSG_D(mpeg4Sample != nullptr, false, "MPEG4 sample is nullptr");
    auto track = FindTrackById(static_cast<int32_t>(mpeg4Sample->trackId));
    return track != nullptr && track->cache != nullptr && track->cache->ResetInfo(mpeg4Sample);
}

bool MPEG4DemuxerPlugin::SetTrackCacheInfo(const std::shared_ptr<MPEG4Sample>& mpeg4Sample)
{
    FALSE_RETURN_V_MSG_D(mpeg4Sample != nullptr, false, "MPEG4 sample is nullptr");
    auto track = FindTrackById(static_cast<int32_t>(mpeg4Sample->trackId));
    return track != nullptr && track->cache != nullptr && track->cache->SetInfo(mpeg4Sample);
}

bool MPEG4DemuxerPlugin::PushTrackCache(uint32_t trackId, const std::shared_ptr<MPEG4Sample>& mpeg4Sample)
{
    auto track = FindTrackById(static_cast<int32_t>(trackId));
    if (track == nullptr || track->cache == nullptr) {
        return false;
    }
    return track->cache->Push(mpeg4Sample);
}

std::shared_ptr<MPEG4Sample> MPEG4DemuxerPlugin::PopTrackCache(uint32_t trackId)
{
    auto track = FindTrackById(static_cast<int32_t>(trackId));
    return track != nullptr && track->cache != nullptr ? track->cache->Pop() : nullptr;
}

std::shared_ptr<MPEG4Sample> MPEG4DemuxerPlugin::FrontTrackCache(uint32_t trackId)
{
    auto track = FindTrackById(static_cast<int32_t>(trackId));
    return track != nullptr && track->cache != nullptr ? track->cache->Front() : nullptr;
}

std::shared_ptr<MPEG4Sample> MPEG4DemuxerPlugin::BackTrackCache(uint32_t trackId)
{
    auto track = FindTrackById(static_cast<int32_t>(trackId));
    return track != nullptr && track->cache != nullptr ? track->cache->Back() : nullptr;
}

Status MPEG4DemuxerPlugin::GetTrackCacheLastPTS(uint32_t trackId, int64_t& maxPts)
{
    auto track = FindTrackById(static_cast<int32_t>(trackId));
    if (track == nullptr || track->cache == nullptr) {
        maxPts = INT64_MIN;
        return Status::ERROR_NOT_EXISTED;
    }
    return track->cache->GetLastPTS(maxPts);
}

Status MPEG4DemuxerPlugin::AddMPEG4SampleToCacheQueue(
    std::shared_ptr<MPEG4Sample> cacheSample, const uint32_t trackId, uint32_t sampleIndex)
{
    Status ret = Status::OK;
    cacheSample->offset = 0;
    cacheSample->trackId = trackId;
    if (sampleIndex == UINT32_MAX) {
        auto track = FindTrackById(static_cast<int32_t>(trackId));
        cacheSample->sampleIndex = track ? track->currentSampleIndex : 0;
    } else {
        cacheSample->sampleIndex = sampleIndex;
    }
    (void)PushTrackCache(trackId, cacheSample);
    ret = CheckCacheDataLimit(trackId);
    uint32_t cacheBytes = GetTrackCacheDataSize(trackId);
    if (cacheBytes < UINT32_MAX) {
        MaybeNotifyCachePressure(trackId, cacheBytes);
    }
    return ret;
}

Status MPEG4DemuxerPlugin::AddSampleToCacheQueue(std::shared_ptr<Sample> sample,
    const uint32_t trackId, uint32_t sampleIndex)
{
    FALSE_RETURN_V_MSG_D(sample != nullptr, Status::ERROR_NULL_POINTER, "sample is nullptr");

    std::shared_ptr<MPEG4Sample> cacheSample = std::make_shared<MPEG4Sample>();
    FALSE_RETURN_V_MSG_D(cacheSample != nullptr, Status::ERROR_NO_MEMORY, "Failed to allocate MPEG4Sample");
    cacheSample->sample = sample;
    return AddMPEG4SampleToCacheQueue(cacheSample, trackId, sampleIndex);
}

Status MPEG4DemuxerPlugin::CheckCacheDataLimit(uint32_t trackId)
{
    if (cachelimitSize_ <= 0) {
        return Status::OK;
    }
    if (!outOfLimit_.load(std::memory_order_relaxed)) {
        uint32_t limitSize = cachelimitSize_.load(std::memory_order_relaxed);
        auto cacheDataSize = GetTrackCacheDataSize(trackId);
        if (cacheDataSize > limitSize) {
            MEDIA_LOG_W("Cache out of limit: trackId=" PUBLIC_LOG_U32 ", cacheBytes=" PUBLIC_LOG_U32
                ", limitBytes=" PUBLIC_LOG_U32 ", byUser=" PUBLIC_LOG_D32, trackId, cacheDataSize,
                limitSize, static_cast<int32_t>(setLimitByUser_.load(std::memory_order_relaxed)));
            outOfLimit_.store(true, std::memory_order_relaxed);
        }
    }
    return Status::OK;
}

bool MPEG4DemuxerPlugin::GetAnnexbOutputBufferSize(uint32_t trackId, const std::shared_ptr<Sample>& sample,
    int32_t& outputBufferSize)
{
    outputBufferSize = 0;
    if (sample == nullptr || sample->size < 0) {
        return false;
    }
    auto track = FindTrackById(trackId);
    if (track == nullptr || track->sampleHelper == nullptr) {
        return false;
    }
    int32_t codecConfigSize = 0;
    if (track->codecParms.hasValidExtradata) {
        if (track->codecParms.annexbExtradataSize < 0 || track->codecParms.annexbExtradataSize > INT32_MAX) {
            return false;
        }
        codecConfigSize = static_cast<int32_t>(track->codecParms.annexbExtradataSize);
    }
    if (sample->size > INT32_MAX - codecConfigSize) {
        MEDIA_LOG_D("Annexb output buffer size overflow, sample=" PUBLIC_LOG_D32 ", config=" PUBLIC_LOG_D32,
            sample->size, codecConfigSize);
        return false;
    }
    outputBufferSize = sample->size + codecConfigSize;
    if (track->sampleHelper->mimeType_ != MimeType::VIDEO_HEVC) {
        return true;
    }
    // HEVC samples use lengthSizeMinusOne-byte NAL length prefixes. Converting to Annex-B
    // replaces each prefix with a 4-byte start code, so the buffer grows by
    // (ANNEXB_START_CODE_SIZE - lengthSize) per NAL. FFmpeg's hevc_mp4toannexb grows the packet
    // accordingly (av_grow_packet) instead of assuming size + extradata.
    // AVC shares the same prefix-to-start-code growth for lengthSize < 4, but its conversion-failure
    // path already falls back to the in-place conversion (HandleAnnexbBufferConversionResult isAvc
    // branch) and existing AVC output-comparison cases depend on the current estimate, so only HEVC
    // gets the exact per-NAL growth here.
    const uint8_t nalLengthSize = GetHevcNalLengthSize(track);
    if (nalLengthSize == 0) {
        if (!track->invalidHevcLengthSizeLogged) {
            MEDIA_LOG_D("Codec config fallback: trackId=" PUBLIC_LOG_U32 ", stage=ANNEXB"
                ", reason=INVALID_CODEC_CONFIG, fallback=LEGACY_SIZE, sampleBytes=" PUBLIC_LOG_D32,
                trackId, sample->size);
            track->invalidHevcLengthSizeLogged = true;
        }
        // Keep the legacy estimate (size + extradata) when the hvcC is too short to read the length
        // size: samples with 4-byte prefixes still convert exactly, and any under-estimate is
        // recovered by the in-place conversion fallback. Returning false here would turn a
        // previously playable track into ERROR_INVALID_DATA.
        return true;
    }
    if (nalLengthSize >= ANNEXB_START_CODE_SIZE) {
        return true;
    }
    const int32_t nalCount = CountLengthPrefixedNalUnits(sample, nalLengthSize);
    const int64_t growth = static_cast<int64_t>(nalCount) * (ANNEXB_START_CODE_SIZE - nalLengthSize);
    if (growth > INT32_MAX - outputBufferSize) {
        MEDIA_LOG_D("Annexb output buffer size overflow, sample=" PUBLIC_LOG_D32 ", nal=" PUBLIC_LOG_D32,
            sample->size, nalCount);
        return false;
    }
    outputBufferSize += static_cast<int32_t>(growth);
    return true;
}

bool MPEG4DemuxerPlugin::CanConvertSampleToAnnexbDirectly(const std::shared_ptr<MPEG4Sample>& mpeg4Sample,
    uint32_t trackId, bool& isAvc)
{
    isAvc = false;
    if (mpeg4Sample == nullptr || mpeg4Sample->sample == nullptr || mpeg4Sample->isAnnexb ||
        mpeg4Sample->offset != 0 || mpeg4Sample->sample->data == nullptr) {
        return false;
    }
    auto track = FindTrackById(trackId);
    if (track == nullptr || track->sampleHelper == nullptr) {
        return false;
    }
    const std::string& mime = track->sampleHelper->mimeType_;
    isAvc = mime == MimeType::VIDEO_AVC;
    return HaveValidParser(mime) && streamParsers_ != nullptr && streamParsers_->ParserIsInited(trackId);
}

Status MPEG4DemuxerPlugin::PrepareAnnexbBufferConversion(const std::shared_ptr<MPEG4Sample>& mpeg4Sample,
    uint32_t trackId, AnnexbBufferConvertContext& context)
{
    if (context.isPrepared) {
        return Status::OK;
    }
    context.handled = false;
    context.shouldConvert = false;
    context.outputDataSize = 0;
    context.isAvc = false;
    FALSE_RETURN_V_MSG_D(mpeg4Sample != nullptr && mpeg4Sample->sample != nullptr,
        Status::ERROR_NULL_POINTER, "Sample is nullptr");
    if (context.outputBuffer == nullptr || context.outputBufferSize < 0 ||
        !CanConvertSampleToAnnexbDirectly(mpeg4Sample, trackId, context.isAvc)) {
        return Status::OK;
    }

    int32_t requiredBufferSize = 0;
    FALSE_RETURN_V_MSG_D(GetAnnexbOutputBufferSize(trackId, mpeg4Sample->sample, requiredBufferSize),
        Status::ERROR_INVALID_DATA, "Invalid annexb output buffer size");
    context.shouldConvert = context.outputBufferSize >= requiredBufferSize;
    context.isPrepared = true;
    return Status::OK;
}

Status MPEG4DemuxerPlugin::CopyOriginalSampleToAnnexbBuffer(const std::shared_ptr<Sample>& srcSample,
    AnnexbBufferConvertContext& context)
{
    FALSE_RETURN_V_MSG_D(srcSample->size <= context.outputBufferSize &&
        memcpy_s(context.outputBuffer, context.outputBufferSize, srcSample->data.get(), srcSample->size) == EOK,
        Status::ERROR_UNKNOWN, "Copy original packet failed");
    context.outputDataSize = srcSample->size;
    context.handled = true;
    return Status::OK;
}

Status MPEG4DemuxerPlugin::HandleAnnexbBufferConversionResult(const std::shared_ptr<Sample>& srcSample,
    AnnexbBufferConvertContext& context, bool convertRet)
{
    FALSE_RETURN_V_MSG_D(context.outputDataSize >= 0, Status::ERROR_PACKET_CONVERT_FAILED,
        "Invalid annexb output size:" PUBLIC_LOG_D32, context.outputDataSize);
    if (convertRet) {
        FALSE_RETURN_V_MSG_D(context.outputDataSize <= context.outputBufferSize, Status::ERROR_PACKET_CONVERT_FAILED,
            "Invalid annexb output size:" PUBLIC_LOG_D32 "/" PUBLIC_LOG_D32,
            context.outputDataSize, context.outputBufferSize);
        context.handled = true;
        return Status::OK;
    }
    if (!convertRet && context.isAvc && context.outputDataSize > context.outputBufferSize) {
        return Status::OK;
    }
    if (!convertRet && !context.isAvc) {
        // HEVC: never deliver the raw length-prefixed sample when the direct buffer conversion
        // fails. Fall back to the parser's in-place conversion (dynamically sized buffer), using
        // the same libav_codec_hevc_parser as the FFmpeg demuxer plugin so lenient samples are
        // delivered converted; unconvertible samples fail with ERROR_PACKET_CONVERT_FAILED.
        // convertRet == true is already validated and returned above, so this branch is only
        // reached on conversion failure. Returning OK here is not handled, so the caller always
        // runs that conversion and never delivers the raw length-prefixed sample.
        return Status::OK;
    }
    FALSE_RETURN_V_MSG_D(context.outputDataSize <= context.outputBufferSize, Status::ERROR_PACKET_CONVERT_FAILED,
        "Invalid annexb output size:" PUBLIC_LOG_D32 "/" PUBLIC_LOG_D32,
        context.outputDataSize, context.outputBufferSize);
    FALSE_RETURN_V_MSG_D(!context.isAvc, Status::ERROR_PACKET_CONVERT_FAILED,
        "Convert avc packet to annexb failed");
    FALSE_RETURN_V_MSG_D(convertRet || context.outputDataSize == 0, Status::ERROR_PACKET_CONVERT_FAILED,
        "Annexb conversion failed after producing output");
    return CopyOriginalSampleToAnnexbBuffer(srcSample, context);
}

Status MPEG4DemuxerPlugin::TryConvertSampleToAnnexbToBuffer(const std::shared_ptr<MPEG4Sample>& mpeg4Sample,
    uint32_t trackId, AnnexbBufferConvertContext& context)
{
    auto track = FindTrackById(trackId);
    FALSE_RETURN_V_MSG_D(UpdateCodecConfigForSample(track, mpeg4Sample->sampleIndex),
        Status::ERROR_PACKET_CONVERT_FAILED, "Update sample codec config failed");
    Status ret = PrepareAnnexbBufferConversion(mpeg4Sample, trackId, context);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Prepare annexb buffer conversion failed");
    if (!context.shouldConvert) {
        return Status::OK;
    }

    auto srcSample = mpeg4Sample->sample;
    PacketConvertToBufferInfo convertInfo(context.outputDataSize);
    convertInfo.srcData = srcSample->data.get();
    convertInfo.srcDataSize = srcSample->size;
    convertInfo.outBuffer = context.outputBuffer;
    convertInfo.outBufferSize = context.outputBufferSize;
    bool convertRet = streamParsers_->ConvertPacketToAnnexb(trackId, convertInfo);
    return HandleAnnexbBufferConversionResult(srcSample, context, convertRet);
}

Status MPEG4DemuxerPlugin::ConvertSampleToAnnexb(std::shared_ptr<MPEG4Sample> dstMpeg4Sample, const uint32_t trackIndex)
{
    Status ret = Status::OK;
    FALSE_RETURN_V_MSG_D(!dstMpeg4Sample->isAnnexb, ret, "Has converted");
    auto track = FindTrackById(trackIndex);
    if (track == nullptr || track->sampleHelper == nullptr) {
        dstMpeg4Sample->isAnnexb = true;
        return ret;
    }
    FALSE_RETURN_V_MSG_D(UpdateCodecConfigForSample(track, dstMpeg4Sample->sampleIndex),
        Status::ERROR_PACKET_CONVERT_FAILED, "Update sample codec config failed");
    const std::string& mime = track->sampleHelper->mimeType_;
    if (HaveValidParser(mime) && streamParsers_ != nullptr &&
        streamParsers_->ParserIsInited(trackIndex)) {
        auto srcSample = dstMpeg4Sample->sample;
        uint8_t* dataPtr = srcSample->data.get();
        PacketConvertInfo convertInfo {nullptr, 0, false};
        bool convertRet = streamParsers_->ConvertPacketToAnnexb(trackIndex, &dataPtr, srcSample->size, convertInfo);
        if (mime == MimeType::VIDEO_AVC || mime == MimeType::VIDEO_HEVC) {
            // FFmpeg's hevc_mp4toannexb returns AVERROR_INVALIDDATA instead of emitting the
            // un-converted length-prefixed packet; keep HEVC in the same error path as AVC.
            FALSE_RETURN_V_MSG_D(convertRet, Status::ERROR_PACKET_CONVERT_FAILED, "Convert packet to annexb failed");
        }
        if (dataPtr != srcSample->data.get()) {
            std::unique_ptr<uint8_t[]> newData = std::make_unique<uint8_t[]>(srcSample->size);
            FALSE_RETURN_V_MSG_D(memcpy_s(newData.get(), srcSample->size, dataPtr, srcSample->size) == EOK,
                Status::ERROR_UNKNOWN, "Copy annexb data failed");
            if (srcSample->dataPooled && srcSample->data != nullptr) {
                Mpeg4SampleBufferPool::Recycle(srcSample->data.release(), srcSample->dataCapacity);
            }
            srcSample->data = std::move(newData);
            srcSample->dataPooled = false;
            srcSample->dataCapacity = 0;
        }
    }
    dstMpeg4Sample->isAnnexb = true;
    return ret;
}

Status MPEG4DemuxerPlugin::SetEosSample(std::shared_ptr<AVBuffer> outBuffer)
{
    outBuffer->pts_ = 0;
    outBuffer->flag_ = static_cast<uint32_t>(AVBufferFlag::EOS);
    MEDIA_LOG_D("Read to end");
    return Status::OK;
}

Status MPEG4DemuxerPlugin::UpdateWebVttCachedSampleDuration(const WebVttReadContext& context,
    const std::shared_ptr<MPEG4Sample>& tempSample, uint32_t nextSampleIndex)
{
    FALSE_RETURN_V_NOLOG(HasTrackCache(context.track), Status::OK);
    std::shared_ptr<MPEG4Sample> cacheSample = BackTrackCache(context.trackId);
    FALSE_RETURN_V_NOLOG(!(tempSample == nullptr && (cacheSample == nullptr || cacheSample->sample == nullptr)),
        Status::OK);
    FALSE_RETURN_V_MSG_D(cacheSample != nullptr && cacheSample->sample != nullptr,
        Status::ERROR_NULL_POINTER, "Cache sample is nullptr");
    if (tempSample != nullptr && tempSample->sample != nullptr && tempSample->sample->pts > cacheSample->sample->pts) {
        cacheSample->sample->duration = tempSample->sample->pts - cacheSample->sample->pts;
    }
    WebVttTailDurationContext tailContext {
        mediaInfo_, context.track, context.trackId, nextSampleIndex, movieTimeScale_
    };
    // The probe reads through the shared DemuxerDataReader, which is not thread safe: keep it
    // exclusive with the sample reads of the other tracks.
    std::lock_guard<std::mutex> sLock(syncMutex_);
    (void)UpdateWebVttTailDurationFromStream(tailContext, cacheSample->sample);
    return Status::OK;
}

Status MPEG4DemuxerPlugin::ReadAndCacheWebVttSample(const WebVttReadContext& context, bool& continueRead)
{
    continueRead = false;
    std::shared_ptr<MPEG4Sample> tempSample = std::make_shared<MPEG4Sample>();
    FALSE_RETURN_V_MSG_D(tempSample != nullptr, Status::ERROR_NO_MEMORY, "Failed to allocate MPEG4Sample");
    tempSample->trackId = context.trackId;
    Status ret = GetSampleBySeekableStatus(context.trackId, tempSample, context.outBuffer);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "GetSampleBySeekableStatus failed");
    if (context.outBuffer->flag_ & static_cast<uint32_t>(AVBufferFlag::EOS)) {
        return UpdateWebVttCachedSampleDuration(context, nullptr, context.track->currentSampleIndex);
    }
    ret = ProcessWebVTTSample(tempSample);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "ProcessWebVTTSample failed");
    if (tempSample->isVttc) {
        ret = AddSampleToCacheQueue(tempSample->sample, context.trackId);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Add cache failed");
        WebVttTailDurationContext tailContext {
            mediaInfo_, context.track, context.trackId, context.track->currentSampleIndex + 1, movieTimeScale_
        };
        std::lock_guard<std::mutex> sLock(syncMutex_);
        (void)UpdateWebVttTailDurationFromStream(tailContext, tempSample->sample);
    } else {
        ret = UpdateWebVttCachedSampleDuration(context, tempSample, context.track->currentSampleIndex + 1);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Update WebVTT cache duration failed");
    }
    continueRead = tempSample->isVttc || !HasTrackCache(context.track);
    context.track->currentSampleIndex += continueRead ? 1 : 0;
    return Status::OK;
}

Status MPEG4DemuxerPlugin::WriteBufferAttr(const SampleReadInfo& sampleInfo,
    std::shared_ptr<AVBuffer> outBuffer, int32_t dataSize, bool memoryNotEnough)
{
    auto track = FindTrackById(sampleInfo.trackId);
    FALSE_RETURN_V_MSG_D(dataSize >= 0 && dataSize <= outBuffer->memory_->GetCapacity(),
        Status::ERROR_INVALID_BUFFER_SIZE, "Invalid buffer data size");
    int32_t trackTimeScale = track->timeScale;
    FALSE_RETURN_V_NOLOG(trackTimeScale > 0, Status::ERROR_INVALID_PARAMETER);
    ReadSamplePacketAttr attr;
    Status ret = BuildTrackSamplePacketAttr(track, sampleInfo.view, sampleInfo.sampleIndex, attr);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Build sample attr failed");
    if (dataSize >= static_cast<int32_t>(MPEG_AUDIO_HEADER_SIZE) && track->currentSamplePos == 0 &&
        MpegAudioPacketParser::IsTrack(track) &&
        !MpegAudioPacketParser::IsLastSample(*this, sampleInfo.trackId, sampleInfo.sampleIndex)) {
        // FFmpeg derives the packet duration from the MP3 frame header even when the sample
        // passes through without parsing (stts may carry unreliable deltas). The last sample keeps
        // the FFmpeg mov_finalize_packet() stream-end duration (st->duration - dts) instead.
        MpegAudioFrameInfo frameInfo;
        const uint8_t* data = static_cast<const uint8_t*>(outBuffer->memory_->GetAddr());
        if (data != nullptr && GetMpegAudioFrameInfo(data, static_cast<size_t>(dataSize), frameInfo) &&
            frameInfo.durationUs > 0) {
            attr.durationUs = frameInfo.durationUs;
        }
    }
    outBuffer->pts_ = attr.ptsUs;
    outBuffer->dts_ = attr.dtsUs;
    outBuffer->duration_ = attr.durationUs;
    outBuffer->memory_->SetSize(dataSize);
    outBuffer->meta_->Set<Tag::BUFFER_DECODING_TIMESTAMP>(attr.dtsUs);
    outBuffer->meta_->Set<Tag::BUFFER_DURATION>(attr.durationUs);
    MEDIA_LOG_D("[%{public}u]CurrentBuffer: [" PUBLIC_LOG_D64 "/" PUBLIC_LOG_D64 "/" PUBLIC_LOG_D64 "]",
        sampleInfo.trackId, outBuffer->pts_, outBuffer->dts_, outBuffer->duration_);
    outBuffer->flag_ = GetFlags(attr.flag, memoryNotEnough);
    return Status::OK;
}

Status MPEG4DemuxerPlugin::ClampReadSizeToFileEnd(int64_t readPos, int32_t readSize, int32_t &clampedSize)
{
    clampedSize = readSize;
    if (readSize <= 0) {
        return Status::OK;
    }
    FALSE_RETURN_V_MSG_D(readPos >= 0, Status::ERROR_INVALID_PARAMETER, "Invalid read pos");
    uint64_t fileSize = 0;
    if (dataSource_ == nullptr || dataSource_->GetSize(fileSize) != Status::OK) {
        return Status::OK;
    }
    uint64_t pos = static_cast<uint64_t>(readPos);
    if (pos >= fileSize) {
        return Status::END_OF_STREAM;
    }
    uint64_t available = fileSize - pos;
    if (available >= static_cast<uint64_t>(readSize)) {
        return Status::OK;
    }
    clampedSize = static_cast<int32_t>(available);
    return Status::ERROR_NOT_ENOUGH_DATA;
}

Status MPEG4DemuxerPlugin::GetSeekableSampleDirectly(uint32_t trackId, std::shared_ptr<AVBuffer> outBuffer)
{
    std::unique_lock<std::mutex> sLock(syncMutex_);
    auto track = FindTrackById(trackId);
    SampleReadInfo sampleInfo;
    Status ret = GetSeekableSampleInfo(trackId, sampleInfo);
    if (ret == Status::END_OF_STREAM) {
        track->currentSamplePos = 0;
        return SetEosSample(outBuffer);
    }
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Get sample info failed");
    int64_t pos = sampleInfo.view.pos;
    int32_t sampleSize = sampleInfo.view.size;
    FALSE_RETURN_V_MSG_D(pos >= 0 && track->currentSamplePos <= INT64_MAX - pos,
        Status::ERROR_INVALID_PARAMETER, "Invalid sample pos");
    FALSE_RETURN_V_MSG_D(track->currentSamplePos >= 0 && track->currentSamplePos <= sampleSize,
        Status::ERROR_INVALID_PARAMETER, "Invalid current pos");

    int32_t capacity = outBuffer->memory_->GetCapacity();
    int32_t remainSize = sampleSize - track->currentSamplePos;
    int32_t readSize = std::min(remainSize, capacity);
    int64_t readPos = pos + track->currentSamplePos;
    bool capacityEnough = readSize >= remainSize;
    // Aligned with FFmpeg mov demuxer: a sample that extends past EOF is delivered as the
    // available short read (e.g. 6348 of 32768 bytes) instead of failing, and a sample whose
    // chunk lies fully beyond EOF terminates with a proper EOS flag so the caller stops reading.
    int32_t clampedSize = readSize;
    ret = ClampReadSizeToFileEnd(readPos, readSize, clampedSize);
    if (ret == Status::END_OF_STREAM) {
        track->currentSamplePos = 0;
        return outBuffer != nullptr ? SetEosSample(outBuffer) : Status::END_OF_STREAM;
    }
    FALSE_RETURN_V_MSG_D(ret == Status::OK || ret == Status::ERROR_NOT_ENOUGH_DATA, ret,
        "Clamp sample read size to file end failed");
    if (ret == Status::ERROR_NOT_ENOUGH_DATA) {
        readSize = clampedSize;
        capacityEnough = true;
    }
    ret = CheckReadSampleDataState(readSize);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Invalid read state");
    if (readSize > 0) {
        ret = FillBufferDirectly(outBuffer, static_cast<uint64_t>(readPos), readSize);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Read sample data failed");
    }
    ret = WriteBufferAttr(sampleInfo, outBuffer, readSize, !capacityEnough);
    FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
    MEDIA_LOG_D("Convert size [" PUBLIC_LOG_D32 "/" PUBLIC_LOG_D32 "/" PUBLIC_LOG_D32 "/" PUBLIC_LOG_D32 "]",
        sampleSize, remainSize, readSize, track->currentSamplePos);
    return FinalizeDirectSampleRead(sampleInfo, track, outBuffer, readSize, capacityEnough);
}

Status MPEG4DemuxerPlugin::FinalizeDirectSampleRead(const SampleReadInfo& sampleInfo,
    const std::shared_ptr<MPEG4AtomParser::Track>& track, std::shared_ptr<AVBuffer> outBuffer,
    int32_t readSize, bool capacityEnough)
{
    FALSE_RETURN_V_MSG_D(track != nullptr, Status::ERROR_NULL_POINTER, "Track is nullptr");
    if (readSize > 0) {
        DumpAVBufferData(outBuffer->memory_->GetAddr(), track->trackIndex, readSize, outBuffer->pts_);
    }
    if (!capacityEnough) {
        track->currentSamplePos += readSize;
        MEDIA_LOG_D("Buffer is not enough");
        return Status::OK;
    }
    track->currentSamplePos = 0;
    track->currentSampleIndex++;
    Status ret = UpdateReadCursor(sampleInfo);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Update read cursor after direct sample read failed");
    return Status::OK;
}

Status MPEG4DemuxerPlugin::GetSampleForWebvtt(uint32_t trackId,
    std::shared_ptr<MPEG4Sample> &mpeg4Sample, std::shared_ptr<AVBuffer> outBuffer)
{
    auto track = FindTrackById(trackId);
    FALSE_RETURN_V_MSG_D(IsValidTrack(track), Status::ERROR_NULL_POINTER, "Track is nullptr");
    WebVttReadContext context { seekable_, trackId, track, outBuffer };
    bool continueRead = false;
    do {
        Status ret = ReadAndCacheWebVttSample(context, continueRead);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Read WebVTT sample failed");
    } while (continueRead);
    mpeg4Sample = PopTrackCache(trackId);
    return Status::OK;
}

Status MPEG4DemuxerPlugin::GetSeekableSample(
    uint32_t trackId, std::shared_ptr<MPEG4Sample> &mpeg4Sample, std::shared_ptr<AVBuffer> outBuffer)
{
    auto track = FindTrackById(static_cast<int32_t>(trackId));
    FALSE_RETURN_V_NOLOG(track != nullptr, Status::ERROR_NULL_POINTER);
    if (MpegAudioPacketParser::IsTrack(track)) {
        return MpegAudioPacketParser::Read(*this, trackId, mpeg4Sample, outBuffer);
    }
    SampleReadInfo sampleInfo;
    Status ret = GetSeekableSampleInfo(trackId, sampleInfo);
    if (ret == Status::END_OF_STREAM) {
        return outBuffer != nullptr ? SetEosSample(outBuffer) : Status::END_OF_STREAM;
    } else if (ret != Status::OK) {
        return ret;
    }
    mpeg4Sample->sampleIndex = sampleInfo.sampleIndex;
    std::unique_lock<std::mutex> sLock(syncMutex_);
    ret = ReadSampleData(mpeg4Sample, sampleInfo);
    sLock.unlock();
    if (ret == Status::END_OF_STREAM) {
        return outBuffer != nullptr ? SetEosSample(outBuffer) : Status::END_OF_STREAM;
    }
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "ReadSampleData failed");
    return Status::OK;
}

Status MPEG4DemuxerPlugin::GetUnseekableSample(
    uint32_t trackId, std::shared_ptr<MPEG4Sample> &mpeg4Sample, std::shared_ptr<AVBuffer> outBuffer)
{
    Status ret = Status::OK;
    while (!HasTrackCache(trackId)) {
        SampleReadInfo sampleInfo;
        ret = GetUnseekableSampleInfo(sampleInfo);
        if (ret == Status::END_OF_STREAM) {
            ret = FlushMpegAudioSampleToCache(*this, trackId);
            FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
            if (HasTrackCache(trackId)) {
                break;
            }
            readToEnd_ = true;
            return outBuffer != nullptr ? SetEosSample(outBuffer) : Status::END_OF_STREAM;
        } else if (ret != Status::OK) {
            return ret;
        }
        auto track = FindTrackById(sampleInfo.trackId);
        std::unique_lock<std::mutex> sLock(syncMutex_);
        auto sample = std::make_shared<Sample>();
        FALSE_RETURN_V_MSG_D(sample != nullptr, Status::ERROR_NO_MEMORY, "Failed to allocate sample");
        ret = ReadSampleData(sample, sampleInfo);
        sLock.unlock();
        if (ret == Status::END_OF_STREAM) {
            return outBuffer != nullptr ? SetEosSample(outBuffer) : Status::END_OF_STREAM;
        }
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "ReadSampleData failed");
        if (MpegAudioPacketParser::IsTrack(track)) {
            auto input = std::make_shared<MPEG4Sample>();
            FALSE_RETURN_V_NOLOG(input != nullptr, Status::ERROR_NO_MEMORY);
            input->sample = sample;
            input->trackId = sampleInfo.trackId;
            input->sampleIndex = sampleInfo.sampleIndex;
            ret = ProcessMpegAudioSampleToCache(*this, input);
        } else {
            ret = AddSampleToCacheQueue(sample, sampleInfo.trackId, sampleInfo.sampleIndex);
        }
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Add cache failed");
        if (track && !MpegAudioPacketParser::IsTrack(track)) {
            track->currentSampleIndex++;
        }
        ret = UpdateReadCursor(sampleInfo);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Update read cursor after cached sample failed");
    }
    std::lock_guard<std::mutex> lockTrack(*trackMtx_[trackId].get());
    mpeg4Sample = FrontTrackCache(trackId);
    FALSE_RETURN_V_MSG_D(mpeg4Sample != nullptr, Status::ERROR_NULL_POINTER, "Cache sample is nullptr");
    return Status::OK;
}

Status MPEG4DemuxerPlugin::GetSampleBySeekableStatus(
    uint32_t trackId, std::shared_ptr<MPEG4Sample> &mpeg4Sample, std::shared_ptr<AVBuffer> outBuffer)
{
    return (seekable_ == Seekable::SEEKABLE) ? GetSeekableSample(trackId, mpeg4Sample, outBuffer) :
                                               GetUnseekableSample(trackId, mpeg4Sample, outBuffer);
}

void MPEG4DemuxerPlugin::DumpAVBufferData(
    const uint8_t* data [[maybe_unused]], uint32_t trackId [[maybe_unused]],
    int32_t size [[maybe_unused]], int64_t pts [[maybe_unused]])
{
#ifdef BUILD_ENG_VERSION
    DumpParam dumpParam {DumpMode(DumpMode::DUMP_AVBUFFER_OUTPUT & dumpState_.mode), const_cast<uint8_t*>(data),
        static_cast<int>(trackId), -1, size, trackDfxInfoMap_[trackId].frameIndex++, pts, -1};
    Dump(dumpParam);
#endif
}

uint32_t MPEG4DemuxerPlugin::GetFlags(uint32_t sampleFlag, bool memoryNotEnough)
{
    uint32_t flags = static_cast<uint32_t>(AVBufferFlag::NONE);
    if (sampleFlag & Sample::SampleFlag::SYNC_FRAME) {
        flags |= static_cast<uint32_t>(AVBufferFlag::SYNC_FRAME);
        flags |= static_cast<uint32_t>(AVBufferFlag::CODEC_DATA);
    }
    if (sampleFlag & Sample::SampleFlag::DISCARD) {
        flags |= static_cast<uint32_t>(AVBufferFlag::DISCARD);
    }
    if (memoryNotEnough) {
        flags |= static_cast<uint32_t>(AVBufferFlag::PARTIAL_FRAME);
    }
    return flags;
}

void MPEG4DemuxerPlugin::SetOutputBufferTiming(uint32_t trackIndex, const std::shared_ptr<AVBuffer>& outBuffer,
    const std::shared_ptr<Sample>& sample)
{
    outBuffer->pts_ = sample->pts;
    outBuffer->dts_ = sample->dts;
    outBuffer->meta_->Set<Tag::BUFFER_DECODING_TIMESTAMP>(sample->dts);
    outBuffer->duration_ = sample->duration;
    outBuffer->meta_->Set<Tag::BUFFER_DURATION>(sample->duration);
    MEDIA_LOG_D("CurrentBuffer: [" PUBLIC_LOG_D64 "/" PUBLIC_LOG_D64 "/" PUBLIC_LOG_D64 "], track: "
        PUBLIC_LOG_U32, outBuffer->pts_, outBuffer->dts_, outBuffer->duration_, trackIndex);
}

void MPEG4DemuxerPlugin::FinishDirectAnnexbBufferWrite(uint32_t trackIndex, const std::shared_ptr<AVBuffer>& outBuffer,
    const std::shared_ptr<MPEG4Sample>& mpeg4Sample, int32_t oldSize, const AnnexbBufferConvertContext& context)
{
    outBuffer->memory_->SetSize(context.outputDataSize);
    outBuffer->flag_ = GetFlags(mpeg4Sample->sample->flag, false);
    DumpAVBufferData(outBuffer->memory_->GetAddr(), trackIndex, context.outputDataSize, outBuffer->pts_);
    SetDrmCencInfo(trackIndex, outBuffer, context.outputDataSize, oldSize, mpeg4Sample->sampleIndex);
}

Status MPEG4DemuxerPlugin::WriteConvertedSampleToBuffer(uint32_t trackIndex, const std::shared_ptr<AVBuffer>& outBuffer,
    const std::shared_ptr<MPEG4Sample>& mpeg4Sample, int32_t oldSize)
{
    if (ResetTrackCacheInfo(mpeg4Sample) == false) {
        MEDIA_LOG_D("Reset info failed");
    }
    Status ret = ConvertSampleToAnnexb(mpeg4Sample, trackIndex);
    if (SetTrackCacheInfo(mpeg4Sample) == false) {
        MEDIA_LOG_D("Set info failed");
    }
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Convert annexb failed");

    int32_t remainSize = mpeg4Sample->sample->size - mpeg4Sample->offset;
    int32_t copySize = remainSize < outBuffer->memory_->GetCapacity() ? remainSize : outBuffer->memory_->GetCapacity();
    MEDIA_LOG_D("Convert size [" PUBLIC_LOG_D32 "/" PUBLIC_LOG_D32 "/" PUBLIC_LOG_D32 "/" PUBLIC_LOG_D32 "]",
        mpeg4Sample->sample->size, remainSize, copySize, mpeg4Sample->offset);
    outBuffer->flag_ = GetFlags(mpeg4Sample->sample->flag, copySize != remainSize);

    // copy data
    if (copySize > 0) {
        FALSE_RETURN_V_MSG_D(mpeg4Sample->sample->data != nullptr && mpeg4Sample->offset >= 0 &&
            mpeg4Sample->offset <= mpeg4Sample->sample->size &&
            copySize <= mpeg4Sample->sample->size - mpeg4Sample->offset,
            Status::ERROR_INVALID_DATA, "Invalid sample data range");
        const uint8_t *writeData = mpeg4Sample->sample->data.get() + mpeg4Sample->offset;
        int32_t writeResult = outBuffer->memory_->Write(writeData, copySize, 0);
        FALSE_RETURN_V_MSG_D(writeResult >= 0, Status::ERROR_INVALID_OPERATION, "Memory write failed");
        DumpAVBufferData(writeData, trackIndex, copySize, outBuffer->pts_);
    }
    outBuffer->memory_->SetSize(copySize);
    SetDrmCencInfo(trackIndex, outBuffer, mpeg4Sample->sample->size, oldSize, mpeg4Sample->sampleIndex);
    if (copySize < remainSize) {
        FALSE_RETURN_V_MSG_D(mpeg4Sample->offset <= INT32_MAX - copySize, Status::ERROR_INVALID_DATA,
            "Invalid offset [" PUBLIC_LOG_D32 "] copySize [" PUBLIC_LOG_D32 "]", mpeg4Sample->offset, copySize);
        mpeg4Sample->offset += copySize;
        {
            std::lock_guard<std::mutex> cacheLock(cacheSamplesMutex_);
            cacheSamples_[trackIndex] = mpeg4Sample;
        }
        MEDIA_LOG_D("Buffer is not enough, next buffer to copy remain data");
        return Status::ERROR_NOT_ENOUGH_DATA;
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::WriteBuffer(uint32_t trackIndex, std::shared_ptr<AVBuffer> outBuffer,
    std::shared_ptr<MPEG4Sample> mpeg4Sample)
{
    FALSE_RETURN_V_MSG_D(outBuffer != nullptr, Status::ERROR_NULL_POINTER, "Buffer is nullptr");
    SetOutputBufferTiming(trackIndex, outBuffer, mpeg4Sample->sample);
    CheckResetXPSSendStatus(trackIndex, mpeg4Sample);
    FALSE_RETURN_V_MSG_D(outBuffer->memory_ != nullptr, Status::ERROR_NULL_POINTER, "Memory is nullptr");
    int32_t oldSize = mpeg4Sample->sample->size;
    AnnexbBufferConvertContext context;
    context.outputBuffer = outBuffer->memory_->GetAddr();
    context.outputBufferSize = outBuffer->memory_->GetCapacity();
    Status ret = TryConvertSampleToAnnexbToBuffer(mpeg4Sample, trackIndex, context);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Convert annexb directly failed");
    if (context.handled) {
        FinishDirectAnnexbBufferWrite(trackIndex, outBuffer, mpeg4Sample, oldSize, context);
        return Status::OK;
    }
    return WriteConvertedSampleToBuffer(trackIndex, outBuffer, mpeg4Sample, oldSize);
}

void MPEG4DemuxerPlugin::CheckResetXPSSendStatus(uint32_t trackIndex, std::shared_ptr<MPEG4Sample> mpeg4Sample)
{
    if (mpeg4Sample == nullptr || mpeg4Sample->sample == nullptr || streamParsers_ == nullptr) {
        return;
    }
    const auto& sample = mpeg4Sample->sample;
    auto track = FindTrackById(trackIndex);
    if (track == nullptr || !IsVideoType(*track)) {
        return;
    }
    if (FirstFrameValid(trackIndex)) {
        // The stss-first metadata probe consumes a later sync sample, so the firstFrame position
        // no longer identifies the first packet of the read sequence. Match FFmpeg bsf/parser
        // state, which starts fresh before the first delivered packet: reset only at the first
        // sample read after initialization (sampleIndex 0); later samples keep the parser's own
        // XPS state machine (in-band SPS/PPS seen flags plus per-slice resets) instead of
        // re-inserting XPS before every IDR. A seek that restarts reading at a non-zero sample
        // intentionally does not reset here, mirroring FFmpegDemuxerPlugin::WriteBufferAttr
        // (firstPkt->pos == firstFrame->pos), which likewise only resets at the sequence start.
        // sampleIndex is always the real sample index: GetSeekableSample assigns it from the
        // sample info, cached samples get it via AddMPEG4SampleToCacheQueue, EOS samples are
        // intercepted before this point, and non-video tracks are filtered out above. The default
        // is UINT32_MAX (mpeg4_sample.h), so an unassigned index can never spuriously match 0.
        if (mpeg4Sample->sampleIndex == 0) {
            streamParsers_->ResetXPSSendStatus(trackIndex);
        }
        return;
    }
    // Fallback when the first frame is unavailable (e.g. a limited pre-read skipped caching it):
    // keep the legacy non-positive-DTS reset, mirroring FFmpegDemuxerPlugin::WriteBufferAttr.
    if (sample->dts != INT64_MIN && sample->dts <= 0) {
        streamParsers_->ResetXPSSendStatus(trackIndex);
    }
}

Status MPEG4DemuxerPlugin::ReadSample(uint32_t trackId, std::shared_ptr<AVBuffer> outBuffer)
{
    std::shared_lock<std::shared_mutex> lock(sharedMutex_);
    MediaAVCodec::AVCodecTrace trace(std::string("ReadSample_") + std::to_string(trackId));
    FALSE_RETURN_V_MSG_E(inited_, Status::ERROR_NULL_POINTER, "Not initialized");
    FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track selected");
    FALSE_RETURN_V_MSG_E(TrackIsSelected(trackId), Status::ERROR_INVALID_PARAMETER,
        "Track not selected: trackId=" PUBLIC_LOG_U32, trackId);
    FALSE_RETURN_V_MSG_E(IsValidBuffer(outBuffer, false), Status::ERROR_INVALID_PARAMETER, "AVBuffer is invalid");
    FALSE_RETURN_V_MSG_E((readModeFlags_.load(std::memory_order_acquire) & ReadModeToFlags(ReadMode::ASYNC)) == 0,
        Status::ERROR_INVALID_OPERATION, "Mixed sync/async read");
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        EnterRuntimeLocked();
    }
    auto track = FindTrackById(trackId);
    FALSE_RETURN_V_MSG_E(IsValidTrack(track), Status::ERROR_INVALID_PARAMETER,
        "Invalid track: trackId=" PUBLIC_LOG_U32, trackId);
    readModeFlags_.fetch_or(ReadModeToFlags(ReadMode::SYNC), std::memory_order_acq_rel);
    bool useCache = HasTrackCache(track);
    bool isMpegAudio = MpegAudioPacketParser::IsTrack(track);
    if (!useCache && seekable_ == Seekable::SEEKABLE && !NeedReadPostProcessing(track->sampleHelper->mimeType_) &&
        (!isMpegAudio || MpegAudioPacketParser::CanDirectRead(*this, trackId)) &&
        !track->drmInfo.isEncrypted && outBuffer->memory_->GetCapacity() > 0) {
        return LogReadBoundaryResult("ReadSample", trackId, -1, GetSeekableSampleDirectly(trackId, outBuffer));
    }
    std::shared_ptr<MPEG4Sample> mpeg4Sample = useCache ? FrontTrackCache(trackId) : std::make_shared<MPEG4Sample>();
    FALSE_RETURN_V_NOLOG(mpeg4Sample != nullptr,
        LogReadBoundaryResult("ReadSample", trackId, -1, Status::ERROR_NO_MEMORY));
    mpeg4Sample->trackId = trackId;
    Status ret = Status::OK;
    if (!useCache) {
        if (track->sampleHelper->mimeType_ == MimeType::TEXT_WEBVTT) {
            ret = GetSampleForWebvtt(trackId, mpeg4Sample, outBuffer);
        } else {
            ret = GetSampleBySeekableStatus(trackId, mpeg4Sample, outBuffer);
        }
        if (ret != Status::OK) {
            return LogReadBoundaryResult("ReadSample", trackId, -1, ret);
        }
    }
    if (IsValidMpeg4Sample(mpeg4Sample)) {
        ret = WriteBuffer(trackId, outBuffer, mpeg4Sample);
    }
    bool isEos = (outBuffer->flag_ & static_cast<uint32_t>(AVBufferFlag::EOS)) != 0;
    return LogReadBoundaryResult("ReadSample", trackId, -1,
        FinalizeReadSample({trackId, track, mpeg4Sample, useCache || isMpegAudio, isEos, ret}));
}

Status MPEG4DemuxerPlugin::FinalizeReadSample(const ReadSampleFinalizeContext& context)
{
    if (context.status == Status::ERROR_PACKET_CONVERT_FAILED) {
        RecordConvertFailure("ReadSample", context.trackId, context.sample);
    }
    FALSE_RETURN_V_NOLOG(context.status != Status::ERROR_NOT_ENOUGH_DATA, Status::OK);
    FALSE_RETURN_V_NOLOG(context.status == Status::OK ||
        context.status == Status::ERROR_PACKET_CONVERT_FAILED, context.status);
    if (context.isEos) {
        return context.status;
    }
    if (context.useCache && seekable_ == Seekable::SEEKABLE) {
        Status cursorRet = UpdateReadCursor(context.sample);
        FALSE_RETURN_V_MSG_D(cursorRet == Status::OK, cursorRet, "Update read cursor after cached sample failed");
    }
    if (seekable_ == Seekable::UNSEEKABLE || context.useCache) {
        PopTrackCache(context.trackId);
    } else {
        {
            std::lock_guard<std::mutex> cacheLock(cacheSamplesMutex_);
            cacheSamples_.erase(context.trackId);
        }
        ++context.track->currentSampleIndex;
    }
    if (!context.useCache && seekable_ == Seekable::SEEKABLE) {
        Status cursorRet = UpdateReadCursor(context.sample);
        FALSE_RETURN_V_MSG_D(cursorRet == Status::OK, cursorRet, "Update read cursor after sample read failed");
    }
    return context.status;
}

Status MPEG4DemuxerPlugin::GetNextSampleSize(uint32_t trackId, int32_t &sampleSize)
{
    std::shared_lock<std::shared_mutex> lock(sharedMutex_);
    MediaAVCodec::AVCodecTrace trace(std::string("GetNextSampleSize_") + std::to_string(trackId));
    FALSE_RETURN_V_MSG_E(inited_, Status::ERROR_UNKNOWN, "Not initialized");
    FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track selected");
    FALSE_RETURN_V_MSG_E(TrackIsSelected(trackId), Status::ERROR_INVALID_PARAMETER,
        "Track not selected: trackId=" PUBLIC_LOG_U32, trackId);
    FALSE_RETURN_V_MSG_E((readModeFlags_.load(std::memory_order_acquire) & ReadModeToFlags(ReadMode::ASYNC)) == 0,
        Status::ERROR_INVALID_OPERATION, "Mixed sync/async read");
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        EnterRuntimeLocked();
    }
    readModeFlags_.fetch_or(ReadModeToFlags(ReadMode::SYNC), std::memory_order_acq_rel);

    auto track = FindTrackById(static_cast<int32_t>(trackId));
    if (MpegAudioPacketParser::IsTrack(track)) {
        return LogReadBoundaryResult("GetNextSampleSize", trackId, -1,
            MpegAudioPacketParser::GetNextSize(*this, trackId, sampleSize));
    }

    auto sample = std::make_shared<Sample>();
    if (sample == nullptr) {
        return LogReadBoundaryResult("GetNextSampleSize", trackId, -1, Status::ERROR_NO_MEMORY);
    }
    uint32_t sampleTrackId = trackId;
    const Status ret = HasTrackCache(trackId) ? GetCachedNextSample(trackId, sample) :
        GetDirectNextSample(trackId, sample, sampleTrackId);
    FALSE_RETURN_V_NOLOG(ret == Status::OK, LogReadBoundaryResult("GetNextSampleSize", trackId, -1, ret));

    sampleSize = GetSampleSizeWithCodecConfig(sample, sampleTrackId);
    return LogReadBoundaryResult("GetNextSampleSize", trackId, -1, Status::OK);
}

Status MPEG4DemuxerPlugin::GetCachedNextSample(uint32_t trackId, std::shared_ptr<Sample>& sample)
{
    std::shared_ptr<MPEG4Sample> mpeg4Sample = FrontTrackCache(trackId);
    FALSE_RETURN_V_NOLOG(mpeg4Sample != nullptr && mpeg4Sample->sample != nullptr, Status::ERROR_NULL_POINTER);
    sample = mpeg4Sample->sample;
    return UpdateReadCursor(mpeg4Sample, true);
}

Status MPEG4DemuxerPlugin::GetDirectNextSample(uint32_t trackId, std::shared_ptr<Sample>& sample,
    uint32_t& sampleTrackId)
{
    SampleReadInfo sampleInfo;
    Status ret = Status::OK;
    if (seekable_ == Seekable::SEEKABLE) {
        ret = GetSeekableSampleInfo(trackId, sampleInfo);
    } else if (seekable_ == Seekable::UNSEEKABLE) {
        ret = GetUnseekableSampleInfo(sampleInfo);
    }
    FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
    FALSE_RETURN_V_NOLOG(sampleInfo.found, Status::ERROR_INVALID_DATA);
    sample->size = sampleInfo.view.size;
    sample->flag = sampleInfo.view.flag;
    sampleTrackId = sampleInfo.trackId;
    return UpdateReadCursor(sampleInfo);
}

void MPEG4DemuxerPlugin::SetCacheLimit(uint32_t limitSize)
{
    setLimitByUser_.store(true, std::memory_order_relaxed);
    cachelimitSize_.store(limitSize, std::memory_order_relaxed);
}

Status MPEG4DemuxerPlugin::GetCurrentCacheSize(uint32_t trackId, uint32_t& size)
{
    MEDIA_LOG_D("TrackId " PUBLIC_LOG_U32, trackId);
    FALSE_RETURN_V_MSG_E(inited_, Status::ERROR_NULL_POINTER, "Not initialized");
    {
        // Both the emptiness check and the lookup traverse the same vector, so they share one scope.
        std::lock_guard<std::mutex> selectionLock(selectedTrackMutex_);
        FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track selected");
        FALSE_RETURN_V_MSG_E(TrackIsSelectedLocked(trackId), Status::ERROR_INVALID_PARAMETER,
            "Track not selected: trackId=" PUBLIC_LOG_U32, trackId);
    }
    uint32_t dataSize = GetTrackCacheDataSize(trackId);
    FALSE_RETURN_V_MSG_D(dataSize < UINT32_MAX, Status::ERROR_WRONG_STATE, "CacheSize is invalid");
    size = dataSize;
    return Status::OK;
}

Status MPEG4DemuxerPlugin::GetCurrentCacheFrameCount(uint32_t trackId, uint32_t& frameCount)
{
    MEDIA_LOG_D("TrackId " PUBLIC_LOG_U32, trackId);
    FALSE_RETURN_V_MSG_E(inited_, Status::ERROR_NULL_POINTER, "Not initialized");
    {
        // Both the emptiness check and the lookup traverse the same vector, so they share one scope.
        std::lock_guard<std::mutex> selectionLock(selectedTrackMutex_);
        FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track selected");
        FALSE_RETURN_V_MSG_E(TrackIsSelectedLocked(trackId), Status::ERROR_INVALID_PARAMETER,
            "Track not selected: trackId=" PUBLIC_LOG_U32, trackId);
    }

    uint32_t cachedFrames = GetTrackCacheFrameCount(trackId); // 返回对应缓存的samplePacket个数
    FALSE_RETURN_V_MSG_D(cachedFrames <= UINT32_MAX, Status::ERROR_WRONG_STATE, "FrameCount is invalid");
    frameCount = cachedFrames;
    return Status::OK;
}

bool MPEG4DemuxerPlugin::GetProbeSize(int32_t &offset, int32_t &size)
{
    offset = 0;
    size = PROBE_SIZE; // 5000000 init probe size
    return true;
}

void MPEG4DemuxerPlugin::SetInterruptState(bool isInterruptNeeded)
{
    const bool previous = isInterruptNeeded_.exchange(isInterruptNeeded);
    if (previous != isInterruptNeeded) {
        MEDIA_LOG_D("SetInterruptState %{public}d", isInterruptNeeded);
    }
}

Status MPEG4DemuxerPlugin::SetDataSourceWithProbSize(const std::shared_ptr<DataSource>& source,
    const int32_t probSize)
{
    std::unique_lock<std::shared_mutex> lock(sharedMutex_);
    FALSE_RETURN_V_MSG_E(!inited_, Status::ERROR_WRONG_STATE, "Already initialized");
    FALSE_RETURN_V_MSG_E(source != nullptr, Status::ERROR_INVALID_PARAMETER, "DataSource is nullptr");
    FALSE_RETURN_V_MSG_D(probSize >= 0, Status::ERROR_INVALID_PARAMETER, "probSize is invalid, probSize="
        PUBLIC_LOG_D32, probSize);
    
    int32_t probScore = Sniff("avdemux_mpeg4", source);
    FALSE_RETURN_V_MSG_D(probScore >= DEF_PROBE_SCORE_LIMIT, Status::ERROR_INVALID_PARAMETER,
        "source and inputformat mismatch, score=" PUBLIC_LOG_D32, probScore);
    lock.unlock();

    return SetDataSource(source);
}

bool MPEG4DemuxerPlugin::IsVideoType(const MPEG4AtomParser::Track &track)
{
    FALSE_RETURN_V_MSG_D(track.sampleHelper != nullptr, track.codecParms.trackType == TrackType::VIDEO_TYPE,
        "SampleHelper is null");
    return track.codecParms.trackType == TrackType::VIDEO_TYPE ||
        (track.codecParms.trackType == TrackType::AUXILIARY_TYPE &&
        track.sampleHelper->mimeType_.find("video") != std::string::npos);
}

bool MPEG4DemuxerPlugin::IsAudioType(const MPEG4AtomParser::Track &track)
{
    FALSE_RETURN_V_MSG_D(track.sampleHelper != nullptr, track.codecParms.trackType == TrackType::AUDIO_TYPE,
        "SampleHelper is null");
    return track.codecParms.trackType == TrackType::AUDIO_TYPE ||
        (track.codecParms.trackType == TrackType::AUXILIARY_TYPE &&
        track.sampleHelper->mimeType_.find("audio") != std::string::npos);
}

namespace {
void IsMPEGPS(int64_t offset, int64_t kMaxOffset, const std::shared_ptr<DemuxerDataReader>& dataReader,
    int32_t& confidence)
{
    const int32_t readSize = 16;
    const int32_t minDataStep = 2;
    const int32_t tagCount = 4;
    const uint8_t secondTagOffset = 2;
    const uint8_t thirdTagOffset = 3;
    while (offset < kMaxOffset - readSize) {
        uint8_t tag[readSize];
        uint32_t tagType[tagCount];
        if (dataReader == nullptr || dataReader->ReadUintData(offset, tag, sizeof(tag)) != Status::OK) {
            return;
        }
        for (uint32_t i = 0; i < sizeof(tagType) / sizeof(tagType[0]); ++i) {
            tagType[i] = GetU32Value(&tag[sizeof(uint32_t) * i]);
        }
        if (tagType[0] == static_cast<uint32_t>(FourccType("hdlr")) &&
            tagType[secondTagOffset] == static_cast<uint32_t>(FourccType("mhlr")) &&
            tagType[thirdTagOffset] == static_cast<uint32_t>(FourccType("MPEG"))) {
            confidence = RANK_MIN;
            break;
        }
        else {
            offset += minDataStep;
        }
    }
}

int32_t GetFtypConfidence(DemuxerDataReader& dataReader, int64_t chunkDataOffset, int64_t chunkDataSize,
    int32_t confidence)
{
    if (chunkDataSize < READ_LEN) {
        return 0;
    }
    uint32_t numBrands = static_cast<uint32_t>((chunkDataSize - READ_LEN) / SNIFF_BRAND_SIZE);
    uint32_t numBrandsIteration = 0;
    uint32_t offSetMore = 2;
    if (__builtin_add_overflow(numBrands, offSetMore, &numBrandsIteration)) {
        return 0;
    }
    for (uint32_t i = 0; i < numBrandsIteration; ++i) {
        if (i == 1U) {
            continue;
        }
        uint32_t brand = 0;
        uint8_t brandData[SNIFF_BRAND_SIZE];
        const int64_t brandOffset = chunkDataOffset + SNIFF_BRAND_SIZE * static_cast<int64_t>(i);
        const Status readRet = dataReader.ReadUintData(brandOffset, brandData, sizeof(brandData));
        if (readRet != Status::OK) {
            return 0;
        }
        brand = GetU32Value(brandData, sizeof(brandData));
        if (IsSupportedBrand(brand)) {
            return FIRST_LEVEL_RANK;
        }
        if (IsUnsupportedBrand(brand)) {
            return 0;
        }
        if (i == 0U) {
            confidence = std::max(confidence, RANK_MIN);
        }
    }
    return confidence;
}

bool UpdateAtomSize(AtomInfo& atom, int64_t offset, int64_t& chunkDataOffset, DemuxerDataReader& dataReader)
{
    if (atom.size == 1U) {
        uint8_t sizeData[READ_LEN];
        const int64_t sizeOffset = offset + READ_LEN;
        const Status readRet = dataReader.ReadUintData(sizeOffset, sizeData, sizeof(sizeData));
        if (readRet != Status::OK) {
            return false;
        }
        atom.size = GetU64Value(sizeData, sizeof(sizeData));
        chunkDataOffset += READ_LEN;
        if (atom.size < static_cast<uint64_t>(MIN_ATOM_SIZE) ||
            atom.size > static_cast<uint64_t>(INT64_MAX)) {
            return false;
        }
    } else if (atom.size < static_cast<uint64_t>(READ_LEN)) {
        return false;
    }
    return true;
}

AtomLevel GetAtomLevel(AtomInfo atom)
{
    switch (atom.type) {
        case FourccType("ftyp"): {
            return AtomLevel::LEVEL_0;
        }
        case FourccType("mdat"):
        case FourccType("pnot"):
        case FourccType("udta"): {
            return AtomLevel::LEVEL_1;
        }
        case FourccType("moov"): {
            return AtomLevel::LEVEL_2;
        }
        // case FourccType("ediw"):
        // case FourccType("junk"):
        // case FourccType("pict"):
        case FourccType("wide"):
        case FourccType("free"): {
            return AtomLevel::LEVEL_3;
        }
        // case 0x82827f7d:
        // case FourccType("prfl"):
        case FourccType("skip"):
        case FourccType("uuid"): {
            return AtomLevel::LEVEL_4;
        }
        default:
            return AtomLevel::LEVEL_DEFAULT;
    }
}

struct SniffState {
    MoovInfo moov {false, -1, -1};
    int64_t offset = 0;
    int32_t confidence = 0;
    bool isFirstAtom = true;
};

struct SniffAtom {
    AtomInfo info;
    int64_t dataOffset = 0;
    int64_t dataSize = 0;
};

enum class SniffStepResult {
    CONTINUE,
    RETURN,
    FAIL,
};

bool ReadSniffAtom(DemuxerDataReader& dataReader, int64_t offset, SniffAtom& atom)
{
    uint8_t atomInfoData[READ_LEN];
    const Status readRet = dataReader.ReadUintData(offset, atomInfoData, sizeof(atomInfoData));
    if (readRet != Status::OK) {
        return false;
    }
    atom.info = AtomInfo {GetU32Value(&atomInfoData[0]),
        GetU32Value(&atomInfoData[sizeof(uint32_t)])};
    int64_t chunkDataOffset = offset + READ_LEN;
    FALSE_RETURN_V_NOLOG(UpdateAtomSize(atom.info, offset, chunkDataOffset, dataReader), false);
    atom.dataSize = static_cast<int64_t>(atom.info.size) - (chunkDataOffset - offset);
    if (atom.dataSize < 0) {
        return false;
    }
    atom.dataOffset = chunkDataOffset;
    return true;
}

SniffStepResult UpdateFtypSniffState(SniffState& state, const SniffAtom& atom, DemuxerDataReader& dataReader)
{
    const int32_t originalConfidence = state.confidence;
    if (atom.info.size >= MPEG4_MAX_BOX_DATA_SIZE) {
        return SniffStepResult::FAIL;
    }
    state.confidence = GetFtypConfidence(dataReader, atom.dataOffset, atom.dataSize, state.confidence);
    FALSE_RETURN_V_NOLOG(state.confidence == FIRST_LEVEL_RANK && state.confidence != originalConfidence,
        SniffStepResult::RETURN);
    return SniffStepResult::CONTINUE;
}

SniffStepResult UpdateSniffState(SniffState& state, const SniffAtom& atom, DemuxerDataReader& dataReader)
{
    if (state.isFirstAtom && atom.info.type != static_cast<uint32_t>(FourccType("ftyp"))) {
        return SniffStepResult::FAIL;
    }
    state.isFirstAtom = false;
    switch (GetAtomLevel(atom.info)) {
        case AtomLevel::LEVEL_0: {
            const SniffStepResult step = UpdateFtypSniffState(state, atom, dataReader);
            FALSE_RETURN_V_NOLOG(step == SniffStepResult::CONTINUE, step);
            break;
        }
        case AtomLevel::LEVEL_1: {
            state.confidence = FIRST_LEVEL_RANK;
            return SniffStepResult::RETURN;
        }
        case AtomLevel::LEVEL_2: {
            if (__builtin_add_overflow(state.offset, static_cast<int64_t>(atom.info.size), &state.moov.endOffset)) {
                return SniffStepResult::FAIL;
            }
            state.moov.offset = state.offset + static_cast<int64_t>(sizeof(atom.info.type));
            state.moov.found = true;
            state.confidence = FIRST_LEVEL_RANK;
            break;
        }
        case AtomLevel::LEVEL_3: {
            state.confidence = std::max(state.confidence, SECOND_LEVEL_RANK);
            break;
        }
        case AtomLevel::LEVEL_4: {
            state.confidence = std::max(state.confidence, THIRD_LEVEL_RANK);
            break;
        }
        default:
            break;
    }
    if (__builtin_add_overflow(state.offset, static_cast<int64_t>(atom.info.size), &state.offset)) {
        return SniffStepResult::FAIL;
    }
    return SniffStepResult::CONTINUE;
}

int32_t GetConfidence(std::shared_ptr<DemuxerDataReader> dataReader)
{
    SniffState state;
    while (!state.moov.found && state.offset < SNIFF_DATA_SIZE) {
        SniffAtom atom;
        FALSE_RETURN_V_NOLOG(ReadSniffAtom(*dataReader, state.offset, atom), 0);
        const SniffStepResult step = UpdateSniffState(state, atom, *dataReader);
        FALSE_RETURN_V_NOLOG(step != SniffStepResult::FAIL, 0);
        FALSE_RETURN_V_NOLOG(step != SniffStepResult::RETURN, state.confidence);
    }
    if (state.confidence > THIRD_LEVEL_RANK && state.moov.offset != -1) {
        const int64_t offset = state.moov.offset;
        IsMPEGPS(offset, SNIFF_DATA_SIZE, dataReader, state.confidence);
    }
    return state.confidence;
}

int Sniff(const std::string& pluginName, std::shared_ptr<DataSource> source)
{
    std::string skip = OHOS::system::GetParameter("Mpeg4DemuxerPlugin.skip", "0");
    if (skip != "0") {
        return 0;
    }
    if (pluginName.empty() || pluginName != "avdemux_mpeg4") {
        return 0;
    }
    if (source == nullptr) {
        return 0;
    }
    if (source->GetSeekable() == Seekable::UNSEEKABLE) {
        return 0;
    }
    auto dataReader = std::make_shared<DemuxerDataReader>();
    if (dataReader == nullptr) {
        return 0;
    }
    dataReader->SetDataReader(source);
    const int32_t confidence = GetConfidence(dataReader);
    if (confidence > 0) {
        MEDIA_LOG_I("Sniff result: score=" PUBLIC_LOG_D32, confidence);
    }
    return confidence == 0 ? 0 : confidence + 1; // 适配自研优先
}

Status RegisterMpeg4Plugin(const std::shared_ptr<Register>& reg)
{
    FALSE_RETURN_V_MSG_E(reg != nullptr, Status::ERROR_INVALID_PARAMETER, "Register is nullptr");
    std::lock_guard<std::mutex> lock(g_mtx);

    std::string pluginName = "avdemux_mpeg4";

    DemuxerPluginDef regInfo;
    regInfo.name = pluginName;
    regInfo.description = "mpeg4 demuxer plugin";
    regInfo.rank = RANK_MAX;
    regInfo.AddExtensions(
        {"mov", "mp4", "m4a", "3gp", "3g2", "mj2", "psp", "m4b", "ism", "ismv", "isma", "f4v", "avif", "heic", "heif"});
    auto func = [](const std::string& name) -> std::shared_ptr<DemuxerPlugin> {
        return std::make_shared<MPEG4DemuxerPlugin>(name);
    };
    regInfo.SetCreator(func);
    regInfo.SetSniffer(Sniff);
    auto ret = reg->AddPlugin(regInfo);
    if (ret != Status::OK) {
        MEDIA_LOG_E("Add plugin failed, err = " PUBLIC_LOG_D32, static_cast<int>(ret));
    } else {
        MEDIA_LOG_D("Add plugin " PUBLIC_LOG_S, pluginName.c_str());
    }
    
    return Status::OK;
}
} // namespace
PLUGIN_DEFINITION(Mpeg4Demuxer, LicenseType::LGPL, RegisterMpeg4Plugin, [] {});
} // namespace MPEG4
} // namespace Plugins
} // namespace Media
} // namespace OHOS
