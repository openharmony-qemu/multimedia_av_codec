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

#ifndef MPEG4_DEMUXER_PLUGIN_INTERNAL_H
#define MPEG4_DEMUXER_PLUGIN_INTERNAL_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "buffer/avbuffer.h"
#include "demuxer_log_compressor.h"
#include "mpeg4_box_parser.h"
#include "mpeg4_sample_helper.h"
#include "plugin/demuxer_plugin.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace MPEG4 {
namespace detail {

enum class CachePhase : uint8_t {
    BOOTSTRAP,
    RUNTIME,
};

enum IndexAndPTSConversionMode : unsigned int {
    GET_FIRST_SAMPLE_PTS,
    INDEX_TO_RELATIVEPTS,
    RELATIVEPTS_TO_INDEX,
};

struct ReadCursor {
    bool valid = false;
    int64_t dtsUs = 0;
    int64_t pos = 0;
    int64_t ptsUs = 0;
    bool usePresentationTime = false;
    SeekMode seekMode {SeekMode::SEEK_PREVIOUS_SYNC};
};

struct SampleReadInfo {
    // Keep one resolved view across selection, I/O and attribute output to avoid sparse replay.
    uint32_t trackId = 0;
    uint32_t sampleIndex = 0;
    MPEG4SampleHelper::SampleIndexView view;
    bool found = false;
};

struct ReadSampleFinalizeContext {
    uint32_t trackId;
    std::shared_ptr<MPEG4AtomParser::Track> track;
    std::shared_ptr<MPEG4Sample> sample;
    bool useCache;
    bool isEos;
    Status status;
};

struct TrackDfxInfo {
    int frameIndex = 0;
};

enum DumpMode : unsigned long {
    DUMP_NONE = 0,
    DUMP_READAT_INPUT = 0b001,
    DUMP_AVPACKET_OUTPUT = 0b010,
    DUMP_AVBUFFER_OUTPUT = 0b100,
};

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

struct DynamicBaseTrackState {
    int64_t& minPts;
    int32_t& baseTrackTimeBase;
    bool& baseTrackIsVideo;
    int32_t& baseTrackIndex;
};

struct SeekTimeContext {
    bool editListApplied = false;
    int32_t baseTrackTimeScale = 0;
    int64_t relativeSeekTime = 0;
    int64_t trackSeekTime = 0;
    int64_t syncSeekTime = 0;
};

struct SeekSampleIndexContext {
    int64_t seekTime = 0;
    int64_t trackSeekTime = 0;
    SeekMode mode = SeekMode::SEEK_PREVIOUS_SYNC;
    uint32_t sampleIndex = 0;
    bool isBaseTrack = true;
};

struct VideoSyncSeekContext {
    uint32_t sampleIndex;
    bool isBaseTrack;
    bool editListApplied;
    int32_t baseTrackTimeScale;
    int64_t& syncSeekTime;
};

struct SeekToFrameByDtsContext {
    std::shared_ptr<MPEG4AtomParser::Track> track;
    uint32_t sampleIndex = 0;
    int64_t actualDts = 0;
    int32_t trackTimeScale = 0;
};

struct AnnexbBufferConvertContext {
    uint8_t* outputBuffer = nullptr;
    int32_t outputBufferSize = 0;
    int32_t outputDataSize = 0;
    bool handled = false;
    bool shouldConvert = false;
    bool isPrepared = false;
    bool isAvc = false;
};

struct WebVttReadContext {
    Seekable seekable;
    uint32_t trackId = 0;
    std::shared_ptr<MPEG4AtomParser::Track> track;
    std::shared_ptr<AVBuffer> outBuffer;
};

struct FailureLogState {
    DemuxerLog::RateLimitState rateLimit {};
    int64_t lastFailureMs {-1};
    uint32_t lastTrackId {0};
    Status lastRet {Status::OK};
    int64_t lastPts {INT64_MIN};
    int64_t lastPos {-1};
    std::atomic<bool> summaryPending {false};
};

struct ReadLogState {
    std::mutex mutex;
    FailureLogState sample;
    FailureLogState sampleZeroCopy;
    FailureLogState nextSampleSize;
    std::unordered_map<uint32_t, FailureLogState> syncConvert;
    std::unordered_map<uint32_t, FailureLogState> asyncConvert;
    std::atomic<bool> syncConvertFailurePending {false};
    std::atomic<bool> asyncConvertFailurePending {false};
};

struct SeekLogState {
    DemuxerLog::RateLimitState rateLimit {};
    Status lastRet {Status::OK};
    int32_t lastMode {0};
    bool active {false};
};

struct DumpRuntimeState {
    DumpMode mode {DumpMode::DUMP_NONE};
    int avpacketIndex {0};
};

struct ContainerFormatState {
    bool isIsom {false};
    bool hasQtBrand {false};
    bool hasMoofBox {false};
};

enum class ThreadState : uint32_t {
    NOT_STARTED,
    WAITING,
    READING,
};

enum class ReadMode : uint32_t {
    NONE = 0,
    SYNC = 1U << 0,
    ASYNC = 1U << 1,
};

constexpr uint32_t ReadModeToFlags(ReadMode mode)
{
    return static_cast<uint32_t>(mode);
}

enum class AVReadPacketStopState : uint32_t {
    UNSET = 0,
    TRUE,
    FALSE,
};

// Clock consulted by the read-data retry loops when they decide whether a stalled read timed out.
// It must stay monotonic: a wall clock can jump backwards and postpone the timeout indefinitely.
using ReadTimeoutClock = int64_t (*)();
ReadTimeoutClock& ReadTimeoutClockHook();

} // namespace detail

bool ShouldClearAudioDiscardForSkipPacket(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t sampleIndex,
    const MPEG4SampleHelper::SampleIndexView& currentSample, bool hasPlayableVideoTrack);

uint32_t GetSkipSamplesFromInfo(const std::vector<uint8_t>& skipSamplesInfo);

void RemoveZeroChannelKeys(Meta& meta);

} // namespace MPEG4
} // namespace Plugins
} // namespace Media
} // namespace OHOS

#endif // MPEG4_DEMUXER_PLUGIN_INTERNAL_H
