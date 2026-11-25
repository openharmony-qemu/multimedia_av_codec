/*
 * Copyright (C) 2025 Huawei Device Co., Ltd.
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

#include "vdec_sync_sample.h"
#include <gtest/gtest.h>
#include "openssl/crypto.h"
#include "openssl/sha.h"

using namespace std;
using namespace OHOS::MediaAVCodec::VCodecTestParam;
using namespace OHOS::MediaAVCodec;

namespace OHOS {
namespace MediaAVCodec {
constexpr uint32_t DEFAULT_INDEX = -1;

VDecCallbackTest::VDecCallbackTest(std::shared_ptr<VDecSignal> signal) {}

VDecCallbackTest::~VDecCallbackTest() {}

void VDecCallbackTest::OnError(int32_t errorCode) {}

void VDecCallbackTest::OnStreamChanged(std::shared_ptr<FormatMock> format) {}

void VDecCallbackTest::OnNeedInputData(uint32_t index, std::shared_ptr<AVMemoryMock> data) {}

void VDecCallbackTest::OnNewOutputData(uint32_t index, std::shared_ptr<AVMemoryMock> data, OH_AVCodecBufferAttr attr) {}

VDecCallbackTestExt::VDecCallbackTestExt(std::shared_ptr<VDecSignal> signal) {}

VDecCallbackTestExt::~VDecCallbackTestExt() {}

void VDecCallbackTestExt::OnError(int32_t errorCode) {}

void VDecCallbackTestExt::OnStreamChanged(std::shared_ptr<FormatMock> format) {}

void VDecCallbackTestExt::OnNeedInputData(uint32_t index, std::shared_ptr<AVBufferMock> data) {}

void VDecCallbackTestExt::OnNewOutputData(uint32_t index, std::shared_ptr<AVBufferMock> data) {}

TestConsumerListener::TestConsumerListener(Surface *cs, std::string_view name, bool needCheckSHA)
{
    cs_ = cs;
    needCheckSHA_ = needCheckSHA;
    outFile_ = std::make_unique<std::ofstream>();
    outFile_->open(name.data(), std::ios::out | std::ios::binary);
}

TestConsumerListener::~TestConsumerListener()
{
    if (outFile_ != nullptr) {
        outFile_->close();
    }
}

void TestConsumerListener::OnBufferAvailable()
{
    sptr<SurfaceBuffer> buffer;
    int32_t flushFence;

    cs_->AcquireBuffer(buffer, flushFence, timestamp_, damage_);

    if ((VideoDecSyncSample::needDump_) && (outFile_ != nullptr) && (outFile_->is_open())) {
        (void)outFile_->write(reinterpret_cast<char *>(buffer->GetVirAddr()), buffer->GetSize());
    }
    cs_->ReleaseBuffer(buffer, -1);
}

VideoDecSyncSample::VideoDecSyncSample(std::shared_ptr<VDecSignal> signal) : signal_(signal)
{
    InitReaderMap();
}

VideoDecSyncSample::~VideoDecSyncSample()
{
    FlushInner();
    consumer_ = nullptr;
    producer_ = nullptr;
    if (videoDec_ != nullptr) {
        (void)videoDec_->Release();
    }
    if (inFile_ != nullptr && inFile_->is_open()) {
        inFile_->close();
    }
    if (outFile_ != nullptr && outFile_->is_open()) {
        outFile_->close();
    }
}

bool VideoDecSyncSample::CreateVideoDecMockByMime(const std::string &mime)
{
    videoDec_ = VCodecMockFactory::CreateVideoDecMockByMime(mime);
    return videoDec_ != nullptr;
}

bool VideoDecSyncSample::needDump_ = false;
bool VideoDecSyncSample::CreateVideoDecMockByName(const std::string &name)
{
    videoDec_ = VCodecMockFactory::CreateVideoDecMockByName(name);
    return videoDec_ != nullptr;
}

int32_t VideoDecSyncSample::SetCallback(std::shared_ptr<AVCodecCallbackMock> cb)
{
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return AV_ERR_OK;
}

int32_t VideoDecSyncSample::SetCallback(std::shared_ptr<MediaCodecCallbackMock> cb)
{
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return AV_ERR_OK;
}

int32_t VideoDecSyncSample::SetOutputSurface()
{
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }

    consumer_ = Surface::CreateSurfaceAsConsumer();
    sptr<IBufferConsumerListener> listener =
        new TestConsumerListener(consumer_.GetRefPtr(), outSurfacePath_, needCheckSHA_);
    consumer_->RegisterConsumerListener(listener);
    auto p = consumer_->GetProducer();
    producer_ = Surface::CreateSurfaceAsProducer(p);
    std::shared_ptr<SurfaceMock> surface = SurfaceMockFactory::CreateSurface(producer_);
    UNITTEST_CHECK_AND_RETURN_RET_LOG(surface != nullptr, AV_ERR_INVALID_VAL, "CreateSurface failed");
    int32_t ret = videoDec_->SetOutputSurface(surface);
    isSurfaceMode_ = (ret == AV_ERR_OK);
    return ret;
}

int32_t VideoDecSyncSample::SetOutputSurface(std::shared_ptr<SurfaceMock> surface)
{
    int32_t ret = videoDec_->SetOutputSurface(surface);
    isSurfaceMode_ = (ret == AV_ERR_OK);
    return ret;
}

int32_t VideoDecSyncSample::Configure(std::shared_ptr<FormatMock> format)
{
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    format->PutIntValue(Media::Tag::AV_CODEC_ENABLE_SYNC_MODE, 1);
    return videoDec_->Configure(format);
}

int32_t VideoDecSyncSample::Prepare()
{
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return videoDec_->Prepare();
}

int32_t VideoDecSyncSample::CreateReader(const std::string &inPath)
{
    int32_t dataProducerType = AVC_STREAM;
    for (const auto &[key, fileType] : fileTypeMap) {
        if (inPath.find(key) != std::string::npos) {
            dataProducerType = fileType;
            break;
        }
    }

    auto it = readerMap_.find(dataProducerType);
    if (it != readerMap_.end()) {
        return (this->*(it->second))();
    }
    return CreateAvccReader();
}

void VideoDecSyncSample::InitReaderMap()
{
    readerMap_[H263_STREAM] = &VideoDecSyncSample::CreateH263Reader;
#ifdef SUPPORT_CODEC_AV1
    readerMap_[AV1_STREAM] = &VideoDecSyncSample::CreateAv1Reader;
#endif
    readerMap_[AVC_STREAM] = &VideoDecSyncSample::CreateAvccReader;
    readerMap_[HEVC_STREAM] = &VideoDecSyncSample::CreateAvccReader;
    readerMap_[MPEG2_STREAM] = &VideoDecSyncSample::CreateMpegReader;
    readerMap_[MPEG4_STREAM] = &VideoDecSyncSample::CreateMpegReader;
#ifdef SUPPORT_CODEC_VC1
    readerMap_[VC1_STREAM] = &VideoDecSyncSample::CreateVc1Reader;
    readerMap_[WVC1_STREAM] = &VideoDecSyncSample::CreateWVc1Reader;
#endif
    readerMap_[MSVIDEO1_STREAM] = &VideoDecSyncSample::CreateMsvideo1Reader;
    readerMap_[WMV3_STREAM] = &VideoDecSyncSample::CreateWmv3Reader;
    readerMap_[WMV1_STREAM] = &VideoDecSyncSample::CreateWmv1Reader;
#ifdef SUPPORT_CODEC_RV
    readerMap_[RV30_STREAM] = &VideoDecSyncSample::CreateRv30Reader;
    readerMap_[RV40_STREAM] = &VideoDecSyncSample::CreateRv40Reader;
#endif
    readerMap_[MPEG1_STREAM] = &VideoDecSyncSample::CreateMpeg1Reader;
    readerMap_[DVVIDEO_STREAM] = &VideoDecSyncSample::CreateDvvideoReader;
    readerMap_[RAWVIDEO_STREAM] = &VideoDecSyncSample::CreateRawvideoReader;
    readerMap_[CINEPAK_STREAM] = &VideoDecSyncSample::CreateCinepakReader;
#ifdef SUPPORT_CODEC_VP8
    readerMap_[VP8_STREAM] = &VideoDecSyncSample::CreateVp8Reader;
#endif
#ifdef SUPPORT_CODEC_VP9
    readerMap_[VP9_STREAM] = &VideoDecSyncSample::CreateVp9Reader;
#endif
}

int32_t VideoDecSyncSample::Start()
{
    if (signal_ == nullptr || videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    int32_t ret = CreateReader(inPath_);
    UNITTEST_CHECK_AND_RETURN_RET_LOG(ret == AV_ERR_OK, ret, "Fatal: CreateReader fail");
    PrepareInner();
    ret = videoDec_->Start();
    UNITTEST_CHECK_AND_RETURN_RET_LOG(ret == AV_ERR_OK, ret, "Fatal: Start fail");
    RunInnerExt();
    WaitForEos();
    return ret;
}

int32_t VideoDecSyncSample::Stop()
{
    FlushInner();
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    lock_guard<shared_mutex> lock(signal_->syncMutex_);
    return videoDec_->Stop();
}

int32_t VideoDecSyncSample::Flush()
{
    FlushInner();
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    lock_guard<shared_mutex> lock(signal_->syncMutex_);
    return videoDec_->Flush();
}

int32_t VideoDecSyncSample::Reset()
{
    FlushInner();
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    lock_guard<shared_mutex> lock(signal_->syncMutex_);
    return videoDec_->Reset();
}

int32_t VideoDecSyncSample::Release()
{
    FlushInner();
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    lock_guard<shared_mutex> lock(signal_->syncMutex_);
    return videoDec_->Release();
}

std::shared_ptr<FormatMock> VideoDecSyncSample::GetOutputDescription()
{
    if (videoDec_ == nullptr) {
        return nullptr;
    }
    std::shared_ptr<FormatMock> format = videoDec_->GetOutputDescription();
    if (format == nullptr) {
        return nullptr;
    }
    cout << "info: " << format->DumpInfo() << endl;
    format->GetIntValue(Media::Tag::VIDEO_PIC_WIDTH, signal_->width_);
    format->GetIntValue(Media::Tag::VIDEO_PIC_HEIGHT, signal_->height_);
    format->GetIntValue(Media::Tag::VIDEO_STRIDE, signal_->wStride_);
    format->GetIntValue(Media::Tag::VIDEO_SLICE_HEIGHT, signal_->hStride_);
    return format;
}

std::shared_ptr<FormatMock> VideoDecSyncSample::GetCodecInfo()
{
    if (videoDec_ == nullptr) {
        return nullptr;
    }
    std::shared_ptr<FormatMock> format = videoDec_->GetCodecInfo();
    if (format == nullptr) {
        return nullptr;
    }
    cout << "codec info: " << format->DumpInfo() << endl;
    return format;
}

int32_t VideoDecSyncSample::SetParameter(std::shared_ptr<FormatMock> format)
{
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return videoDec_->SetParameter(format);
}

int32_t VideoDecSyncSample::PushInputData(uint32_t index, OH_AVCodecBufferAttr &attr)
{
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    frameInputCount_++;
    return videoDec_->PushInputData(index, attr);
}

int32_t VideoDecSyncSample::RenderOutputData(uint32_t index)
{
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return videoDec_->RenderOutputData(index);
}

int32_t VideoDecSyncSample::FreeOutputData(uint32_t index)
{
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return videoDec_->FreeOutputData(index);
}

int32_t VideoDecSyncSample::PushInputBuffer(uint32_t index)
{
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    frameInputCount_++;
    return videoDec_->PushInputBuffer(index);
}

int32_t VideoDecSyncSample::RenderOutputBuffer(uint32_t index)
{
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return videoDec_->RenderOutputBuffer(index);
}

int32_t VideoDecSyncSample::RenderOutputBufferAtTime(uint32_t index, int64_t renderTimestampNs)
{
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return videoDec_->RenderOutputBufferAtTime(index, renderTimestampNs);
}

int32_t VideoDecSyncSample::FreeOutputBuffer(uint32_t index)
{
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return videoDec_->FreeOutputBuffer(index);
}

bool VideoDecSyncSample::IsValid()
{
    if (videoDec_ == nullptr) {
        return false;
    }
    return videoDec_->IsValid();
}

void VideoDecSyncSample::SetOutPath(const std::string &path)
{
    outPath_ = path + ".yuv";
    outSurfacePath_ = path + ".rgba";
}

void VideoDecSyncSample::SetSource(const std::string &path)
{
    inPath_ = path;
}

void VideoDecSyncSample::SetSourceType(bool isAvcStream)
{
    dataProducerType_ = isAvcStream;
}

int32_t VideoDecSyncSample::CreateAvccReader()
{
    std::shared_ptr<AvccReaderInfo> info = std::make_shared<AvccReaderInfo>();
    info->inPath = inPath_;
    info->isAvcStream = dataProducerType_ & AVC_STREAM;

    avccReader_ = std::make_shared<AvccReader>();
    int32_t ret = avccReader_->Init(info);
    return ret;
}

int32_t VideoDecSyncSample::CreateMpegReader()
{
    std::shared_ptr<MpegReaderInfo> info = std::make_shared<MpegReaderInfo>();
    info->inPath = inPath_;
    info->isMpeg2Stream = dataProducerType_ & MPEG2_STREAM;

    mpegReader_ = std::make_shared<MpegReader>();
    int32_t ret = mpegReader_->Init(info);
    return ret;
}

int32_t VideoDecSyncSample::CreateH263Reader()
{
    std::shared_ptr<H263ReaderInfo> info = std::make_shared<H263ReaderInfo>();
    info->inPath = inPath_;

    h263Reader_ = std::make_shared<H263Reader>();
    int32_t ret = h263Reader_->Init(info);
    return ret;
}

#ifdef SUPPORT_CODEC_AV1
int32_t VideoDecSyncSample::CreateAv1Reader()
{
    std::shared_ptr<Av1ReaderInfo> info = std::make_shared<Av1ReaderInfo>();
    info->inPath = inPath_;

    av1Reader_ = std::make_shared<Av1Reader>();
    int32_t ret = av1Reader_->Init(info);
    return ret;
}
#endif

#ifdef SUPPORT_CODEC_VC1
int32_t VideoDecSyncSample::CreateVc1Reader()
{
    std::shared_ptr<Vc1ReaderInfo> info = std::make_shared<Vc1ReaderInfo>();
    info->inPath = inPath_;

    vc1Reader_ = std::make_shared<Vc1Reader>();
    int32_t ret = vc1Reader_->Init(info);
    return ret;
}

int32_t VideoDecSyncSample::CreateWVc1Reader()
{
    std::shared_ptr<WVc1ReaderInfo> info = std::make_shared<WVc1ReaderInfo>();
    info->inPath = inPath_;

    wvc1Reader_ = std::make_shared<WVc1Reader>();
    int32_t ret = wvc1Reader_->Init(info);
    return ret;
}
#endif

int32_t VideoDecSyncSample::CreateMsvideo1Reader()
{
    std::shared_ptr<Msvideo1ReaderInfo> info = std::make_shared<Msvideo1ReaderInfo>();
    info->inPath = inPath_;

    msvideo1Reader_ = std::make_shared<Msvideo1Reader>();
    int32_t ret = msvideo1Reader_->Init(info);
    return ret;
}

int32_t VideoDecSyncSample::CreateWmv3Reader()
{
    std::shared_ptr<Wmv3ReaderInfo> info = std::make_shared<Wmv3ReaderInfo>();
    info->inPath = inPath_;
    info->isMainStream = false;

    wmv3Reader_ = std::make_shared<Wmv3Reader>();
    int32_t ret = wmv3Reader_->Init(info);
    return ret;
}

int32_t VideoDecSyncSample::CreateWmv1Reader()
{
    std::shared_ptr<Wmv1ReaderInfo> info = std::make_shared<Wmv1ReaderInfo>();
    info->inPath = inPath_;

    wmv1Reader_ = std::make_shared<Wmv1Reader>();
    int32_t ret = wmv1Reader_->Init(info);
    return ret;
}

#ifdef SUPPORT_CODEC_RV
int32_t VideoDecSyncSample::CreateRv30Reader()
{
    std::shared_ptr<Rv30ReaderInfo> info = std::make_shared<Rv30ReaderInfo>();
    info->inPath = inPath_;

    rv30Reader_ = std::make_shared<Rv30Reader>();
    int32_t ret = rv30Reader_->Init(info);
    return ret;
}

int32_t VideoDecSyncSample::CreateRv40Reader()
{
    std::shared_ptr<Rv40ReaderInfo> info = std::make_shared<Rv40ReaderInfo>();
    info->inPath = inPath_;

    rv40Reader_ = std::make_shared<Rv40Reader>();
    int32_t ret = rv40Reader_->Init(info);
    return ret;
}
#endif

int32_t VideoDecSyncSample::CreateMpeg1Reader()
{
    std::shared_ptr<Mpeg1ReaderInfo> info = std::make_shared<Mpeg1ReaderInfo>();
    info->inPath = inPath_;

    mpeg1Reader_ = std::make_shared<Mpeg1Reader>();
    int32_t ret = mpeg1Reader_->Init(info);
    return ret;
}


int32_t VideoDecSyncSample::CreateDvvideoReader()
{
    std::shared_ptr<DvvideoReaderInfo> info = std::make_shared<DvvideoReaderInfo>();
    info->inPath = inPath_;

    dvvideoReader_ = std::make_shared<DvvideoReader>();
    int32_t ret = dvvideoReader_->Init(info);
    return ret;
}

int32_t VideoDecSyncSample::CreateRawvideoReader()
{
    std::shared_ptr<RawvideoReaderInfo> info = std::make_shared<RawvideoReaderInfo>();
    info->inPath = inPath_;

    rawvideoReader_ = std::make_shared<RawvideoReader>();
    int32_t ret = rawvideoReader_->Init(info);
    return ret;
}

int32_t VideoDecSyncSample::CreateCinepakReader()
{
    std::shared_ptr<CinepakReaderInfo> info = std::make_shared<CinepakReaderInfo>();
    info->inPath = inPath_;
    info->isMainStream = false;
	
    cinepakReader_ = std::make_shared<CinepakReader>();
    int32_t ret = cinepakReader_->Init(info);
    return ret;
}

#ifdef SUPPORT_CODEC_VP8
int32_t VideoDecSyncSample::CreateVp8Reader()
{
    std::shared_ptr<Vp8ReaderInfo> info = std::make_shared<Vp8ReaderInfo>();
    info->inPath = inPath_;

    vp8Reader_ = std::make_shared<Vp8Reader>();
    int32_t ret = vp8Reader_->Init(info);
    return ret;
}
#endif

#ifdef SUPPORT_CODEC_VP9
int32_t VideoDecSyncSample::CreateVp9Reader()
{
    std::shared_ptr<Vp9ReaderInfo> info = std::make_shared<Vp9ReaderInfo>();
    info->inPath = inPath_;
    
    vp9Reader_ = std::make_shared<Vp9Reader>();
    int32_t ret = vp9Reader_->Init(info);
    return ret;
}
#endif

void VideoDecSyncSample::FlushInner()
{
    if (signal_ == nullptr) {
        return;
    }
    signal_->isRunning_.store(false);
    if (inputLoop_ != nullptr && inputLoop_->joinable()) {
        inputLoop_->join();
        frameInputCount_ = frameOutputCount_ = 0;
        inFile_ = std::make_unique<std::ifstream>();
        ASSERT_NE(inFile_, nullptr);
        inFile_->open(inPath_, std::ios::in | std::ios::binary);
        ASSERT_TRUE(inFile_->is_open());
    }
    if (outputLoop_ != nullptr && outputLoop_->joinable()) {
        outputLoop_->join();
    }
}

void VideoDecSyncSample::RunInnerExt()
{
    if (signal_ == nullptr) {
        return;
    }
    signal_->isPreparing_.store(false);
    signal_->isRunning_.store(true);
    inputLoop_ = make_unique<thread>(&VideoDecSyncSample::InputLoopFuncExt, this);
    ASSERT_NE(inputLoop_, nullptr);

    outputLoop_ = make_unique<thread>(&VideoDecSyncSample::OutputLoopFuncExt, this);
    ASSERT_NE(outputLoop_, nullptr);
}

void VideoDecSyncSample::WaitForEos()
{
    unique_lock<mutex> lock(signal_->mutex_);
    auto lck = [this]() { return !signal_->isRunning_.load(); };
    bool isNotTimeout = signal_->cond_.wait_for(lock, chrono::seconds(SAMPLE_TIMEOUT), lck);
    lock.unlock();
    int64_t tempTime =
        chrono::time_point_cast<chrono::milliseconds>(chrono::system_clock::now()).time_since_epoch().count();
    EXPECT_TRUE(isNotTimeout);
    if (!isNotTimeout) {
        cout << "Run func timeout, time used: " << tempTime - time_ << "ms" << endl;
    } else {
        cout << "Run func finish, time used: " << tempTime - time_ << "ms" << endl;
    }
    FlushInner();
}

void VideoDecSyncSample::PrepareInner()
{
    if (signal_ == nullptr) {
        return;
    }
    FlushInner();
    signal_->isPreparing_.store(true);
    signal_->isRunning_.store(false);
    if (inFile_ == nullptr) {
        inFile_ = std::make_unique<std::ifstream>();
        ASSERT_NE(inFile_, nullptr);
        inFile_->open(inPath_, std::ios::in | std::ios::binary);
        ASSERT_TRUE(inFile_->is_open());
    }
    if (needCheckSHA_) {
        g_shaBufferCount = 0;
        SHA512_Init(&g_ctxTest);
    }
    time_ = chrono::time_point_cast<chrono::milliseconds>(chrono::system_clock::now()).time_since_epoch().count();
}

void VideoDecSyncSample::CheckSHA()
{
    const uint8_t *sha = nullptr;
    switch (testParam_) {
        case VCodecTestParam::SW_AVC:
        case VCodecTestParam::HW_AVC:
            sha = SHA_AVC;
            break;
        case VCodecTestParam::HW_HEVC:
            sha = SHA_HEVC;
            break;
        case VCodecTestParam::SW_H263:
            sha = SHA_H263;
            break;
        default:
            return;
    }
    cout << std::hex << "========================================";
    for (uint32_t i = 0; i < SHA512_DIGEST_LENGTH; ++i) {
        ASSERT_EQ(g_mdTest[i], sha[i]) << "i: " << i;
        if ((i % 8) == 0) { // 8: print width
            cout << "\n";
        }
        cout << "0x" << setw(2) << setfill('0') << static_cast<int32_t>(g_mdTest[i]) << ","; // 2: append print zero
    }
    cout << std::dec << "\n========================================\n";
}

void VideoDecSyncSample::UpdateSHA(const char *addr, int32_t size)
{
    if (needCheckSHA_) {
        ++g_shaBufferCount;
    }
    const char *temp = addr;
    if (needCheckSHA_ && g_shaBufferCount < BUFFER_COUNT && size > 0) {
        for (int32_t i = 0; i < signal_->height_; ++i) {
            SHA512_Update(&g_ctxTest, temp, signal_->width_);
            temp += signal_->wStride_;
        }
        temp += (signal_->hStride_ - signal_->height_) * signal_->wStride_;
        for (int32_t i = 0; i < (signal_->height_ / 2); ++i) { // 2: denom
            SHA512_Update(&g_ctxTest, temp, signal_->width_);
            temp += signal_->wStride_;
        }
    }
    if ((addr != nullptr) && (outFile_ != nullptr) && (outFile_->is_open()) && (size > 0)) {
        (void)outFile_->write(addr, size);
    }
}

void VideoDecSyncSample::OutputLoopFuncExt()
{
    ASSERT_NE(signal_, nullptr);
    ASSERT_NE(videoDec_, nullptr);
    if (!isSurfaceMode_ && needDump_) {
        outFile_ = std::make_unique<std::ofstream>();
        ASSERT_NE(outFile_, nullptr) << "Fatal: No memory";
        outFile_->open(outPath_, std::ios::out | std::ios::binary | std::ios::ate);
        ASSERT_TRUE(outFile_->is_open()) << "outFile_ can not find";
    }

    frameOutputCount_ = 0;
    while (signal_->isRunning_.load()) {
        shared_lock<shared_mutex> lock(signal_->syncMutex_);
        UNITTEST_CHECK_AND_BREAK_LOG(signal_->isRunning_.load(), "OutputLoopFuncExt stop running");
        if (frameOutputCount_ == 0) {
            GetOutputDescription();
        }

        int32_t ret = OutputLoopInnerExt();
        if (ret == AV_ERR_TRY_AGAIN_LATER || ret == AV_ERR_STREAM_CHANGED) {
            ret = AV_ERR_OK;
        } else if (ret == AV_ERR_OK) {
            frameOutputCount_++;
        }

        EXPECT_EQ(ret, AV_ERR_OK) << "frameOutputCount_: " << frameOutputCount_ << "\n";
        UNITTEST_CHECK_AND_BREAK_LOG(ret == AV_ERR_OK, "Fatal: OutputLoopInnerExt fail, exit");
    }
    unique_lock<mutex> lock(signal_->mutex_);
    signal_->isRunning_.store(false);
    signal_->cond_.notify_all();
}

void VideoDecSyncSample::CheckFormatKey()
{
    std::shared_ptr<FormatMock> format = videoDec_->GetOutputDescription();
    int32_t pictureWidth = 0;
    int32_t pictureHeight = 0;
    EXPECT_TRUE(format->GetIntValue(Media::Tag::VIDEO_PIC_WIDTH, pictureWidth));
    EXPECT_TRUE(format->GetIntValue(Media::Tag::VIDEO_PIC_HEIGHT, pictureHeight));
    format->Destroy();
}

void VideoDecSyncSample::HandleEOSFrame()
{
    if (!isSurfaceMode_ && needDump_ && outFile_->is_open()) {
        outFile_->close();
    }
    if (needCheckSHA_) {
        (void)memset_s(g_mdTest, SHA512_DIGEST_LENGTH, 0, SHA512_DIGEST_LENGTH);
        SHA512_Final(g_mdTest, &g_ctxTest);
        OPENSSL_cleanse(&g_ctxTest, sizeof(g_ctxTest));
        CheckSHA();
    }
    cout << "Output EOS Frame, frameCount = " << frameOutputCount_ << endl;
    cout << "Get EOS Frame, output func exit" << endl;
    unique_lock<mutex> lock(signal_->mutex_);
    EXPECT_LE(frameOutputCount_, frameInputCount_);
}

bool VideoDecSyncSample::CompareMetadata(std::shared_ptr<std::ifstream> file, int32_t size,
    std::shared_ptr<SurfaceBufferMock> surfaceBufferMock, bool isDynamic)
{
    if (!file || !file->is_open()) {
        return true;
    }

    std::vector<uint8_t> metadataFromFile;
    metadataFromFile.resize(size);
    file->read(reinterpret_cast<char*>(metadataFromFile.data()), size);

    std::vector<uint8_t> metadataFromBuffer;
    if (isDynamic) {
        surfaceBufferMock->GetHDRDynamicMetadata(metadataFromBuffer);
    } else {
        surfaceBufferMock->GetHDRStaticMetadata(metadataFromBuffer);
    }
    // check meta
    if (metadataFromBuffer != metadataFromFile) {
        signal_->errorNum++;
        return false;
    }
    return true;
}

bool VideoDecSyncSample::CompareHdrInfo(std::shared_ptr<AVBufferMock> buffer)
{
    if (isSurfaceMode_ || (testParam_ != VCodecTestParam::HW_HDR && testParam_ != VCodecTestParam::HW_HDR_HLG_FULL &&
        testParam_ != VCodecTestParam::HW_HDR10)) {
        return true;
    }
    int ret;
    if (frameOutputCount_ == 0) {
        if (g_hdrDynamicMeta.find(testParam_) != g_hdrDynamicMeta.end()) {
            dynamicMetadataFile_ = std::make_unique<std::ifstream>(g_hdrDynamicMeta.at(testParam_),
                std::ios::binary | std::ios::in);
        }
        if (g_hdrStaticMeta.find(testParam_) != g_hdrStaticMeta.end()) {
            staticMetadataFile_ = std::make_unique<std::ifstream>(g_hdrStaticMeta.at(testParam_),
                std::ios::binary | std::ios::in);
        }
        if (!dynamicMetadataFile_ && !staticMetadataFile_) {
            return true;
        }
    }

    // check meta
    std::shared_ptr<SurfaceBufferMock> surfaceBufferMock = SurfaceBufferMockFactory::CreateSurfaceBuffer(buffer);
    if (g_hdrDynamicMetaSize.find(testParam_) != g_hdrDynamicMetaSize.end()) {
        ret = CompareMetadata(dynamicMetadataFile_,
            g_hdrDynamicMetaSize.at(testParam_)[frameOutputCount_], surfaceBufferMock, true);
        UNITTEST_CHECK_AND_RETURN_RET_LOG(ret, false, "Fatal: GetHDRDynamicMetadata fail");
    }
    if (g_hdrStaticMetaSize.find(testParam_) != g_hdrStaticMetaSize.end()) {
        ret = CompareMetadata(staticMetadataFile_,
            g_hdrStaticMetaSize.at(testParam_)[frameOutputCount_], surfaceBufferMock, false);
        UNITTEST_CHECK_AND_RETURN_RET_LOG(ret, false, "Fatal: GetHDRStaticMetadata fail");
    }

    // check hdr type
    int hdrType;
    if (!surfaceBufferMock->GetHDRMetadataType(hdrType) || hdrType != g_hdrType.at(testParam_)) {
        signal_->errorNum++;
        printf("Fatal: GetHDRMetadataType fail\n");
        return false;
    }
    return true;
}

int32_t VideoDecSyncSample::GetOutputBufferSize(std::shared_ptr<AVBufferMock> buffer,
                                                const struct OH_AVCodecBufferAttr &attr)
{
    bool useAttrSize = (testParam_ == VCodecTestParam::SW_AVC || testParam_ == VCodecTestParam::SW_MPEG2 ||
                        testParam_ == VCodecTestParam::SW_MPEG4 || testParam_ == VCodecTestParam::SW_H263 ||
                        testParam_ == VCodecTestParam::SW_VC1 || testParam_ == VCodecTestParam::SW_MSVIDEO1 ||
                        testParam_ == VCodecTestParam::SW_WMV3 || testParam_ == VCodecTestParam::SW_WMV1 ||
                        testParam_ == VCodecTestParam::SW_RV30 ||
                        testParam_ == VCodecTestParam::SW_RV40_TEST || testParam_ == VCodecTestParam::SW_WVC1 ||
                        testParam_ == VCodecTestParam::SW_MPEG1 || testParam_ == VCodecTestParam::SW_DVVIDEO ||
                        testParam_ == VCodecTestParam::SW_RAWVIDEO || testParam_ == VCodecTestParam::SW_CINEPAK ||
                        testParam_ == VCodecTestParam::SW_VP8 || testParam_ == VCodecTestParam::SW_VP9 ||
                        testParam_ == VCodecTestParam::SW_AV1_TEST);
    return useAttrSize ? attr.size : buffer->GetNativeBuffer()->GetSize();
}

int32_t VideoDecSyncSample::OutputLoopInnerExt()
{
    UNITTEST_CHECK_AND_RETURN_RET_LOG(outFile_ != nullptr || !needDump_ || isSurfaceMode_, AV_ERR_INVALID_VAL,
                                      "can not dump output file");
    uint32_t index = DEFAULT_INDEX;
    uint32_t ret = videoDec_->QueryOutputBuffer(index, -1);
    if (ret == AV_ERR_STREAM_CHANGED) {
        std::shared_ptr<FormatMock> format = videoDec_->GetOutputDescription();
        std::cout << "format = " << format->DumpInfo() << std::endl;
    }

    if (ret != AV_ERR_OK) {
        return ret;
    }

    auto buffer = videoDec_->GetOutputBuffer(index);
    UNITTEST_CHECK_AND_RETURN_RET_LOG(buffer != nullptr, AV_ERR_INVALID_VAL,
                                      "Fatal: GetOutputBuffer fail, exit, index: %d", index);
    CheckFormatKey();
    struct OH_AVCodecBufferAttr attr;
    (void)buffer->GetBufferAttr(attr);
    if (!isSurfaceMode_ && attr.flags != AVCODEC_BUFFER_FLAG_EOS) {
        char *bufferAddr = reinterpret_cast<char *>(buffer->GetAddr());
        int32_t size = GetOutputBufferSize(buffer, attr);
        UNITTEST_CHECK_AND_RETURN_RET_LOG(bufferAddr != nullptr, AV_ERR_INVALID_VAL,
                                          "Fatal: GetOutputBuffer fail, exit, index: %d", index);
        UpdateSHA(bufferAddr, size);
        CompareHdrInfo(buffer);
        ret = FreeOutputBuffer(index);
        UNITTEST_CHECK_AND_RETURN_RET_LOG(ret == AV_ERR_OK, ret, "Fatal: FreeOutputData fail index: %d", index);
    } else if (attr.flags != AVCODEC_BUFFER_FLAG_EOS) {
        int64_t renderTimestamp =
            chrono::duration_cast<chrono::nanoseconds>(chrono::high_resolution_clock::now().time_since_epoch()).count();
        ret =
            (renderAtTimeFlag_ == true) ? RenderOutputBufferAtTime(index, renderTimestamp) : RenderOutputBuffer(index);
        UNITTEST_CHECK_AND_RETURN_RET_LOG(ret == AV_ERR_OK, ret, "Fatal: RenderOutputBuffer failed index: %d", index);
    }
    if (attr.flags == AVCODEC_BUFFER_FLAG_EOS) {
        HandleEOSFrame();
        signal_->isRunning_.store(false);
        signal_->cond_.notify_all();
    }
    return AV_ERR_OK;
}

void VideoDecSyncSample::InputLoopFuncExt()
{
    ASSERT_NE(signal_, nullptr);
    ASSERT_NE(videoDec_, nullptr);
    frameInputCount_ = 0;
    while (signal_->isRunning_.load()) {
        shared_lock<shared_mutex> lock(signal_->syncMutex_);
        UNITTEST_CHECK_AND_BREAK_LOG(signal_->isRunning_.load(), "InputLoopFuncExt stop running");
        UNITTEST_CHECK_AND_BREAK_LOG(inFile_ != nullptr && inFile_->is_open() && !inFile_->eof(), "inFile is invalid");
        int32_t ret = InputLoopInnerExt();
        UNITTEST_CHECK_AND_BREAK_LOG(ret == AV_ERR_OK, "PushInputData fail or eos, exit");
    }
}

int32_t VideoDecSyncSample::InputLoopInnerExt()
{
    uint32_t index = DEFAULT_INDEX;
    auto ret = videoDec_->QueryInputBuffer(index, -1);
    if (ret == AV_ERR_TRY_AGAIN_LATER) {
        return AV_ERR_OK;
    }

    UNITTEST_CHECK_AND_RETURN_RET_LOG(ret == AV_ERR_OK, ret, "Fatal: QueryInputBuffer fail");
    auto buffer = videoDec_->GetInputBuffer(index);
    UNITTEST_CHECK_AND_RETURN_RET_LOG(buffer != nullptr && buffer->GetAddr() != nullptr, AV_ERR_INVALID_VAL,
                                      "Fatal: GetInputBuffer fail, index: %d", index);

    struct OH_AVCodecBufferAttr attr = {0, 0, 0, AVCODEC_BUFFER_FLAG_NONE};
    if (h263Reader_ != nullptr) {
        h263Reader_->FillBuffer(buffer->GetAddr(), attr);
    } else if (avccReader_ != nullptr) {
        isKeepExecuting_ == false ? avccReader_->FillBuffer(buffer->GetAddr(), attr)
                                  : avccReader_->KeepFillBuffer(buffer->GetAddr(), attr);
    } else if (mpegReader_ != nullptr) {
        mpegReader_->FillBuffer(buffer->GetAddr(), attr);
#ifdef SUPPORT_CODEC_VC1
    } else if (vc1Reader_ != nullptr) {
        vc1Reader_->FillBuffer(buffer->GetAddr(), attr);
    } else if (wvc1Reader_ != nullptr) {
        wvc1Reader_->FillBuffer(buffer->GetAddr(), attr);
#endif
    } else if (wmv3Reader_ != nullptr) {
        wmv3Reader_->FillBuffer(buffer->GetAddr(), attr);
    } else if (wmv1Reader_ != nullptr) {
        wmv1Reader_->FillBuffer(buffer->GetAddr(), attr);
#ifdef SUPPORT_CODEC_AV1
    } else if (av1Reader_ != nullptr) {
        av1Reader_->FillBuffer(buffer->GetAddr(), attr);
#endif
#ifdef SUPPORT_CODEC_RV
    } else if (rv30Reader_ != nullptr) {
        rv30Reader_->FillBuffer(buffer->GetAddr(), attr);
    } else if (rv40Reader_ != nullptr) {
        rv40Reader_->FillBuffer(buffer->GetAddr(), attr);
#endif
    } else if (mpeg1Reader_ != nullptr) {
        mpeg1Reader_->FillBuffer(buffer->GetAddr(), attr);
    } else if (dvvideoReader_ != nullptr) {
        dvvideoReader_->FillBuffer(buffer->GetAddr(), attr);
    } else if (rawvideoReader_ != nullptr) {
        rawvideoReader_->FillBuffer(buffer->GetAddr(), attr);
    } else if (cinepakReader_ != nullptr) {
        cinepakReader_->FillBuffer(buffer->GetAddr(), attr);
#ifdef SUPPORT_CODEC_VP8
    } else if (vp8Reader_ != nullptr) {
        vp8Reader_->FillBuffer(buffer->GetAddr(), attr);
#endif
#ifdef SUPPORT_CODEC_VP9
    } else if (vp9Reader_ != nullptr) {
        vp9Reader_->FillBuffer(buffer->GetAddr(), attr);
#endif
    } else {
        msvideo1Reader_->FillBuffer(buffer->GetAddr(), attr);
    }
    buffer->SetBufferAttr(attr);
    return PushInputBuffer(index);
}

int32_t VideoDecSyncSample::SetVideoDecryptionConfig()
{
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return videoDec_->SetVideoDecryptionConfig();
}

int32_t VideoDecSyncSample::RegisterReclaimCallback(const std::function<void()> &callback)
{
    if (videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return videoDec_->RegisterReclaimCallback(callback);
}

#ifdef VIDEODEC_CAPI_UNIT_TEST
OH_AVCodec *VideoDecSyncSample::GetCodec() const
{
    if (videoDec_ == nullptr) {
        return nullptr;
    }
    return static_cast<VideoDecCapiMock *>(videoDec_.get())->GetCodec();
}
#endif
} // namespace MediaAVCodec
} // namespace OHOS