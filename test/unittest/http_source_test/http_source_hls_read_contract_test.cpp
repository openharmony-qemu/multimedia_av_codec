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
#include <string_view>

#include "hls_source_callback.h"
#include "sniffer_test_support.h"

using namespace testing::ext;

namespace OHOS::Media::Plugins::HttpPlugin::ReadContract {
namespace {
constexpr char ENTRY[] = "hls/entry";
constexpr char FIRST_TS[] = "hls/one.ts";
constexpr char SECOND_TS[] = "hls/two.ts";
constexpr char LOW_TS_MANIFEST[] = "hls/low.m3u8";
constexpr char HIGH_TS_MANIFEST[] = "hls/high/index.m3u8";
constexpr char HIGH_FIRST_TS[] = "hls/high/one.ts";
constexpr char HIGH_SECOND_TS[] = "hls/high/two.ts";
constexpr char HIGH_TARGET_TS[] = "hls/high/three.ts";
constexpr char FIRST_CMAF[] = "hls/video/one.cmfv";
constexpr char SECOND_CMAF[] = "hls/video/two.cmfv";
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
constexpr size_t PROBE_BYTES = 4096;
constexpr int64_t NS_PER_SECOND = 1000000000;
constexpr int64_t TS_SECOND_SEGMENT_TIME = 6 * NS_PER_SECOND;
constexpr int64_t CMAF_SECOND_SEGMENT_TIME = 7 * NS_PER_SECOND;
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
        return SnifferTest::WaitFor([&] { return completedDownloads_.load() >= count; });
    }

private:
    std::atomic<size_t> completedDownloads_ {0};
};

class HlsReadContractTest : public ReadContractTest {
protected:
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

    void RegisterCmaf()
    {
        init_ = LoadFixture(std::string(CMAF_FIXTURES) + "init.cmfv");
        first_ = LoadFixture(std::string(CMAF_FIXTURES) + "_000000001.cmfv");
        second_ = LoadFixture(std::string(CMAF_FIXTURES) + "_000000002.cmfv");
        ASSERT_GT(init_.size(), 1U);
        ASSERT_GT(first_.size(), PROBE_BYTES);
        ASSERT_GT(second_.size(), PROBE_BYTES);
        ASSERT_NE(Prefix(first_), Prefix(second_));
        Register(ENTRY, CMAF_MASTER);
        Register("hls/video/index.m3u8", CMAF_MEDIA);
        Register("hls/video/init.cmfv", init_);
        Register(FIRST_CMAF, first_);
        Register(SECOND_CMAF, second_);
    }

    void OpenHls(bool fmp4)
    {
        ASSERT_EQ(Open(ENTRY, {}, true), Status::OK);
        ASSERT_TRUE(plugin_->IsHls());
        ASSERT_GE(SelectedVideoId(), 0);
        ASSERT_TRUE(SnifferTest::WaitFor([&] { return plugin_->IsHlsFmp4() == fmp4; }));
    }

    static std::string_view Prefix(std::string_view bytes)
    {
        return bytes.substr(0, PROBE_BYTES);
    }

    void ExpectInitialRead(int32_t id, uint64_t offset)
    {
        const auto chunk = ReadAvailable(id, offset, PROBE_BYTES);
        ASSERT_EQ(chunk.status, Status::OK);
        ASSERT_EQ(chunk.streamId, id);
        ASSERT_EQ(std::string_view(chunk.bytes), Prefix(first_));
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

INSTANTIATE_TEST_SUITE_P(Backends, HlsReadContractTest, testing::Values(Transport::CURL, Transport::LOADER),
    ReadContractTest::TransportName);
} // namespace OHOS::Media::Plugins::HttpPlugin::ReadContract
