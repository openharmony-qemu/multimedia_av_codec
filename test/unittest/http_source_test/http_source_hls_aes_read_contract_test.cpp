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

#include <utility>

#include "sniffer_test_support.h"

using namespace testing::ext;

namespace OHOS::Media::Plugins::HttpPlugin::ReadContract {
namespace {
constexpr char FIXTURE_ROOT[] = "http_source_read/hls/aes/";
constexpr char ENTRY[] = "hls/aes/index.m3u8";
constexpr char KEY_PATH[] = "hls/aes/key.bin";
constexpr char FIRST_CIPHER_PATH[] = "hls/aes/encrypted/seg-1.ts";
constexpr char SECOND_CIPHER_PATH[] = "hls/aes/encrypted/seg-2.ts";
constexpr char CLEAR_PATH[] = "hls/aes/video/seg-3.ts";
constexpr char RANGED_MEDIA_PATH[] = "hls/aes/video/aes-combined.ts";
constexpr char EXPLICIT_FIRST[] = "test_hls/out000.ts";
constexpr char EXPLICIT_SECOND[] = "test_hls/out001.ts";
constexpr size_t INITIAL_READ = 4096;
constexpr size_t AES_BLOCK_SIZE = 16;
constexpr int64_t FIRST_RANGE_LENGTH = 280512;
constexpr int64_t SECOND_RANGE_LENGTH = 55664;
constexpr int64_t FIRST_SEGMENT_SEEK_NS = 500000000;

class HlsAesReadContractTest : public ReadContractTest {
protected:
    static std::string LoadAesFixture(const std::string& name)
    {
        return LoadFixture(FIXTURE_ROOT + name);
    }

    void Prepare(const std::string& manifestName)
    {
        auto manifest = LoadAesFixture(manifestName);
        auto key = LoadFixture("test_hls/enc.key");
        ASSERT_FALSE(manifest.empty());
        ASSERT_EQ(key.size(), AES_BLOCK_SIZE);
        first_ = LoadAesFixture("seg-1.mpegts");
        second_ = LoadAesFixture("seg-2.mpegts");
        padding_ = LoadAesFixture("pkcs7-padding.bin");
        ASSERT_EQ(first_.size() + padding_.size(), static_cast<size_t>(FIRST_RANGE_LENGTH));
        ASSERT_EQ(second_.size() + padding_.size(), static_cast<size_t>(SECOND_RANGE_LENGTH));
        ASSERT_EQ(padding_, std::string(AES_BLOCK_SIZE, static_cast<char>(AES_BLOCK_SIZE)));
        ASSERT_NE(first_.substr(0, INITIAL_READ), second_.substr(0, INITIAL_READ));
        Register(ENTRY, std::move(manifest));
        Register(KEY_PATH, std::move(key));
    }

    void RegisterCipherSegments(std::string first, std::string second)
    {
        ASSERT_EQ(first.size(), static_cast<size_t>(FIRST_RANGE_LENGTH));
        ASSERT_EQ(second.size(), static_cast<size_t>(SECOND_RANGE_LENGTH));
        ASSERT_NE(first.substr(0, INITIAL_READ), first_.substr(0, INITIAL_READ));
        ASSERT_NE(second.substr(0, INITIAL_READ), second_.substr(0, INITIAL_READ));
        Register(FIRST_CIPHER_PATH, std::move(first));
        Register(SECOND_CIPHER_PATH, std::move(second));
    }

    void OpenTs()
    {
        ASSERT_EQ(Open(ENTRY, {}, true), Status::OK);
        ASSERT_TRUE(plugin_->IsHls());
        ASSERT_GE(SelectedVideoId(), 0);
        ASSERT_TRUE(SnifferTest::WaitFor([this] { return !plugin_->IsHlsFmp4(); }));
    }

    ReadChunk ReadAtBoundary(int32_t streamId, uint64_t offset)
    {
        auto chunk = ReadAvailable(streamId, offset, INITIAL_READ);
        if (chunk.status != Status::END_OF_STREAM) {
            return chunk;
        }
        EXPECT_EQ(chunk.streamId, streamId);
        EXPECT_TRUE(chunk.bytes.empty());
        EXPECT_FALSE(plugin_->IsHlsEnd(streamId));
        return ReadAvailable(streamId, offset, INITIAL_READ);
    }

    void ExpectNextSegment(int32_t streamId, uint64_t offset, std::string_view expected)
    {
        const auto chunk = ReadAtBoundary(streamId, offset);
        ASSERT_EQ(chunk.status, Status::OK);
        ASSERT_EQ(chunk.streamId, streamId);
        ASSERT_FALSE(chunk.bytes.empty());
        ASSERT_LE(chunk.bytes.size(), expected.size());
        ASSERT_EQ(std::string_view(chunk.bytes), expected.substr(0, chunk.bytes.size()));
        ExpectBytes(streamId, offset + chunk.bytes.size(), expected.substr(chunk.bytes.size()));
    }

    void ReadOrdinarySegments(int32_t streamId)
    {
        ASSERT_TRUE(SnifferTest::WaitFor([this] { return RequestCount(SECOND_CIPHER_PATH) > 0; }));
        EXPECT_GT(RequestCount(KEY_PATH), 0U);
        EXPECT_GT(RequestCount(FIRST_CIPHER_PATH), 0U);
        const auto initial = ReadAvailable(streamId, 0, INITIAL_READ);
        ASSERT_EQ(initial.status, Status::OK);
        ASSERT_EQ(initial.streamId, streamId);
        ASSERT_EQ(initial.bytes, first_.substr(0, INITIAL_READ));
        ASSERT_NO_FATAL_FAILURE(ExpectBytes(streamId, INITIAL_READ, std::string_view(first_).substr(INITIAL_READ)));
        // Ordinary encrypted TS retains the decrypted CBC padding.
        ASSERT_NO_FATAL_FAILURE(ExpectBytes(streamId, first_.size(), padding_));
        plugin_->SetDemuxerState(streamId);

        const auto secondOffset = first_.size() + padding_.size();
        ASSERT_NO_FATAL_FAILURE(ExpectNextSegment(streamId, secondOffset, second_));
        ExpectBytes(streamId, secondOffset + second_.size(), padding_);
    }

    size_t EncryptedPairEnd() const
    {
        return first_.size() + padding_.size() + second_.size() + padding_.size();
    }

    std::string first_;
    std::string second_;
    std::string padding_;
};
} // namespace

HWTEST_P(HlsAesReadContractTest, ExplicitIvReturnsDecryptedTransportStream, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(Prepare("aes.m3u8"));
    ASSERT_NO_FATAL_FAILURE(RegisterCipherSegments(LoadFixture(EXPLICIT_FIRST), LoadFixture(EXPLICIT_SECOND)));
    ASSERT_NO_FATAL_FAILURE(OpenTs());
    const auto id = SelectedVideoId();
    ASSERT_NO_FATAL_FAILURE(ReadOrdinarySegments(id));
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(id, EncryptedPairEnd()));
    EXPECT_TRUE(plugin_->IsHlsEnd(id));
}

HWTEST_P(HlsAesReadContractTest, SequenceIvDecryptsBothSegmentsAndAfterSeek, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(Prepare("aes-implicit.m3u8"));
    ASSERT_NO_FATAL_FAILURE(RegisterCipherSegments(LoadAesFixture("implicit-1.bin"), LoadAesFixture("implicit-2.bin")));
    ASSERT_NO_FATAL_FAILURE(OpenTs());
    const auto id = SelectedVideoId();
    ASSERT_NO_FATAL_FAILURE(ReadOrdinarySegments(id));
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(id, EncryptedPairEnd()));
    ASSERT_TRUE(plugin_->IsHlsEnd(id));

    const auto requests = RequestCount(FIRST_CIPHER_PATH);
    ASSERT_EQ(plugin_->SeekToTime(FIRST_SEGMENT_SEEK_NS, SeekMode::SEEK_PREVIOUS_SYNC), Status::OK);
    ASSERT_NO_FATAL_FAILURE(ExpectBytes(id, EncryptedPairEnd(), std::string_view(first_).substr(0, INITIAL_READ)));
    EXPECT_GT(RequestCount(FIRST_CIPHER_PATH), requests);
}

HWTEST_P(HlsAesReadContractTest, MethodNoneReturnsUnencryptedNextSegment, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(Prepare("aes-clear.m3u8"));
    ASSERT_NO_FATAL_FAILURE(RegisterCipherSegments(LoadFixture(EXPLICIT_FIRST), LoadFixture(EXPLICIT_SECOND)));
    const auto clear = LoadFixture("test_hls/out002.ts");
    ASSERT_GT(clear.size(), INITIAL_READ);
    Register(CLEAR_PATH, clear);
    ASSERT_NO_FATAL_FAILURE(OpenTs());
    const auto id = SelectedVideoId();

    ASSERT_NO_FATAL_FAILURE(ReadOrdinarySegments(id));
    ASSERT_NO_FATAL_FAILURE(ExpectNextSegment(id, EncryptedPairEnd(), clear));
    EXPECT_GT(RequestCount(CLEAR_PATH), 0U);
    ASSERT_NO_FATAL_FAILURE(ExpectEndOfStream(id, EncryptedPairEnd() + clear.size()));
    EXPECT_TRUE(plugin_->IsHlsEnd(id));
}

HWTEST_P(HlsAesReadContractTest, EncryptedByteRangesRemoveSegmentPadding, TestSize.Level1)
{
    ASSERT_NO_FATAL_FAILURE(Prepare("aes-byterange.m3u8"));
    auto cipher = LoadAesFixture("aes-combined.bin");
    ASSERT_EQ(cipher.size(), static_cast<size_t>(FIRST_RANGE_LENGTH + SECOND_RANGE_LENGTH));
    Register(RANGED_MEDIA_PATH, std::move(cipher));
    ASSERT_NO_FATAL_FAILURE(OpenTs());
    const auto id = SelectedVideoId();
    ASSERT_TRUE(SnifferTest::WaitFor([this] {
        return RequestRangeCount(RANGED_MEDIA_PATH, FIRST_RANGE_LENGTH, SECOND_RANGE_LENGTH) > 0;
    }));
    EXPECT_GT(RequestRangeCount(RANGED_MEDIA_PATH, 0, FIRST_RANGE_LENGTH), 0U);
    EXPECT_GT(RequestCount(KEY_PATH), 0U);

    // The first nonterminal range strips padding as the read advances to the second range.
    const auto first = ReadAvailable(id, 0, FIRST_RANGE_LENGTH);
    ASSERT_EQ(first.status, Status::OK);
    ASSERT_EQ(first.streamId, id);
    ASSERT_EQ(first.bytes, first_);
    plugin_->SetDemuxerState(id);
    ExpectNextSegment(id, first_.size(), second_);
}

INSTANTIATE_TEST_SUITE_P(Backends, HlsAesReadContractTest, testing::Values(Transport::CURL, Transport::LOADER),
    ReadContractTest::TransportName);
} // namespace OHOS::Media::Plugins::HttpPlugin::ReadContract
