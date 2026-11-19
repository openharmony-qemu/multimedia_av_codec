/*
 * Copyright (c) 2023 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <iostream>
#include <cstdio>
#include <atomic>
#include <fstream>
#include <map>
#include <memory>
#include <thread>
#include <mutex>
#include <queue>
#include <string>

#include "gtest/gtest.h"
#include "serverdec_sample.h"
#include "avcodec_video_decoder.h"
#include "meta/format.h"
#include "avcodec_errors.h"
#include "avcodec_common.h"
#include "native_avcapability.h"

using namespace std;
using namespace OHOS;
using namespace OHOS::MediaAVCodec;
using namespace testing::ext;

namespace {
class HevcswdecInnerApiNdkTest : public testing::Test {
public:
    // SetUpTestCase: Called before all test cases
    static void SetUpTestCase(void);
    // TearDownTestCase: Called after all test case
    static void TearDownTestCase(void);
    // SetUp: Called before each test case
    void SetUp() override;
    // TearDown: Called after each test case
    void TearDown() override;
protected:
    const char *INP_DIR_720_30 = "/data/test/media/720_1280_25_avcc.h265";
};

std::shared_ptr<AVCodecVideoDecoder> vdec_ = nullptr;
std::shared_ptr<VDecInnerSignal> signal_ = nullptr;
std::string g_invalidCodecMime = "avdec_h265";
std::string g_codecMime = "video/hevc";
std::string g_codecName = "";

void HevcswdecInnerApiNdkTest::SetUpTestCase()
{
    OH_AVCapability *cap = OH_AVCodec_GetCapabilityByCategory(g_codecMime.c_str(), false, SOFTWARE);
    const char *tmpCodecName = OH_AVCapability_GetName(cap);
    g_codecName = tmpCodecName;
    cout << "g_codecName: " << g_codecName << endl;
}

void HevcswdecInnerApiNdkTest::TearDownTestCase() {}

void HevcswdecInnerApiNdkTest::SetUp()
{
    signal_ = make_shared<VDecInnerSignal>();
}

void HevcswdecInnerApiNdkTest::TearDown()
{
    if (signal_) {
        signal_ = nullptr;
    }

    if (vdec_ != nullptr) {
        vdec_->Release();
        vdec_ = nullptr;
    }
}
} // namespace

namespace {
/**
 * @tc.number    : VIDEO_MEMORYRECYCLE_0100
 * @tc.name      : Normal decoding process
 * @tc.desc      : api test
 */
HWTEST_F(HevcswdecInnerApiNdkTest, VIDEO_MEMORYRECYCLE_0100, TestSize.Level1)
{
    if (!access("/system/lib64/media/", 0)) {
        shared_ptr<VDecNdkInnerSample> vDecSample = make_shared<VDecNdkInnerSample>();
        vDecSample->inputDir = INP_DIR_720_30;
        vDecSample->defaultWidth = 1920;
        vDecSample->defaultHeight = 1080;
        vDecSample->defaultFrameRate = 30;
        vDecSample->sfOutput = true;
        ASSERT_EQ(AVCS_ERR_OK, vDecSample->RunHEVCVideoDecoder(g_codecName));
        vDecSample->WaitForEOS();
    }
}

/**
 * @tc.number    : VIDEO_MEMORYRECYCLE_0200
 * @tc.name      : Normal decoding process
 * @tc.desc      : api test
 */
HWTEST_F(HevcswdecInnerApiNdkTest, VIDEO_MEMORYRECYCLE_0200, TestSize.Level1)
{
    if (!access("/system/lib64/media/", 0)) {
        shared_ptr<VDecNdkInnerSample> vDecSample = make_shared<VDecNdkInnerSample>();
        vDecSample->inputDir = INP_DIR_720_30;
        vDecSample->defaultWidth = 1920;
        vDecSample->defaultHeight = 1080;
        vDecSample->defaultFrameRate = 30;
        vDecSample->sfOutput = true;
        ASSERT_EQ(AVCS_ERR_OK, vDecSample->RunHEVCErrorVideoDecoder(g_codecName));
        vDecSample->WaitForEOS();
    }
}

/**
 * @tc.number    : VIDEO_MEMORYRECYCLE_0300
 * @tc.name      : Normal decoding process
 * @tc.desc      : api test
 */
HWTEST_F(HevcswdecInnerApiNdkTest, VIDEO_MEMORYRECYCLE_0300, TestSize.Level1)
{
    if (!access("/system/lib64/media/", 0)) {
        shared_ptr<VDecNdkInnerSample> vDecSample = make_shared<VDecNdkInnerSample>();
        vDecSample->inputDir = INP_DIR_720_30;
        vDecSample->defaultWidth = 1920;
        vDecSample->defaultHeight = 1080;
        vDecSample->defaultFrameRate = 30;
        vDecSample->sfOutput = true;
        ASSERT_EQ(AVCS_ERR_OK, vDecSample->RunFcodecVideoDecoder(g_codecName));
        vDecSample->WaitForEOS();
    }
}

/**
 * @tc.number    : VIDEO_MEMORYRECYCLE_0400
 * @tc.name      : Normal decoding process
 * @tc.desc      : api test
 */
HWTEST_F(HevcswdecInnerApiNdkTest, VIDEO_MEMORYRECYCLE_0400, TestSize.Level1)
{
    if (!access("/system/lib64/media/", 0)) {
        shared_ptr<VDecNdkInnerSample> vDecSample = make_shared<VDecNdkInnerSample>();
        vDecSample->inputDir = INP_DIR_720_30;
        vDecSample->defaultWidth = 1920;
        vDecSample->defaultHeight = 1080;
        vDecSample->defaultFrameRate = 30;
        vDecSample->sfOutput = false;
        ASSERT_EQ(AVCS_ERR_OK, vDecSample->RunFcodecVideoDecoder(g_codecName));
        vDecSample->WaitForEOS();
    }
}

/**
 * @tc.number    : VIDEO_MEMORYRECYCLE_0500
 * @tc.name      : Normal decoding process
 * @tc.desc      : api test
 */
HWTEST_F(HevcswdecInnerApiNdkTest, VIDEO_MEMORYRECYCLE_0500, TestSize.Level1)
{
    if (!access("/system/lib64/media/", 0)) {
        shared_ptr<VDecNdkInnerSample> vDecSample = make_shared<VDecNdkInnerSample>();
        vDecSample->inputDir = INP_DIR_720_30;
        vDecSample->defaultWidth = 1920;
        vDecSample->defaultHeight = 1080;
        vDecSample->defaultFrameRate = 30;
        vDecSample->sfOutput = true;
        ASSERT_EQ(AVCS_ERR_OK, vDecSample->RunFcodecErrorVideoDecoder(g_codecName));
        vDecSample->WaitForEOS();
    }
}

} // namespace

namespace {
const char *HEVC_TAKEOVER_INPUT_DIR = "/data/test/media/720_1280_25_avcc.h265";
const char *HEVC_TAKEOVER_CODEC_NAME = "OH.Media.Codec.Decoder.Video.HEVC";
constexpr uint32_t HEVC_TAKEOVER_WIDTH = 1920;
constexpr uint32_t HEVC_TAKEOVER_HEIGHT = 1080;
constexpr double HEVC_TAKEOVER_FRAME_RATE = 30.0;
constexpr uint32_t HEVC_TAKEOVER_INPUT_BUFFER_COUNT = 4;
constexpr int32_t HEVC_TAKEOVER_TIMEOUT_MS = 60000;

/**
 * Fixture of the hard-to-software switch input buffer takeover cases.Every case owns one
 * in-process HEVC decoder and the same external input pool, so cases stay independent.
 */
class HevcSetInputBuffersTest : public testing::Test {
public:
    void SetUp() override
    {
        sample_ = make_shared<VDecNdkInnerSample>();
        if (sample_ != nullptr) {
            sample_->inputDir = HEVC_TAKEOVER_INPUT_DIR;
            sample_->defaultWidth = HEVC_TAKEOVER_WIDTH;
            sample_->defaultHeight = HEVC_TAKEOVER_HEIGHT;
            sample_->defaultFrameRate = HEVC_TAKEOVER_FRAME_RATE;
        }
    }
    void TearDown() override
    {
        if (sample_ != nullptr) {
            sample_->ReleaseInFile();
            sample_->Release();
            sample_ = nullptr;
        }
    }

protected:
    std::shared_ptr<VDecNdkInnerSample> sample_;
};

/**
 * @tc.number    : VIDEO_SET_INPUT_BUFFERS_0100
 * @tc.name      : SetInputBuffers rejected in INITIALIZED state
 * @tc.desc      : hard-to-software switch input buffer takeover test
 */
HWTEST_F(HevcSetInputBuffersTest, HEVC_SET_INPUT_BUFFERS_REJECT_IN_INIT_STATE_0100, TestSize.Level1)
{
    if (sample_ == nullptr) {
        return;
    }

    ASSERT_EQ(AVCS_ERR_OK, sample_->CreateHevcDecoderByNameAndInit(HEVC_TAKEOVER_CODEC_NAME));
    ASSERT_EQ(AVCS_ERR_OK, sample_->PrepareTakeoverInputPool());
    ASSERT_EQ(AVCS_ERR_INVALID_STATE, sample_->SetTakeoverInputBuffers(sample_->takeoverPool_));
}

/**
 * @tc.number    : VIDEO_SET_INPUT_BUFFERS_0200
 * @tc.name      : SetInputBuffers rejected for empty input pool
 * @tc.desc      : hard-to-software switch input buffer takeover test
 */
HWTEST_F(HevcSetInputBuffersTest, HEVC_SET_INPUT_BUFFERS_REJECT_EMPTY_POOL_0200, TestSize.Level1)
{
    if (sample_ == nullptr) {
        return;
    }

    ASSERT_EQ(AVCS_ERR_OK, sample_->CreateHevcDecoderByNameAndInit(HEVC_TAKEOVER_CODEC_NAME));
    ASSERT_EQ(AVCS_ERR_OK, sample_->ConfigureDecoder());
    std::map<uint32_t, std::shared_ptr<OHOS::Media::AVBuffer>> emptyPool;
    ASSERT_EQ(AVCS_ERR_INVALID_VAL, sample_->SetTakeoverInputBuffers(emptyPool));
}

/**
 * @tc.number    : VIDEO_SET_INPUT_BUFFERS_0300
 * @tc.name      : SetInputBuffers rejected for buffer count out of range
 * @tc.desc      : hard-to-software switch input buffer takeover test
 */
HWTEST_F(HevcSetInputBuffersTest, HEVC_SET_INPUT_BUFFERS_REJECT_BUFFER_COUNT_NOT_IN_RANGE_0300, TestSize.Level1)
{
    if (sample_ == nullptr) {
        return;
    }

    ASSERT_EQ(AVCS_ERR_OK, sample_->CreateHevcDecoderByNameAndInit(HEVC_TAKEOVER_CODEC_NAME));
    ASSERT_EQ(AVCS_ERR_OK, sample_->PrepareTakeoverInputPool());
    ASSERT_EQ(AVCS_ERR_OK, sample_->ConfigureDecoder());
    std::map<uint32_t, std::shared_ptr<OHOS::Media::AVBuffer>> tooFewPool;
    tooFewPool[0] = sample_->takeoverPool_[0];
    ASSERT_EQ(AVCS_ERR_INVALID_VAL, sample_->SetTakeoverInputBuffers(tooFewPool));

    std::map<uint32_t, std::shared_ptr<OHOS::Media::AVBuffer>> tooManyPool;
    for (uint32_t i = 0; i < 11; i++) {
        tooManyPool[i] = sample_->takeoverPool_[i % HEVC_TAKEOVER_INPUT_BUFFER_COUNT];
    }
    ASSERT_EQ(AVCS_ERR_INVALID_VAL, sample_->SetTakeoverInputBuffers(tooManyPool));
}

/**
 * @tc.number    : VIDEO_SET_INPUT_BUFFERS_0400
 * @tc.name      : SetInputBuffers rejected in RUNNING state
 * @tc.desc      : hard-to-software switch input buffer takeover test
 */
HWTEST_F(HevcSetInputBuffersTest, HEVC_SET_INPUT_BUFFERS_REJECT_IN_RUNNING_STATE_0400, TestSize.Level1)
{
    if (sample_ == nullptr) {
        return;
    }

    ASSERT_EQ(AVCS_ERR_OK, sample_->CreateHevcDecoderByNameAndInit(HEVC_TAKEOVER_CODEC_NAME));
    ASSERT_EQ(AVCS_ERR_OK, sample_->PrepareTakeoverInputPool());
    ASSERT_EQ(AVCS_ERR_OK, sample_->ConfigureDecoder());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetCallback());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetTakeoverInputBuffers(sample_->takeoverPool_));
    ASSERT_EQ(AVCS_ERR_OK, sample_->Start());
    ASSERT_EQ(AVCS_ERR_INVALID_STATE, sample_->SetTakeoverInputBuffers(sample_->takeoverPool_));
}

/**
 * @tc.number    : VIDEO_SET_INPUT_BUFFERS_0500
 * @tc.name      : Takeover buffers with non-conitiguous business indexes returned with the same binding
 * @tc.desc      : hard-to-software switch input buffer takeover test
 */
HWTEST_F(HevcSetInputBuffersTest, HEVC_SET_INPUT_BUFFERS_PENDING_RETURN_SAME_BINDING_0500, TestSize.Level1)
{
    if (sample_ == nullptr) {
        return;
    }

    ASSERT_EQ(AVCS_ERR_OK, sample_->CreateHevcDecoderByNameAndInit(HEVC_TAKEOVER_CODEC_NAME));
    // 硬解回调的 index 不保证从 0 连续，用 {2,5,7,9} 验证输入索引适配层
    sample_->takeoverInputIndexes_ = {2, 5, 7, 9};
    ASSERT_EQ(AVCS_ERR_OK, sample_->PrepareTakeoverInputPool());
    ASSERT_EQ(AVCS_ERR_OK, sample_->ConfigureDecoder());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetCallback());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetTakeoverInputBuffers(sample_->takeoverPool_));
    ASSERT_EQ(AVCS_ERR_OK, sample_->Start());
    // 首 Start 软解不重复上报，业务侧按自己的 index 把持有的接管池入队后解码归还
    ASSERT_EQ(AVCS_ERR_OK, sample_->QueueTakeoverInputBuffers());
    ASSERT_EQ(AVCS_ERR_OK, sample_->WaitTakeoverPendingReturned(HEVC_TAKEOVER_TIMEOUT_MS));
    ASSERT_EQ(HEVC_TAKEOVER_INPUT_BUFFER_COUNT, sample_->takeoverReturnedCount_);
    ASSERT_EQ(true, sample_->takeoverAddrCheckPass_);
}

/**
 * @tc.number    : VIDEO_SET_INPUT_BUFFERS_0600
 * @tc.name      : Takeover session keeps decoding from file until EOS
 * @tc.desc      : hard-to-software switch input buffer takeover test
 */
HWTEST_F(HevcSetInputBuffersTest, HEVC_SET_INPUT_BUFFERS_DECODE_UNTIL_EOS_0600, TestSize.Level1)
{
    if (sample_ == nullptr) {
        return;
    }

    ASSERT_EQ(AVCS_ERR_OK, sample_->CreateHevcDecoderByNameAndInit(HEVC_TAKEOVER_CODEC_NAME));
    ASSERT_EQ(AVCS_ERR_OK, sample_->PrepareTakeoverInputPool());
    ASSERT_EQ(AVCS_ERR_OK, sample_->ConfigureDecoder());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetCallback());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetTakeoverInputBuffers(sample_->takeoverPool_));
    ASSERT_EQ(AVCS_ERR_OK, sample_->Start());
    // 先原样入队业务持有的接管池（首块含 XPS），再继续从文件续流至 EOS
    ASSERT_EQ(AVCS_ERR_OK, sample_->QueueTakeoverInputBuffers());
    ASSERT_EQ(AVCS_ERR_OK, sample_->FeedTakeoverUntilEos(HEVC_TAKEOVER_TIMEOUT_MS));
    ASSERT_GE(sample_->takeoverOutCount_, 1u);
}

/**
 * @tc.number    : VIDEO_SET_INPUT_BUFFERS_0700
 * @tc.name      : Non-contiguous takeover indexes decode from file until EOS with binding kept
 * @tc.desc      : hard-to-software switch input buffer takeover test
 */
HWTEST_F(HevcSetInputBuffersTest, HEVC_SET_INPUT_BUFFERS_NON_CONTIGUOUS_INDEX_DECODE_UNTIL_EOS_0700, TestSize.Level1)
{
    if (sample_ == nullptr) {
        return;
    }

    ASSERT_EQ(AVCS_ERR_OK, sample_->CreateHevcDecoderByNameAndInit(HEVC_TAKEOVER_CODEC_NAME));
    // 硬解回调的 index 不保证从 0 连续，用 {2,5,7,9} 覆盖“适配层 + 续流到 EOS"闭环
    sample_->takeoverInputIndexes_ = {2, 5, 7, 9};
    ASSERT_EQ(AVCS_ERR_OK, sample_->PrepareTakeoverInputPool());
    ASSERT_EQ(AVCS_ERR_OK, sample_->ConfigureDecoder());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetCallback());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetTakeoverInputBuffers(sample_->takeoverPool_));
    ASSERT_EQ(AVCS_ERR_OK, sample_->Start());
    // 先原样入队业务持有的接管池（首块含 XPS），再继续从文件续流至 EOS
    ASSERT_EQ(AVCS_ERR_OK, sample_->QueueTakeoverInputBuffers());
    ASSERT_EQ(AVCS_ERR_OK, sample_->FeedTakeoverUntilEos(HEVC_TAKEOVER_TIMEOUT_MS));
    ASSERT_GE(sample_->takeoverOutCount_, 1u);
    ASSERT_EQ(true, sample_->takeoverAddrCheckPass_);
}

namespace {
const char *FCODEC_TAKEOVER_INPUT_DIR = "/data/test/media/720_1280_25_avcc.h264";
const char *FCODEC_TAKEOVER_CODEC_NAME = "OH.Media.Codec.Decoder.Video.AVC";
constexpr uint32_t FCODEC_TAKEOVER_WIDTH = 1920;
constexpr uint32_t FCODEC_TAKEOVER_HEIGHT = 1080;
constexpr double FCODEC_TAKEOVER_FRAME_RATE = 30.0;
constexpr uint32_t FCODEC_TAKEOVER_INPUT_BUFFER_COUNT = 4;
constexpr int32_t FCODEC_TAKEOVER_TIMEOUT_MS = 60000;

/**
 * Fixture of the hard-to-software switch input buffer takeover cases for FCodec (FFmpeg AVC soft decoder).
 * Unlike the HEVC cases above, this exercises the FCodec path: it owns its own FFmpeg-based decoder,
 * parses H.264 NAL units (SPS=7/PPS=8), and reuses the same external input pool binding invariants.
 */
class FcodecSetInputBuffersTest : public testing::Test {
public:
    void SetUp() override
    {
        sample_ = make_shared<VDecNdkInnerSample>();
        if (sample_ != nullptr) {
            sample_->inputDir = FCODEC_TAKEOVER_INPUT_DIR;
            sample_->defaultWidth = FCODEC_TAKEOVER_WIDTH;
            sample_->defaultHeight = FCODEC_TAKEOVER_HEIGHT;
            sample_->defaultFrameRate = FCODEC_TAKEOVER_FRAME_RATE;
            // AVC parameter sets are SPS/PPS (no VPS); select the H.264 NAL parser.
            sample_->useH264Nal_ = true;
        }
    }
    void TearDown() override
    {
        if (sample_ != nullptr) {
            sample_->ReleaseInFile();
            sample_->Release();
            sample_ = nullptr;
        }
    }

protected:
    std::shared_ptr<VDecNdkInnerSample> sample_;
};

/**
 * @tc.number    : VIDEO_SET_INPUT_BUFFERS_0100
 * @tc.name      : FCodec SetInputBuffers rejected in INITIALIZED state
 * @tc.desc      : hard-to-software switch input buffer takeover test (FCodec/AVC)
 */
HWTEST_F(FcodecSetInputBuffersTest, FCODEC_SET_INPUT_BUFFERS_REJECT_IN_INIT_STATE_0100, TestSize.Level1)
{
    if (sample_ == nullptr) {
        return;
    }

    ASSERT_EQ(AVCS_ERR_OK, sample_->CreateDecoderByNameAndInit(FCODEC_TAKEOVER_CODEC_NAME));
    ASSERT_EQ(AVCS_ERR_OK, sample_->PrepareTakeoverInputPool());
    ASSERT_EQ(AVCS_ERR_INVALID_STATE, sample_->SetTakeoverInputBuffers(sample_->takeoverPool_));
}

/**
 * @tc.number    : VIDEO_SET_INPUT_BUFFERS_0200
 * @tc.name      : FCodec SetInputBuffers rejected for empty input pool
 * @tc.desc      : hard-to-software switch input buffer takeover test (FCodec/AVC)
 */
HWTEST_F(FcodecSetInputBuffersTest, FCODEC_SET_INPUT_BUFFERS_REJECT_EMPTY_POOL_0200, TestSize.Level1)
{
    if (sample_ == nullptr) {
        return;
    }

    ASSERT_EQ(AVCS_ERR_OK, sample_->CreateDecoderByNameAndInit(FCODEC_TAKEOVER_CODEC_NAME));
    ASSERT_EQ(AVCS_ERR_OK, sample_->ConfigureDecoder());
    std::map<uint32_t, std::shared_ptr<OHOS::Media::AVBuffer>> emptyPool;
    ASSERT_EQ(AVCS_ERR_INVALID_VAL, sample_->SetTakeoverInputBuffers(emptyPool));
}

/**
 * @tc.number    : VIDEO_SET_INPUT_BUFFERS_0300
 * @tc.name      : FCodec SetInputBuffers rejected for buffer count out of range
 * @tc.desc      : hard-to-software switch input buffer takeover test (FCodec/AVC)
 */
HWTEST_F(FcodecSetInputBuffersTest, FCODEC_SET_INPUT_BUFFERS_REJECT_BUFFER_COUNT_NOT_IN_RANGE_0300, TestSize.Level1)
{
    if (sample_ == nullptr) {
        return;
    }

    ASSERT_EQ(AVCS_ERR_OK, sample_->CreateDecoderByNameAndInit(FCODEC_TAKEOVER_CODEC_NAME));
    ASSERT_EQ(AVCS_ERR_OK, sample_->PrepareTakeoverInputPool());
    ASSERT_EQ(AVCS_ERR_OK, sample_->ConfigureDecoder());
    std::map<uint32_t, std::shared_ptr<OHOS::Media::AVBuffer>> tooFewPool;
    tooFewPool[0] = sample_->takeoverPool_[0];
    ASSERT_EQ(AVCS_ERR_INVALID_VAL, sample_->SetTakeoverInputBuffers(tooFewPool));

    std::map<uint32_t, std::shared_ptr<OHOS::Media::AVBuffer>> tooManyPool;
    for (uint32_t i = 0; i < 11; i++) {
        tooManyPool[i] = sample_->takeoverPool_[i % FCODEC_TAKEOVER_INPUT_BUFFER_COUNT];
    }
    ASSERT_EQ(AVCS_ERR_INVALID_VAL, sample_->SetTakeoverInputBuffers(tooManyPool));
}

/**
 * @tc.number    : VIDEO_SET_INPUT_BUFFERS_0400
 * @tc.name      : FCodec SetInputBuffers rejected in RUNNING state
 * @tc.desc      : hard-to-software switch input buffer takeover test (FCodec/AVC)
 */
HWTEST_F(FcodecSetInputBuffersTest, FCODEC_SET_INPUT_BUFFERS_REJECT_IN_RUNNING_STATE_0400, TestSize.Level1)
{
    if (sample_ == nullptr) {
        return;
    }

    ASSERT_EQ(AVCS_ERR_OK, sample_->CreateDecoderByNameAndInit(FCODEC_TAKEOVER_CODEC_NAME));
    ASSERT_EQ(AVCS_ERR_OK, sample_->PrepareTakeoverInputPool());
    ASSERT_EQ(AVCS_ERR_OK, sample_->ConfigureDecoder());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetCallback());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetTakeoverInputBuffers(sample_->takeoverPool_));
    ASSERT_EQ(AVCS_ERR_OK, sample_->Start());
    ASSERT_EQ(AVCS_ERR_INVALID_STATE, sample_->SetTakeoverInputBuffers(sample_->takeoverPool_));
}

/**
 * @tc.number    : VIDEO_SET_INPUT_BUFFERS_0500
 * @tc.name      : FCodec takeover buffers with non-contiguous business indexes returned with the same binding
 * @tc.desc      : hard-to-software switch input buffer takeover test (FCodec/AVC)
 */
HWTEST_F(FcodecSetInputBuffersTest, FCODEC_SET_INPUT_BUFFERS_PENDING_RETURN_SAME_BINDING_0500, TestSize.Level1)
{
    if (sample_ == nullptr) {
        return;
    }

    ASSERT_EQ(AVCS_ERR_OK, sample_->CreateDecoderByNameAndInit(FCODEC_TAKEOVER_CODEC_NAME));
    // 业务侧 index 不保证从 0 连续，用 {2,5,7,9} 验证 FCodec 输入索引适配层
    sample_->takeoverInputIndexes_ = {2, 5, 7, 9};
    ASSERT_EQ(AVCS_ERR_OK, sample_->PrepareTakeoverInputPool());
    ASSERT_EQ(AVCS_ERR_OK, sample_->ConfigureDecoder());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetCallback());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetTakeoverInputBuffers(sample_->takeoverPool_));
    ASSERT_EQ(AVCS_ERR_OK, sample_->Start());
    // 首 Start 软解不重复上报，业务侧按自己的 index 把持有的接管池入队后解码归还
    ASSERT_EQ(AVCS_ERR_OK, sample_->QueueTakeoverInputBuffers());
    ASSERT_EQ(AVCS_ERR_OK, sample_->WaitTakeoverPendingReturned(FCODEC_TAKEOVER_TIMEOUT_MS));
    ASSERT_EQ(FCODEC_TAKEOVER_INPUT_BUFFER_COUNT, sample_->takeoverReturnedCount_);
    ASSERT_EQ(true, sample_->takeoverAddrCheckPass_);
}

/**
 * @tc.number    : VIDEO_SET_INPUT_BUFFERS_0600
 * @tc.name      : FCodec takeover session keeps decoding from file until EOS
 * @tc.desc      : hard-to-software switch input buffer takeover test (FCodec/AVC)
 */
HWTEST_F(FcodecSetInputBuffersTest, FCODEC_SET_INPUT_BUFFERS_DECODE_UNTIL_EOS_0600, TestSize.Level1)
{
    if (sample_ == nullptr) {
        return;
    }

    ASSERT_EQ(AVCS_ERR_OK, sample_->CreateDecoderByNameAndInit(FCODEC_TAKEOVER_CODEC_NAME));
    ASSERT_EQ(AVCS_ERR_OK, sample_->PrepareTakeoverInputPool());
    ASSERT_EQ(AVCS_ERR_OK, sample_->ConfigureDecoder());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetCallback());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetTakeoverInputBuffers(sample_->takeoverPool_));
    ASSERT_EQ(AVCS_ERR_OK, sample_->Start());
    // 先原样入队业务持有的接管池（首块含 SPS/PPS），再继续从文件续流至 EOS
    ASSERT_EQ(AVCS_ERR_OK, sample_->QueueTakeoverInputBuffers());
    ASSERT_EQ(AVCS_ERR_OK, sample_->FeedTakeoverUntilEos(FCODEC_TAKEOVER_TIMEOUT_MS));
    ASSERT_GE(sample_->takeoverOutCount_, 1u);
}

/**
 * @tc.number    : VIDEO_SET_INPUT_BUFFERS_0700
 * @tc.name      : FCodec non-contiguous takeover indexes decode from file until EOS with binding kept
 * @tc.desc      : hard-to-software switch input buffer takeover test (FCodec/AVC)
 */
HWTEST_F(FcodecSetInputBuffersTest, FCODEC_SET_INPUT_BUFFERS_NONCONTIGUOUS_INDEX_DECODE_UNTIL_EOS_0700, TestSize.Level1)
{
    if (sample_ == nullptr) {
        return;
    }

    ASSERT_EQ(AVCS_ERR_OK, sample_->CreateDecoderByNameAndInit(FCODEC_TAKEOVER_CODEC_NAME));
    // 业务侧 index 不保证从 0 连续，用 {2,5,7,9} 覆盖 FCodec "适配层 + 续流到 EOS" 闭环
    sample_->takeoverInputIndexes_ = {2, 5, 7, 9};
    ASSERT_EQ(AVCS_ERR_OK, sample_->PrepareTakeoverInputPool());
    ASSERT_EQ(AVCS_ERR_OK, sample_->ConfigureDecoder());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetCallback());
    ASSERT_EQ(AVCS_ERR_OK, sample_->SetTakeoverInputBuffers(sample_->takeoverPool_));
    ASSERT_EQ(AVCS_ERR_OK, sample_->Start());
    // 先原样入队业务持有的接管池（首块含 SPS/PPS），再继续从文件续流至 EOS
    ASSERT_EQ(AVCS_ERR_OK, sample_->QueueTakeoverInputBuffers());
    ASSERT_EQ(AVCS_ERR_OK, sample_->FeedTakeoverUntilEos(FCODEC_TAKEOVER_TIMEOUT_MS));
    ASSERT_GE(sample_->takeoverOutCount_, 1u);
    ASSERT_EQ(true, sample_->takeoverAddrCheckPass_);
}

} // namespace

} // namespace