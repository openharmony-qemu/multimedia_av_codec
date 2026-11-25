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

#include "videodec_reclaim_sample.h"
#include "media_description.h"
#include "unittest_log.h"

namespace {
constexpr int32_t RECLAIM_WAIT_POLL_MS = 10;
} // namespace

namespace OHOS {
namespace MediaAVCodec {
VideoDecReclaimSample::VideoDecReclaimSample()
{
    signal_ = std::make_shared<VDecSignal>();
}

VideoDecReclaimSample::~VideoDecReclaimSample()
{
    (void)Release();
}

bool VideoDecReclaimSample::CreateByName(const std::string &name)
{
    if (decSample_ != nullptr) {
        return false;
    }
    decSample_ = std::make_shared<VideoDecSample>(signal_);
    if (decSample_ == nullptr) {
        return false;
    }
    if (!decSample_->CreateVideoDecMockByName(name)) {
        decSample_ = nullptr;
        return false;
    }
    return true;
}

bool VideoDecReclaimSample::CreateByMime(const std::string &mime)
{
    if (decSample_ != nullptr) {
        return false;
    }
    decSample_ = std::make_shared<VideoDecSample>(signal_);
    if (decSample_ == nullptr) {
        return false;
    }
    if (!decSample_->CreateVideoDecMockByMime(mime)) {
        decSample_ = nullptr;
        return false;
    }
    return true;
}

void VideoDecReclaimSample::SetSource(const std::string &path)
{
    sourcePath_ = path;
    if (decSample_ != nullptr) {
        decSample_->SetSource(path);
    }
}

void VideoDecReclaimSample::SetFormat(int32_t width, int32_t height, int32_t pixelFormat)
{
    width_ = width;
    height_ = height;
    pixelFormat_ = pixelFormat;
}

int32_t VideoDecReclaimSample::SetCallback()
{
    if (decSample_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    if (decSample_->isAVBufferMode_) {
        callbackExt_ = std::make_shared<VDecCallbackTestExt>(signal_);
        if (callbackExt_ == nullptr) {
            return AV_ERR_UNKNOWN;
        }
        return decSample_->SetCallback(callbackExt_);
    }
    callback_ = std::make_shared<VDecCallbackTest>(signal_);
    if (callback_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return decSample_->SetCallback(callback_);
}

int32_t VideoDecReclaimSample::DoConfigure()
{
    if (decSample_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    format_ = FormatMockFactory::CreateFormat();
    if (format_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    format_->PutIntValue(MediaDescriptionKey::MD_KEY_WIDTH, width_);
    format_->PutIntValue(MediaDescriptionKey::MD_KEY_HEIGHT, height_);
    format_->PutIntValue(MediaDescriptionKey::MD_KEY_PIXEL_FORMAT, pixelFormat_);
    return decSample_->Configure(format_);
}

int32_t VideoDecReclaimSample::Configure()
{
    return DoConfigure();
}

int32_t VideoDecReclaimSample::Prepare()
{
    if (decSample_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return decSample_->Prepare();
}

int32_t VideoDecReclaimSample::Start()
{
    if (decSample_ == nullptr || decSample_->videoDec_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    // 回收测试仅做控制面 Start，不依赖输入码流文件，也不等待 EOS
    return decSample_->videoDec_->Start();
}

int32_t VideoDecReclaimSample::Stop()
{
    if (decSample_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return decSample_->Stop();
}

int32_t VideoDecReclaimSample::Flush()
{
    if (decSample_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return decSample_->Flush();
}

int32_t VideoDecReclaimSample::Reset()
{
    if (decSample_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    return decSample_->Reset();
}

int32_t VideoDecReclaimSample::Release()
{
    if (released_ || decSample_ == nullptr) {
        return AV_ERR_OK;
    }
    int32_t ret = decSample_->Release();
    decSample_ = nullptr;
    released_ = true;
    return ret;
}

int32_t VideoDecReclaimSample::RegisterReclaimCallback(const std::function<void()> &callback)
{
    if (decSample_ == nullptr) {
        return AV_ERR_UNKNOWN;
    }
    auto state = reclaimState_;
    int32_t ret = decSample_->RegisterReclaimCallback([state]() {
        std::function<void()> cb;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->reclaimed.store(true);
            cb = state->callback;
        }
        if (cb != nullptr) {
            cb();
        }
    });
    if (ret != AV_ERR_OK) {
        return ret;
    }
    std::lock_guard<std::mutex> lock(state->mutex);
    state->callback = callback;
    return AV_ERR_OK;
}

bool VideoDecReclaimSample::IsReclaimed() const
{
    return reclaimState_->reclaimed.load();
}

bool VideoDecReclaimSample::WaitForReclaim(int32_t timeoutMs)
{
    auto start = std::chrono::steady_clock::now();
    while (!reclaimState_->reclaimed.load()) {
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count();
        if (elapsed >= timeoutMs) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(RECLAIM_WAIT_POLL_MS));
    }
    return reclaimState_->reclaimed.load();
}

int32_t VideoDecReclaimSample::GetLastError() const
{
    return signal_->errorNum;
}

bool VideoDecReclaimSample::IsValid() const
{
    if (decSample_ == nullptr) {
        return false;
    }
    return decSample_->IsValid();
}

std::shared_ptr<VideoDecSample> VideoDecReclaimSample::GetDecSample() const
{
    return decSample_;
}

#ifdef VIDEODEC_CAPI_UNIT_TEST
OH_AVCodec *VideoDecReclaimSample::GetCodec() const
{
    if (decSample_ == nullptr) {
        return nullptr;
    }
    return decSample_->GetCodec();
}
#endif

bool VideoDecReclaimSample::TriggerReclaimByCreatingInstances(const std::string &codecName,
    std::vector<std::shared_ptr<VideoDecReclaimSample>> &victims, int32_t maxInstances)
{
    std::vector<std::shared_ptr<VideoDecReclaimSample>> triggerInstances;
    bool triggered = false;
    for (int32_t i = 0; i < maxInstances && !triggered; ++i) {
        auto instance = std::make_shared<VideoDecReclaimSample>();
        if (!instance->CreateByName(codecName)) {
            break;
        }
        if (instance->SetCallback() != AV_ERR_OK) {
            break;
        }
        if (instance->Configure() != AV_ERR_OK) {
            break;
        }
        if (instance->Prepare() != AV_ERR_OK) {
            break;
        }
        (void)instance->Start();
        triggerInstances.push_back(instance);
        for (const auto &victim : victims) {
            if (victim != nullptr && victim->IsReclaimed()) {
                triggered = true;
                break;
            }
        }
    }
    return triggered;
}
} // namespace MediaAVCodec
} // namespace OHOS
