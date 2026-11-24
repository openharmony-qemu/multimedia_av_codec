/*
 * Copyright (C) 2023-2025 Huawei Device Co., Ltd.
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

#include <functional>
#include "codec_server.h"
#include "avcodec_errors.h"
#include "avcodec_log.h"
#include "buffer/avbuffer.h"
#include "media_description.h"
#include "meta/meta_key.h"

namespace {
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = {LOG_CORE, LOG_DOMAIN_FRAMEWORK, "CodecServer"};

struct PostProcessingCallbackUserData {
    std::shared_ptr<OHOS::MediaAVCodec::CodecServer> codecServer;
};

void PostProcessingCallbackOnError(int32_t errorCode, void* userData)
{
    CHECK_AND_RETURN_LOG(userData != nullptr, "Post processing callback's userData is nullptr");
    auto callbackUserData = static_cast<PostProcessingCallbackUserData*>(userData);
    auto codecServer = callbackUserData->codecServer;
    CHECK_AND_RETURN_LOG(codecServer != nullptr, "Codec server dose not exit");
    codecServer->PostProcessingOnError(errorCode);
}

void PostProcessingCallbackOnOutputBufferAvailable(uint32_t index, int32_t flag, void* userData)
{
    CHECK_AND_RETURN_LOG(userData != nullptr, "Post processing callback's userData is nullptr");
    auto callbackUserData = static_cast<PostProcessingCallbackUserData*>(userData);
    auto codecServer = callbackUserData->codecServer;
    CHECK_AND_RETURN_LOG(codecServer != nullptr, "Codec server dose not exit");
    codecServer->PostProcessingOnOutputBufferAvailable(index, flag);
}

void PostProcessingCallbackOnOutputFormatChanged(const OHOS::Media::Format& format, void* userData)
{
    CHECK_AND_RETURN_LOG(userData != nullptr, "Post processing callback's userData is nullptr");
    auto callbackUserData = static_cast<PostProcessingCallbackUserData *>(userData);
    auto codecServer = callbackUserData->codecServer;
    CHECK_AND_RETURN_LOG(codecServer != nullptr, "Codec server dose not exit");
    codecServer->PostProcessingOnOutputFormatChanged(format);
}
} // namespace

namespace OHOS {
namespace MediaAVCodec {
using namespace Media;

int32_t CodecServer::CreatePostProcessing(const Format& format)
{
    if (codecType_ != AVCODEC_TYPE_VIDEO_DECODER) {
        return AVCS_ERR_OK;
    }
    int32_t colorSpaceType;
    if (!format.GetIntValue(MediaDescriptionKey::MD_KEY_VIDEO_DECODER_OUTPUT_COLOR_SPACE, colorSpaceType)) {
        return AVCS_ERR_OK;
    }
    CHECK_AND_RETURN_RET_LOG_WITH_TAG(codecBase_, AVCS_ERR_UNKNOWN, "Decoder is not found");
    int32_t ret;
    postProcessing_ = PostProcessingType::Create(codecBase_, format, ret);
    EXPECT_AND_LOGI_WITH_TAG(postProcessing_, "Post processing is configured");

    OnInstanceAdvancedFeatureEvent("PostProcessing", nullptr);
    return ret;
}

int32_t CodecServer::SetCallbackForPostProcessing()
{
    using namespace std::placeholders;
    postProcessingCallback_.onError = std::bind(PostProcessingCallbackOnError, _1, _2);
    postProcessingCallback_.onOutputBufferAvailable =
        std::bind(PostProcessingCallbackOnOutputBufferAvailable, _1, _2, _3);
    postProcessingCallback_.onOutputFormatChanged = std::bind(PostProcessingCallbackOnOutputFormatChanged, _1, _2);
    auto userData = new PostProcessingCallbackUserData;
    CHECK_AND_RETURN_RET_LOG_WITH_TAG(userData != nullptr, AVCS_ERR_NO_MEMORY,
                                      "Failed to create post processing callback userdata");
    userData->codecServer = shared_from_this();
    postProcessingUserData_ = static_cast<void *>(userData);
    return postProcessing_->SetCallback(postProcessingCallback_, postProcessingUserData_);
}

int32_t CodecServer::SetOutputSurfaceForPostProcessing(sptr<Surface> surface)
{
    int32_t ret = postProcessing_->SetOutputSurface(surface);
    CHECK_AND_RETURN_RET_LOG_WITH_TAG(ret == AVCS_ERR_OK, ret, "Set output surface failed");
    return ret;
}

int32_t CodecServer::PreparePostProcessing()
{
    if (!postProcessing_) {
        return AVCS_ERR_OK;
    }

    int32_t ret{AVCS_ERR_OK};
    if (postProcessingUserData_ == nullptr) {
        std::lock_guard<std::shared_mutex> lock(cbMutex_);
        ret = SetCallbackForPostProcessing();
        CHECK_AND_RETURN_RET_LOG_WITH_TAG(ret == AVCS_ERR_OK, ret, "Set callback for post post processing failed");
    }

    if (decodedBufferInfoQueue_ == nullptr) {
        decodedBufferInfoQueue_ = DecodedBufferInfoQueue::Create("DecodedBufferInfoQueue");
        CHECK_AND_RETURN_RET_LOG_WITH_TAG(decodedBufferInfoQueue_, AVCS_ERR_NO_MEMORY,
                                          "Create decoded buffer info queue failed");
    }

    if (postProcessingInputBufferInfoQueue_ == nullptr) {
        postProcessingInputBufferInfoQueue_ =
            PostProcessingBufferInfoQueue::Create("PostProcessingInputBufferInfoQueue");
        CHECK_AND_RETURN_RET_LOG_WITH_TAG(postProcessingInputBufferInfoQueue_, AVCS_ERR_NO_MEMORY,
                                          "Create post processing input buffer info queue failed");
    }

    ret = postProcessing_->Prepare();
    CHECK_AND_RETURN_RET_LOG_WITH_TAG(ret == AVCS_ERR_OK, ret, "Prepare post processing failed");

    AVCODEC_LOGI_WITH_TAG("Post processing is prepared");
    return AVCS_ERR_OK;
}

int32_t CodecServer::StartPostProcessing()
{
    if (!postProcessing_) {
        return AVCS_ERR_OK;
    }
    int32_t ret = postProcessing_->Start();
    if (ret != AVCS_ERR_OK) {
        StatusChanged(ERROR);
        return ret;
    }
    ret = StartPostProcessingTask();
    if (ret != AVCS_ERR_OK) {
        StatusChanged(ERROR);
        return ret;
    }
    AVCODEC_LOGI_WITH_TAG("Post processing is started");
    return ret;
}

int32_t CodecServer::StopPostProcessing()
{
    DeactivatePostProcessingQueue();
    if (postProcessingTask_) {
        postProcessingTask_->Stop();
    }
    if (postProcessing_) {
        int32_t ret = postProcessing_->Stop();
        CHECK_AND_RETURN_RET_LOG_WITH_TAG(ret == AVCS_ERR_OK, ret, "Stop post processing failed");
        AVCODEC_LOGI_WITH_TAG("Post processing is stopped");
    }
    if (decodedBufferInfoQueue_) {
        decodedBufferInfoQueue_->Clear();
    }
    if (postProcessingInputBufferInfoQueue_) {
        postProcessingInputBufferInfoQueue_->Clear();
    }

    return AVCS_ERR_OK;
}

int32_t CodecServer::FlushPostProcessing()
{
    if (!postProcessing_) {
        return AVCS_ERR_OK;
    }
    DeactivatePostProcessingQueue();
    if (postProcessingTask_) {
        postProcessingTask_->Pause();
    }
    auto ret = postProcessing_->Flush();
    if (decodedBufferInfoQueue_) {
        decodedBufferInfoQueue_->Clear();
    }
    if (postProcessingInputBufferInfoQueue_) {
        postProcessingInputBufferInfoQueue_->Clear();
    }

    CHECK_AND_RETURN_RET_LOG_WITH_TAG(ret == AVCS_ERR_OK, ret, "Flush post processing failed");
    AVCODEC_LOGI_WITH_TAG("Post processing is flushed");
    return AVCS_ERR_OK;
}

int32_t CodecServer::ResetPostProcessing()
{
    if (postProcessing_) {
        DeactivatePostProcessingQueue();
        if (postProcessingTask_) {
            postProcessingTask_->Stop();
        }
        postProcessing_->Reset();
        CleanPostProcessingResource();
        postProcessing_.reset();
        AVCODEC_LOGI_WITH_TAG("Post processing is reset");
    }
    return AVCS_ERR_OK;
}

int32_t CodecServer::ReleasePostProcessing()
{
    if (postProcessing_) {
        DeactivatePostProcessingQueue();
        if (postProcessingTask_) {
            postProcessingTask_->Stop();
        }
        postProcessing_->Release();
        CleanPostProcessingResource();
        postProcessing_.reset();
        AVCODEC_LOGI_WITH_TAG("Post processing is released");
    }

    if (postProcessingUserData_ != nullptr) {
        std::lock_guard<std::shared_mutex> lock(cbMutex_);
        auto p = static_cast<PostProcessingCallbackUserData*>(postProcessingUserData_);
        delete p;
        postProcessingUserData_ = nullptr;
    }

    return AVCS_ERR_OK;
}

int32_t CodecServer::ReleaseOutputBufferOfPostProcessing(uint32_t index, bool render)
{
    CHECK_AND_RETURN_RET_LOG_WITH_TAG(postProcessing_, AVCS_ERR_UNKNOWN, "Post processing is null");
    return postProcessing_->ReleaseOutputBuffer(index, render);
}

int32_t CodecServer::GetPostProcessingOutputFormat(Format& format)
{
    postProcessing_->GetOutputFormat(format);
    return AVCS_ERR_OK;
}

int32_t CodecServer::PushDecodedBufferInfo(uint32_t index, std::shared_ptr<AVBuffer> buffer)
{
    CHECK_AND_RETURN_RET_LOG_WITH_TAG(buffer != nullptr, AVCS_ERR_UNKNOWN, "buffer is nullptr!");
    auto info = DecodedBufferInfo(index, *buffer);
    CHECK_AND_RETURN_RET_LOG_WITH_TAG(decodedBufferInfoQueue_, AVCS_ERR_UNKNOWN, "Queue is null");
    auto ret = decodedBufferInfoQueue_->PushWait(info);
    CHECK_AND_RETURN_RET_LOG_WITH_TAG(ret == QueueResult::OK, AVCS_ERR_UNKNOWN, "Push data failed, %{public}s",
                                      QUEUE_RESULT_DESCRIPTION[static_cast<int32_t>(ret)]);
    return AVCS_ERR_OK;
}

void CodecServer::PostProcessingOnError(int32_t errorCode)
{
    std::lock_guard<std::shared_mutex> lock(cbMutex_);
    if (videoCb_ == nullptr) {
        AVCODEC_LOGD_WITH_TAG("Missing video callback");
        return;
    }
    int32_t ret = VPEErrorToAVCSError(errorCode);
    AVCODEC_LOGW_WITH_TAG("PostProcessingOnError, errorCodec:%{public}d -> %{public}d", errorCode, ret);
    videoCb_->OnError(AVCodecErrorType::AVCODEC_ERROR_INTERNAL, ret);
}

void CodecServer::PostProcessingOnOutputBufferAvailable(uint32_t index, int32_t flag)
{
    std::shared_ptr<AVBuffer> buffer;
    {
        std::lock_guard<std::shared_mutex> lock(cbMutex_);
        if (videoCb_ == nullptr) {
            AVCODEC_LOGD_WITH_TAG("Missing video callback");
            return;
        }
        CHECK_AND_RETURN_LOG_WITH_TAG(postProcessingInputBufferInfoQueue_, "Queue is null");
        DecodedBufferInfo info;
        auto ret = postProcessingInputBufferInfoQueue_->PopWait(info);
        CHECK_AND_RETURN_LOG_WITH_TAG(ret == QueueResult::OK, "Get data failed, %{public}s",
            QUEUE_RESULT_DESCRIPTION[static_cast<int32_t>(ret)]);
        if (flag == 1) { // 1: EOS flag
            info.flag = AVCODEC_BUFFER_FLAG_EOS;
            AVCODEC_LOGI_WITH_TAG("Catch EOS frame");
        }
        buffer = info.CreateAVBuffer();
        CHECK_AND_RETURN_LOG_WITH_TAG(buffer != nullptr, "Create AVBuffer failed");
    }
    HandleOutputBufferAvailability(index, buffer);
}

void CodecServer::PostProcessingOnOutputFormatChanged(const Format& format)
{
    std::lock_guard<std::shared_mutex> lock(cbMutex_);
    if (videoCb_ == nullptr) {
        AVCODEC_LOGD_WITH_TAG("Missing video callback");
        return;
    }
    int32_t width = 0;
    if (format.GetIntValue(Media::Tag::VIDEO_WIDTH, width)) {
        outputFormatChanged_.PutIntValue(Media::Tag::VIDEO_WIDTH, width);
        outputFormatChanged_.PutIntValue(Media::Tag::VIDEO_PIC_WIDTH, width);
    }
    int32_t height = 0;
    if (format.GetIntValue(Media::Tag::VIDEO_HEIGHT, height)) {
        outputFormatChanged_.PutIntValue(Media::Tag::VIDEO_HEIGHT, height);
        outputFormatChanged_.PutIntValue(Media::Tag::VIDEO_PIC_HEIGHT, height);
    }
    int32_t stride = 0;
    if (format.GetIntValue(Media::Tag::VIDEO_STRIDE, stride)) {
        outputFormatChanged_.PutIntValue(Media::Tag::VIDEO_STRIDE, stride);
    }
    int32_t sliceHeight = 0;
    if (format.GetIntValue(Media::Tag::VIDEO_SLICE_HEIGHT, sliceHeight)) {
        outputFormatChanged_.PutIntValue(Media::Tag::VIDEO_SLICE_HEIGHT, sliceHeight);
    }
    int32_t outputColorSpace = 0;
    if (format.GetIntValue(Media::Tag::VIDEO_DECODER_OUTPUT_COLOR_SPACE, outputColorSpace)) {
        outputFormatChanged_.PutIntValue(Media::Tag::VIDEO_DECODER_OUTPUT_COLOR_SPACE, outputColorSpace);
    }
    videoCb_->OnOutputFormatChanged(outputFormatChanged_);
}

int32_t CodecServer::StartPostProcessingTask()
{
    if (!postProcessingTask_) {
        postProcessingTask_ = std::make_unique<TaskThread>("PostProcessing");
        CHECK_AND_RETURN_RET_LOG_WITH_TAG(postProcessingTask_, AVCS_ERR_UNKNOWN, "Create task post processing failed");
        std::function<void()> task = std::bind(&CodecServer::PostProcessingTask, this);
        postProcessingTask_->RegisterHandler(task);
    }
    if (decodedBufferInfoQueue_) {
        decodedBufferInfoQueue_->Activate();
    }
    if (postProcessingInputBufferInfoQueue_) {
        postProcessingInputBufferInfoQueue_->Activate();
    }
    postProcessingTask_->Start();

    return AVCS_ERR_OK;
}

void CodecServer::PostProcessingTask()
{
    CHECK_AND_RETURN_LOG_WITH_TAG(decodedBufferInfoQueue_ && postProcessingInputBufferInfoQueue_, "Queue is null");
    DecodedBufferInfo info;
    auto ret = decodedBufferInfoQueue_->PopWait(info);
    CHECK_AND_RETURN_LOG_WITH_TAG(ret == QueueResult::OK, "Get data failed, %{public}s",
                                  QUEUE_RESULT_DESCRIPTION[static_cast<int32_t>(ret)]);
    ret = postProcessingInputBufferInfoQueue_->PushWait(info);
    CHECK_AND_RETURN_LOG_WITH_TAG(ret == QueueResult::OK, "Push data failed, %{public}s",
                                  QUEUE_RESULT_DESCRIPTION[static_cast<int32_t>(ret)]);
    if (info.flag == AVCODEC_BUFFER_FLAG_EOS) {
        AVCODEC_LOGI_WITH_TAG("Catch EOS frame, notify post processing eos");
        postProcessing_->NotifyEos();
    }
    (void)ReleaseOutputBufferOfCodec(info.index, true);
}

void CodecServer::DeactivatePostProcessingQueue()
{
    if (decodedBufferInfoQueue_) {
        decodedBufferInfoQueue_->Deactivate();
    }
    if (postProcessingInputBufferInfoQueue_) {
        postProcessingInputBufferInfoQueue_->Deactivate();
    }
}

void CodecServer::CleanPostProcessingResource()
{
    std::lock_guard<std::shared_mutex> lock(cbMutex_);
    postProcessingCallback_.onError = nullptr;
    postProcessingCallback_.onOutputBufferAvailable = nullptr;
    postProcessingCallback_.onOutputFormatChanged = nullptr;
    if (postProcessingTask_) {
        postProcessingTask_.reset();
    }
    if (decodedBufferInfoQueue_) {
        decodedBufferInfoQueue_.reset();
    }
    if (postProcessingInputBufferInfoQueue_) {
        postProcessingInputBufferInfoQueue_.reset();
    }
}

CodecServer::DecodedBufferInfo::DecodedBufferInfo(uint32_t index, AVBuffer &buffer)
{
    this->index = index;
    this->pts   = buffer.pts_;
    this->flag  = buffer.flag_;
}

std::shared_ptr<AVBuffer> CodecServer::DecodedBufferInfo::CreateAVBuffer()
{
    auto buffer = AVBuffer::CreateAVBuffer();
    CHECK_AND_RETURN_RET_LOG(buffer != nullptr, nullptr, "Create AVBuffer failed");
    buffer->pts_  = this->pts;
    buffer->flag_ = this->flag;
    return buffer;
}
} // namespace MediaAVCodec
} // namespace OHOS
