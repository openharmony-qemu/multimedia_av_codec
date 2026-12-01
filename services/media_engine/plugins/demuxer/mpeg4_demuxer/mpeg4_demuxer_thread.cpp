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
#define HST_LOG_TAG "MPEG4DemuxerThread"
#include <unistd.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include "avcodec_trace.h"
#include "common/log.h"
#include "mpeg4_demuxer_plugin.h"
#include "mpeg4_sample_memory.h"
#include "qos.h"

namespace {
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = { LOG_CORE, LOG_DOMAIN_DEMUXER, "MPEG4DemuxerThread" };
} // namespace

namespace OHOS {
namespace Media {
namespace Plugins {
namespace MPEG4 {
using namespace detail;
void ResetMpegAudioParserStates(MPEG4DemuxerPlugin& plugin);
void ResetMpegAudioParserTrack(MPEG4DemuxerPlugin& plugin, uint32_t trackId);
Status ProcessMpegAudioSampleToCache(MPEG4DemuxerPlugin& plugin, const std::shared_ptr<MPEG4Sample>& sample);
Status FlushMpegAudioSampleToCache(MPEG4DemuxerPlugin& plugin, uint32_t trackId);

namespace detail {
int64_t SteadyClockMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

ReadTimeoutClock& ReadTimeoutClockHook()
{
    static ReadTimeoutClock clock = &SteadyClockMs;
    return clock;
}
} // namespace detail

namespace {
constexpr uint8_t READ_RETRY_TIMES = 10;
constexpr uint32_t READ_RETRY_SLEEP_TIME_US = 5000;
constexpr uint32_t DEFAULT_CACHE_PRESSURE_WINDOW_MS = 500;
constexpr int64_t NS_PER_MS = 1000000LL;
const int READ_SIZE_LIMIT_DEFAULT = 4096 * 2160 * 3 * 2; // 帧数据大小限制

bool HaveValidParserForThread(const std::string& mime)
{
    return mime == "video/avc" || mime == "video/hevc" || mime == "video/vvc";
}

bool IsReadSampleApi(const char* api)
{
    return std::strcmp(api, "ReadSample") == 0 || std::strcmp(api, "ReadSampleZeroCopy") == 0;
}

bool IsAsyncReadApi(const char* api)
{
    return std::strcmp(api, "ReadSampleZeroCopy") == 0 || std::strstr(api, "_async") != nullptr;
}
} // namespace

int32_t MPEG4DemuxerPlugin::GetSampleSizeWithCodecConfig(const std::shared_ptr<Sample>& sample, uint32_t trackId)
{
    FALSE_RETURN_V_MSG_D(sample != nullptr, 0, "Sample is nullptr");
    int32_t sampleSize = sample->size;
    auto track = FindTrackById(trackId);
    FALSE_RETURN_V_MSG_D(track != nullptr && track->sampleHelper != nullptr, sampleSize, "Track is nullptr");
    FALSE_RETURN_V_NOLOG(sample->flag & Sample::SampleFlag::SYNC_FRAME, sampleSize);
    if (HaveValidParserForThread(track->sampleHelper->mimeType_) && track->codecParms.hasValidExtradata) {
        int64_t extradataSize = track->codecParms.annexbExtradataSize;
        FALSE_RETURN_V_MSG_D(extradataSize >= 0 && extradataSize < INT32_MAX, 0, "extradataSize overflow");
        int32_t newSampleSize = 0;
        FALSE_RETURN_V_MSG_D(!__builtin_add_overflow(sampleSize, static_cast<int32_t>(extradataSize), &newSampleSize),
                             0, "SampleSize overflow");
        sampleSize = newSampleSize;
    }
    return sampleSize;
}

Status MPEG4DemuxerPlugin::CheckSeekToFrameByDtsParam(int32_t trackId, int64_t seekTime, SeekMode mode)
{
    FALSE_RETURN_V_MSG_E(inited_, Status::ERROR_NULL_POINTER, "Plugin has not been initialized");
    FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track has been selected");
    FALSE_RETURN_V_MSG_E(seekTime >= INT64_MIN / MS_TO_NS && seekTime <= INT64_MAX / MS_TO_NS,
        Status::ERROR_INVALID_PARAMETER, "Seek time " PUBLIC_LOG_D64 " is not supported", seekTime);
    FALSE_RETURN_V_MSG_E(mode == SeekMode::SEEK_CLOSEST, Status::ERROR_INVALID_PARAMETER,
        "Seek mode " PUBLIC_LOG_U32 " is not supported", static_cast<uint32_t>(mode));
    int32_t trackCount = 0;
    FALSE_RETURN_V_MSG_E(mediaInfo_.general.Get<Tag::MEDIA_TRACK_COUNT>(trackCount),
        Status::ERROR_INVALID_DATA, "Get track count failed");
    FALSE_RETURN_V_MSG_E(trackId >= 0 && trackId < trackCount, Status::ERROR_INVALID_PARAMETER,
        "Invalid trackId " PUBLIC_LOG_D32, trackId);
    FALSE_RETURN_V_MSG_E(TrackIsSelected(static_cast<uint32_t>(trackId)), Status::ERROR_INVALID_OPERATION,
        "Track " PUBLIC_LOG_D32 " is not selected", trackId);
    return Status::OK;
}

void MPEG4DemuxerPlugin::ResetCacheForSeek()
{
    ReleaseReadLoop();
    std::lock_guard<std::mutex> configLock(readConfigMutex_);
    InvalidateTrackCachesLocked(false, false);
    readCursor_ = ReadCursor {};
    readToEnd_ = false;
}

Status MPEG4DemuxerPlugin::PrepareSeekToFrameByDts(int32_t trackId, int64_t seekTime,
    SeekToFrameByDtsContext& context)
{
    context.track = FindTrackById(trackId);
    FALSE_RETURN_V_MSG_D(context.track != nullptr && context.track->sampleHelper != nullptr,
        Status::ERROR_NULL_POINTER, "Track or sampleHelper is nullptr");
    context.trackTimeScale = context.track->timeScale;
    FALSE_RETURN_V_MSG_D(context.trackTimeScale > 0, Status::ERROR_INVALID_PARAMETER, "Get track time scale failed");
    int64_t targetDts = 0;
    FALSE_RETURN_V_MSG_D(ConvertTimeScale(seekTime, static_cast<int64_t>(context.trackTimeScale), 1000LL,
        &targetDts) == Status::OK, Status::ERROR_INVALID_PARAMETER, "Convert seek time failed");
    MEDIA_LOG_D("trackId is " PUBLIC_LOG_D32 ", seekTime is " PUBLIC_LOG_D64 ", targetDts is " PUBLIC_LOG_D64,
        trackId, seekTime, targetDts);
    Status ret = FindFirstSampleIndexByDts(context.track, targetDts, context.sampleIndex);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Find sample by dts failed");
    FALSE_RETURN_V_MSG_D(context.track->sampleHelper->GetSampleDts(context.sampleIndex, context.actualDts) ==
        Status::OK, Status::ERROR_INVALID_DATA, "Get sample dts failed");
    ret = SyncSelectedTracksByDts(trackId, context.actualDts);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Sync selected tracks failed");
    return Status::OK;
}

Status MPEG4DemuxerPlugin::SeekToFrameByDts(int32_t trackId, int64_t seekTime,
    SeekMode mode, int64_t& realSeekTime, uint32_t timeoutMs)
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    MediaAVCodec::AVCodecTrace trace("SeekToFrameByDts");
    auto start = std::chrono::steady_clock::now();
    auto isTimeout = [timeoutMs, start]() {
        return timeoutMs > 0 && std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count() > static_cast<int64_t>(timeoutMs);
    };

    Status ret = CheckSeekToFrameByDtsParam(trackId, seekTime, mode);
    FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
    ret = EnsureSelectedTracksDense();
    if (ret != Status::OK) {
        return LogSeekBoundaryResult(seekTime, mode, ret);
    }
    int64_t startMs = NowMs();
    ResetCacheForSeek();
    SeekToFrameByDtsContext context;
    ret = PrepareSeekToFrameByDts(trackId, seekTime, context);
    if (ret != Status::OK) {
        return LogSeekBoundaryResult(seekTime, mode, ret);
    }
    if (isTimeout()) {
        return LogSeekBoundaryResult(seekTime, mode, Status::ERROR_WAIT_TIMEOUT);
    }
    ret = PrefetchSeekSampleWithTimeout(context.track, context.sampleIndex, startMs, timeoutMs);
    if (ret != Status::OK) {
        return LogSeekBoundaryResult(seekTime, mode, ret);
    }
    if (ConvertTimeScale(context.actualDts, NS_PER_MS * 1000LL, context.trackTimeScale,
        &realSeekTime) != Status::OK) {
        return LogSeekBoundaryResult(seekTime, mode, Status::ERROR_INVALID_PARAMETER);
    }
    ret = SetReadCursorFromSeek(static_cast<uint32_t>(trackId), context.sampleIndex, mode, false);
    if (ret != Status::OK) {
        return LogSeekBoundaryResult(seekTime, mode, ret);
    }
    return LogSeekBoundaryResult(seekTime, mode, isTimeout() ? Status::ERROR_WAIT_TIMEOUT : Status::OK);
}

Status MPEG4DemuxerPlugin::SeekToStartInternal()
{
    // Caller must hold sharedMutex_ exclusively; SeekToStart does, so the reader stays joined for the
    // whole reset instead of racing the track state changes below.
    FALSE_RETURN_V_MSG_D(inited_, Status::ERROR_NULL_POINTER, "Plugin has not been initialized");
    FALSE_RETURN_V_MSG_D(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track has been selected");

    ReleaseReadLoop();
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        InvalidateTrackCachesLocked(false, false);
        for (const auto& selectedTrackId : selectedTrackIds_) {
            auto track = FindTrackById(static_cast<int32_t>(selectedTrackId));
            FALSE_RETURN_V_MSG_D(track != nullptr, Status::ERROR_NULL_POINTER, "Track is nullptr");
            track->currentSampleIndex = 0;
            track->currentSamplePos = 0;
        }
        currentFragment_ = 0;
        minElstInitEmptyEdit_ = INT64_MAX;
        relativeEndPts_ = 0;
        readToEnd_ = false;
        readLoopStatus_.store(Status::OK, std::memory_order_release);
        readCursor_ = ReadCursor {true, INT64_MIN, -1};
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::FindFirstSampleIndexByDts(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, int64_t targetDts, uint32_t& sampleIndex) const
{
    FALSE_RETURN_V_MSG_D(track != nullptr && track->sampleHelper != nullptr,
        Status::ERROR_NULL_POINTER, "Track or sampleHelper is nullptr");
    FALSE_RETURN_V_MSG_D(!track->sampleHelper->IsSampleIndexEmpty(), Status::ERROR_INVALID_DATA,
        "Sample index entry is empty");
    Status ret = track->sampleHelper->FindFirstSampleByDts(targetDts, sampleIndex);
    FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
    MEDIA_LOG_D("sampleIndex is " PUBLIC_LOG_U32, sampleIndex);
    return Status::OK;
}

Status MPEG4DemuxerPlugin::SyncSelectedTracksByDts(int32_t baseTrackId, int64_t baseDts)
{
    auto baseTrack = FindTrackById(baseTrackId);
    FALSE_RETURN_V_MSG_D(baseTrack != nullptr, Status::ERROR_NULL_POINTER, "Base track is nullptr");
    int32_t baseTimeScale = baseTrack->timeScale;
    FALSE_RETURN_V_MSG_D(baseTimeScale > 0, Status::ERROR_INVALID_PARAMETER, "Get base time scale failed");

    for (const auto& selectedTrackId : selectedTrackIds_) {
        int32_t currentTrackId = static_cast<int32_t>(selectedTrackId);
        if (currentTrackId == baseTrackId) {
            continue;
        }
        auto track = FindTrackById(currentTrackId);
        FALSE_RETURN_V_MSG_D(track != nullptr && track->sampleHelper != nullptr,
            Status::ERROR_NULL_POINTER, "Track or sampleHelper is nullptr");
        int32_t trackTimeScale = track->timeScale;
        FALSE_RETURN_V_MSG_D(trackTimeScale > 0, Status::ERROR_INVALID_PARAMETER, "Get track time scale failed");

        int64_t targetDts = 0;
        FALSE_RETURN_V_MSG_D(ConvertTimeScale(baseDts, static_cast<int64_t>(trackTimeScale),
            static_cast<int64_t>(baseTimeScale), &targetDts) == Status::OK,
            Status::ERROR_INVALID_PARAMETER, "Convert dts failed");
        uint32_t sampleIndex = 0;
        Status ret = FindFirstSampleIndexByDts(track, targetDts, sampleIndex);
        track->currentSamplePos = 0;
        if (ret == Status::OK) {
            track->currentSampleIndex = sampleIndex;
        } else if (ret == Status::END_OF_STREAM) {
            track->currentSampleIndex = static_cast<uint32_t>(track->sampleHelper->GetSampleCount());
        } else {
            return ret;
        }
    }
    return Status::OK;
}

namespace {
class ReadTimeoutScope {
public:
    ReadTimeoutScope(std::atomic<int64_t>& timeoutMs, std::atomic<int64_t>& startTimeMs, int64_t scopedTimeoutMs)
        : timeoutMs_(timeoutMs), startTimeMs_(startTimeMs),
          savedTimeoutMs_(timeoutMs.load(std::memory_order_acquire))
    {
        timeoutMs_.store(scopedTimeoutMs, std::memory_order_release);
        startTimeMs_.store(0, std::memory_order_release);
    }

    ~ReadTimeoutScope()
    {
        timeoutMs_.store(savedTimeoutMs_, std::memory_order_release);
        startTimeMs_.store(0, std::memory_order_release);
    }

    ReadTimeoutScope(const ReadTimeoutScope&) = delete;
    ReadTimeoutScope& operator=(const ReadTimeoutScope&) = delete;

private:
    std::atomic<int64_t>& timeoutMs_;
    std::atomic<int64_t>& startTimeMs_;
    int64_t savedTimeoutMs_;
};
} // namespace

Status MPEG4DemuxerPlugin::PrefetchSeekSampleWithTimeout(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t sampleIndex, int64_t startMs, uint32_t timeoutMs)
{
    if (timeoutMs == 0) {
        return PrefetchSeekSample(track, sampleIndex);
    }
    int64_t elapsedMs = NowMs() - startMs;
    if (elapsedMs >= static_cast<int64_t>(timeoutMs)) {
        return Status::ERROR_WAIT_TIMEOUT;
    }
    // The scoped timeout is a transaction over two atomics: the guard restores the configured value
    // on every return path and never restores the previous start time, because an expired window
    // left by an earlier read would make the next ERROR_AGAIN time out immediately.
    ReadTimeoutScope timeoutScope(readTimeoutMs_, readStartTimeMs_,
        static_cast<int64_t>(timeoutMs) - elapsedMs);
    return PrefetchSeekSample(track, sampleIndex);
}

Status MPEG4DemuxerPlugin::PrefetchSeekSample(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, uint32_t sampleIndex)
{
    FALSE_RETURN_V_MSG_D(track != nullptr && track->sampleHelper != nullptr,
        Status::ERROR_NULL_POINTER, "Track or sampleHelper is nullptr");
    FALSE_RETURN_V_MSG_D(sampleIndex < track->sampleHelper->GetSampleCount(),
        Status::ERROR_INVALID_PARAMETER, "Invalid sample index");

    uint32_t oldIndex = track->currentSampleIndex;
    int32_t oldPos = track->currentSamplePos;
    track->currentSampleIndex = sampleIndex;
    track->currentSamplePos = 0;
    auto sample = std::make_shared<Sample>();
    FALSE_RETURN_V_MSG_D(sample != nullptr, Status::ERROR_NO_MEMORY, "Failed to allocate sample");
    {
        std::unique_lock<std::mutex> sLock(syncMutex_);
        SampleReadInfo sampleInfo {track->trackIndex, sampleIndex, {}, false};
        if (track->sampleHelper->GetSampleIndexView(sampleIndex, sampleInfo.view) != Status::OK) {
            track->currentSampleIndex = oldIndex;
            track->currentSamplePos = oldPos;
            return Status::ERROR_INVALID_DATA;
        }
        sampleInfo.found = true;
        Status ret = ReadSampleData(sample, sampleInfo);
        if (ret != Status::OK) {
            track->currentSampleIndex = oldIndex;
            track->currentSamplePos = oldPos;
            return ret;
        }
    }
    Status ret = AddSampleToCacheQueue(sample, track->trackIndex, sampleIndex);
    if (ret != Status::OK) {
        track->currentSampleIndex = oldIndex;
        track->currentSamplePos = oldPos;
        return ret;
    }
    track->currentSampleIndex = std::min<uint32_t>(sampleIndex + 1,
        static_cast<uint32_t>(track->sampleHelper->GetSampleCount()));
    return Status::OK;
}

Status MPEG4DemuxerPlugin::CheckReadSampleDataState(int32_t size)
{
    FALSE_RETURN_V_NOLOG(!isInterruptNeeded_.load(), Status::ERROR_WRONG_STATE);
    FALSE_RETURN_V_MSG_D(!stopReadThread_.load(std::memory_order_acquire),
        Status::ERROR_WRONG_STATE, "Read thread stopped");
    FALSE_RETURN_V_MSG_D(avReadPacketStopState_.load(std::memory_order_acquire) != AVReadPacketStopState::TRUE,
        Status::ERROR_WRONG_STATE, "AVReadPacket stopped");
    FALSE_RETURN_V_MSG_D(size >= 0, Status::ERROR_INVALID_PARAMETER, "Invalid size");
    return Status::OK;
}

Status MPEG4DemuxerPlugin::UpdateReadSampleDataTimeout(Status ret, std::shared_ptr<Sample> sample)
{
    int64_t timeoutMs = readTimeoutMs_.load(std::memory_order_acquire);
    if (ret != Status::ERROR_AGAIN || timeoutMs <= 0) {
        return Status::OK;
    }
    // Same monotonic domain as the start time: a wall-clock rollback must not postpone the timeout.
    int64_t nowMs = ReadTimeoutClockHook()();
    int64_t startMs = readStartTimeMs_.load(std::memory_order_acquire);
    if (startMs <= 0) {
        readStartTimeMs_.store(nowMs, std::memory_order_release);
    } else if (nowMs - startMs > timeoutMs) {
        MEDIA_LOG_D("ReadSampleData timeout: elapsedMs=" PUBLIC_LOG_D64 ", limitMs=" PUBLIC_LOG_D64,
            nowMs - startMs, timeoutMs);
        if (sample != nullptr) {
            if (sample->dataPooled && sample->data != nullptr) {
                Mpeg4SampleBufferPool::Recycle(sample->data.release(), sample->dataCapacity);
                sample->dataPooled = false;
                sample->dataCapacity = 0;
            } else {
                sample->data.reset();
            }
        }
        return Status::ERROR_UNKNOWN;
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::CheckReadSampleDataStopState(const std::shared_ptr<Sample>& sample)
{
    if (!stopReadThread_.load(std::memory_order_acquire) &&
        avReadPacketStopState_.load(std::memory_order_acquire) != AVReadPacketStopState::TRUE) {
        return Status::OK;
    }
    MEDIA_LOG_D("ReadSampleData stopped");
    if (sample != nullptr) {
        if (sample->dataPooled && sample->data != nullptr) {
                Mpeg4SampleBufferPool::Recycle(sample->data.release(), sample->dataCapacity);
                sample->dataPooled = false;
                sample->dataCapacity = 0;
            } else {
                sample->data.reset();
            }
    }
    return Status::ERROR_WRONG_STATE;
}

void MPEG4DemuxerPlugin::DumpReadAtData(
    uint8_t* data [[maybe_unused]], uint64_t pos [[maybe_unused]], size_t size [[maybe_unused]])
{
#ifdef BUILD_ENG_VERSION
    DumpParam dumpParam {DumpMode(DumpMode::DUMP_READAT_INPUT & dumpState_.mode), data, -1, static_cast<int64_t>(pos),
        static_cast<int>(size), readatIndex_++, -1, -1};
    Dump(dumpParam);
#endif
}

void MPEG4DemuxerPlugin::DumpAVPacketData(
    const std::shared_ptr<Sample>& sample [[maybe_unused]],
    uint32_t trackId [[maybe_unused]], uint64_t pos [[maybe_unused]])
{
#ifdef BUILD_ENG_VERSION
    DumpParam dumpParam {DumpMode(DumpMode::DUMP_AVPACKET_OUTPUT & dumpState_.mode), sample->data.get(),
        static_cast<int>(trackId),
        -1, sample->size, dumpState_.avpacketIndex++, sample->pts, static_cast<int64_t>(pos)};
    Dump(dumpParam);
#endif
}

Status MPEG4DemuxerPlugin::FillBufferDirectly(std::shared_ptr<AVBuffer> sample, uint64_t pos, int32_t size)
{
    FALSE_RETURN_V_MSG_D(
        size > 0 && size < READ_SIZE_LIMIT_DEFAULT, Status::ERROR_INVALID_BUFFER_SIZE, "Invalid read size");
    FALSE_RETURN_V_MSG_D(dataSource_ != nullptr, Status::ERROR_NULL_POINTER, "DataSource is nullptr");
    int32_t capacity = sample->memory_->GetCapacity();
    FALSE_RETURN_V_MSG_D(capacity >= size, Status::ERROR_INVALID_BUFFER_SIZE, "Buffer capacity is insufficient");
    size_t needSize = static_cast<size_t>(size);
    readCache_->SetFallbackDataSource(dataSource_);
    Status ret = Status::ERROR_AGAIN;
    uint32_t count = 0;
    size_t totalRead = 0;
    MediaAVCodec::AVCodecTrace trace("AVReadPacket_ReadAtDirectly");
    while (totalRead < needSize && (readTimeoutMs_.load(std::memory_order_acquire) >= 0 || count < READ_RETRY_TIMES)) {
        ret = CheckReadSampleDataStopState(nullptr);
        FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
        size_t remaining = needSize - totalRead;
        FALSE_RETURN_V_MSG_D(totalRead <= UINT64_MAX - pos, Status::ERROR_INVALID_PARAMETER, "Read position overflow");
        uint64_t currentPos = pos + static_cast<uint64_t>(totalRead);
        size_t readSize = 0;
        ret = readCache_->Read(currentPos, sample->memory_->GetAddr() + totalRead, remaining, readSize);
        MEDIA_LOG_D("Part:Want[%{public}zu] Get[%{public}zu] offset:" PUBLIC_LOG_U64, remaining, readSize, currentPos);
        if (readSize > 0) {
            DumpReadAtData(sample->memory_->GetAddr() + totalRead, currentPos, readSize);
            totalRead += readSize;
            readStartTimeMs_.store(0, std::memory_order_release);
            count = 0;
            continue;
        }
        FALSE_BREAK_NOLOG(ret == Status::OK || ret == Status::ERROR_AGAIN);
        Status retryRet = UpdateReadSampleDataTimeout(Status::ERROR_AGAIN, nullptr);
        FALSE_RETURN_V_NOLOG(retryRet == Status::OK, retryRet);
        ++count;
        usleep(READ_RETRY_SLEEP_TIME_US);
    }
    FALSE_RETURN_V_MSG_D(totalRead <= INT32_MAX, Status::ERROR_UNKNOWN, "TotalRead size too large");
    int32_t dataSize = static_cast<int32_t>(totalRead);
    MEDIA_LOG_D("Want:" PUBLIC_LOG_D32 ", Get:" PUBLIC_LOG_D32 ", offset:" PUBLIC_LOG_D64, size, dataSize, pos);
    FALSE_RETURN_V_NOLOG((totalRead == needSize || ret == Status::OK || ret == Status::ERROR_AGAIN), ret);
    FALSE_RETURN_V_MSG_D(totalRead == needSize, Status::ERROR_AGAIN, "Insufficient data");
    return Status::OK;
}


Status MPEG4DemuxerPlugin::ReadSampleDataToBuffer(std::shared_ptr<Sample> sample, uint64_t pos, int32_t size)
{
    FALSE_RETURN_V_MSG_D(size > 0, Status::ERROR_INVALID_BUFFER_SIZE, "Invalid buffer size");
    FALSE_RETURN_V_MSG_D(size < READ_SIZE_LIMIT_DEFAULT, Status::ERROR_INVALID_BUFFER_SIZE, "Invalid buffer size");
    size_t bufferSize = static_cast<size_t>(size);
    size_t dataCapacity = 0;
    uint8_t* pooledData = Mpeg4SampleBufferPool::Instance().Acquire(static_cast<size_t>(size), dataCapacity);
    FALSE_RETURN_V_MSG_D(pooledData != nullptr, Status::ERROR_NO_MEMORY, "Memory allocation failed");
    sample->data.reset(pooledData);
    sample->dataCapacity = dataCapacity;
    sample->dataPooled = true;

    readCache_->SetFallbackDataSource(dataSource_);
    Status ret = Status::ERROR_AGAIN;
    uint32_t count = 0;
    size_t totalRead = 0;
    MediaAVCodec::AVCodecTrace trace("AVReadPacket_ReadAt");
    while (totalRead < bufferSize &&
        (readTimeoutMs_.load(std::memory_order_acquire) >= 0 || count < READ_RETRY_TIMES)) {
        ret = CheckReadSampleDataStopState(sample);
        FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
        size_t remaining = bufferSize - totalRead;
        uint64_t currentPos = pos + static_cast<uint64_t>(totalRead);
        size_t readSize = 0;
        ret = readCache_->Read(currentPos, sample->data.get() + totalRead, remaining, readSize);
        MEDIA_LOG_D("Want:" PUBLIC_LOG_ZU ", Get:" PUBLIC_LOG_ZU ", offset:" PUBLIC_LOG_U64,
            remaining, readSize, currentPos);
        if (readSize > 0) {
            DumpReadAtData(sample->data.get() + totalRead, currentPos, readSize);
            totalRead += readSize;
            readStartTimeMs_.store(0, std::memory_order_release);
            count = 0;
            continue;
        }
        if (ret != Status::OK && ret != Status::ERROR_AGAIN) {
            break;
        }
        Status retryRet = UpdateReadSampleDataTimeout(Status::ERROR_AGAIN, sample);
        FALSE_RETURN_V_NOLOG(retryRet == Status::OK, retryRet);
        ++count;
        usleep(READ_RETRY_SLEEP_TIME_US);
    }
    FALSE_RETURN_V_MSG_D(totalRead <= INT32_MAX, Status::ERROR_UNKNOWN,
        "TotalRead size too large, may cause dataSize overflow");
    int32_t dataSize = static_cast<int32_t>(totalRead);
    MEDIA_LOG_D("Want:" PUBLIC_LOG_D32 ", Get:" PUBLIC_LOG_D32 ", offset:" PUBLIC_LOG_D64, size, dataSize, pos);
    if (totalRead != bufferSize && ret != Status::OK && ret != Status::ERROR_AGAIN) {
        return ret;
    }
    FALSE_RETURN_V_MSG_D(totalRead == bufferSize, Status::ERROR_AGAIN, "Insufficient data");
    return Status::OK;
}

Status MPEG4DemuxerPlugin::ReadSampleData(std::shared_ptr<Sample> sample, const SampleReadInfo& sampleInfo)
{
    MEDIA_LOG_D("In");
    Status ret = CheckReadSampleDataState(sampleInfo.view.size);
    FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
    if (sampleInfo.view.size == 0) {
        return WriteSampleAttr(sampleInfo, sample);
    }
    int32_t readSize = sampleInfo.view.size;
    int32_t clampedSize = readSize;
    // Aligned with FFmpeg mov demuxer: EOF-clamp the read (short-read delivery) and let the
    // caller terminate with a proper EOS flag when the sample lies fully beyond EOF.
    ret = ClampReadSizeToFileEnd(sampleInfo.view.pos, readSize, clampedSize);
    if (ret == Status::END_OF_STREAM) {
        return Status::END_OF_STREAM;
    }
    if (ret == Status::ERROR_NOT_ENOUGH_DATA) {
        readSize = clampedSize;
    }
    ret = ReadSampleDataToBuffer(sample, sampleInfo.view.pos, readSize);
    if (ret == Status::OK) {
        ret = WriteSampleAttr(sampleInfo, sample);
        FALSE_RETURN_V_NOLOG(ret == Status::OK, ret);
        if (readSize != sampleInfo.view.size) {
            sample->size = readSize;
        }
        DumpAVPacketData(sample, sampleInfo.trackId, sampleInfo.view.pos);
        return Status::OK;
    }
    if (sample->dataPooled && sample->data != nullptr) {
                Mpeg4SampleBufferPool::Recycle(sample->data.release(), sample->dataCapacity);
                sample->dataPooled = false;
                sample->dataCapacity = 0;
            } else {
                sample->data.reset();
            }
    return ret;
}

Status MPEG4DemuxerPlugin::SetReadTimeoutForInitSeek(int64_t timeoutMs)
{
    FALSE_RETURN_V_MSG_D(timeoutMs >= 0, Status::ERROR_INVALID_PARAMETER,
        "SetReadTimeoutForInitSeek timeoutMs must be non-negative");
    MEDIA_LOG_D("Set read timeout for init/seek: timeoutMs=" PUBLIC_LOG_D64, timeoutMs);
    readTimeoutMs_.store(timeoutMs, std::memory_order_release);
    readStartTimeMs_.store(0, std::memory_order_release);
    return Status::OK;
}

Status MPEG4DemuxerPlugin::SetCachePressureCallback(CachePressureCallback cb)
{
    std::lock_guard<std::mutex> lock(cachePressureMutex_);
    cachePressureCb_ = std::move(cb);
    return Status::OK;
}

Status MPEG4DemuxerPlugin::SetTrackCacheLimit(uint32_t trackId, uint32_t limitBytes, uint32_t windowMs)
{
    std::lock_guard<std::mutex> lock(cachePressureMutex_);
    if (limitBytes == 0) {
        trackCacheLimitMap_.erase(trackId);
        trackThrottleWindowMs_.erase(trackId);
        trackLastNotifyMs_.erase(trackId);
        return Status::OK;
    }
    trackCacheLimitMap_[trackId] = limitBytes;
    trackThrottleWindowMs_[trackId] = (windowMs == 0) ? DEFAULT_CACHE_PRESSURE_WINDOW_MS : windowMs;
    trackLastNotifyMs_.erase(trackId);
    return Status::OK;
}

int64_t MPEG4DemuxerPlugin::NowMs() const
{
    return detail::SteadyClockMs();
}

void MPEG4DemuxerPlugin::MaybeNotifyCachePressure(uint32_t trackId, uint32_t cacheBytes)
{
    CachePressureCallback callback;
    {
        std::lock_guard<std::mutex> lock(cachePressureMutex_);
        if (!cachePressureCb_) {
            return;
        }
        auto limitIt = trackCacheLimitMap_.find(trackId);
        if (limitIt == trackCacheLimitMap_.end() || limitIt->second == 0 || cacheBytes < limitIt->second) {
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
            return;
        }
        // The timestamp must be stamped under the lock, otherwise a second read thread would notify
        // the same track again for the same window.
        trackLastNotifyMs_[trackId] = now;
        callback = cachePressureCb_;
    }
    // The callback runs on the read thread and executes plugin code, so it is invoked outside the
    // lock; cancelling a callback does not recall a notification already handed out here.
    callback(trackId, cacheBytes);
}

Status MPEG4DemuxerPlugin::SetEosSample(std::shared_ptr<AVBuffer> outBuffer, bool replaceMemory)
{
    outBuffer->pts_ = 0;
    outBuffer->dts_ = 0;
    outBuffer->duration_ = 0;
    outBuffer->flag_ = static_cast<uint32_t>(AVBufferFlag::EOS);
    if (replaceMemory) {
        auto eosSample = std::make_shared<Sample>();
        FALSE_RETURN_V_MSG_D(eosSample != nullptr, Status::ERROR_NO_MEMORY, "Failed to allocate eos sample");
        eosSample->size = 1;
        eosSample->data = std::make_unique<uint8_t[]>(1);
        FALSE_RETURN_V_MSG_D(eosSample->data != nullptr, Status::ERROR_NO_MEMORY,
            "Failed to allocate eos sample data");
        auto sampleMemory = std::make_shared<MPEG4SampleMemory>(eosSample);
        FALSE_RETURN_V_MSG_D(sampleMemory != nullptr, Status::ERROR_NO_MEMORY, "Failed to allocate eos memory");
        outBuffer->memory_ = std::static_pointer_cast<AVMemory>(sampleMemory);
    }
    MEDIA_LOG_D("Read to end");
    return Status::OK;
}

Status MPEG4DemuxerPlugin::WriteSampleMemory(uint32_t trackIndex, std::shared_ptr<AVBuffer> outBuffer,
    std::shared_ptr<MPEG4Sample> mpeg4Sample)
{
    FALSE_RETURN_V_MSG_D(outBuffer != nullptr, Status::ERROR_NULL_POINTER, "Buffer is nullptr");
    FALSE_RETURN_V_MSG_D(mpeg4Sample != nullptr && mpeg4Sample->sample != nullptr, Status::ERROR_NULL_POINTER,
        "Sample is nullptr");
    outBuffer->pts_ = mpeg4Sample->sample->pts;
    outBuffer->dts_ = mpeg4Sample->sample->dts;
    outBuffer->duration_ = mpeg4Sample->sample->duration;
    MEDIA_LOG_D("CurrentBuffer: [" PUBLIC_LOG_D64 "/" PUBLIC_LOG_D64 "/" PUBLIC_LOG_D64 "], track: "
        PUBLIC_LOG_U32, outBuffer->pts_, outBuffer->dts_, outBuffer->duration_, trackIndex);
    CheckResetXPSSendStatus(trackIndex, mpeg4Sample);
    int32_t oldSize = mpeg4Sample->sample->size;
    std::unique_ptr<uint8_t[]> directData;
    AnnexbBufferConvertContext context;
    Status ret = ConvertSampleMemoryToAnnexb(trackIndex, mpeg4Sample, directData, context);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Convert annexb failed");

    outBuffer->flag_ = GetFlags(mpeg4Sample->sample->flag, false);
    auto sampleMemory = std::make_shared<MPEG4SampleMemory>(mpeg4Sample->sample, mpeg4Sample->offset);
    FALSE_RETURN_V_MSG_D(sampleMemory != nullptr, Status::ERROR_NO_MEMORY, "Create sample memory failed");
    outBuffer->memory_ = std::static_pointer_cast<AVMemory>(sampleMemory);
    if (context.handled) {
        DumpAVBufferData(mpeg4Sample->sample->data.get(), trackIndex, context.outputDataSize, outBuffer->pts_);
    }
    SetDrmCencInfo(trackIndex, outBuffer, mpeg4Sample->sample->size, oldSize, mpeg4Sample->sampleIndex);
    return Status::OK;
}

Status MPEG4DemuxerPlugin::ConvertSampleMemoryToAnnexb(uint32_t trackIndex,
    const std::shared_ptr<MPEG4Sample>& mpeg4Sample, std::unique_ptr<uint8_t[]>& directData,
    AnnexbBufferConvertContext& context)
{
    if (CanConvertSampleToAnnexbDirectly(mpeg4Sample, trackIndex, context.isAvc)) {
        int32_t directBufferSize = 0;
        FALSE_RETURN_V_MSG_D(GetAnnexbOutputBufferSize(trackIndex, mpeg4Sample->sample, directBufferSize) &&
            directBufferSize > 0, Status::ERROR_INVALID_DATA, "Invalid annexb output buffer size");
        directData = std::make_unique<uint8_t[]>(static_cast<size_t>(directBufferSize));
        FALSE_RETURN_V_MSG_D(directData != nullptr, Status::ERROR_NO_MEMORY, "Allocate annexb data failed");
        context.outputBuffer = directData.get();
        context.outputBufferSize = directBufferSize;
        context.shouldConvert = true;
        context.isPrepared = true;
    }
    if (ResetTrackCacheInfo(mpeg4Sample) == false) {
        MEDIA_LOG_D("Reset info failed");
    }
    Status ret = Status::OK;
    if (context.outputBuffer != nullptr) {
        ret = TryConvertSampleToAnnexbToBuffer(mpeg4Sample, trackIndex, context);
    }
    if (ret == Status::OK && context.handled) {
        if (mpeg4Sample->sample->dataPooled && mpeg4Sample->sample->data != nullptr) {
            Mpeg4SampleBufferPool::Recycle(mpeg4Sample->sample->data.release(),
                mpeg4Sample->sample->dataCapacity);
        }
        mpeg4Sample->sample->data = std::move(directData);
        mpeg4Sample->sample->dataPooled = false;
        mpeg4Sample->sample->dataCapacity = 0;
        mpeg4Sample->sample->size = context.outputDataSize;
        mpeg4Sample->isAnnexb = true;
    } else if (ret == Status::OK) {
        ret = ConvertSampleToAnnexb(mpeg4Sample, trackIndex);
    }
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Convert annexb failed");
    if (SetTrackCacheInfo(mpeg4Sample) == false) {
        MEDIA_LOG_D("Set info failed");
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::ReadSample(uint32_t trackId, std::shared_ptr<AVBuffer> outBuffer, uint32_t timeout)
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    MediaAVCodec::AVCodecTrace trace(std::string("ReadSample_timeout_") + std::to_string(trackId));
    FALSE_RETURN_V_MSG_E(inited_, Status::ERROR_NULL_POINTER, "Plugin has not been initialized");
    FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track has been selected");
    FALSE_RETURN_V_MSG_E(TrackIsSelected(trackId), Status::ERROR_INVALID_PARAMETER, "Track has not been selected");
    FALSE_RETURN_V_MSG_E(IsValidBuffer(outBuffer, false), Status::ERROR_INVALID_PARAMETER, "AVBuffer is invalid");
    FALSE_RETURN_V_MSG_E((readModeFlags_.load(std::memory_order_acquire) & ReadModeToFlags(ReadMode::SYNC)) == 0,
        Status::ERROR_INVALID_OPERATION, "Cannot use sync and async Read together");
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        EnterRuntimeLocked();
    }
    readModeFlags_.fetch_or(ReadModeToFlags(ReadMode::ASYNC), std::memory_order_acq_rel);

    isPauseReadPacket_.store(false, std::memory_order_release);
    trackId_.store(trackId, std::memory_order_release);
    if (!HasTrackCache(trackId) && timeout == 0) {
        return LogReadBoundaryResult("ReadSample", trackId, timeout, Status::ERROR_WAIT_TIMEOUT);
    }

    Status ret = EnsureReadLoopStarted();
    if (ret != Status::OK) {
        return LogReadBoundaryResult("ReadSample", trackId, timeout, ret);
    }
    ret = WaitForLoop(trackId, timeout);
    if (ret != Status::OK) {
        return LogReadBoundaryResult("ReadSample", trackId, timeout, ret);
    }

    std::lock_guard<std::mutex> lockTrack(*trackMtx_[trackId].get());
    auto mpeg4Sample = FrontTrackCache(trackId);
    if (mpeg4Sample == nullptr || mpeg4Sample->sample == nullptr) {
        return LogReadBoundaryResult("ReadSample", trackId, timeout, Status::ERROR_NULL_POINTER);
    }

    if ((mpeg4Sample->sample->flag & Sample::SampleFlag::EOS) != 0) {
        return LogReadBoundaryResult("ReadSample", trackId, timeout,
            HandleReadSampleEos(trackId, outBuffer, false));
    }

    ret = WriteBuffer(trackId, outBuffer, mpeg4Sample);
    if (ret == Status::ERROR_NOT_ENOUGH_DATA) {
        return LogReadBoundaryResult("ReadSample", trackId, timeout, Status::OK);
    } else if (ret == Status::OK) {
        ConsumeFrontCachedSample(trackId);
    }
    if (ret == Status::ERROR_PACKET_CONVERT_FAILED) {
        ret = SkipPacketAfterPacketConvertError("ReadSample_async", trackId, mpeg4Sample, true, false);
    }
    return LogReadBoundaryResult("ReadSample", trackId, timeout, ret);
}

Status MPEG4DemuxerPlugin::GetNextSampleSize(uint32_t trackId, int32_t &sampleSize, uint32_t timeout)
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    MediaAVCodec::AVCodecTrace trace(std::string("GetNextSampleSize_timeout_") + std::to_string(trackId));
    MEDIA_LOG_D("In, track " PUBLIC_LOG_D32, trackId);
    FALSE_RETURN_V_MSG_E(inited_, Status::ERROR_UNKNOWN, "Plugin has not been initialized");
    FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track has been selected");
    FALSE_RETURN_V_MSG_E(TrackIsSelected(trackId), Status::ERROR_INVALID_PARAMETER, "Track has not been selected");
    FALSE_RETURN_V_MSG_E((readModeFlags_.load(std::memory_order_acquire) & ReadModeToFlags(ReadMode::SYNC)) == 0,
        Status::ERROR_INVALID_OPERATION, "Cannot use sync and async Read together");
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        EnterRuntimeLocked();
    }
    readModeFlags_.fetch_or(ReadModeToFlags(ReadMode::ASYNC), std::memory_order_acq_rel);

    isPauseReadPacket_.store(false, std::memory_order_release);
    trackId_.store(trackId, std::memory_order_release);
    if (!HasTrackCache(trackId) && timeout == 0) {
        return LogReadBoundaryResult("GetNextSampleSize", trackId, timeout, Status::ERROR_WAIT_TIMEOUT);
    }

    Status ret = EnsureReadLoopStarted();
    if (ret != Status::OK) {
        return LogReadBoundaryResult("GetNextSampleSize", trackId, timeout, ret);
    }
    ret = WaitForLoop(trackId, timeout);
    if (ret != Status::OK) {
        return LogReadBoundaryResult("GetNextSampleSize", trackId, timeout, ret);
    }

    std::lock_guard<std::mutex> lockTrack(*trackMtx_[trackId].get());
    auto mpeg4Sample = FrontTrackCache(trackId);
    if (mpeg4Sample == nullptr || mpeg4Sample->sample == nullptr) {
        return LogReadBoundaryResult("GetNextSampleSize", trackId, timeout, Status::ERROR_NULL_POINTER);
    }
    if ((mpeg4Sample->sample->flag & Sample::SampleFlag::EOS) != 0) {
        return LogReadBoundaryResult("GetNextSampleSize", trackId, timeout, Status::END_OF_STREAM);
    }
    sampleSize = GetSampleSizeWithCodecConfig(mpeg4Sample->sample, trackId);
    return LogReadBoundaryResult("GetNextSampleSize", trackId, timeout, Status::OK);
}

Status MPEG4DemuxerPlugin::Pause()
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    isPauseReadPacket_.store(true, std::memory_order_release);
    return Status::OK;
}

Status MPEG4DemuxerPlugin::GetLastPTSByTrackId(uint32_t trackId, int64_t &lastPTS)
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    FALSE_RETURN_V_MSG_E(inited_, Status::ERROR_NULL_POINTER, "Plugin has not been initialized");
    FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track has been selected");
    FALSE_RETURN_V_MSG_E(TrackIsSelected(trackId), Status::ERROR_INVALID_PARAMETER, "Track has not been selected");
    lastPTS = INT64_MIN;
    return GetTrackCacheLastPTS(trackId, lastPTS);
}

bool MPEG4DemuxerPlugin::ShouldWaitForRead(uint32_t trackId)
{
    return !HasTrackCache(trackId);
}

Status MPEG4DemuxerPlugin::EnsureReadLoopStarted()
{
    std::lock_guard<std::mutex> lock(readThreadMutex_);
    if (readThread_ != nullptr) {
        return Status::OK;
    }
    stopReadThread_.store(false, std::memory_order_release);
    readLoopStatus_.store(Status::OK, std::memory_order_release);
    qosFailureLogged_.store(false, std::memory_order_release);
    readThread_ = std::make_unique<std::thread>(&MPEG4DemuxerPlugin::MPEG4ReadLoop, this);
    FALSE_RETURN_V_MSG_D(readThread_ != nullptr, Status::ERROR_NO_MEMORY, "Create read thread failed");
    return Status::OK;
}

Status MPEG4DemuxerPlugin::WaitForLoop(uint32_t trackId, uint32_t timeout)
{
    FALSE_RETURN_V_MSG_D(readThread_ != nullptr, Status::ERROR_UNKNOWN, "Read thread is nullptr");
    auto track = FindTrackById(static_cast<int32_t>(trackId));
    if (ShouldWaitForRead(track)) {
        isWaitingForReadThread_.store(true, std::memory_order_release);
        readCacheCv_.notify_all();
        if (threadState_.load(std::memory_order_acquire) == ThreadState::WAITING) {
            std::lock_guard<std::mutex> readLock(readThreadMutex_);
            threadReady_.store(true, std::memory_order_release);
            readLoopCv_.notify_one();
        }
        {
            std::unique_lock<std::mutex> readLock(readSampleMutex_);
            if (!readCacheCv_.wait_for(readLock, std::chrono::milliseconds(timeout), [this, track] {
                    return !ShouldWaitForRead(track);
                })) {
                isWaitingForReadThread_.store(false, std::memory_order_release);
                const Status loopStatus = readLoopStatus_.load(std::memory_order_acquire);
                FALSE_RETURN_V_MSG_D(loopStatus == Status::OK, loopStatus,
                    "read thread abnormal end, ret=" PUBLIC_LOG_D32, static_cast<int32_t>(loopStatus));
                return Status::ERROR_WAIT_TIMEOUT;
            }
        }
    }
    isWaitingForReadThread_.store(false, std::memory_order_release);
    return Status::OK;
}

bool MPEG4DemuxerPlugin::ShouldWaitForRead(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    return !HasTrackCache(track);
}

bool MPEG4DemuxerPlugin::NeedWaitForRead(uint32_t trackId)
{
    return (HasTrackCache(trackId) || isPauseReadPacket_.load(std::memory_order_acquire)) &&
        !stopReadThread_.load(std::memory_order_acquire);
}

bool MPEG4DemuxerPlugin::IsWebVTTTrack(const std::shared_ptr<MPEG4AtomParser::Track>& track) const
{
    return track != nullptr && track->sampleHelper != nullptr &&
        track->sampleHelper->mimeType_ == MimeType::TEXT_WEBVTT;
}

void MPEG4DemuxerPlugin::AdvanceSampleIndex(const std::shared_ptr<MPEG4AtomParser::Track>& track)
{
    if (seekable_ == Seekable::SEEKABLE && track != nullptr) {
        ++track->currentSampleIndex;
    }
}

static void UpdateWebVTTDuration(const std::shared_ptr<Sample>& sample, int64_t endPts)
{
    FALSE_RETURN(sample != nullptr);
    if (endPts > sample->pts) {
        sample->duration = endPts - sample->pts;
    }
}

static bool GetRoundedDurationUs(int64_t durationUs, int32_t trackTimeScale, int64_t& roundedDurationUs)
{
    FALSE_RETURN_V_NOLOG(durationUs > 0 && trackTimeScale > 0, false);

    constexpr int64_t halfDivisor = 2;
    int64_t durationTicks = 0;
    int64_t temp = 0;
    int64_t usPerSecond = static_cast<int64_t>(S_TO_US);
    if (__builtin_mul_overflow(durationUs, static_cast<int64_t>(trackTimeScale), &temp)) {
        return false;
    }
    durationTicks = temp / usPerSecond;
    if (temp % usPerSecond >= usPerSecond / halfDivisor) {
        ++durationTicks;
    }
    return durationTicks > 0 &&
        ConvertTimeScale(durationTicks, usPerSecond, trackTimeScale, &roundedDurationUs) == Status::OK;
}

int64_t MPEG4DemuxerPlugin::GetWebVTTFlushEndPtsUs(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, const std::shared_ptr<Sample>& sample) const
{
    int32_t trackTimeScale = 0;
    if (sample != nullptr && sample->duration > 0) {
        int64_t sampleEndPts = 0;
        if (!__builtin_add_overflow(sample->pts, sample->duration, &sampleEndPts)) {
            return sampleEndPts;
        }
    }

    int64_t trackDuration = 0;
    if (track != nullptr) {
        trackTimeScale = track->timeScale;
    }
    if (track != nullptr && trackTimeScale > 0 &&
        ConvertTimeScale(track->duration, static_cast<int64_t>(S_TO_US), trackTimeScale, &trackDuration) ==
        Status::OK) {
        return trackDuration;
    }

    int64_t fileDuration = 0;
    int64_t roundedFileDuration = 0;
    if (track != nullptr && trackTimeScale > 0 && mediaInfo_.general.Get<Tag::MEDIA_DURATION>(fileDuration) &&
        GetRoundedDurationUs(fileDuration, trackTimeScale, roundedFileDuration)) {
        return roundedFileDuration;
    }
    return 0;
}

Status MPEG4DemuxerPlugin::CacheSampleForCurrentReadLocked(uint32_t trackId,
    uint64_t expectedReadConfigEpoch, const std::shared_ptr<MPEG4Sample>& sample)
{
    if (!IsReadConfigCurrentLocked(trackId, expectedReadConfigEpoch)) {
        return Status::ERROR_AGAIN;
    }
    FALSE_RETURN_V_MSG_D(sample != nullptr && sample->sample != nullptr, Status::ERROR_NULL_POINTER,
        "Sample is nullptr while caching current read");
    sample->offset = 0;
    sample->trackId = trackId;
    FALSE_RETURN_V_MSG_D(PushTrackCache(trackId, sample), Status::ERROR_UNKNOWN,
        "Push sample to track cache failed");
    return Status::OK;
}

Status MPEG4DemuxerPlugin::ProcessWebVTTSampleForCache(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, std::shared_ptr<MPEG4Sample> mpeg4Sample,
    uint64_t expectedReadConfigEpoch)
{
    FALSE_RETURN_V_MSG_D(track != nullptr, Status::ERROR_NULL_POINTER, "Track is nullptr");
    FALSE_RETURN_V_MSG_D(mpeg4Sample != nullptr && mpeg4Sample->sample != nullptr,
        Status::ERROR_NULL_POINTER, "Sample is nullptr");

    uint32_t trackId = track->trackIndex;
    Status ret = ProcessWebVTTSample(mpeg4Sample);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "ProcessWebVTTSample failed");
    uint32_t cacheBytes = UINT32_MAX;
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        ret = CommitWebVTTSampleForCacheLocked(track, mpeg4Sample, expectedReadConfigEpoch, cacheBytes);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Commit WebVTT sample to cache failed");
    }
    if (cacheBytes < UINT32_MAX) {
        MaybeNotifyCachePressure(trackId, cacheBytes);
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::CommitWebVTTSampleForCacheLocked(
    const std::shared_ptr<MPEG4AtomParser::Track>& track, const std::shared_ptr<MPEG4Sample>& sample,
    uint64_t expectedReadConfigEpoch, uint32_t& cacheBytes)
{
    uint32_t trackId = track->trackIndex;
    if (!IsReadConfigCurrentLocked(trackId, expectedReadConfigEpoch)) {
        return Status::ERROR_AGAIN;
    }
    AdvanceSampleIndex(track);
    SampleReadInfo committedInfo;
    committedInfo.trackId = trackId;
    committedInfo.sampleIndex = sample->sampleIndex;
    committedInfo.view.pos = sample->sample->pos;
    committedInfo.view.size = sample->sample->size;
    committedInfo.found = true;
    UpdateReadCursorLocked(committedInfo, sample->sample->dts);

    auto enqueue = [this, trackId, expectedReadConfigEpoch, &cacheBytes](
        const std::shared_ptr<MPEG4Sample>& queuedSample) {
        Status ret = CacheSampleForCurrentReadLocked(trackId, expectedReadConfigEpoch, queuedSample);
        if (ret != Status::OK) {
            return ret;
        }
        CheckCacheDataLimit(trackId);
        cacheBytes = GetTrackCacheDataSize(trackId);
        return Status::OK;
    };
    auto pending = pendingWebVttSamples_.find(trackId);
    if (sample->isVttc) {
        if (pending != pendingWebVttSamples_.end() && pending->second != nullptr) {
            UpdateWebVTTDuration(pending->second->sample, sample->sample->pts);
            Status ret = enqueue(pending->second);
            FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Add pending WebVTT cache failed");
        }
        pendingWebVttSamples_[trackId] = sample;
    } else if (pending != pendingWebVttSamples_.end() && pending->second != nullptr) {
        UpdateWebVTTDuration(pending->second->sample, sample->sample->pts);
        Status ret = enqueue(pending->second);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Add WebVTT cache failed");
        pendingWebVttSamples_.erase(pending);
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::FlushPendingWebVTTSample(uint32_t trackId, uint64_t expectedReadConfigEpoch)
{
    uint32_t cacheBytes = UINT32_MAX;
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        if (!IsReadConfigCurrentLocked(trackId, expectedReadConfigEpoch)) {
            return Status::ERROR_AGAIN;
        }
        auto iter = pendingWebVttSamples_.find(trackId);
        if (iter == pendingWebVttSamples_.end() || iter->second == nullptr) {
            return Status::OK;
        }
        auto track = FindTrackById(static_cast<int32_t>(trackId));
        int64_t endPts = GetWebVTTFlushEndPtsUs(track, iter->second->sample);
        if (endPts > 0) {
            UpdateWebVTTDuration(iter->second->sample, endPts);
        }
        auto queuedSample = iter->second;
        Status ret = CacheSampleForCurrentReadLocked(trackId, expectedReadConfigEpoch, queuedSample);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Push pending WebVTT sample failed");
        CheckCacheDataLimit(trackId);
        cacheBytes = GetTrackCacheDataSize(trackId);
        pendingWebVttSamples_.erase(iter);
    }
    if (cacheBytes < UINT32_MAX) {
        MaybeNotifyCachePressure(trackId, cacheBytes);
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::FlushPendingWebVTTSamples()
{
    std::vector<uint32_t> trackIds;
    uint64_t epoch = 0;
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        epoch = readConfigEpoch_;
        for (const auto& [trackId, sample] : pendingWebVttSamples_) {
            if (sample != nullptr) {
                trackIds.push_back(trackId);
            }
        }
    }
    for (uint32_t trackId : trackIds) {
        Status ret = FlushPendingWebVTTSample(trackId, epoch);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Flush pending WebVTT sample failed");
    }
    return Status::OK;
}

void MPEG4DemuxerPlugin::HandleReadWait()
{
    std::unique_lock<std::mutex> readLock(readThreadMutex_);
    {
        std::unique_lock<std::mutex> seekWaitLock(seekWaitMutex_);
        threadState_.store(ThreadState::WAITING, std::memory_order_release);
        seekWaitCv_.notify_one();
    }
    readLoopCv_.wait(readLock, [this]() {
        auto trackId = trackId_.load(std::memory_order_acquire);
        return threadReady_.load(std::memory_order_acquire) ||
            stopReadThread_.load(std::memory_order_acquire) ||
            (!HasTrackCache(trackId) && !isPauseReadPacket_.load(std::memory_order_acquire)) ||
            isWaitingForReadThread_.load(std::memory_order_acquire);
    });
    threadState_.store(ThreadState::READING, std::memory_order_release);
    threadReady_.store(false, std::memory_order_release);
}

bool MPEG4DemuxerPlugin::ReadAndCacheSample()
{
    auto trackId = trackId_.load(std::memory_order_acquire);
    uint64_t readConfigEpoch = 0;
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        EnterRuntimeLocked();
        readConfigEpoch = readConfigEpoch_;
    }
    readLoopStatus_.store(Status::OK, std::memory_order_release);
    Status ret = ReadSampleToCache(trackId, readConfigEpoch);
    if (ret == Status::ERROR_AGAIN) {
        MEDIA_LOG_D("Read sample again, keep async read thread alive");
        readLoopStatus_.store(Status::OK, std::memory_order_release);
        return true;
    }
    if (ret == Status::END_OF_STREAM) {
        readToEnd_ = true;
        ret = PushEosToCache(trackId, readConfigEpoch);
        if (ret == Status::ERROR_AGAIN) {
            readLoopStatus_.store(Status::OK, std::memory_order_release);
            return true;
        }
        if (ret != Status::OK) {
            readLoopStatus_.store(ret, std::memory_order_release);
            return false;
        }
        readLoopStatus_.store(Status::END_OF_STREAM, std::memory_order_release);
        std::lock_guard<std::mutex> readLock(readSampleMutex_);
        readCacheCv_.notify_all();
        return true;
    }
    if (ret != Status::OK) {
        readLoopStatus_.store(ret, std::memory_order_release);
        return false;
    }
    std::lock_guard<std::mutex> readLock(readSampleMutex_);
    readCacheCv_.notify_all();
    return true;
}

Status MPEG4DemuxerPlugin::ReadSampleToCache(uint32_t trackId, uint64_t expectedReadConfigEpoch)
{
    if (readToEnd_) {
        return Status::END_OF_STREAM;
    }
    while (!HasTrackCache(trackId)) {
        Status ret = ReadAndCacheNextSample(trackId, expectedReadConfigEpoch);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Read and cache next sample failed");
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::ReadAndCacheNextSample(uint32_t trackId, uint64_t expectedReadConfigEpoch)
{
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        if (!IsReadConfigCurrentLocked(trackId, expectedReadConfigEpoch)) {
            return Status::ERROR_AGAIN;
        }
    }
    SampleReadInfo sampleInfo;
    Status ret = GetUnseekableSampleInfo(sampleInfo);
    FALSE_RETURN_V_MSG_D(ret == Status::OK || ret == Status::END_OF_STREAM, ret, "Get sample info failed");
    if (ret == Status::END_OF_STREAM) {
        ret = FlushMpegAudioSampleToCache(*this, trackId);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Flush pending MPEG audio samples failed");
        ret = FlushPendingWebVTTSample(trackId, expectedReadConfigEpoch);
        FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Flush pending WebVTT samples failed");
        return HasTrackCache(trackId) ? Status::OK : Status::END_OF_STREAM;
    }
    return ReadAndCacheResolvedSample(sampleInfo, trackId, expectedReadConfigEpoch);
}

Status MPEG4DemuxerPlugin::ReadAndCacheResolvedSample(const SampleReadInfo& sampleInfo, uint32_t trackId,
    uint64_t expectedReadConfigEpoch)
{
    Status ret = Status::OK;
    auto currentTrack = FindTrackById(static_cast<int32_t>(sampleInfo.trackId));
    FALSE_RETURN_V_MSG_D(currentTrack != nullptr, Status::ERROR_NULL_POINTER, "Track is nullptr");
    auto sample = std::make_shared<Sample>();
    FALSE_RETURN_V_MSG_D(sample != nullptr, Status::ERROR_NO_MEMORY, "Failed to allocate sample");
    auto mpeg4Sample = std::make_shared<MPEG4Sample>();
    FALSE_RETURN_V_MSG_D(mpeg4Sample != nullptr, Status::ERROR_NO_MEMORY, "Failed to allocate MPEG4Sample");
    mpeg4Sample->sample = sample;
    mpeg4Sample->trackId = sampleInfo.trackId;
    mpeg4Sample->sampleIndex = sampleInfo.sampleIndex;
    ret = SetInFlightSample(sampleInfo, expectedReadConfigEpoch);
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Mark sample in-flight failed");
    {
        std::unique_lock<std::mutex> sLock(syncMutex_);
        ret = ReadSampleData(sample, sampleInfo);
    }
    if (ret != Status::OK) {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        ClearInFlightSampleLocked(sampleInfo, expectedReadConfigEpoch);
        return ret;
    }
    if (IsWebVTTTrack(currentTrack)) {
        ret = ProcessWebVTTSampleForCache(currentTrack, mpeg4Sample, expectedReadConfigEpoch);
    } else if (currentTrack->sampleHelper != nullptr &&
        currentTrack->sampleHelper->mimeType_ == MimeType::AUDIO_MPEG) {
        ret = ProcessMpegAudioSampleToCache(*this, mpeg4Sample);
        if (ret == Status::OK) {
            std::lock_guard<std::mutex> configLock(readConfigMutex_);
            if (!IsReadConfigCurrentLocked(trackId, expectedReadConfigEpoch)) {
                ret = Status::ERROR_AGAIN;
            } else {
                AdvanceSampleIndex(currentTrack);
                UpdateReadCursorLocked(sampleInfo, sample->dts);
            }
        }
    } else {
        ret = CacheReadSampleForCurrentTrack(sampleInfo, currentTrack, mpeg4Sample, expectedReadConfigEpoch);
    }
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        ClearInFlightSampleLocked(sampleInfo, expectedReadConfigEpoch);
    }
    FALSE_RETURN_V_MSG_D(ret == Status::OK, ret, "Add cache failed");
    return Status::OK;
}

Status MPEG4DemuxerPlugin::CacheReadSampleForCurrentTrack(const SampleReadInfo& sampleInfo,
    const std::shared_ptr<MPEG4AtomParser::Track>& track, const std::shared_ptr<MPEG4Sample>& sample,
    uint64_t expectedReadConfigEpoch)
{
    uint32_t cacheBytes = UINT32_MAX;
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        sample->sampleIndex = sampleInfo.sampleIndex;
        Status ret = CacheSampleForCurrentReadLocked(sampleInfo.trackId, expectedReadConfigEpoch, sample);
        if (ret != Status::OK) {
            return ret;
        }
        AdvanceSampleIndex(track);
        UpdateReadCursorLocked(sampleInfo, sample->sample->dts);
        CheckCacheDataLimit(sampleInfo.trackId);
        cacheBytes = GetTrackCacheDataSize(sampleInfo.trackId);
    }
    if (cacheBytes < UINT32_MAX) {
        MaybeNotifyCachePressure(sampleInfo.trackId, cacheBytes);
    }
    return Status::OK;
}

Status MPEG4DemuxerPlugin::PushEosToCache(uint32_t trackId, uint64_t expectedReadConfigEpoch)
{
    std::vector<std::pair<uint32_t, uint32_t>> cachePressure;
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        if (!IsReadConfigCurrentLocked(trackId, expectedReadConfigEpoch)) {
            return Status::ERROR_AGAIN;
        }
        for (const auto& selectedTrackId : selectedTrackIds_) {
            if (!IsReadConfigCurrentLocked(selectedTrackId, expectedReadConfigEpoch)) {
                return Status::ERROR_AGAIN;
            }
            auto track = FindTrackById(static_cast<int32_t>(selectedTrackId));
            FALSE_RETURN_V_MSG_D(track != nullptr && track->cache != nullptr, Status::ERROR_UNKNOWN,
                "Track cache is unavailable while pushing EOS");
            auto eosSample = std::make_shared<MPEG4Sample>();
            FALSE_RETURN_V_MSG_D(eosSample != nullptr, Status::ERROR_NO_MEMORY, "Failed to allocate eos sample");
            eosSample->trackId = selectedTrackId;
            eosSample->sample = std::make_shared<Sample>();
            FALSE_RETURN_V_MSG_D(eosSample->sample != nullptr, Status::ERROR_NO_MEMORY,
                "Failed to allocate eos sample data");
            eosSample->sample->pts = 0;
            eosSample->sample->dts = 0;
            eosSample->sample->duration = 0;
            eosSample->sample->flag = Sample::SampleFlag::EOS;
            eosSample->sample->size = 0;
            bool inserted = false;
            FALSE_RETURN_V_MSG_D(track->cache->PushEosIfAbsent(eosSample, inserted), Status::ERROR_UNKNOWN,
                "Push EOS to track cache failed");
            if (!inserted) {
                continue;
            }
            MEDIA_LOG_I("EOS: trackId=" PUBLIC_LOG_U32 ", sampleIndex=" PUBLIC_LOG_U32,
                selectedTrackId, track->currentSampleIndex);
            CheckCacheDataLimit(selectedTrackId);
            uint32_t cacheBytes = GetTrackCacheDataSize(selectedTrackId);
            cachePressure.emplace_back(selectedTrackId, cacheBytes);
        }
    }
    for (const auto& [selectedTrackId, cacheBytes] : cachePressure) {
        MaybeNotifyCachePressure(selectedTrackId, cacheBytes);
    }
    return Status::OK;
}

void MPEG4DemuxerPlugin::MPEG4ReadLoop()
{
    MEDIA_LOG_D("Read loop start");
    if (isAsyncReadThreadPrioritySet_.load(std::memory_order_acquire)) {
        UpdateAsyncReadThreadPriority();
    }
    threadState_.store(ThreadState::READING, std::memory_order_release);
    while (!stopReadThread_.load(std::memory_order_acquire)) {
        uint32_t trackId = trackId_.load(std::memory_order_acquire);
        if (NeedWaitForRead(trackId)) {
            HandleReadWait();
        }
        if (stopReadThread_.load(std::memory_order_acquire)) {
            break;
        }
        {
            std::lock_guard<std::mutex> readLock(readSampleMutex_);
            readCacheCv_.notify_all();
        }
        if (!ReadAndCacheSample()) {
            break;
        }
    }
    {
        std::lock_guard<std::mutex> readLock(readSampleMutex_);
        readCacheCv_.notify_all();
    }
    {
        std::lock_guard<std::mutex> seekWaitLock(seekWaitMutex_);
        threadState_.store(ThreadState::NOT_STARTED, std::memory_order_release);
        seekWaitCv_.notify_all();
    }
    MEDIA_LOG_D("Read loop end");
}

Status MPEG4DemuxerPlugin::BoostReadThreadPriority()
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    FALSE_RETURN_V_MSG_D(threadState_.load(std::memory_order_acquire) == ThreadState::NOT_STARTED ||
        readThread_ == nullptr, Status::ERROR_WRONG_STATE,
        "Async read thread is running, cannot set priority now");
    FALSE_RETURN_V_MSG_D(!isAsyncReadThreadPrioritySet_.load(std::memory_order_acquire),
        Status::ERROR_WRONG_STATE, "Async read thread priority has been set, cannot set again");
    isAsyncReadThreadPrioritySet_.store(true, std::memory_order_release);
    MEDIA_LOG_D("Boost read thread priority to user interactive");
    return Status::OK;
}

Status MPEG4DemuxerPlugin::SetAVReadPacketStopState(bool state)
{
    avReadPacketStopState_.store(
        state ? AVReadPacketStopState::TRUE : AVReadPacketStopState::FALSE, std::memory_order_release);
    return Status::OK;
}

void MPEG4DemuxerPlugin::UpdateAsyncReadThreadPriority()
{
    auto ret = SetThreadQos(OHOS::QOS::QosLevel::QOS_USER_INTERACTIVE);
    if (ret != 0) {
        if (!qosFailureLogged_.exchange(true, std::memory_order_acq_rel)) {
            MEDIA_LOG_W("QoS set failed: component=READ_THREAD, ret=" PUBLIC_LOG_D32, ret);
        }
    } else {
        MEDIA_LOG_D("Set thread QoS success, level=" PUBLIC_LOG_U32,
            OHOS::QOS::QosLevel::QOS_USER_INTERACTIVE);
    }
}

void MPEG4DemuxerPlugin::ReleaseReadLoop()
{
    {
        std::lock_guard<std::mutex> readLock(readThreadMutex_);
        stopReadThread_.store(true, std::memory_order_release);
        isPauseReadPacket_.store(false, std::memory_order_release);
        threadReady_.store(true, std::memory_order_release);
    }
    readLoopCv_.notify_all();
    {
        std::lock_guard<std::mutex> readLock(readSampleMutex_);
        readCacheCv_.notify_all();
    }
    if (readThread_ != nullptr && readThread_->joinable()) {
        readThread_->join();
    }
    readThread_ = nullptr;
    stopReadThread_.store(false, std::memory_order_release);
    threadReady_.store(false, std::memory_order_release);
    isWaitingForReadThread_.store(false, std::memory_order_release);
    threadState_.store(ThreadState::NOT_STARTED, std::memory_order_release);
    readLoopStatus_.store(Status::OK, std::memory_order_release);
}

void MPEG4DemuxerPlugin::ResetReadLogStates()
{
    std::lock_guard<std::mutex> lock(readLogState_.mutex);
    TakeReadFailureSummaryLocked(readLogState_.sample);
    TakeReadFailureSummaryLocked(readLogState_.sampleZeroCopy);
    TakeReadFailureSummaryLocked(readLogState_.nextSampleSize);
    ResetConvertFailureLogStatesLocked();
    ResetFailureLogState(readLogState_.sample);
    ResetFailureLogState(readLogState_.sampleZeroCopy);
    ResetFailureLogState(readLogState_.nextSampleSize);
    DemuxerLog::ResetRateLimit(seekLog_.rateLimit);
    seekLog_.active = false;
    seekLog_.lastRet = Status::OK;
    seekLog_.lastMode = 0;
}

Status MPEG4DemuxerPlugin::LogSeekBoundaryResult(int64_t seekTime, SeekMode mode, Status ret)
{
    std::lock_guard<std::mutex> lock(readLogState_.mutex);
    if (ret == Status::OK) {
        DemuxerLog::RateLimitSummary summary;
        if (seekLog_.active && DemuxerLog::TakeRateLimitSummary(seekLog_.rateLimit, summary)) {
            MEDIA_LOG_I("Seek failure summary: count=" PUBLIC_LOG_U32 ", windowMs=" PUBLIC_LOG_D64
                ", suppressed=" PUBLIC_LOG_U32 ", lastRet=" PUBLIC_LOG_D32 ", lastMode=" PUBLIC_LOG_D32,
                summary.total, DemuxerLog::DEFAULT_RATE_LIMIT_WINDOW_MS, summary.suppressed,
                static_cast<int32_t>(seekLog_.lastRet), seekLog_.lastMode);
        }
        seekLog_.active = false;
        seekLog_.lastRet = Status::OK;
        seekLog_.lastMode = 0;
        return ret;
    }
    seekLog_.active = true;
    seekLog_.lastRet = ret;
    seekLog_.lastMode = static_cast<int32_t>(mode);
    if (DemuxerLog::ShouldEmitRateLimited(seekLog_.rateLimit, DemuxerLog::CurrentTimeMs())) {
        MEDIA_LOG_E("Seek failed: targetMs=" PUBLIC_LOG_D64 ", mode=" PUBLIC_LOG_D32 ", ret=" PUBLIC_LOG_D32
            ", count=" PUBLIC_LOG_U32, seekTime, static_cast<int32_t>(mode), static_cast<int32_t>(ret),
            seekLog_.rateLimit.total);
    }
    return ret;
}

detail::FailureLogState& MPEG4DemuxerPlugin::GetReadFailureLogState(const char* api)
{
    if (std::strcmp(api, "ReadSampleZeroCopy") == 0) {
        return readLogState_.sampleZeroCopy;
    }
    if (std::strcmp(api, "GetNextSampleSize") == 0) {
        return readLogState_.nextSampleSize;
    }
    return readLogState_.sample;
}

detail::FailureLogState& MPEG4DemuxerPlugin::GetConvertFailureLogStateLocked(
    uint32_t trackId, bool async)
{
    auto& states = async ? readLogState_.asyncConvert : readLogState_.syncConvert;
    return states.try_emplace(trackId).first->second;
}

void MPEG4DemuxerPlugin::ResetFailureLogState(detail::FailureLogState& state)
{
    DemuxerLog::ResetRateLimit(state.rateLimit);
    state.lastFailureMs = -1;
    state.lastTrackId = 0;
    state.lastRet = Status::OK;
    state.lastPts = INT64_MIN;
    state.lastPos = -1;
    state.summaryPending.store(false, std::memory_order_release);
}

void MPEG4DemuxerPlugin::TakeReadFailureSummaryLocked(detail::FailureLogState& state)
{
    if (!state.summaryPending.load(std::memory_order_acquire)) {
        return;
    }
    DemuxerLog::RateLimitSummary summary;
    if (DemuxerLog::TakeRateLimitSummary(state.rateLimit, summary)) {
        MEDIA_LOG_I("Read failure summary: count=" PUBLIC_LOG_U32 ", windowMs=" PUBLIC_LOG_D64
            ", suppressed=" PUBLIC_LOG_U32 ", lastTrackId=" PUBLIC_LOG_U32 ", lastRet=" PUBLIC_LOG_D32,
            summary.total, DemuxerLog::DEFAULT_RATE_LIMIT_WINDOW_MS, summary.suppressed,
            state.lastTrackId, static_cast<int32_t>(state.lastRet));
    }
    state.lastFailureMs = -1;
    state.lastTrackId = 0;
    state.lastRet = Status::OK;
    state.summaryPending.store(false, std::memory_order_release);
}

void MPEG4DemuxerPlugin::TakeConvertFailureSummaryLocked(detail::FailureLogState& state)
{
    if (!state.summaryPending.load(std::memory_order_acquire)) {
        return;
    }
    if (state.rateLimit.total > 0) {
        MEDIA_LOG_I("Convert failure summary: count=" PUBLIC_LOG_U32 ", lastTrackId=" PUBLIC_LOG_U32
            ", lastRet=" PUBLIC_LOG_D32 ", lastPts=" PUBLIC_LOG_D64 ", lastPos=" PUBLIC_LOG_D64,
            state.rateLimit.total, state.lastTrackId, static_cast<int32_t>(state.lastRet),
            state.lastPts, state.lastPos);
    }
    ResetFailureLogState(state);
}

void MPEG4DemuxerPlugin::LogReadFailureSummary(detail::FailureLogState& state)
{
    if (!state.summaryPending.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(readLogState_.mutex);
    TakeReadFailureSummaryLocked(state);
}

void MPEG4DemuxerPlugin::ResetConvertFailureLogStatesLocked()
{
    for (auto& entry : readLogState_.syncConvert) {
        TakeConvertFailureSummaryLocked(entry.second);
    }
    for (auto& entry : readLogState_.asyncConvert) {
        TakeConvertFailureSummaryLocked(entry.second);
    }
    readLogState_.syncConvert.clear();
    readLogState_.asyncConvert.clear();
    readLogState_.syncConvertFailurePending.store(false, std::memory_order_release);
    readLogState_.asyncConvertFailurePending.store(false, std::memory_order_release);
}

void MPEG4DemuxerPlugin::LogConvertFailureSummary(uint32_t trackId, bool async, bool force)
{
    std::atomic<bool>& pending = async ? readLogState_.asyncConvertFailurePending :
        readLogState_.syncConvertFailurePending;
    if (!pending.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(readLogState_.mutex);
    auto& states = async ? readLogState_.asyncConvert : readLogState_.syncConvert;
    auto iter = states.find(trackId);
    if (iter == states.end()) {
        return;
    }
    // A successful read between intermittent failures must not restart the aggregation window.
    if (!force && !DemuxerLog::HasRateLimitQuietPeriodElapsed(iter->second.lastFailureMs,
        DemuxerLog::CurrentTimeMs())) {
        return;
    }
    TakeConvertFailureSummaryLocked(iter->second);
    states.erase(iter);
    if (states.empty()) {
        pending.store(false, std::memory_order_release);
    }
}

Status MPEG4DemuxerPlugin::LogReadBoundaryResult(const char* api, uint32_t trackId, int64_t timeoutMs, Status ret)
{
    if (ret == Status::ERROR_PACKET_CONVERT_FAILED) {
        return ret;
    }
    if (ret == Status::OK || ret == Status::END_OF_STREAM || ret == Status::ERROR_WRONG_STATE) {
        detail::FailureLogState& state = GetReadFailureLogState(api);
        if (state.summaryPending.load(std::memory_order_acquire)) {
            LogReadFailureSummary(state);
        }
        if (IsReadSampleApi(api)) {
            LogConvertFailureSummary(trackId, IsAsyncReadApi(api), ret != Status::OK);
        }
        return ret;
    }
    if (ret == Status::ERROR_AGAIN || ret == Status::ERROR_NOT_ENOUGH_DATA) {
        detail::FailureLogState& state = GetReadFailureLogState(api);
        if (state.summaryPending.load(std::memory_order_acquire)) {
            LogReadFailureSummary(state);
        }
        return ret;
    }
    if (ret == Status::ERROR_WAIT_TIMEOUT && timeoutMs == 0) {
        return ret;
    }

    detail::FailureLogState& state = GetReadFailureLogState(api);
    std::lock_guard<std::mutex> lock(readLogState_.mutex);
    state.lastTrackId = trackId;
    state.lastRet = ret;
    state.summaryPending.store(true, std::memory_order_release);
    if (!DemuxerLog::ShouldEmitRateLimited(state.rateLimit, DemuxerLog::CurrentTimeMs())) {
        return ret;
    }
    if (ret == Status::ERROR_WAIT_TIMEOUT) {
        MEDIA_LOG_E("Read timeout: trackId=" PUBLIC_LOG_U32 ", timeoutMs=" PUBLIC_LOG_D64
            ", ret=" PUBLIC_LOG_D32 ", count=" PUBLIC_LOG_U32 ", windowMs=" PUBLIC_LOG_D64,
            trackId, timeoutMs, static_cast<int32_t>(ret), state.rateLimit.total,
            DemuxerLog::DEFAULT_RATE_LIMIT_WINDOW_MS);
        return ret;
    }
    MEDIA_LOG_E("Read failed: trackId=" PUBLIC_LOG_U32 ", timeoutMs=" PUBLIC_LOG_D64
        ", ret=" PUBLIC_LOG_D32 ", count=" PUBLIC_LOG_U32 ", windowMs=" PUBLIC_LOG_D64,
        trackId, timeoutMs, static_cast<int32_t>(ret), state.rateLimit.total,
        DemuxerLog::DEFAULT_RATE_LIMIT_WINDOW_MS);
    return ret;
}

void MPEG4DemuxerPlugin::RecordConvertFailure(const char* api, uint32_t trackId,
    const std::shared_ptr<MPEG4Sample>& mpeg4Sample)
{
    const bool async = IsAsyncReadApi(api);

    std::lock_guard<std::mutex> lock(readLogState_.mutex);
    detail::FailureLogState& state = GetConvertFailureLogStateLocked(trackId, async);
    const int64_t nowMs = DemuxerLog::CurrentTimeMs();
    if (state.summaryPending.load(std::memory_order_acquire) &&
        DemuxerLog::HasRateLimitQuietPeriodElapsed(state.lastFailureMs, nowMs)) {
        TakeConvertFailureSummaryLocked(state);
    }
    state.lastFailureMs = nowMs;
    DemuxerLog::IncrementSaturated(state.rateLimit.total);
    state.lastTrackId = trackId;
    state.lastRet = Status::ERROR_PACKET_CONVERT_FAILED;
    state.lastPts = mpeg4Sample != nullptr && mpeg4Sample->sample != nullptr ?
        mpeg4Sample->sample->pts : INT64_MIN;
    state.lastPos = mpeg4Sample != nullptr && mpeg4Sample->sample != nullptr ?
        mpeg4Sample->sample->pos : -1;
    state.summaryPending.store(true, std::memory_order_release);
    std::atomic<bool>& pending = async ? readLogState_.asyncConvertFailurePending :
        readLogState_.syncConvertFailurePending;
    pending.store(true, std::memory_order_release);
}

// restoreCacheInfo must be true only when the current sample was removed from cache statistics before conversion.
Status MPEG4DemuxerPlugin::SkipPacketAfterPacketConvertError(const char* api,
    uint32_t trackId, const std::shared_ptr<MPEG4Sample>& mpeg4Sample, bool popSample, bool restoreCacheInfo)
{
    RecordConvertFailure(api, trackId, mpeg4Sample);
    if (restoreCacheInfo && mpeg4Sample != nullptr && !SetTrackCacheInfo(mpeg4Sample)) {
        MEDIA_LOG_D("Set info failed before skip packet");
    }
    if (popSample) {
        PopTrackCache(trackId);
    }
    return Status::ERROR_PACKET_CONVERT_FAILED;
}

Status MPEG4DemuxerPlugin::ReadSampleZeroCopy(uint32_t trackId, std::shared_ptr<AVBuffer> outBuffer, uint32_t timeout)
{
    std::lock_guard<std::shared_mutex> lock(sharedMutex_);
    MediaAVCodec::AVCodecTrace trace(std::string("ReadSampleZeroCopy_timeout_") + std::to_string(trackId));
    FALSE_RETURN_V_MSG_E(inited_, Status::ERROR_NULL_POINTER, "Plugin has not been initialized");
    FALSE_RETURN_V_MSG_E(!selectedTrackIds_.empty(), Status::ERROR_INVALID_OPERATION, "No track has been selected");
    FALSE_RETURN_V_MSG_E(TrackIsSelected(trackId), Status::ERROR_INVALID_PARAMETER, "Track has not been selected");
    FALSE_RETURN_V_MSG_E(IsValidBuffer(outBuffer, true), Status::ERROR_INVALID_PARAMETER, "AVBuffer is nullptr");
    FALSE_RETURN_V_MSG_E((readModeFlags_.load(std::memory_order_acquire) & ReadModeToFlags(ReadMode::SYNC)) == 0,
        Status::ERROR_INVALID_OPERATION, "Cannot use sync and async Read together");
    {
        std::lock_guard<std::mutex> configLock(readConfigMutex_);
        EnterRuntimeLocked();
    }
    readModeFlags_.fetch_or(ReadModeToFlags(ReadMode::ASYNC), std::memory_order_acq_rel);

    isPauseReadPacket_.store(false, std::memory_order_release);
    trackId_.store(trackId, std::memory_order_release);
    if (!HasTrackCache(trackId) && timeout == 0) {
        return LogReadBoundaryResult("ReadSampleZeroCopy", trackId, timeout, Status::ERROR_WAIT_TIMEOUT);
    }

    Status ret = EnsureReadLoopStarted();
    if (ret != Status::OK) {
        return LogReadBoundaryResult("ReadSampleZeroCopy", trackId, timeout, ret);
    }
    ret = WaitForLoop(trackId, timeout);
    if (ret != Status::OK) {
        return LogReadBoundaryResult("ReadSampleZeroCopy", trackId, timeout, ret);
    }

    std::lock_guard<std::mutex> lockTrack(*trackMtx_[trackId].get());
    auto mpeg4Sample = FrontTrackCache(trackId);
    if (mpeg4Sample == nullptr || mpeg4Sample->sample == nullptr) {
        return LogReadBoundaryResult("ReadSampleZeroCopy", trackId, timeout, Status::ERROR_NULL_POINTER);
    }

    if ((mpeg4Sample->sample->flag & Sample::SampleFlag::EOS) != 0) {
        return LogReadBoundaryResult("ReadSampleZeroCopy", trackId, timeout,
            HandleReadSampleEos(trackId, outBuffer, true));
    }

    ret = WriteSampleMemory(trackId, outBuffer, mpeg4Sample);
    if (ret == Status::OK) {
        ConsumeFrontCachedSample(trackId);
    }
    if (ret == Status::ERROR_PACKET_CONVERT_FAILED) {
        ret = SkipPacketAfterPacketConvertError("ReadSampleZeroCopy", trackId, mpeg4Sample, true, true);
    }
    return LogReadBoundaryResult("ReadSampleZeroCopy", trackId, timeout, ret);
}

void MPEG4DemuxerPlugin::ConsumeFrontCachedSample(uint32_t trackId)
{
    PopTrackCache(trackId);
    cacheSamples_.erase(trackId);
}

Status MPEG4DemuxerPlugin::HandleReadSampleEos(uint32_t trackId, const std::shared_ptr<AVBuffer>& outBuffer,
    bool replaceMemory)
{
    Status ret = SetEosSample(outBuffer, replaceMemory);
    if (ret == Status::OK) {
        ConsumeFrontCachedSample(trackId);
    }
    return ret;
}
} // namespace MPEG4
} // namespace Plugins
} // namespace Media
} // namespace OHOS
