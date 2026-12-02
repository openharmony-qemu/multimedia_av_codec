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

#include <algorithm>
#include <string_view>
#include <utility>

#include "http_source_read_contract_test.h"
#include "sniffer_test_support.h"

using namespace testing::ext;

namespace OHOS::Media::Plugins::HttpPlugin::ReadContract {
namespace {
constexpr int32_t STREAM_ID = 0;
constexpr size_t INITIAL_READ = 257;
constexpr size_t NEXT_READ = 1031;
constexpr size_t SEEK_OFFSET = 64 * 1024;
constexpr size_t TAIL_READ = 173;
constexpr size_t KIB = 1024;
constexpr size_t MIB = 1024 * KIB;
constexpr size_t PRIMARY_FORWARD_OFFSET = 10 * MIB;
constexpr size_t PRIMARY_CONTINUATION_OFFSET = PRIMARY_FORWARD_OFFSET + 4 * KIB;
constexpr size_t BACKWARD_OFFSET = 512 * KIB;
constexpr size_t AUXILIARY_WINDOW_SIZE = 2 * MIB;
constexpr size_t AUXILIARY_HIT_OFFSET = BACKWARD_OFFSET + 4 * KIB;
constexpr size_t MANUAL_SEEK_OFFSET = BACKWARD_OFFSET + 8 * KIB;
constexpr size_t LONG_RESOURCE_SIZE = 12 * MIB;
constexpr size_t HANDOFF_RESOURCE_SIZE = 64 * KIB;
constexpr char MP4_FIXTURE[] = "segment_base/media-video-1.mp4";
constexpr char FORMAL_MP4_FIXTURE[] = "segment_base/media-video-2.mp4";
constexpr char FLV_FIXTURE[] = "h264.flv";
constexpr char TAIL_MOOV_FIXTURE[] = "dewu.mp4";
constexpr char NON_INTERLEAVED_FIXTURE[] = "ROTATE_NONE_ut.mp4";
constexpr char FRONT_MOOV_INTERLEAVED_FIXTURE[] = "delay_v1s.mp4";
constexpr char MEDIA_PATH[] = "media";

struct Mp4Region {
    size_t offset;
    size_t size;
};

// Top-level MP4 box offsets and packet positions measured from the complete deployed files.
constexpr size_t TAIL_MOOV_FILE_SIZE = 67817172;
constexpr Mp4Region TAIL_MOOV {67794184, 22988};
constexpr Mp4Region INTERLEAVED_FIRST_AUDIO {48, 448};
constexpr Mp4Region INTERLEAVED_FIRST_VIDEO {120680, 404410};
constexpr Mp4Region INTERLEAVED_NEXT_AUDIO {24488, 610};
constexpr Mp4Region INTERLEAVED_NEXT_VIDEO {525090, 268207};
constexpr size_t NON_INTERLEAVED_FILE_SIZE = 2867847;
constexpr Mp4Region FRONT_MOOV {24, 1960};
constexpr Mp4Region NON_INTERLEAVED_FIRST_VIDEO {3232, 139371};
constexpr Mp4Region NON_INTERLEAVED_FIRST_AUDIO {2859462, 185};
constexpr Mp4Region NON_INTERLEAVED_NEXT_VIDEO {142603, 164286};
constexpr size_t FRONT_MOOV_INTERLEAVED_FILE_SIZE = 1122151;
constexpr Mp4Region INTERLEAVED_FRONT_MOOV {20, 5997};
constexpr Mp4Region VIDEO_BEFORE_AUDIO_CHUNK {135090, 501};
constexpr Mp4Region FIRST_AUDIO_IN_INTERLEAVED_CHUNK {135591, 249};
constexpr Mp4Region VIDEO_AFTER_AUDIO_CHUNK {142237, 481};
constexpr size_t BOX_TYPE_OFFSET = 4;
constexpr std::string_view MOOV_BOX_TYPE = "moov";
} // namespace

class HttpReadContractTest : public ReadContractTest {
protected:
    void ExpectInitialRead(std::string_view bytes)
    {
        const auto initial = ReadAvailable(STREAM_ID, 0, INITIAL_READ);
        ASSERT_EQ(initial.status, Status::OK);
        ASSERT_EQ(initial.streamId, STREAM_ID);
        ASSERT_EQ(initial.bytes.size(), INITIAL_READ);
        ASSERT_EQ(std::string_view(initial.bytes), bytes.substr(0, INITIAL_READ));
    }

    void OpenResource(const std::string& bytes)
    {
        Register(MEDIA_PATH, bytes);
        ASSERT_EQ(Open(MEDIA_PATH), Status::OK);
        ASSERT_NO_FATAL_FAILURE(ExpectFiniteResource(bytes));
    }

    void ExpectFiniteResource(const std::string& bytes)
    {
        ASSERT_NO_FATAL_FAILURE(ExpectInitialRead(bytes));
        plugin_->SetDemuxerState(STREAM_ID);

        uint64_t length = 0;
        ASSERT_EQ(plugin_->GetSize(length), Status::OK);
        EXPECT_EQ(length, bytes.size());
        ASSERT_EQ(plugin_->GetSeekable(), Seekable::SEEKABLE);
    }

    void SeekAndRead(std::string_view bytes, size_t offset, bool manualSeek = false)
    {
        ASSERT_EQ(plugin_->SeekTo(offset, manualSeek), Status::OK);
        ASSERT_NO_FATAL_FAILURE(ExpectBytes(STREAM_ID, offset, bytes.substr(offset, NEXT_READ)));
    }

    void SeekAndReadMp4Region(std::string_view bytes, const Mp4Region& region)
    {
        SCOPED_TRACE(region.offset);
        ASSERT_LE(region.offset + region.size, bytes.size());
        ASSERT_EQ(plugin_->SeekTo(region.offset, false), Status::OK);
        ASSERT_NO_FATAL_FAILURE(ExpectBytes(STREAM_ID, region.offset, bytes.substr(region.offset, region.size)));
    }

    void ExpectShortTailAndEos(const std::string& bytes)
    {
        const size_t offset = bytes.size() - TAIL_READ;
        ASSERT_EQ(plugin_->SeekTo(offset, true), Status::OK);
        const auto tail = ReadAvailable(STREAM_ID, offset, NEXT_READ);
        ASSERT_EQ(tail.status, Status::OK);
        EXPECT_EQ(tail.streamId, STREAM_ID);
        ASSERT_EQ(tail.bytes.size(), TAIL_READ);
        EXPECT_EQ(tail.bytes, bytes.substr(offset));
        ExpectEndOfStream(STREAM_ID, bytes.size());
    }

    bool WasRequestedAt(size_t offset) const
    {
        const auto requestedOffsets = RequestOffsets(MEDIA_PATH);
        return std::find(requestedOffsets.begin(), requestedOffsets.end(), static_cast<int64_t>(offset)) !=
            requestedOffsets.end();
    }

    bool RequestedAuxiliaryRange() const
    {
        const auto requests = HttpRequests(MEDIA_PATH);
        const auto header = "\r\nRange: bytes=" + std::to_string(BACKWARD_OFFSET) + "-" +
            std::to_string(BACKWARD_OFFSET + AUXILIARY_WINDOW_SIZE - 1) + "\r\n";
        return std::any_of(requests.begin(), requests.end(), [&header](const std::string& request) {
            return request.find(header) != std::string::npos;
        });
    }
};

HWTEST_P(HttpReadContractTest, ReadOffsetDoesNotRepositionWithoutSeek, TestSize.Level1)
{
    const auto bytes = LoadFixture(MP4_FIXTURE);
    ASSERT_GE(bytes.size(), SEEK_OFFSET + NEXT_READ);
    ASSERT_NO_FATAL_FAILURE(OpenResource(bytes));

    const auto next = ReadAvailable(STREAM_ID, SEEK_OFFSET, NEXT_READ);
    ASSERT_EQ(next.status, Status::OK);
    EXPECT_EQ(next.streamId, STREAM_ID);
    ASSERT_FALSE(next.bytes.empty());
    ASSERT_LE(next.bytes.size(), NEXT_READ);
    EXPECT_EQ(next.bytes, bytes.substr(INITIAL_READ, next.bytes.size()));

    SeekAndRead(bytes, SEEK_OFFSET, true);
}

HWTEST_P(HttpReadContractTest, RejectedSeekKeepsReadPosition, TestSize.Level1)
{
    const auto bytes = LoadFixture(MP4_FIXTURE);
    ASSERT_GE(bytes.size(), INITIAL_READ + NEXT_READ);
    ASSERT_NO_FATAL_FAILURE(OpenResource(bytes));

    EXPECT_EQ(plugin_->SeekTo(bytes.size() + 1, true), Status::ERROR_INVALID_PARAMETER);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(STREAM_ID, INITIAL_READ, std::string_view(bytes).substr(INITIAL_READ,
        NEXT_READ)));
}

HWTEST_P(HttpReadContractTest, FiniteHttpSeekReturnsShortTailAndEos, TestSize.Level1)
{
    const auto bytes = LoadFixture(MP4_FIXTURE);
    ASSERT_GT(bytes.size(), INITIAL_READ + TAIL_READ);
    ASSERT_NO_FATAL_FAILURE(OpenResource(bytes));

    ExpectShortTailAndEos(bytes);
}

HWTEST_P(HttpReadContractTest, FiniteFlvWithoutFileSuffixSupportsByteSeekAndEos, TestSize.Level1)
{
    const auto bytes = LoadFixture(FLV_FIXTURE);
    ASSERT_GT(bytes.size(), INITIAL_READ + TAIL_READ);
    ASSERT_EQ(bytes.substr(0, 3), "FLV");
    Register(MEDIA_PATH, bytes);
    ASSERT_EQ(Open(MEDIA_PATH), Status::OK);
    ASSERT_EQ(plugin_->SetReadBlockingFlag(true), Status::OK);
    ASSERT_NO_FATAL_FAILURE(ExpectFiniteResource(bytes));

    EXPECT_FALSE(plugin_->IsFlvLive());

    // Wait for queued data so the paused read exercises the ring-buffer gate rather than starvation.
    ASSERT_TRUE(SnifferTest::WaitFor([this] {
        PlaybackInfo info {};
        return plugin_->GetPlaybackInfo(info) == Status::OK && info.bufferDuration > 0;
    }));
    ASSERT_EQ(plugin_->SetReadBlockingFlag(false), Status::OK);
    const auto paused = ReadOnce(STREAM_ID, INITIAL_READ, 1);
    EXPECT_EQ(paused.status, Status::OK);
    EXPECT_EQ(paused.streamId, STREAM_ID);
    EXPECT_TRUE(paused.bytes.empty());
    ASSERT_EQ(plugin_->SetReadBlockingFlag(true), Status::OK);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(STREAM_ID, INITIAL_READ, std::string_view(bytes).substr(INITIAL_READ,
        NEXT_READ)));

    ExpectShortTailAndEos(bytes);
}

HWTEST_P(HttpReadContractTest, SnifferHandoffReadsOnlyFormalResponse, TestSize.Level1)
{
    auto probe = LoadFixture(MP4_FIXTURE).substr(0, HANDOFF_RESOURCE_SIZE);
    const auto formal = LoadFixture(FORMAL_MP4_FIXTURE).substr(0, HANDOFF_RESOURCE_SIZE);
    ASSERT_EQ(probe.size(), HANDOFF_RESOURCE_SIZE);
    ASSERT_EQ(formal.size(), HANDOFF_RESOURCE_SIZE);
    ASSERT_NE(probe.substr(0, INITIAL_READ), formal.substr(0, INITIAL_READ));

    MediaAVCodec::HttpServerDemo::Response response;
    response.content = std::move(probe);
    response.subsequentContent = formal;
    Register(MEDIA_PATH, std::move(response));
    ASSERT_EQ(Open(MEDIA_PATH), Status::OK);
    ASSERT_NO_FATAL_FAILURE(ExpectInitialRead(formal));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(STREAM_ID, INITIAL_READ, std::string_view(formal).substr(INITIAL_READ)));
    ExpectEndOfStream(STREAM_ID, formal.size());

    const auto offsets = RequestOffsets(MEDIA_PATH);
    ASSERT_GE(offsets.size(), 2u);
    EXPECT_EQ(offsets[0], 0);
    EXPECT_EQ(offsets[1], 0);
}

HWTEST_P(HttpReadContractTest, BackwardSeekAndManualResetReadCorrectRegions, TestSize.Level1)
{
    const auto bytes = LoadFixture(TAIL_MOOV_FIXTURE).substr(0, LONG_RESOURCE_SIZE);
    ASSERT_EQ(bytes.size(), LONG_RESOURCE_SIZE);
    ASSERT_NO_FATAL_FAILURE(OpenResource(bytes));

    // Move the main download beyond its maximum 4 MiB cache before seeking back into an uncached region.
    ASSERT_NO_FATAL_FAILURE(SeekAndRead(bytes, PRIMARY_FORWARD_OFFSET));
    ASSERT_TRUE(WasRequestedAt(PRIMARY_FORWARD_OFFSET));
    ASSERT_NO_FATAL_FAILURE(SeekAndRead(bytes, BACKWARD_OFFSET));
    ASSERT_TRUE(WasRequestedAt(BACKWARD_OFFSET));
    EXPECT_EQ(RequestedAuxiliaryRange(), GetParam() == Transport::CURL);

    // The Curl auxiliary prefill covers this nearby address. A Loader source serves it through the main path.
    ASSERT_NO_FATAL_FAILURE(SeekAndRead(bytes, AUXILIARY_HIT_OFFSET));
    if (GetParam() == Transport::CURL) {
        EXPECT_FALSE(WasRequestedAt(AUXILIARY_HIT_OFFSET));
    }

    // The auxiliary download leaves the Curl main range in place. The Loader main range had to move.
    ASSERT_NO_FATAL_FAILURE(SeekAndRead(bytes, PRIMARY_CONTINUATION_OFFSET));
    EXPECT_EQ(WasRequestedAt(PRIMARY_CONTINUATION_OFFSET), GetParam() == Transport::LOADER);

    // The manual target is already cached by the auxiliary link, but a manual seek resets dual mode.
    ASSERT_NO_FATAL_FAILURE(SeekAndRead(bytes, MANUAL_SEEK_OFFSET, true));
    EXPECT_TRUE(WasRequestedAt(MANUAL_SEEK_OFFSET));
}

HWTEST_P(HttpReadContractTest, TailMoovInterleavedMp4ReadsActualBoxAndSampleOffsets, TestSize.Level1)
{
    const auto bytes = LoadFixture(TAIL_MOOV_FIXTURE);
    ASSERT_EQ(bytes.size(), TAIL_MOOV_FILE_SIZE);
    ASSERT_EQ(std::string_view(bytes).substr(TAIL_MOOV.offset + BOX_TYPE_OFFSET, MOOV_BOX_TYPE.size()), MOOV_BOX_TYPE);
    ASSERT_NO_FATAL_FAILURE(OpenResource(bytes));

    ASSERT_NO_FATAL_FAILURE(SeekAndReadMp4Region(bytes, TAIL_MOOV));
    EXPECT_TRUE(WasRequestedAt(TAIL_MOOV.offset));

    ASSERT_NO_FATAL_FAILURE(SeekAndReadMp4Region(bytes, INTERLEAVED_FIRST_AUDIO));
    EXPECT_TRUE(WasRequestedAt(INTERLEAVED_FIRST_AUDIO.offset));
    ASSERT_NO_FATAL_FAILURE(SeekAndReadMp4Region(bytes, INTERLEAVED_FIRST_VIDEO));
    ASSERT_NO_FATAL_FAILURE(SeekAndReadMp4Region(bytes, INTERLEAVED_NEXT_AUDIO));
    ASSERT_NO_FATAL_FAILURE(SeekAndReadMp4Region(bytes, INTERLEAVED_NEXT_VIDEO));
}

HWTEST_P(HttpReadContractTest, FrontMoovNonInterleavedMp4ReusesCachedTrackOffsets, TestSize.Level1)
{
    const auto bytes = LoadFixture(NON_INTERLEAVED_FIXTURE);
    ASSERT_EQ(bytes.size(), NON_INTERLEAVED_FILE_SIZE);
    ASSERT_EQ(std::string_view(bytes).substr(FRONT_MOOV.offset + BOX_TYPE_OFFSET, MOOV_BOX_TYPE.size()), MOOV_BOX_TYPE);
    ASSERT_NO_FATAL_FAILURE(OpenResource(bytes));

    // Wait for the entire small file to be cached so both backends take the same warm seek path.
    ASSERT_TRUE(SnifferTest::WaitFor([this] {
        PlaybackInfo info {};
        return plugin_->GetPlaybackInfo(info) == Status::OK && !info.isDownloading;
    }));
    const auto offsetsBeforeSeek = RequestOffsets(MEDIA_PATH);
    ASSERT_FALSE(offsetsBeforeSeek.empty());

    ASSERT_NO_FATAL_FAILURE(SeekAndReadMp4Region(bytes, FRONT_MOOV));
    ASSERT_NO_FATAL_FAILURE(SeekAndReadMp4Region(bytes, NON_INTERLEAVED_FIRST_VIDEO));
    ASSERT_NO_FATAL_FAILURE(SeekAndReadMp4Region(bytes, NON_INTERLEAVED_FIRST_AUDIO));
    ASSERT_NO_FATAL_FAILURE(SeekAndReadMp4Region(bytes, NON_INTERLEAVED_NEXT_VIDEO));
    EXPECT_EQ(RequestOffsets(MEDIA_PATH), offsetsBeforeSeek);
}

HWTEST_P(HttpReadContractTest, FrontMoovInterleavedMp4ReusesCachedTrackOffsets, TestSize.Level1)
{
    const auto bytes = LoadFixture(FRONT_MOOV_INTERLEAVED_FIXTURE);
    ASSERT_EQ(bytes.size(), FRONT_MOOV_INTERLEAVED_FILE_SIZE);
    const auto moovType = INTERLEAVED_FRONT_MOOV.offset + BOX_TYPE_OFFSET;
    ASSERT_EQ(std::string_view(bytes).substr(moovType, MOOV_BOX_TYPE.size()), MOOV_BOX_TYPE);
    ASSERT_NO_FATAL_FAILURE(OpenResource(bytes));

    ASSERT_TRUE(SnifferTest::WaitFor([this] {
        PlaybackInfo info {};
        return plugin_->GetPlaybackInfo(info) == Status::OK && !info.isDownloading;
    }));
    const auto offsetsBeforeSeek = RequestOffsets(MEDIA_PATH);
    ASSERT_FALSE(offsetsBeforeSeek.empty());

    ASSERT_NO_FATAL_FAILURE(SeekAndReadMp4Region(bytes, INTERLEAVED_FRONT_MOOV));
    // Visit the actual video and audio sample positions in a different order from storage.
    ASSERT_NO_FATAL_FAILURE(SeekAndReadMp4Region(bytes, VIDEO_BEFORE_AUDIO_CHUNK));
    ASSERT_NO_FATAL_FAILURE(SeekAndReadMp4Region(bytes, VIDEO_AFTER_AUDIO_CHUNK));
    ASSERT_NO_FATAL_FAILURE(SeekAndReadMp4Region(bytes, FIRST_AUDIO_IN_INTERLEAVED_CHUNK));
    EXPECT_EQ(RequestOffsets(MEDIA_PATH), offsetsBeforeSeek);
}

INSTANTIATE_TEST_SUITE_P(Backends, HttpReadContractTest, testing::Values(Transport::CURL, Transport::LOADER),
    ReadContractTest::TransportName);
} // namespace OHOS::Media::Plugins::HttpPlugin::ReadContract
