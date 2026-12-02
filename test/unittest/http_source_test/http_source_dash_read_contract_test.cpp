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
#include <array>
#include <string_view>

#include "http_source_read_contract_test.h"
#include "sniffer_test_support.h"

using namespace testing::ext;

namespace OHOS::Media::Plugins::HttpPlugin::ReadContract {
namespace {
constexpr char VIDEO_FIXTURE[] = "segment_base/media-video-1.mp4";
constexpr char SECOND_VIDEO_FIXTURE[] = "segment_base/media-video-2.mp4";
constexpr char AUDIO_FIXTURE[] = "segment_base/media-audio-und-mp4a.mp4";
constexpr char DASH_MIME[] = "application/dash+xml";
constexpr char MANIFEST[] = "dash/manifest.mpd";
constexpr char INIT_PATH[] = "dash/init.mp4";
constexpr char SEGMENT_BASE_PATH[] = "dash/whole.mp4";
constexpr char SECOND_TARGET_PATH[] = "dash/second/seg-2.m4s";
constexpr size_t INIT_LENGTH = 3312;
constexpr size_t SIDX_END = 3716;
constexpr size_t FIRST_SEGMENT_LENGTH = 89968;
constexpr size_t SECOND_SEGMENT_LENGTH = 132441;
constexpr size_t THIRD_SEGMENT_LENGTH = 154974;
constexpr size_t FOURTH_SEGMENT_LENGTH = 126395;
constexpr size_t SECOND_VIDEO_INIT_LENGTH = 3273;
constexpr size_t SECOND_VIDEO_SIDX_END = 3677;
constexpr size_t SECOND_VIDEO_FIRST_SEGMENT_LENGTH = 149657;
constexpr size_t SECOND_VIDEO_SECOND_SEGMENT_LENGTH = 212265;
constexpr size_t AUDIO_INIT_LENGTH = 662;
constexpr size_t AUDIO_SIDX_END = 1066;
constexpr size_t AUDIO_SEGMENT_LENGTH = 72664;
constexpr size_t SAMPLE_LENGTH = 1024;
constexpr int64_t SEEK_TO_SECOND_NS = 2500000000;
constexpr int64_t SEEK_TO_THIRD_NS = 4500000000;
constexpr uint64_t NONCURRENT_READ_OFFSET = 1000000;
constexpr uint32_t FIRST_PERIOD_BITRATE = 535988;
constexpr uint32_t SECOND_PERIOD_BITRATE = 797947;

// Sample boundaries from the SIDX at source offsets 3312 through 3715.
constexpr std::array<size_t, 4> MEDIA_BOUNDARIES = {
    SIDX_END,
    SIDX_END + FIRST_SEGMENT_LENGTH,
    SIDX_END + FIRST_SEGMENT_LENGTH + SECOND_SEGMENT_LENGTH,
    SIDX_END + FIRST_SEGMENT_LENGTH + SECOND_SEGMENT_LENGTH + THIRD_SEGMENT_LENGTH,
};

constexpr std::array<const char*, 3> NUMBER_SEGMENT_PATHS = {
    "dash/seg-1.m4s", "dash/seg-2.m4s", "dash/seg-3.m4s",
};
constexpr std::array<const char*, 3> TIMELINE_SEGMENT_PATHS = {
    "dash/time-0.m4s", "dash/time-2000.m4s", "dash/time-4000.m4s",
};

constexpr char SEGMENT_LIST_MPD[] = R"xml(
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" minBufferTime="PT1S" mediaPresentationDuration="PT6S">
  <Period duration="PT6S">
    <AdaptationSet mimeType="video/mp4">
      <Representation id="video" bandwidth="535988" codecs="hev1.1.6.L90.90" width="854" height="480">
        <SegmentList timescale="1000" duration="2000">
          <Initialization sourceURL="init.mp4"/>
          <SegmentURL media="seg-1.m4s"/>
          <SegmentURL media="seg-2.m4s"/>
          <SegmentURL media="seg-3.m4s"/>
        </SegmentList>
      </Representation>
    </AdaptationSet>
  </Period>
</MPD>
)xml";

constexpr char DURATION_MPD[] = R"xml(
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" minBufferTime="PT1S" mediaPresentationDuration="PT6S">
  <Period duration="PT6S">
    <AdaptationSet mimeType="video/mp4">
      <Representation id="video" bandwidth="535988" codecs="hev1.1.6.L90.90" width="854" height="480">
        <SegmentTemplate timescale="1000" duration="2000" startNumber="1"
            initialization="init.mp4" media="seg-$Number$.m4s"/>
      </Representation>
    </AdaptationSet>
  </Period>
</MPD>
)xml";

constexpr char TIMELINE_MPD[] = R"xml(
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" minBufferTime="PT1S" mediaPresentationDuration="PT6S">
  <Period start="PT0S" duration="PT6S">
    <AdaptationSet mimeType="video/mp4">
      <Representation id="video" bandwidth="535988" codecs="hev1.1.6.L90.90" width="854" height="480">
        <SegmentTemplate timescale="1000" startNumber="1" initialization="init.mp4" media="time-$Time$.m4s">
          <SegmentTimeline>
            <S t="0" d="2000" r="-1"/>
            <S t="4000" d="2000" r="-1"/>
          </SegmentTimeline>
        </SegmentTemplate>
      </Representation>
    </AdaptationSet>
  </Period>
</MPD>
)xml";

constexpr char SEGMENT_BASE_MPD[] = R"xml(
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" profiles="urn:mpeg:dash:profile:isoff-on-demand:2011"
    type="static" minBufferTime="PT1S" mediaPresentationDuration="PT61S">
  <Period duration="PT61S">
    <AdaptationSet mimeType="video/mp4">
      <Representation id="video" bandwidth="535988" codecs="hev1.1.6.L90.90" width="854" height="480">
        <BaseURL>whole.mp4</BaseURL>
        <SegmentBase indexRange="3312-3715">
          <Initialization range="0-3311"/>
        </SegmentBase>
      </Representation>
    </AdaptationSet>
  </Period>
</MPD>
)xml";

constexpr char PERIODS_MPD[] = R"xml(
<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" minBufferTime="PT1S" mediaPresentationDuration="PT6S">
  <Period id="start" start="PT0S" duration="PT2S">
    <AdaptationSet mimeType="video/mp4">
      <Representation id="video-first" bandwidth="535988" codecs="hev1.1.6.L90.90" width="854" height="480">
        <SegmentTemplate timescale="1000" duration="2000" startNumber="1"
            initialization="first/init.mp4" media="first/seg-$Number$.m4s"/>
      </Representation>
    </AdaptationSet>
  </Period>
  <Period id="next" start="PT2S" duration="PT4S">
    <AdaptationSet mimeType="video/mp4">
      <Representation id="video-second" bandwidth="797947" codecs="hev1.1.6.L93.90" width="1280" height="720">
        <SegmentTemplate timescale="1000" duration="2000" startNumber="1"
            initialization="second/init.mp4" media="second/seg-$Number$.m4s"/>
      </Representation>
    </AdaptationSet>
  </Period>
</MPD>
)xml";
} // namespace

class DashReadContractTest : public ReadContractTest {
protected:
    void LoadVideo()
    {
        video_ = LoadFixture(VIDEO_FIXTURE);
        ASSERT_GE(video_.size(), MEDIA_BOUNDARIES.back());
    }

    void RegisterSegments(const std::array<const char*, 3>& paths)
    {
        Register(INIT_PATH, std::string(Init()));
        for (size_t i = 0; i < paths.size(); ++i) {
            Register(paths[i], std::string(Media(i)));
        }
    }

    Status OpenDash(std::string_view manifest)
    {
        Register(MANIFEST, std::string(manifest));
        const auto status = Open(MANIFEST, DASH_MIME, true);
        if (status != Status::OK) {
            return status;
        }
        return plugin_->GetSeekable() == Seekable::SEEKABLE ? Status::OK : Status::ERROR_INVALID_OPERATION;
    }

    int32_t VideoStreamId(uint32_t bitrate = FIRST_PERIOD_BITRATE)
    {
        std::vector<StreamInfo> streams;
        EXPECT_EQ(plugin_->GetStreamInfo(streams, true), Status::OK);
        const auto stream = std::find_if(streams.begin(), streams.end(), [bitrate](const auto& info) {
            return info.type == StreamType::VIDEO && info.bitRate == bitrate;
        });
        return stream == streams.end() ? -1 : stream->streamId;
    }

    std::string_view Init() const
    {
        return std::string_view(video_).substr(0, INIT_LENGTH);
    }

    std::string_view Media(size_t index) const
    {
        return std::string_view(video_).substr(MEDIA_BOUNDARIES[index],
            MEDIA_BOUNDARIES[index + 1] - MEDIA_BOUNDARIES[index]);
    }

    std::string video_;
};

HWTEST_P(DashReadContractTest, SegmentListReadsSequentially, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(LoadVideo());
    RegisterSegments(NUMBER_SEGMENT_PATHS);
    ASSERT_EQ(OpenDash(SEGMENT_LIST_MPD), Status::OK);
    const int32_t id = VideoStreamId();
    ASSERT_GE(id, 0);

    // The third request confirms that the init and first two media segments have arrived.
    ASSERT_TRUE(SnifferTest::WaitFor([this] { return RequestCount(NUMBER_SEGMENT_PATHS.back()) > 0; }));
    const auto initPrefix = ReadAvailable(id, 0, SAMPLE_LENGTH);
    ASSERT_EQ(initPrefix.status, Status::OK);
    ASSERT_EQ(initPrefix.streamId, id);
    ASSERT_TRUE(initPrefix.bytes == Init().substr(0, SAMPLE_LENGTH));
    const auto initTail = ReadAvailable(id, SAMPLE_LENGTH, INIT_LENGTH);
    ASSERT_EQ(initTail.status, Status::OK);
    ASSERT_EQ(initTail.streamId, id);
    ASSERT_TRUE(initTail.bytes == Init().substr(SAMPLE_LENGTH));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, NONCURRENT_READ_OFFSET, Media(0)));
    plugin_->SetDemuxerState(id);

    const auto media = ReadAvailable(id, 0, Media(1).size() + SAMPLE_LENGTH);
    ASSERT_EQ(media.status, Status::OK);
    ASSERT_EQ(media.streamId, id);
    ASSERT_TRUE(media.bytes == Media(1));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, Media(2)));
    ExpectEndOfStream(id, 0);
    for (const auto* path : NUMBER_SEGMENT_PATHS) {
        EXPECT_GT(RequestCount(path), 0u) << path;
    }
}

HWTEST_P(DashReadContractTest, SegmentListWithoutInitializationReadsMediaDirectly, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(LoadVideo());
    Register(NUMBER_SEGMENT_PATHS[0], std::string(Media(0)));
    Register(NUMBER_SEGMENT_PATHS[1], std::string(Media(1)));
    const auto manifest = LoadFixture("http_source_read/dash/segment-list-without-init.mpd");
    ASSERT_FALSE(manifest.empty());
    ASSERT_EQ(OpenDash(manifest), Status::OK);
    const int32_t id = VideoStreamId();
    ASSERT_GE(id, 0);

    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, Media(0)));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, Media(0).size(), Media(1)));
    ExpectEndOfStream(id, Media(0).size() + Media(1).size());
    EXPECT_GT(RequestCount(NUMBER_SEGMENT_PATHS[0]), 0u);
    EXPECT_GT(RequestCount(NUMBER_SEGMENT_PATHS[1]), 0u);
    EXPECT_EQ(RequestCount(INIT_PATH), 0u);
}

HWTEST_P(DashReadContractTest, SegmentListRangesReadAndSeekWithinSharedResource, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(LoadVideo());
    Register(SEGMENT_BASE_PATH, video_);
    const auto manifest = LoadFixture("http_source_read/dash/segment-list-ranges.mpd");
    ASSERT_FALSE(manifest.empty());
    ASSERT_EQ(OpenDash(manifest), Status::OK);
    const int32_t id = VideoStreamId();
    ASSERT_GE(id, 0);

    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, Init()));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, Init().size(), Media(0)));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, Init().size() + Media(0).size(), Media(1)));
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(id, Init().size() + Media(0).size() + Media(1).size()));
    EXPECT_GT(RequestRangeCount(SEGMENT_BASE_PATH, 0, INIT_LENGTH), 0u);
    EXPECT_GT(RequestRangeCount(SEGMENT_BASE_PATH, SIDX_END, FIRST_SEGMENT_LENGTH), 0u);
    constexpr int64_t targetStart = MEDIA_BOUNDARIES[1];
    const auto targetRequests = RequestRangeCount(SEGMENT_BASE_PATH, targetStart, SECOND_SEGMENT_LENGTH);
    ASSERT_GT(targetRequests, 0u);

    ASSERT_EQ(plugin_->SeekToTime(SEEK_TO_SECOND_NS, SeekMode::SEEK_PREVIOUS_SYNC), Status::OK);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, Init()));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, Init().size(), Media(1)));
    ExpectEndOfStream(id, Init().size() + Media(1).size());
    EXPECT_GT(RequestRangeCount(SEGMENT_BASE_PATH, targetStart, SECOND_SEGMENT_LENGTH), targetRequests);
}

HWTEST_P(DashReadContractTest, SegmentListTimelineSeeksByExplicitDurations, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(LoadVideo());
    ASSERT_GE(video_.size(), MEDIA_BOUNDARIES.back() + FOURTH_SEGMENT_LENGTH);
    const std::string_view video(video_);
    // The second URL spans two consecutive 2-second fragments from the SIDX.
    const std::array<std::string_view, 3> segments = {
        Media(0),
        video.substr(MEDIA_BOUNDARIES[1], SECOND_SEGMENT_LENGTH + THIRD_SEGMENT_LENGTH),
        video.substr(MEDIA_BOUNDARIES.back(), FOURTH_SEGMENT_LENGTH),
    };
    Register(INIT_PATH, std::string(Init()));
    for (size_t i = 0; i < segments.size(); ++i) {
        Register(NUMBER_SEGMENT_PATHS[i], std::string(segments[i]));
    }
    const auto manifest = LoadFixture("http_source_read/dash/segment-list-timeline.mpd");
    ASSERT_FALSE(manifest.empty());
    ASSERT_EQ(OpenDash(manifest), Status::OK);
    const int32_t id = VideoStreamId();
    ASSERT_GE(id, 0);

    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, Init()));
    uint64_t offset = Init().size();
    for (size_t i = 0; i < segments.size(); ++i) {
        SCOPED_TRACE(NUMBER_SEGMENT_PATHS[i]);
        ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, offset, segments[i]));
        EXPECT_GT(RequestCount(NUMBER_SEGMENT_PATHS[i]), 0u);
        offset += segments[i].size();
    }
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(id, offset));

    constexpr int64_t secondSeekNs = 4500000000;
    constexpr int64_t thirdSeekNs = 6500000000;
    ASSERT_EQ(plugin_->SeekToTime(secondSeekNs, SeekMode::SEEK_PREVIOUS_SYNC), Status::OK);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, Init()));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, Init().size(), segments[1]));
    ASSERT_EQ(plugin_->SeekToTime(thirdSeekNs, SeekMode::SEEK_PREVIOUS_SYNC), Status::OK);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, Init()));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, Init().size(), segments[2]));
    ExpectEndOfStream(id, Init().size() + segments[2].size());
}

HWTEST_P(DashReadContractTest, BaseUrlWithoutInitializationReadsWholeResource, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(LoadVideo());
    Register(SEGMENT_BASE_PATH, video_);
    const auto manifest = LoadFixture("http_source_read/dash/base-url-without-init.mpd");
    ASSERT_FALSE(manifest.empty());
    ASSERT_EQ(OpenDash(manifest), Status::OK);
    const int32_t id = VideoStreamId();
    ASSERT_GE(id, 0);

    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, video_));
    ExpectEndOfStream(id, video_.size());
    EXPECT_GT(RequestCount(SEGMENT_BASE_PATH), 0u);
    EXPECT_EQ(RequestCount(INIT_PATH), 0u);
}

HWTEST_P(DashReadContractTest, AudioOnlyReadsAndSeeksWithoutVideo, TestSize.Level1)
{
    const auto audio = LoadFixture(AUDIO_FIXTURE);
    ASSERT_GE(audio.size(), AUDIO_SIDX_END + NUMBER_SEGMENT_PATHS.size() * AUDIO_SEGMENT_LENGTH);
    const auto init = std::string_view(audio).substr(0, AUDIO_INIT_LENGTH);
    Register(INIT_PATH, std::string(init));
    // The first three SIDX references have equal size and duration (96256 ticks at 48000 Hz).
    for (size_t i = 0; i < NUMBER_SEGMENT_PATHS.size(); ++i) {
        const auto segment = std::string_view(audio).substr(AUDIO_SIDX_END + i * AUDIO_SEGMENT_LENGTH,
            AUDIO_SEGMENT_LENGTH);
        Register(NUMBER_SEGMENT_PATHS[i], std::string(segment));
    }
    const auto manifest = LoadFixture("http_source_read/dash/audio-only.mpd");
    ASSERT_FALSE(manifest.empty());
    ASSERT_EQ(OpenDash(manifest), Status::OK);
    std::vector<StreamInfo> streams;
    ASSERT_EQ(plugin_->GetStreamInfo(streams, true), Status::OK);
    ASSERT_EQ(streams.size(), 1u);
    ASSERT_EQ(streams.front().type, StreamType::AUDIO);
    const int32_t id = streams.front().streamId;
    ASSERT_GE(id, 0);

    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, init));
    const auto first = std::string_view(audio).substr(AUDIO_SIDX_END, AUDIO_SEGMENT_LENGTH);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, init.size(), first));
    ASSERT_EQ(plugin_->SeekToTime(SEEK_TO_SECOND_NS, SeekMode::SEEK_PREVIOUS_SYNC), Status::OK);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, init));
    const auto second = std::string_view(audio).substr(AUDIO_SIDX_END + AUDIO_SEGMENT_LENGTH, AUDIO_SEGMENT_LENGTH);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, init.size(), second));
    EXPECT_GT(RequestCount(NUMBER_SEGMENT_PATHS[1]), 0u);
}

HWTEST_P(DashReadContractTest, DurationTemplateSeekReplaysBufferedSegment, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(LoadVideo());
    RegisterSegments(NUMBER_SEGMENT_PATHS);
    ASSERT_EQ(OpenDash(DURATION_MPD), Status::OK);
    const int32_t id = VideoStreamId();
    ASSERT_GE(id, 0);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, Init()));
    // DASH starts the third download after the second segment has been buffered.
    ASSERT_TRUE(SnifferTest::WaitFor([this] { return RequestCount(NUMBER_SEGMENT_PATHS.back()) > 0; }));
    const auto requests = RequestCount(NUMBER_SEGMENT_PATHS[1]);
    ASSERT_GT(requests, 0u);

    ASSERT_EQ(plugin_->SeekToTime(SEEK_TO_SECOND_NS, SeekMode::SEEK_PREVIOUS_SYNC), Status::OK);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, Init()));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, Init().size(), Media(1).substr(0, SAMPLE_LENGTH)));
    EXPECT_EQ(RequestCount(NUMBER_SEGMENT_PATHS[1]), requests);
}

HWTEST_P(DashReadContractTest, TimelineRepeatResolvesTimeUrlsAndSeeksInNanoseconds, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(LoadVideo());
    RegisterSegments(TIMELINE_SEGMENT_PATHS);
    ASSERT_EQ(OpenDash(TIMELINE_MPD), Status::OK);
    const int32_t id = VideoStreamId();
    ASSERT_GE(id, 0);

    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, Init()));
    uint64_t offset = Init().size();
    for (size_t i = 0; i < TIMELINE_SEGMENT_PATHS.size(); ++i) {
        SCOPED_TRACE(TIMELINE_SEGMENT_PATHS[i]);
        ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, offset, Media(i)));
        EXPECT_GT(RequestCount(TIMELINE_SEGMENT_PATHS[i]), 0u);
        offset += Media(i).size();
    }
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(id, offset));

    ASSERT_EQ(plugin_->SeekToTime(SEEK_TO_THIRD_NS, SeekMode::SEEK_PREVIOUS_SYNC), Status::OK);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, Init()));
    ExpectBytes(id, Init().size(), Media(2).substr(0, SAMPLE_LENGTH));
}

HWTEST_P(DashReadContractTest, SegmentBaseReturnsInitAndIndexedMediaRanges, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(LoadVideo());
    Register(SEGMENT_BASE_PATH, video_);
    ASSERT_EQ(OpenDash(SEGMENT_BASE_MPD), Status::OK);
    const int32_t id = VideoStreamId();
    ASSERT_GE(id, 0);

    // DASH downloads the initialization and its adjacent SIDX in one initial range.
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, std::string_view(video_).substr(0, SIDX_END)));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, SIDX_END, Media(0)));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, MEDIA_BOUNDARIES[1], Media(1).substr(0, SAMPLE_LENGTH)));
    const auto offsets = RequestOffsets(SEGMENT_BASE_PATH);
    EXPECT_NE(std::find(offsets.begin(), offsets.end(), 0), offsets.end());
    EXPECT_NE(std::find(offsets.begin(), offsets.end(), static_cast<int64_t>(MEDIA_BOUNDARIES[0])), offsets.end());
    EXPECT_NE(std::find(offsets.begin(), offsets.end(), static_cast<int64_t>(MEDIA_BOUNDARIES[1])), offsets.end());
}

HWTEST_P(DashReadContractTest, SegmentBaseSeparateInitializationAndIndexReadAfterSeek, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(LoadVideo());
    Register(SEGMENT_BASE_PATH, video_);
    Register(INIT_PATH, std::string(Init()));
    const auto manifest = LoadFixture("http_source_read/dash/segment-base-separate-init.mpd");
    ASSERT_FALSE(manifest.empty());
    ASSERT_EQ(OpenDash(manifest), Status::OK);
    const int32_t id = VideoStreamId();
    ASSERT_GE(id, 0);

    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, Init()));
    uint64_t offset = Init().size();
    for (size_t i = 0; i + 1 < MEDIA_BOUNDARIES.size(); ++i) {
        SCOPED_TRACE(i);
        ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, offset, Media(i)));
        offset += Media(i).size();
    }
    EXPECT_GT(RequestCount(INIT_PATH), 0u);
    EXPECT_GT(RequestRangeCount(SEGMENT_BASE_PATH, INIT_LENGTH, SIDX_END - INIT_LENGTH), 0u);
    EXPECT_EQ(RequestRangeCount(SEGMENT_BASE_PATH, 0, SIDX_END), 0u);
    EXPECT_GT(RequestRangeCount(SEGMENT_BASE_PATH, SIDX_END, FIRST_SEGMENT_LENGTH), 0u);
    EXPECT_GT(RequestRangeCount(SEGMENT_BASE_PATH, MEDIA_BOUNDARIES[1], SECOND_SEGMENT_LENGTH), 0u);
    constexpr int64_t targetStart = MEDIA_BOUNDARIES[2];
    const auto targetRequests = RequestRangeCount(SEGMENT_BASE_PATH, targetStart, THIRD_SEGMENT_LENGTH);
    ASSERT_GT(targetRequests, 0u);

    ASSERT_EQ(plugin_->SeekToTime(SEEK_TO_THIRD_NS, SeekMode::SEEK_PREVIOUS_SYNC), Status::OK);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, 0, Init()));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, Init().size(), Media(2)));
    EXPECT_GT(RequestRangeCount(SEGMENT_BASE_PATH, targetStart, THIRD_SEGMENT_LENGTH), targetRequests);
}

HWTEST_P(DashReadContractTest, PeriodEndSignalsNewStreamBeforeItsBytes, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(LoadVideo());
    const auto secondVideo = LoadFixture(SECOND_VIDEO_FIXTURE);
    constexpr size_t secondMediaOffset = SECOND_VIDEO_SIDX_END + SECOND_VIDEO_FIRST_SEGMENT_LENGTH;
    ASSERT_GE(secondVideo.size(), secondMediaOffset + SECOND_VIDEO_SECOND_SEGMENT_LENGTH);
    const auto secondInit = std::string_view(secondVideo).substr(0, SECOND_VIDEO_INIT_LENGTH);
    const auto firstTargetSegment = std::string_view(secondVideo).substr(SECOND_VIDEO_SIDX_END,
        SECOND_VIDEO_FIRST_SEGMENT_LENGTH);
    const auto secondTargetSegment = std::string_view(secondVideo).substr(secondMediaOffset,
        SECOND_VIDEO_SECOND_SEGMENT_LENGTH);
    Register("dash/first/init.mp4", std::string(Init()));
    Register("dash/first/seg-1.m4s", std::string(Media(0)));
    Register("dash/second/init.mp4", std::string(secondInit));
    Register("dash/second/seg-1.m4s", std::string(firstTargetSegment));
    Register(SECOND_TARGET_PATH, std::string(secondTargetSegment));
    ASSERT_EQ(OpenDash(PERIODS_MPD), Status::OK);
    const int32_t firstId = VideoStreamId();
    const int32_t nextId = VideoStreamId(SECOND_PERIOD_BITRATE);
    ASSERT_GE(firstId, 0);
    ASSERT_GE(nextId, 0);
    ASSERT_NE(firstId, nextId);

    ASSERT_NO_FATAL_FAILURE(ExpectBytes(firstId, 0, Init()));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(firstId, Init().size(), Media(0)));
    const uint64_t boundary = Init().size() + Media(0).size();
    const auto transition = ReadOnce(firstId, boundary, SAMPLE_LENGTH);
    ASSERT_EQ(transition.status, Status::OK);
    ASSERT_EQ(transition.streamId, firstId);
    ASSERT_TRUE(transition.bytes.empty());

    // The next media request confirms that the first target segment is already buffered.
    ASSERT_TRUE(SnifferTest::WaitFor([this] { return RequestCount(SECOND_TARGET_PATH) > 0; }));
    const auto handoff = ReadOnce(firstId, boundary, SAMPLE_LENGTH);
    ASSERT_EQ(handoff.status, Status::OK);
    ASSERT_EQ(handoff.streamId, nextId);
    ASSERT_TRUE(handoff.bytes.empty());

    ASSERT_NO_FATAL_FAILURE(ExpectBytes(nextId, 0, secondInit));
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(nextId, secondInit.size(), firstTargetSegment));
    const uint64_t secondTargetOffset = secondInit.size() + firstTargetSegment.size();
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(nextId, secondTargetOffset, secondTargetSegment));
    ExpectEndOfStream(nextId, secondTargetOffset + secondTargetSegment.size());
}

INSTANTIATE_TEST_SUITE_P(Backends, DashReadContractTest, testing::Values(Transport::CURL, Transport::LOADER),
    ReadContractTest::TransportName);
} // namespace OHOS::Media::Plugins::HttpPlugin::ReadContract
