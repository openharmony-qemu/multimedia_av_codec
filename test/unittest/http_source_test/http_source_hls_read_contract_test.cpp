/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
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
#include "http_source_read_contract_test.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <string_view>
#include <thread>

#include "hls_source_callback.h"
#include "sniffer_test_support.h"

using namespace testing::ext;

namespace OHOS::Media::Plugins::HttpPlugin::ReadContract {
namespace {
constexpr char ENTRY[] = "hls/entry";
constexpr char FIRST_TS[] = "hls/one.ts";
constexpr char SECOND_TS[] = "hls/two.ts";
constexpr char THIRD_TS[] = "hls/three.ts";
constexpr char FOURTH_TS[] = "hls/four.ts";
constexpr char LOW_TS_MANIFEST[] = "hls/low.m3u8";
constexpr char HIGH_TS_MANIFEST[] = "hls/high/index.m3u8";
constexpr char HIGH_FIRST_TS[] = "hls/high/one.ts";
constexpr char HIGH_SECOND_TS[] = "hls/high/two.ts";
constexpr char HIGH_TARGET_TS[] = "hls/high/three.ts";
constexpr char FIRST_CMAF[] = "hls/video/one.cmfv";
constexpr char SECOND_CMAF[] = "hls/video/two.cmfv";
constexpr char FIRST_AUDIO_CMAF[] = "hls/audio/one.cmfa";
constexpr char SECOND_AUDIO_CMAF[] = "hls/audio/two.cmfa";
constexpr char VIDEO_PLAYLIST[] = "hls/video/index.m3u8";
constexpr char AUDIO_PLAYLIST[] = "hls/audio/index.m3u8";
constexpr char SEPARATED_VIDEO_TS[] = "hls/video/only.ts";
constexpr char SEPARATED_AUDIO_TS[] = "hls/audio/only.ts";
constexpr char SHARED_TS[] = "hls/shared.ts";
constexpr char SHARED_FMP4[] = "hls/video/shared.mp4";
constexpr char FIRST_MIXED_FMP4[] = "hls/video/one.m4s";
constexpr char SECOND_MIXED_FMP4[] = "hls/video/two.m4s";
constexpr char TS_VOD[] = "#EXTM3U\n"
    "#EXT-X-TARGETDURATION:7\n"
    "#EXT-X-MEDIA-SEQUENCE:0\n"
    "#EXTINF:5.0,\n"
    "one.ts\n"
    "#EXTINF:6.4,\n"
    "two.ts\n"
    "#EXT-X-ENDLIST\n";
constexpr char TS_LIVE[] = "#EXTM3U\n"
    "#EXT-X-TARGETDURATION:7\n"
    "#EXT-X-MEDIA-SEQUENCE:1\n"
    "#EXTINF:5.0,\n"
    "one.ts\n";
constexpr char TS_MASTER[] = "#EXTM3U\n"
    "#EXT-X-STREAM-INF:BANDWIDTH=1000000,RESOLUTION=1280x720,CODECS=\"avc1.4d401f\"\n"
    "low.m3u8\n"
    "#EXT-X-STREAM-INF:BANDWIDTH=3000000,RESOLUTION=1920x1080,CODECS=\"avc1.4d4028\"\n"
    "high/index.m3u8\n";
constexpr char TS_HIGH_VOD[] = "#EXTM3U\n"
    "#EXT-X-TARGETDURATION:7\n"
    "#EXT-X-MEDIA-SEQUENCE:0\n"
    "#EXTINF:5.0,\n"
    "one.ts\n"
    "#EXTINF:6.4,\n"
    "two.ts\n"
    "#EXTINF:5.0,\n"
    "three.ts\n"
    "#EXT-X-ENDLIST\n";
constexpr char CMAF_MASTER[] = "#EXTM3U\n"
    "#EXT-X-VERSION:6\n"
    "#EXT-X-STREAM-INF:BANDWIDTH=2000000,RESOLUTION=960x540,CODECS=\"avc1.4d401f\"\n"
    "video/index.m3u8\n";
constexpr char CMAF_MEDIA[] = "#EXTM3U\n"
    "#EXT-X-VERSION:6\n"
    "#EXT-X-TARGETDURATION:7\n"
    "#EXT-X-MEDIA-SEQUENCE:1\n"
    "#EXT-X-MAP:URI=\"init.cmfv\"\n"
    "#EXTINF:6.006,\n"
    "one.cmfv\n"
    "#EXTINF:6.006,\n"
    "two.cmfv\n"
    "#EXT-X-ENDLIST\n";
constexpr char CMAF_FIXTURES[] = "test_detach_hls/cmaf/avc/540p_2000/avc_540p_2000";
constexpr char AUDIO_CMAF_FIXTURES[] = "test_detach_hls/cmaf/aac/lc_192/aac_lc_192";
constexpr char HLS_MANIFEST_FIXTURES[] = "http_source_read/hls/";
constexpr size_t PROBE_BYTES = 4096;
constexpr size_t AUDIO_PROBE_BYTES = 2048;
constexpr int32_t LIVE_REFRESH_WAIT_SECONDS = 8;
constexpr int64_t NS_PER_SECOND = 1000000000;
constexpr int64_t TS_SECOND_SEGMENT_TIME = 6 * NS_PER_SECOND;
constexpr int64_t CMAF_SECOND_SEGMENT_TIME = 7 * NS_PER_SECOND;
constexpr int64_t MIXED_SECOND_SEGMENT_TIME = 2500000000;
// Packet-aligned PAT/PMT preceding the second video keyframe in video_1.ts.
constexpr int64_t TS_RANGE_FIRST_SIZE = 213004;
constexpr int64_t TS_RANGE_SECOND_SIZE = 632432;
// double_sidx_at_top.mp4 consists of an init, two SIDX boxes, and media fragments.
constexpr int64_t MIXED_INIT_SIZE = 1342;
constexpr int64_t MIXED_FIRST_OFFSET = 1926;
constexpr int64_t MIXED_FIRST_SIZE = 360517;
constexpr int64_t MIXED_SECOND_OFFSET = MIXED_FIRST_OFFSET + MIXED_FIRST_SIZE;
constexpr int64_t MIXED_SECOND_SIZE = 380936;
constexpr uint32_t HIGH_BITRATE = 3000000;
constexpr size_t LOW_FRAGMENT_COUNT = 2;

class HlsDownloadCallback final : public HlsSourceCallback {
public:
    using HlsSourceCallback::HlsSourceCallback;

    void OnEvent(const PluginEvent& event) override
    {
        HlsSourceCallback::OnEvent(event);
        if (event.type == PluginEventType::LOADING_RATE_CHANGED) {
            ++completedDownloads_;
        }
    }

    bool WaitForCompletedDownloads(size_t count) const
    {
        return SnifferTest::WaitFor([this, count] { return completedDownloads_.load() >= count; });
    }

private:
    std::atomic<size_t> completedDownloads_ {0};
};

class HlsRenditionCallback final : public SourceCallback {
public:
    explicit HlsRenditionCallback(std::weak_ptr<HttpSourcePlugin> plugin) : plugin_(std::move(plugin)) {}

    void OnEvent(const PluginEvent& event) override
    {
        if (event.type != PluginEventType::STREAM_UPDATE) {
            return;
        }
        const auto plugin = plugin_.lock();
        std::vector<StreamInfo> streams;
        if (plugin != nullptr && plugin->GetStreamInfo(streams, true) == Status::OK) {
            for (const auto& stream : streams) {
                if (stream.type == StreamType::VIDEO) {
                    videoId_ = stream.streamId;
                } else if (stream.type == StreamType::AUDIO) {
                    audioId_ = stream.streamId;
                }
            }
            if (videoId_ >= 0 && audioId_ >= 0) {
                // Rendition managers copy the original master before the playlist callback clears it.
                int32_t subtitleId = -1;
                plugin->SetDefaultStreamId(videoId_, audioId_, subtitleId);
            }
        }
        selected_.Set();
    }

    bool WaitSelected() { return selected_.Wait() && videoId_ >= 0 && audioId_ >= 0; }
    int32_t VideoId() const { return videoId_; }
    int32_t AudioId() const { return audioId_; }

private:
    std::weak_ptr<HttpSourcePlugin> plugin_;
    int32_t videoId_ {-1};
    int32_t audioId_ {-1};
    SnifferTest::Signal selected_;
};

class HlsReadContractTest : public ReadContractTest {
protected:
    struct AudioRendition {
        std::string init;
        std::string first;
        std::string second;
    };

    void RegisterTs(bool live = false, const std::string& manifestPath = ENTRY)
    {
        first_ = LoadFixture("test_cbr/720_1M/video_0.ts");
        ASSERT_GT(first_.size(), PROBE_BYTES);
        Register(FIRST_TS, first_);
        if (live) {
            Register(manifestPath, TS_LIVE);
            return;
        }
        second_ = LoadFixture("test_cbr/720_1M/video_1.ts");
        ASSERT_GT(second_.size(), PROBE_BYTES);
        ASSERT_NE(Prefix(first_), Prefix(second_));
        Register(SECOND_TS, second_);
        Register(manifestPath, TS_VOD);
    }

    void RegisterCmaf(const std::string& master = CMAF_MASTER, const std::string& playlist = CMAF_MEDIA)
    {
        init_ = LoadFixture(std::string(CMAF_FIXTURES) + "init.cmfv");
        first_ = LoadFixture(std::string(CMAF_FIXTURES) + "_000000001.cmfv");
        second_ = LoadFixture(std::string(CMAF_FIXTURES) + "_000000002.cmfv");
        ASSERT_GT(init_.size(), 1U);
        ASSERT_GT(first_.size(), PROBE_BYTES);
        ASSERT_GT(second_.size(), PROBE_BYTES);
        ASSERT_NE(Prefix(first_), Prefix(second_));
        Register(ENTRY, master);
        Register("hls/video/index.m3u8", playlist);
        Register("hls/video/init.cmfv", init_);
        Register(FIRST_CMAF, first_);
        Register(SECOND_CMAF, second_);
    }

    void RegisterSeparatedCmaf(AudioRendition& audio)
    {
        const std::string manifests = HLS_MANIFEST_FIXTURES;
        const auto master = LoadFixture(manifests + "separated-cmaf-master.m3u8");
        const auto videoPlaylist = LoadFixture(manifests + "separated-cmaf-video.m3u8");
        const auto audioPlaylist = LoadFixture(manifests + "separated-cmaf-audio.m3u8");
        const std::string audioFiles = AUDIO_CMAF_FIXTURES;
        audio.init = LoadFixture(audioFiles + "init.cmfa");
        audio.first = LoadFixture(audioFiles + "_000000001.cmfa");
        audio.second = LoadFixture(audioFiles + "_000000002.cmfa");
        ASSERT_FALSE(master.empty());
        ASSERT_FALSE(videoPlaylist.empty());
        ASSERT_FALSE(audioPlaylist.empty());
        ASSERT_FALSE(audio.init.empty());
        ASSERT_GT(audio.first.size(), AUDIO_PROBE_BYTES);
        ASSERT_NE(Prefix(audio.first), Prefix(audio.second));
        ASSERT_GT(audio.second.size(), AUDIO_PROBE_BYTES);
        ASSERT_NO_FATAL_FAILURE(RegisterCmaf(master, videoPlaylist));
        Register("hls/audio/index.m3u8", audioPlaylist);
        Register("hls/audio/init.cmfa", audio.init);
        Register(FIRST_AUDIO_CMAF, audio.first);
        Register(SECOND_AUDIO_CMAF, audio.second);
    }

    void RegisterManifest(const std::string& path, const std::string& file)
    {
        auto manifest = LoadFixture(HLS_MANIFEST_FIXTURES + file);
        ASSERT_FALSE(manifest.empty()) << file;
        Register(path, std::move(manifest));
    }

    void RegisterMixedFmp4(bool ranged)
    {
        auto source = LoadFixture("double_sidx_at_top.mp4");
        ASSERT_GE(source.size(), static_cast<size_t>(MIXED_SECOND_OFFSET + MIXED_SECOND_SIZE));
        init_ = source.substr(0, MIXED_INIT_SIZE);
        first_ = source.substr(MIXED_FIRST_OFFSET, MIXED_FIRST_SIZE);
        second_ = source.substr(MIXED_SECOND_OFFSET, MIXED_SECOND_SIZE);
        ASSERT_NE(Prefix(first_), Prefix(second_));
        ASSERT_NO_FATAL_FAILURE(RegisterManifest(ENTRY, "mixed-fmp4-master.m3u8"));
        if (ranged) {
            ASSERT_NO_FATAL_FAILURE(RegisterManifest(VIDEO_PLAYLIST, "mixed-fmp4-ranged.m3u8"));
            Register(SHARED_FMP4, std::move(source));
            return;
        }
        ASSERT_NO_FATAL_FAILURE(RegisterManifest(VIDEO_PLAYLIST, "mixed-fmp4-media.m3u8"));
        Register("hls/video/init.mp4", init_);
        Register(FIRST_MIXED_FMP4, first_);
        Register(SECOND_MIXED_FMP4, second_);
    }

    void OpenHls(bool fmp4)
    {
        ASSERT_EQ(Open(ENTRY, {}, true), Status::OK);
        ASSERT_TRUE(plugin_->IsHls());
        ASSERT_GE(SelectedVideoId(), 0);
        ASSERT_TRUE(SnifferTest::WaitFor([&] { return plugin_->IsHlsFmp4() == fmp4; }));
    }

    void OpenRenditions(const std::shared_ptr<HlsRenditionCallback>& selection, bool fmp4)
    {
        ASSERT_EQ(plugin_->SetCallback(selection), Status::OK);
        ASSERT_EQ(Open(std::make_shared<MediaSource>(Url(ENTRY))), Status::OK);
        ASSERT_TRUE(selection->WaitSelected());
        ASSERT_TRUE(plugin_->IsHls());
        ASSERT_TRUE(SnifferTest::WaitFor([this, fmp4] { return plugin_->IsHlsFmp4() == fmp4; }));
        ASSERT_GT(selection->VideoId(), 0);
        ASSERT_GT(selection->AudioId(), 0);
        ASSERT_NE(selection->VideoId(), selection->AudioId());
    }

    static std::string_view Prefix(std::string_view bytes)
    {
        return bytes.substr(0, PROBE_BYTES);
    }

    void ExpectInitialRead(int32_t id, uint64_t offset)
    {
        ASSERT_NO_FATAL_FAILURE(ExpectExactRead(id, offset, Prefix(first_)));
    }

    void ExpectExactRead(int32_t id, uint64_t offset, std::string_view expected)
    {
        const auto chunk = ReadAvailable(id, offset, expected.size());
        ASSERT_EQ(chunk.status, Status::OK);
        ASSERT_EQ(chunk.streamId, id);
        ASSERT_EQ(std::string_view(chunk.bytes), expected);
    }

    void ReadFirstFragment(int32_t id, uint64_t offset)
    {
        ASSERT_NO_FATAL_FAILURE(ExpectInitialRead(id, offset));
        const auto rest = std::string_view(first_).substr(PROBE_BYTES);
        ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, offset + PROBE_BYTES, rest));
        plugin_->SetDemuxerState(id);
    }

    void ExpectNextFragment(int32_t id, uint64_t offset, std::string_view expected)
    {
        const auto requestSize = std::min(PROBE_BYTES, expected.size());
        auto chunk = ReadAvailable(id, offset, requestSize);
        if (chunk.status == Status::END_OF_STREAM) {
            ASSERT_EQ(chunk.streamId, id);
            ASSERT_TRUE(chunk.bytes.empty());
            ASSERT_FALSE(plugin_->IsHlsEnd(id));
            chunk = ReadAvailable(id, offset, requestSize);
        }
        ASSERT_EQ(chunk.status, Status::OK);
        ASSERT_EQ(chunk.streamId, id);
        ASSERT_FALSE(chunk.bytes.empty());
        ASSERT_LE(chunk.bytes.size(), requestSize);
        ASSERT_EQ(std::string_view(chunk.bytes), expected.substr(0, chunk.bytes.size()));
        if (chunk.bytes.size() < expected.size()) {
            ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, offset + chunk.bytes.size(), expected.substr(chunk.bytes.size())));
        }
    }

    void ExpectMixedFmp4Fragments(int32_t id)
    {
        const auto next = init_.size() + first_.size();
        ASSERT_NO_FATAL_FAILURE(ExpectExactRead(id, 0, init_));
        ASSERT_NO_FATAL_FAILURE(ReadFirstFragment(id, init_.size()));
        ASSERT_NO_FATAL_FAILURE(ExpectNextFragment(id, next, init_));
        ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, next + init_.size(), second_));
        ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(id, next + init_.size() + second_.size()));
        EXPECT_TRUE(plugin_->IsHlsEnd(id));
    }

    void WaitForLiveRequest(const std::string& path) const
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(LIVE_REFRESH_WAIT_SECONDS);
        while (RequestCount(path) == 0 && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(SnifferTest::POLL_MS));
        }
        ASSERT_GT(RequestCount(path), 0U) << path;
    }

    std::string init_;
    std::string first_;
    std::string second_;
};
} // namespace

HWTEST_P(HlsReadContractTest, TsVodReadsAcrossFragmentBoundary, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(RegisterTs());
    ASSERT_NO_FATAL_FAILURE(OpenHls(false));
    const auto id = SelectedVideoId();
    ASSERT_NO_FATAL_FAILURE(ReadFirstFragment(id, 0));
    ASSERT_NO_FATAL_FAILURE(ExpectNextFragment(id, first_.size(), second_));
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(id, first_.size() + second_.size()));
    EXPECT_TRUE(plugin_->IsHlsEnd(id));
    EXPECT_GT(RequestCount(FIRST_TS), 0U);
    EXPECT_GT(RequestCount(SECOND_TS), 0U);
}

HWTEST_P(HlsReadContractTest, TsVodSeekAfterEndReadsTargetFragment, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(RegisterTs());
    ASSERT_NO_FATAL_FAILURE(OpenHls(false));
    const auto id = SelectedVideoId();
    const auto end = first_.size() + second_.size();
    ASSERT_NO_FATAL_FAILURE(ReadFirstFragment(id, 0));
    ASSERT_NO_FATAL_FAILURE(ExpectNextFragment(id, first_.size(), second_));
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(id, end));
    ASSERT_TRUE(plugin_->IsHlsEnd(id));
    const auto requests = RequestCount(SECOND_TS);
    ASSERT_EQ(plugin_->SeekToTime(TS_SECOND_SEGMENT_TIME, SeekMode::SEEK_PREVIOUS_SYNC), Status::OK);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, end, Prefix(second_)));
    EXPECT_GT(RequestCount(SECOND_TS), requests);
}

HWTEST_P(HlsReadContractTest, CmafInitRequiresSufficientCapacity, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(RegisterCmaf());
    ASSERT_NO_FATAL_FAILURE(OpenHls(true));
    const auto id = SelectedVideoId();
    ASSERT_GT(id, 0);
    ASSERT_TRUE(SnifferTest::WaitFor([&] { return RequestCount(FIRST_CMAF) > 0; }));
    const auto shortRead = ReadOnce(id, 0, init_.size() - 1);
    EXPECT_EQ(shortRead.status, Status::OK);
    EXPECT_EQ(shortRead.streamId, id);
    EXPECT_TRUE(shortRead.bytes.empty());
    const auto init = ReadAvailable(id, 0, init_.size());
    ASSERT_EQ(init.status, Status::OK);
    EXPECT_EQ(init.streamId, id);
    ASSERT_EQ(init.bytes, init_);
    ASSERT_NO_FATAL_FAILURE(ExpectInitialRead(id, init_.size()));
}

HWTEST_P(HlsReadContractTest, CmafSeekRedeliversInitBeforeTargetFragment, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(RegisterCmaf());
    ASSERT_NO_FATAL_FAILURE(OpenHls(true));
    const auto id = SelectedVideoId();
    ASSERT_GT(id, 0);
    const auto next = init_.size() + first_.size();
    const auto end = next + init_.size() + second_.size();
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, init_));
    ASSERT_NO_FATAL_FAILURE(ReadFirstFragment(id, init_.size()));
    ASSERT_NO_FATAL_FAILURE(ExpectNextFragment(id, next, init_));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, next + init_.size(), second_));
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(id, end));
    ASSERT_TRUE(plugin_->IsHlsEnd(id));
    const auto requests = RequestCount(SECOND_CMAF);
    ASSERT_EQ(plugin_->SeekToTime(CMAF_SECOND_SEGMENT_TIME, SeekMode::SEEK_PREVIOUS_SYNC), Status::OK);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, end, init_));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, end + init_.size(), Prefix(second_)));
    EXPECT_GT(RequestCount(SECOND_CMAF), requests);
}

HWTEST_P(HlsReadContractTest, TsLiveReadContinuesAfterRejectedSeekAndStopsOnInterrupt, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(RegisterTs(true));
    ASSERT_NO_FATAL_FAILURE(OpenHls(false));
    const auto id = SelectedVideoId();
    ASSERT_NO_FATAL_FAILURE(ExpectInitialRead(id, 0));
    plugin_->SetDemuxerState(id);
    EXPECT_EQ(plugin_->GetSeekable(), Seekable::UNSEEKABLE);
    EXPECT_EQ(plugin_->SeekToTime(0, SeekMode::SEEK_PREVIOUS_SYNC), Status::ERROR_INVALID_OPERATION);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, PROBE_BYTES, std::string_view(first_).substr(PROBE_BYTES, PROBE_BYTES)));
    plugin_->SetInterruptState(true);
    const auto interrupted = ReadOnce(id, 2 * PROBE_BYTES, PROBE_BYTES);
    EXPECT_EQ(interrupted.status, Status::END_OF_STREAM);
    EXPECT_EQ(interrupted.streamId, id);
    EXPECT_TRUE(interrupted.bytes.empty());
}

HWTEST_P(HlsReadContractTest, TsExplicitBitrateSwitchReadsNewStreamAfterOldEnd, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(RegisterTs(false, LOW_TS_MANIFEST));
    Register(ENTRY, TS_MASTER);
    Register(HIGH_TS_MANIFEST, TS_HIGH_VOD);
    Register(HIGH_FIRST_TS, first_);
    Register(HIGH_SECOND_TS, second_);
    Register(HIGH_TARGET_TS, first_);

    auto callback = std::make_shared<HlsDownloadCallback>(plugin_);
    ASSERT_EQ(plugin_->SetCallback(callback), Status::OK);
    ASSERT_EQ(Open(std::make_shared<MediaSource>(Url(ENTRY))), Status::OK);
    ASSERT_TRUE(callback->WaitSelected());
    ASSERT_TRUE(plugin_->IsHls());
    ASSERT_FALSE(plugin_->IsHlsFmp4());
    const auto oldId = callback->VideoId();
    ASSERT_GT(oldId, 0);
    std::vector<StreamInfo> streams;
    ASSERT_EQ(plugin_->GetStreamInfo(streams, true), Status::OK);
    const auto target = std::find_if(streams.begin(), streams.end(), [](const StreamInfo& stream) {
        return stream.type == StreamType::VIDEO && stream.bitRate == HIGH_BITRATE;
    });
    ASSERT_NE(target, streams.end());
    ASSERT_NE(target->streamId, oldId);

    const auto end = first_.size() + second_.size();
    ASSERT_NO_FATAL_FAILURE(ReadFirstFragment(oldId, 0));
    ASSERT_NO_FATAL_FAILURE(ExpectNextFragment(oldId, first_.size(), second_));
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(oldId, end));
    // The final download notification follows completion of the old fragment queue.
    ASSERT_TRUE(callback->WaitForCompletedDownloads(LOW_FRAGMENT_COUNT));
    EXPECT_EQ(RequestCount(HIGH_TARGET_TS), 0U);
    ASSERT_EQ(plugin_->SelectBitRate(HIGH_BITRATE), Status::OK);
    ASSERT_TRUE(callback->WaitForCompletedDownloads(LOW_FRAGMENT_COUNT + 1));
    EXPECT_EQ(RequestCount(HIGH_FIRST_TS), 0U);
    EXPECT_EQ(RequestCount(HIGH_SECOND_TS), 0U);
    EXPECT_GT(RequestCount(HIGH_TARGET_TS), 0U);

    const auto handoff = ReadAvailable(oldId, end, PROBE_BYTES);
    ASSERT_EQ(handoff.status, Status::OK);
    ASSERT_EQ(handoff.streamId, target->streamId);
    ASSERT_TRUE(handoff.bytes.empty());
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(target->streamId, end, first_));
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(target->streamId, end + first_.size()));
}

HWTEST_P(HlsReadContractTest, CmafSeparatedTracksReadWithIndependentOffsets, TestSize.Level1)
{
    AudioRendition audio;
    ASSERT_NO_FATAL_FAILURE(RegisterSeparatedCmaf(audio));

    auto selection = std::make_shared<HlsRenditionCallback>(plugin_);
    ASSERT_NO_FATAL_FAILURE(OpenRenditions(selection, true));
    const auto videoId = selection->VideoId();
    const auto audioId = selection->AudioId();

    // Each manager starts media downloads after its own initialization segment is available.
    ASSERT_TRUE(SnifferTest::WaitFor([&] { return RequestCount(FIRST_CMAF) > 0; })) << FIRST_CMAF <<
        " playlist requests " << RequestCount("hls/video/index.m3u8") <<
        " init requests " << RequestCount("hls/video/init.cmfv");
    ASSERT_TRUE(SnifferTest::WaitFor([&] { return RequestCount(FIRST_AUDIO_CMAF) > 0; })) << FIRST_AUDIO_CMAF <<
        " playlist requests " << RequestCount("hls/audio/index.m3u8") <<
        " init requests " << RequestCount("hls/audio/init.cmfa");
    ASSERT_NO_FATAL_FAILURE(ExpectExactRead(videoId, 0, init_));
    ASSERT_NO_FATAL_FAILURE(ExpectExactRead(audioId, 0, audio.init));
    ASSERT_NO_FATAL_FAILURE(ExpectInitialRead(videoId, init_.size()));
    const std::string_view audioFirstView = audio.first;
    ASSERT_NO_FATAL_FAILURE(ExpectExactRead(audioId, audio.init.size(), audioFirstView.substr(0, AUDIO_PROBE_BYTES)));
    plugin_->SetDemuxerState(videoId);

    const auto nextAudio = audio.init.size() + audio.first.size();
    const auto nextVideo = init_.size() + first_.size();
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(audioId, audio.init.size() + AUDIO_PROBE_BYTES,
        audioFirstView.substr(AUDIO_PROBE_BYTES)));
    ASSERT_NO_FATAL_FAILURE(ExpectNextFragment(audioId, nextAudio, audio.init));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(videoId, init_.size() + PROBE_BYTES,
        std::string_view(first_).substr(PROBE_BYTES)));
    ASSERT_NO_FATAL_FAILURE(ExpectNextFragment(videoId, nextVideo, init_));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(audioId, nextAudio + audio.init.size(), audio.second));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(videoId, nextVideo + init_.size(), second_));
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(audioId, nextAudio + audio.init.size() + audio.second.size()));
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(videoId, nextVideo + init_.size() + second_.size()));
    EXPECT_TRUE(plugin_->IsHlsEnd(audioId));
    EXPECT_TRUE(plugin_->IsHlsEnd(videoId));
    EXPECT_GT(RequestCount(FIRST_AUDIO_CMAF), 0U);
    EXPECT_GT(RequestCount(SECOND_AUDIO_CMAF), 0U);
    EXPECT_GT(RequestCount(FIRST_CMAF), 0U);
    EXPECT_GT(RequestCount(SECOND_CMAF), 0U);
}

HWTEST_P(HlsReadContractTest, TsLiveRollsWindowAndReadsEndList, TestSize.Level1)
{
    const std::string manifests = HLS_MANIFEST_FIXTURES;
    const auto initial = LoadFixture(manifests + "rolling-ts-a.m3u8");
    const auto refreshed = LoadFixture(manifests + "rolling-ts-b.m3u8");
    const auto ended = LoadFixture(manifests + "rolling-ts-end.m3u8");
    const auto third = LoadFixture("test_cbr/720_1M/video_2.ts");
    const auto fourth = LoadFixture("test_cbr/720_1M/video_3.ts");
    ASSERT_FALSE(initial.empty());
    ASSERT_FALSE(refreshed.empty());
    ASSERT_FALSE(ended.empty());
    ASSERT_GT(third.size(), PROBE_BYTES);
    ASSERT_GT(fourth.size(), PROBE_BYTES);
    ASSERT_NO_FATAL_FAILURE(RegisterTs());
    ASSERT_NE(Prefix(second_), Prefix(third));
    ASSERT_NE(Prefix(third), Prefix(fourth));
    Register(ENTRY, initial);
    Register(THIRD_TS, third);
    Register(FOURTH_TS, fourth);
    ASSERT_NO_FATAL_FAILURE(OpenHls(false));

    const auto id = SelectedVideoId();
    const auto initialEnd = first_.size() + second_.size();
    ASSERT_NO_FATAL_FAILURE(ReadFirstFragment(id, 0));
    ASSERT_NO_FATAL_FAILURE(ExpectNextFragment(id, first_.size(), second_));
    const auto empty = ReadOnce(id, initialEnd, PROBE_BYTES);
    ASSERT_EQ(empty.status, Status::ERROR_AGAIN);
    EXPECT_EQ(empty.streamId, id);
    EXPECT_TRUE(empty.bytes.empty());
    ASSERT_FALSE(plugin_->IsHlsEnd(id));
    ASSERT_EQ(RequestCount(THIRD_TS), 0U);
    const auto secondRequests = RequestCount(SECOND_TS);

    Register(ENTRY, refreshed);
    ASSERT_NO_FATAL_FAILURE(WaitForLiveRequest(THIRD_TS));
    ASSERT_NO_FATAL_FAILURE(ExpectNextFragment(id, initialEnd, third));
    EXPECT_EQ(RequestCount(SECOND_TS), secondRequests);
    ASSERT_EQ(RequestCount(FOURTH_TS), 0U);
    const auto thirdRequests = RequestCount(THIRD_TS);

    Register(ENTRY, ended);
    ASSERT_NO_FATAL_FAILURE(WaitForLiveRequest(FOURTH_TS));
    ASSERT_NO_FATAL_FAILURE(ExpectNextFragment(id, initialEnd + third.size(), fourth));
    EXPECT_EQ(RequestCount(THIRD_TS), thirdRequests);
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(id, initialEnd + third.size() + fourth.size()));
    EXPECT_TRUE(plugin_->IsHlsEnd(id));
}

HWTEST_P(HlsReadContractTest, MixedFmp4ReadsAudioVideoBytesOnOneStream, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(RegisterMixedFmp4(false));
    ASSERT_NO_FATAL_FAILURE(OpenHls(true));
    std::vector<StreamInfo> streams;
    ASSERT_EQ(plugin_->GetStreamInfo(streams, true), Status::OK);
    ASSERT_EQ(streams.size(), 1U);
    const auto id = SelectedVideoId();
    ASSERT_EQ(streams.front().type, StreamType::VIDEO);
    ASSERT_EQ(streams.front().streamId, id);
    ASSERT_TRUE(SnifferTest::WaitFor([this] { return RequestCount(FIRST_MIXED_FMP4) > 0; }));

    ASSERT_NO_FATAL_FAILURE(ExpectMixedFmp4Fragments(id));
    EXPECT_GT(RequestCount("hls/video/init.mp4"), 0U);
    EXPECT_GT(RequestCount(SECOND_MIXED_FMP4), 0U);
}

HWTEST_P(HlsReadContractTest, SeparatedTsReadsDistinctAudioAndVideo, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(RegisterManifest(ENTRY, "separated-ts-master.m3u8"));
    ASSERT_NO_FATAL_FAILURE(RegisterManifest(VIDEO_PLAYLIST, "separated-ts-media.m3u8"));
    ASSERT_NO_FATAL_FAILURE(RegisterManifest(AUDIO_PLAYLIST, "separated-ts-media.m3u8"));
    const std::string fixtureDir = HLS_MANIFEST_FIXTURES;
    first_ = LoadFixture(fixtureDir + "separated-ts-video.mpegts");
    const auto audio = LoadFixture(fixtureDir + "separated-ts-audio.mpegts");
    ASSERT_GT(first_.size(), PROBE_BYTES);
    ASSERT_GT(audio.size(), PROBE_BYTES);
    ASSERT_NE(Prefix(first_), Prefix(audio));
    Register(SEPARATED_VIDEO_TS, first_);
    Register(SEPARATED_AUDIO_TS, audio);

    auto selection = std::make_shared<HlsRenditionCallback>(plugin_);
    ASSERT_NO_FATAL_FAILURE(OpenRenditions(selection, false));
    const auto videoId = selection->VideoId();
    const auto audioId = selection->AudioId();
    ASSERT_TRUE(SnifferTest::WaitFor([this] { return RequestCount(SEPARATED_VIDEO_TS) > 0; }));
    ASSERT_TRUE(SnifferTest::WaitFor([this] { return RequestCount(SEPARATED_AUDIO_TS) > 0; }));
    ASSERT_NO_FATAL_FAILURE(ExpectInitialRead(videoId, 0));
    const std::string_view audioView = audio;
    ASSERT_NO_FATAL_FAILURE(ExpectExactRead(audioId, 0, audioView.substr(0, AUDIO_PROBE_BYTES)));
    plugin_->SetDemuxerState(videoId);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(audioId, AUDIO_PROBE_BYTES, audioView.substr(AUDIO_PROBE_BYTES)));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(videoId, PROBE_BYTES, std::string_view(first_).substr(PROBE_BYTES)));
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(audioId, audio.size()));
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(videoId, first_.size()));
    EXPECT_TRUE(plugin_->IsHlsEnd(audioId));
    EXPECT_TRUE(plugin_->IsHlsEnd(videoId));
}

HWTEST_P(HlsReadContractTest, TsByteRangesReadDistinctRegionsOfOneUrl, TestSize.Level1)
{
    auto source = LoadFixture("test_cbr/720_1M/video_1.ts");
    ASSERT_EQ(source.size(), static_cast<size_t>(TS_RANGE_FIRST_SIZE + TS_RANGE_SECOND_SIZE));
    first_ = source.substr(0, TS_RANGE_FIRST_SIZE);
    second_ = source.substr(TS_RANGE_FIRST_SIZE, TS_RANGE_SECOND_SIZE);
    ASSERT_NE(Prefix(first_), Prefix(second_));
    ASSERT_NO_FATAL_FAILURE(RegisterManifest(ENTRY, "ranged-ts.m3u8"));
    Register(SHARED_TS, std::move(source));
    ASSERT_NO_FATAL_FAILURE(OpenHls(false));
    const auto id = SelectedVideoId();

    ASSERT_NO_FATAL_FAILURE(ReadFirstFragment(id, 0));
    ASSERT_NO_FATAL_FAILURE(ExpectNextFragment(id, first_.size(), second_));
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(id, first_.size() + second_.size()));
    EXPECT_TRUE(plugin_->IsHlsEnd(id));
    EXPECT_GT(RequestRangeCount(SHARED_TS, 0, TS_RANGE_FIRST_SIZE), 0U);
    EXPECT_GT(RequestRangeCount(SHARED_TS, TS_RANGE_FIRST_SIZE, TS_RANGE_SECOND_SIZE), 0U);
}

HWTEST_P(HlsReadContractTest, Fmp4RangedInitAndMediaReadFromOneUrl, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(RegisterMixedFmp4(true));
    ASSERT_NO_FATAL_FAILURE(OpenHls(true));
    const auto id = SelectedVideoId();
    ASSERT_TRUE(SnifferTest::WaitFor([this] {
        return RequestRangeCount(SHARED_FMP4, MIXED_FIRST_OFFSET, MIXED_FIRST_SIZE) > 0;
    }));
    ASSERT_NO_FATAL_FAILURE(ExpectMixedFmp4Fragments(id));
    EXPECT_GT(RequestRangeCount(SHARED_FMP4, 0, MIXED_INIT_SIZE), 0U);
    EXPECT_GT(RequestRangeCount(SHARED_FMP4, MIXED_FIRST_OFFSET, MIXED_FIRST_SIZE), 0U);
    const auto secondRequests = RequestRangeCount(SHARED_FMP4, MIXED_SECOND_OFFSET, MIXED_SECOND_SIZE);
    ASSERT_GT(secondRequests, 0U);

    const auto end = init_.size() + first_.size() + init_.size() + second_.size();
    ASSERT_EQ(plugin_->SeekToTime(MIXED_SECOND_SEGMENT_TIME, SeekMode::SEEK_PREVIOUS_SYNC), Status::OK);
    ASSERT_NO_FATAL_FAILURE(ExpectExactRead(id, end, init_));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, end + init_.size(), Prefix(second_)));
    EXPECT_GT(RequestRangeCount(SHARED_FMP4, MIXED_SECOND_OFFSET, MIXED_SECOND_SIZE), secondRequests);
}

INSTANTIATE_TEST_SUITE_P(Backends, HlsReadContractTest, testing::Values(Transport::CURL, Transport::LOADER),
    ReadContractTest::TransportName);
} // namespace OHOS::Media::Plugins::HttpPlugin::ReadContract
