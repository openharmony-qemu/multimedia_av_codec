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

#ifndef VIDEODEC_RECLAIM_SAMPLE_H
#define VIDEODEC_RECLAIM_SAMPLE_H

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#ifdef VIDEODEC_CAPI_UNIT_TEST
#include "native_avcodec_videodecoder.h"
#endif
#include "func_sample_decoder_base.h"
#include "vdec_async_sample.h"
#include "vcodec_mock.h"

namespace OHOS {
namespace MediaAVCodec {

class VideoDecReclaimSample : public NoCopyable {
public:
    VideoDecReclaimSample();
    ~VideoDecReclaimSample();

    bool CreateByName(const std::string &name);
    bool CreateByMime(const std::string &mime);

    void SetSource(const std::string &path);
    void SetFormat(int32_t width, int32_t height, int32_t pixelFormat);

    int32_t SetCallback();
    int32_t Configure();
    int32_t Prepare();
    int32_t Start();
    int32_t Stop();
    int32_t Flush();
    int32_t Reset();
    int32_t Release();

    int32_t RegisterReclaimCallback(const std::function<void()> &callback);

    bool IsReclaimed() const;
    bool WaitForReclaim(int32_t timeoutMs);
    int32_t GetLastError() const;

    bool IsValid() const;

    // Trigger reclaim by creating instances until one of the victims is reclaimed.
    // Returns true if a callback was received on any victim, false otherwise.
    static bool TriggerReclaimByCreatingInstances(const std::string &codecName,
                                                  std::vector<std::shared_ptr<VideoDecReclaimSample>> &victims,
                                                  int32_t maxInstances);

    std::shared_ptr<VideoDecSample> GetDecSample() const;
#ifdef VIDEODEC_CAPI_UNIT_TEST
    OH_AVCodec *GetCodec() const;
#endif

    static constexpr int32_t DEFAULT_WIDTH = 720;
    static constexpr int32_t DEFAULT_HEIGHT = 1280;
    static constexpr int32_t DEFAULT_PIXEL_FORMAT = static_cast<int32_t>(VideoPixelFormat::NV12);

private:
    int32_t DoConfigure();

    std::shared_ptr<VDecSignal> signal_;
    std::shared_ptr<VDecCallbackTest> callback_;
    std::shared_ptr<VDecCallbackTestExt> callbackExt_;
    std::shared_ptr<VideoDecSample> decSample_;
    std::shared_ptr<FormatMock> format_;

    std::atomic<bool> isReclaimed_{false};
    std::function<void()> reclaimCallback_;

    int32_t width_ = DEFAULT_WIDTH;
    int32_t height_ = DEFAULT_HEIGHT;
    int32_t pixelFormat_ = DEFAULT_PIXEL_FORMAT;
    std::string sourcePath_;
    bool released_ = false;
};

} // namespace MediaAVCodec
} // namespace OHOS

#endif // VIDEODEC_RECLAIM_SAMPLE_H
