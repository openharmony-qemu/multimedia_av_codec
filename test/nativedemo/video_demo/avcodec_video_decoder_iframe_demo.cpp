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

#include <atomic>
#include <iostream>
#include <string>
#include <unistd.h>
#include "securec.h"

#include "avcodec_codec_name.h"
#include "avcodec_common.h"
#include "avcodec_errors.h"
#include "demo_log.h"
#include "media_description.h"
#include "native_avcodec_base.h"
#include "native_avformat.h"
#include "avcodec_video_decoder_iframe_demo.h"

using namespace OHOS;
using namespace OHOS::MediaAVCodec;
using namespace OHOS::MediaAVCodec::VideoDemo;
using namespace std;

namespace {
constexpr uint32_t DEFAULT_WIDTH = 320;
constexpr uint32_t DEFAULT_HEIGHT = 240;
constexpr int32_t VIDEO_INBUF_SIZE = 10240;
constexpr int32_t VIDEO_REFILL_THRESH = 4096;
constexpr uint32_t FRAME_DURATION_US = 33000;
constexpr int32_t WAIT_EOS_TIMEOUT_S = 60;

// Statistics used to verify the I-frame-only behaviour.
std::atomic<uint32_t> g_inputCbCount{0};
std::atomic<uint32_t> g_pushCount{0};
std::atomic<uint32_t> g_outputCount{0};
} // namespace

static void OnError(OH_AVCodec *codec, int32_t errorCode, void *userData)
{
    (void)codec;
    (void)userData;
    cout << "[IframeDemo] OnError, errorCode:" << errorCode << endl;
}

static void OnOutputFormatChanged(OH_AVCodec *codec, OH_AVFormat *format, void *userData)
{
    (void)codec;
    (void)format;
    (void)userData;
    cout << "[IframeDemo] OnOutputFormatChanged received" << endl;
}

static void OnInputBufferAvailable(OH_AVCodec *codec, uint32_t index, OH_AVMemory *data, void *userData)
{
    (void)codec;
    auto *signal = static_cast<IframeSignal *>(userData);
    g_inputCbCount++;
    unique_lock<mutex> lock(signal->inMutex_);
    signal->inQueue_.push(index);
    signal->inBufferQueue_.push(data);
    signal->inCond_.notify_all();
}

static void OnOutputBufferAvailable(OH_AVCodec *codec, uint32_t index, OH_AVMemory *data,
                                    OH_AVCodecBufferAttr *attr, void *userData)
{
    (void)codec;
    auto *signal = static_cast<IframeSignal *>(userData);
    if (attr == nullptr) {
        cout << "[IframeDemo] OnOutputBufferAvailable error, attr is nullptr" << endl;
        return;
    }
    unique_lock<mutex> lock(signal->outMutex_);
    signal->outQueue_.push(index);
    signal->outBufferQueue_.push(data);
    signal->attrQueue_.push(*attr);
    g_outputCount++;
    signal->outCond_.notify_all();
}

VDecIframeDemo::VDecIframeDemo() : inbuf_(VIDEO_INBUF_SIZE + AV_INPUT_BUFFER_PADDING_SIZE, 0)
{
    codec_ = avcodec_find_decoder(AV_CODEC_ID_H264);
    DEMO_CHECK_AND_RETURN_LOG(codec_ != nullptr, "Fatal: find h264 decoder fail");

    parser_ = av_parser_init(codec_->id);
    DEMO_CHECK_AND_RETURN_LOG(parser_ != nullptr, "Fatal: parser init fail");

    codecCtx_ = avcodec_alloc_context3(codec_);
    DEMO_CHECK_AND_RETURN_LOG(codecCtx_ != nullptr, "Fatal: alloc context fail");

    DEMO_CHECK_AND_RETURN_LOG(avcodec_open2(codecCtx_, codec_, nullptr) >= 0, "Fatal: codec open fail");

    pkt_ = av_packet_alloc();
    DEMO_CHECK_AND_RETURN_LOG(pkt_ != nullptr, "Fatal: alloc pkt fail");
    pkt_->data = nullptr;
    pkt_->size = 0;
}

VDecIframeDemo::~VDecIframeDemo()
{
    if (signal_ != nullptr) {
        delete signal_;
        signal_ = nullptr;
    }
    avcodec_free_context(&codecCtx_);
    av_parser_close(parser_);
    av_packet_free(&pkt_);
    if (inputFile_ != nullptr) {
        inputFile_->close();
    }
    if (outFile_ != nullptr) {
        outFile_->close();
    }
}

int32_t VDecIframeDemo::CreateDec()
{
    // Explicitly pick the software AVC decoder.
    videoDec_ = OH_VideoDecoder_CreateByName(AVCodecCodecName::VIDEO_DECODER_AVC_NAME.data());
    DEMO_CHECK_AND_RETURN_RET_LOG(videoDec_ != nullptr, AVCS_ERR_UNKNOWN, "Fatal: CreateByName fail");

    signal_ = new IframeSignal();
    DEMO_CHECK_AND_RETURN_RET_LOG(signal_ != nullptr, AVCS_ERR_UNKNOWN, "Fatal: no memory");

    cb_ = {&OnError, &OnOutputFormatChanged, &OnInputBufferAvailable, &OnOutputBufferAvailable};
    int32_t ret = OH_VideoDecoder_SetCallback(videoDec_, cb_, signal_);
    DEMO_CHECK_AND_RETURN_RET_LOG(ret == AVCS_ERR_OK, AVCS_ERR_UNKNOWN, "Fatal: SetCallback fail");
    return AVCS_ERR_OK;
}

int32_t VDecIframeDemo::Start()
{
    inputFile_ = std::make_unique<std::ifstream>();
    DEMO_CHECK_AND_RETURN_RET_LOG(inputFile_ != nullptr, AVCS_ERR_UNKNOWN, "Fatal: no memory");
    inputFile_->open(inputPath_.data(), std::ios::in | std::ios::binary);
    DEMO_CHECK_AND_RETURN_RET_LOG(inputFile_->is_open(), AVCS_ERR_UNKNOWN,
        "Fatal: open input file fail: %s", inputPath_.data());
    cout << "[IframeDemo] input file: " << inputPath_ << endl;

    outFile_ = std::make_unique<std::ofstream>();
    DEMO_CHECK_AND_RETURN_RET_LOG(outFile_ != nullptr, AVCS_ERR_UNKNOWN, "Fatal: no memory");
    outFile_->open(outputPath_.data(), std::ios::out | std::ios::binary);
    DEMO_CHECK_AND_RETURN_RET_LOG(outFile_->is_open(), AVCS_ERR_UNKNOWN,
        "Fatal: open output file fail: %s", outputPath_.data());
    cout << "[IframeDemo] output file: " << outputPath_ << endl;

    isRunning_.store(true);
    inputLoop_ = make_unique<thread>(&VDecIframeDemo::InputFunc, this);
    DEMO_CHECK_AND_RETURN_RET_LOG(inputLoop_ != nullptr, AVCS_ERR_UNKNOWN, "Fatal: no memory");
    outputLoop_ = make_unique<thread>(&VDecIframeDemo::OutputFunc, this);
    DEMO_CHECK_AND_RETURN_RET_LOG(outputLoop_ != nullptr, AVCS_ERR_UNKNOWN, "Fatal: no memory");

    int32_t ret = OH_VideoDecoder_Start(videoDec_);
    DEMO_CHECK_AND_RETURN_RET_LOG(ret == AVCS_ERR_OK, AVCS_ERR_UNKNOWN, "Fatal: Start fail");
    return AVCS_ERR_OK;
}

void VDecIframeDemo::Stop()
{
    isRunning_.store(false);
    if (inputLoop_ != nullptr && inputLoop_->joinable()) {
        {
            unique_lock<mutex> lock(signal_->inMutex_);
            signal_->inCond_.notify_all();
        }
        inputLoop_->join();
    }
    if (outputLoop_ != nullptr && outputLoop_->joinable()) {
        {
            unique_lock<mutex> lock(signal_->outMutex_);
            signal_->outCond_.notify_all();
        }
        outputLoop_->join();
    }
    (void)OH_VideoDecoder_Stop(videoDec_);
}

void VDecIframeDemo::Release()
{
    (void)OH_VideoDecoder_Destroy(videoDec_);
    videoDec_ = nullptr;
}

int32_t VDecIframeDemo::ExtractPacket()
{
    int32_t len = 0;
    if (data_ == nullptr) {
        data_ = inbuf_.data();
        (void)inputFile_->read(reinterpret_cast<char *>(inbuf_.data()), VIDEO_INBUF_SIZE);
        dataSize_ = static_cast<size_t>(inputFile_->gcount());
    }

    if ((dataSize_ < VIDEO_REFILL_THRESH) && !fileEnd_) {
        (void)memmove_s(inbuf_.data(), dataSize_, data_, dataSize_);
        data_ = inbuf_.data();
        (void)inputFile_->read(reinterpret_cast<char *>(data_ + dataSize_), VIDEO_INBUF_SIZE - dataSize_);
        len = static_cast<int32_t>(inputFile_->gcount());
        if (len > 0) {
            dataSize_ += static_cast<size_t>(len);
        } else if (dataSize_ == 0) {
            fileEnd_ = true;
            cout << "[IframeDemo] file end" << endl;
        }
    }

    if (dataSize_ > 0) {
        int32_t ret = av_parser_parse2(parser_, codecCtx_, &pkt_->data, &pkt_->size, data_,
            static_cast<int>(dataSize_), AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
        if (ret < 0) {
            cout << "[IframeDemo] av_parser_parse2 error" << endl;
            return AVCS_ERR_UNKNOWN;
        }
        data_ += ret;
        dataSize_ -= static_cast<size_t>(ret);
        return (pkt_->size > 0) ? AVCS_ERR_OK : AVCS_ERR_UNKNOWN;
    }
    return AVCS_ERR_UNKNOWN;
}

void VDecIframeDemo::InputFunc()
{
    while (isRunning_.load()) {
        unique_lock<mutex> lock(signal_->inMutex_);
        signal_->inCond_.wait(lock, [this]() { return (signal_->inQueue_.size() > 0 || !isRunning_.load()); });
        if (!isRunning_.load()) {
            break;
        }

        uint32_t index = signal_->inQueue_.front();
        OH_AVMemory *buffer = signal_->inBufferQueue_.front();
        lock.unlock();

        if (!fileEnd_ && (ExtractPacket() != AVCS_ERR_OK || pkt_->size == 0)) {
            continue;
        }

        OH_AVCodecBufferAttr info {};
        if (fileEnd_) {
            info.size = 0;
            info.offset = 0;
            info.pts = 0;
            info.flags = AVCODEC_BUFFER_FLAGS_EOS;
            (void)OH_VideoDecoder_PushInputData(videoDec_, index, info);
            cout << "[IframeDemo] push EOS" << endl;
            break;
        }

        DEMO_CHECK_AND_BREAK_LOG(buffer != nullptr, "Fatal: GetInputBuffer fail");
        uint8_t *addr = OH_AVMemory_GetAddr(buffer);
        DEMO_CHECK_AND_BREAK_LOG(addr != nullptr, "Fatal: input buffer addr is null");
        if (memcpy_s(addr, pkt_->size, pkt_->data, pkt_->size) != EOK) {
            cout << "[IframeDemo] memcpy_s fail" << endl;
            break;
        }

        info.size = pkt_->size;
        info.offset = 0;
        info.pts = timeStamp_;
        info.flags = isFirstFrame_ ? AVCODEC_BUFFER_FLAGS_SYNC_FRAME : AVCODEC_BUFFER_FLAGS_NONE;
        isFirstFrame_ = false;

        int32_t ret = OH_VideoDecoder_PushInputData(videoDec_, index, info);
        DEMO_CHECK_AND_BREAK_LOG(ret == AVCS_ERR_OK, "Fatal: PushInputData fail, ret=%d", ret);
        g_pushCount++;
        timeStamp_ += FRAME_DURATION_US;

        lock.lock();
        signal_->inQueue_.pop();
        signal_->inBufferQueue_.pop();
    }
}

void VDecIframeDemo::OutputFunc()
{
    while (isRunning_.load()) {
        unique_lock<mutex> lock(signal_->outMutex_);
        signal_->outCond_.wait(lock, [this]() { return (signal_->outQueue_.size() > 0 || !isRunning_.load()); });
        if (!isRunning_.load()) {
            break;
        }

        uint32_t index = signal_->outQueue_.front();
        OH_AVCodecBufferAttr attr = signal_->attrQueue_.front();
        OH_AVMemory *data = signal_->outBufferQueue_.front();
        lock.unlock();

        if (attr.size != 0 && data != nullptr && OH_AVMemory_GetAddr(data) != nullptr) {
            outFile_->write(reinterpret_cast<char *>(OH_AVMemory_GetAddr(data)), attr.size);
        }
        cout << "[IframeDemo] output index:" << index << ", pts:" << attr.pts << ", size:" << attr.size
             << ", eos:" << ((attr.flags & AVCODEC_BUFFER_FLAGS_EOS) != 0) << endl;

        (void)OH_VideoDecoder_FreeOutputData(videoDec_, index);

        if ((attr.flags & AVCODEC_BUFFER_FLAGS_EOS) != 0) {
            isRunning_.store(false);
        }

        lock.lock();
        signal_->outQueue_.pop();
        signal_->outBufferQueue_.pop();
        signal_->attrQueue_.pop();
    }
}

void VDecIframeDemo::RunCase(const std::string &inputPath, const std::string &outputPath)
{
    inputPath_ = inputPath;
    outputPath_ = outputPath;

    g_inputCbCount = 0;
    g_pushCount = 0;
    g_outputCount = 0;

    DEMO_CHECK_AND_RETURN_LOG(CreateDec() == AVCS_ERR_OK, "Fatal: CreateDec fail");

    OH_AVFormat *format = OH_AVFormat_Create();
    DEMO_CHECK_AND_RETURN_LOG(format != nullptr, "Fatal: create format fail");
    OH_AVFormat_SetIntValue(format, MediaDescriptionKey::MD_KEY_WIDTH.data(), DEFAULT_WIDTH);
    OH_AVFormat_SetIntValue(format, MediaDescriptionKey::MD_KEY_HEIGHT.data(), DEFAULT_HEIGHT);
    OH_AVFormat_SetIntValue(format, MediaDescriptionKey::MD_KEY_PIXEL_FORMAT.data(),
                            static_cast<int32_t>(VideoPixelFormat::NV12));
    // The only difference from the ordinary decoder demo: turn on I-frame-only decoding.
    OH_AVFormat_SetIntValue(format, OH_MD_KEY_VIDEO_DECODER_ONLY_I_FRAME, 1);

    int32_t ret = OH_VideoDecoder_Configure(videoDec_, format);
    OH_AVFormat_Destroy(format);
    DEMO_CHECK_AND_RETURN_LOG(ret == AVCS_ERR_OK, "Fatal: Configure fail, ret=%d", ret);

    DEMO_CHECK_AND_RETURN_LOG(Start() == AVCS_ERR_OK, "Fatal: Start fail");

    for (int32_t i = 0; i < WAIT_EOS_TIMEOUT_S && isRunning_.load(); ++i) {
        sleep(1);
    }
    if (isRunning_.load()) {
        cout << "[IframeDemo] WARN: wait EOS timeout" << endl;
    }
    Stop();
    Release();

    // With I-frame-only enabled, P/B packets are dropped before decoding, so the
    // number of decoded frames should be close to the IDR frame count of the stream.
    cout << "================ IframeDemo summary ================" << endl;
    cout << "input callbacks : " << g_inputCbCount.load() << endl;
    cout << "pushed packets  : " << g_pushCount.load() << endl;
    cout << "decoded frames  : " << g_outputCount.load() << endl;
    cout << "note: pushed packets includes every packet of the file; only I frames are decoded."
         << endl;
    cout << "====================================================" << endl;
}
