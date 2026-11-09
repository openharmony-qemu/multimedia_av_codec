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

#ifndef AVCODEC_VIDEO_DECODER_IFRAME_DEMO_H
#define AVCODEC_VIDEO_DECODER_IFRAME_DEMO_H

#include <atomic>
#include <condition_variable>
#include <fstream>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>

#include "nocopyable.h"
#include "native_avcodec_videodecoder.h"

#ifdef __cplusplus
extern "C" {
#endif
#include "libavcodec/avcodec.h"
#ifdef __cplusplus
}
#endif

namespace OHOS {
namespace MediaAVCodec {
namespace VideoDemo {
class IframeSignal {
public:
    std::mutex inMutex_;
    std::mutex outMutex_;
    std::condition_variable inCond_;
    std::condition_variable outCond_;
    std::queue<uint32_t> inQueue_;
    std::queue<uint32_t> outQueue_;
    std::queue<OH_AVMemory *> inBufferQueue_;
    std::queue<OH_AVMemory *> outBufferQueue_;
    std::queue<OH_AVCodecBufferAttr> attrQueue_;
};

// A minimal H.264 software-decoding demo that turns on the I-frame-only sub-feature
// (OH_MD_KEY_VIDEO_DECODER_ONLY_I_FRAME). Everything is pushed to the decoder; SFD
// drops the non-I packets internally and returns those input buffers back to us.
class VDecIframeDemo : public NoCopyable {
public:
    VDecIframeDemo();
    virtual ~VDecIframeDemo();

    void RunCase(const std::string &inputPath, const std::string &outputPath);

private:
    int32_t CreateDec();
    int32_t Start();
    void Stop();
    void Release();
    int32_t ExtractPacket();
    void InputFunc();
    void OutputFunc();

    std::atomic<bool> isRunning_{false};
    std::string inputPath_;
    std::string outputPath_;
    std::unique_ptr<std::ifstream> inputFile_{nullptr};
    std::unique_ptr<std::ofstream> outFile_{nullptr};
    std::unique_ptr<std::thread> inputLoop_{nullptr};
    std::unique_ptr<std::thread> outputLoop_{nullptr};
    OH_AVCodec *videoDec_{nullptr};
    IframeSignal *signal_{nullptr};
    struct OH_AVCodecAsyncCallback cb_ {};
    bool isFirstFrame_{true};
    bool fileEnd_{false};
    int64_t timeStamp_{0};

    // ffmpeg parser for Annex-B packet splitting
    const AVCodec *codec_{nullptr};
    AVCodecParserContext *parser_{nullptr};
    AVCodecContext *codecCtx_{nullptr};
    AVPacket *pkt_{nullptr};
    size_t dataSize_{0};
    uint8_t *data_{nullptr};

    static constexpr int32_t VIDEO_INBUF_SIZE = 10240;
    static constexpr int32_t VIDEO_REFILL_THRESH = 4096;
    static constexpr uint32_t FRAME_DURATION_US = 33000;
    static constexpr int32_t WAIT_EOS_TIMEOUT_S = 60;
    uint8_t inbuf_[VIDEO_INBUF_SIZE + AV_INPUT_BUFFER_PADDING_SIZE] = {0};
};
} // namespace VideoDemo
} // namespace MediaAVCodec
} // namespace OHOS
#endif // AVCODEC_VIDEO_DECODER_IFRAME_DEMO_H
