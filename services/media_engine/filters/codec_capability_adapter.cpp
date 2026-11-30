/*
 * Copyright (c) 2021-2026 Huawei Device Co., Ltd.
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

#include "common/log.h"
#include "codec_capability_adapter.h"

namespace {
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = { LOG_CORE, LOG_DOMAIN_SYSTEM_PLAYER, "CodecCapabilityAdapter" };
}


namespace OHOS {
namespace Media {
namespace Pipeline {
CodecCapabilityAdapter::CodecCapabilityAdapter()
{
}

CodecCapabilityAdapter::~CodecCapabilityAdapter()
{
    if (codeclist_) {
        codeclist_ = nullptr;
    }
}

void CodecCapabilityAdapter::Init()
{
    codeclist_ = MediaAVCodec::AVCodecListFactory::CreateAVCodecList();
    MEDIA_LOG_I("CodecCapabilityAdapter Init end");
}

Status CodecCapabilityAdapter::GetAvailableEncoder(std::vector<MediaAVCodec::CapabilityData*> &encoderInfo)
{
    FALSE_RETURN_V_MSG_E(codeclist_ != nullptr, Status::ERROR_NULL_POINTER,
        "codeclist_ is null, Init not called or failed");
    GetAudioEncoder(encoderInfo);
    GetVideoEncoder(encoderInfo);
    return Status::OK;
}

Status CodecCapabilityAdapter::IsWatermarkSupported(std::string &codecMimeType, bool &isWatermarkSupported)
{
    FALSE_RETURN_V_MSG_E(codeclist_ != nullptr, Status::ERROR_NULL_POINTER,
        "codeclist_ is null, Init not called or failed");
    MediaAVCodec::CapabilityData *capabilityData = codeclist_->GetCapability(codecMimeType,
        true, MediaAVCodec::AVCodecCategory::AVCODEC_HARDWARE);
    if (capabilityData != nullptr) {
        if (capabilityData->featuresMap.count(
            static_cast<int32_t>(MediaAVCodec::AVCapabilityFeature::VIDEO_WATERMARK))) {
            isWatermarkSupported = true;
        } else {
            isWatermarkSupported = false;
        }
        return Status::OK;
    }

    capabilityData = codeclist_->GetCapability(codecMimeType, true,
        MediaAVCodec::AVCodecCategory::AVCODEC_SOFTWARE);
    if (capabilityData != nullptr) {
        if (capabilityData->featuresMap.count(
            static_cast<int32_t>(MediaAVCodec::AVCapabilityFeature::VIDEO_WATERMARK))) {
            isWatermarkSupported = true;
        } else {
            isWatermarkSupported = false;
        }
        return Status::OK;
    }

    return Status::ERROR_UNKNOWN;
}

Status CodecCapabilityAdapter::GetCapabilityByMime(const std::string &mime, bool isEncoder,
    MediaAVCodec::AVCodecCategory category, MediaAVCodec::CapabilityData* &capabilityData)
{
    FALSE_RETURN_V_MSG_E(codeclist_ != nullptr, Status::ERROR_NULL_POINTER,
        "codeclist_ is null, Init not called or failed");
    capabilityData = codeclist_->GetCapability(mime, isEncoder, category);
    if (capabilityData != nullptr) {
        return Status::OK;
    }
    MEDIA_LOG_W("No matching capability found for mime: %{public}s, isEncoder: %{public}d, category: %{public}d",
        mime.c_str(), static_cast<int32_t>(isEncoder), static_cast<int32_t>(category));
    return Status::ERROR_UNKNOWN;
}

Status CodecCapabilityAdapter::GetAudioEncoder(std::vector<MediaAVCodec::CapabilityData*> &encoderInfo)
{
    FALSE_RETURN_V_MSG_E(codeclist_ != nullptr, Status::ERROR_NULL_POINTER,
        "codeclist_ is null, Init not called or failed");
    MediaAVCodec::CapabilityData *capabilityData = codeclist_->GetCapability(
        std::string(MediaAVCodec::CodecMimeType::AUDIO_AAC), true, MediaAVCodec::AVCodecCategory::AVCODEC_SOFTWARE);
    if (capabilityData != nullptr) {
        encoderInfo.push_back(capabilityData);
    }
    return Status::OK;
}

Status CodecCapabilityAdapter::GetVideoEncoder(std::vector<MediaAVCodec::CapabilityData*> &encoderInfo)
{
    FALSE_RETURN_V_MSG_E(codeclist_ != nullptr, Status::ERROR_NULL_POINTER,
        "codeclist_ is null, Init not called or failed");
    MediaAVCodec::CapabilityData *capabilityDataAVC = codeclist_->GetCapability(
        std::string(MediaAVCodec::CodecMimeType::VIDEO_AVC), true, MediaAVCodec::AVCodecCategory::AVCODEC_HARDWARE);
    if (capabilityDataAVC != nullptr) {
        encoderInfo.push_back(capabilityDataAVC);
    } else {
        MediaAVCodec::CapabilityData *capabilityDataAVCSoft = codeclist_->GetCapability(
            std::string(MediaAVCodec::CodecMimeType::VIDEO_AVC), true,
            MediaAVCodec::AVCodecCategory::AVCODEC_SOFTWARE);
        if (capabilityDataAVCSoft != nullptr) {
            encoderInfo.push_back(capabilityDataAVCSoft);
        }
    }

    MediaAVCodec::CapabilityData *capabilityDataHEVC = codeclist_->GetCapability(
        std::string(MediaAVCodec::CodecMimeType::VIDEO_HEVC), true, MediaAVCodec::AVCodecCategory::AVCODEC_HARDWARE);
    if (capabilityDataHEVC != nullptr) {
        encoderInfo.push_back(capabilityDataHEVC);
    }
    return Status::OK;
}
} // namespace Pipeline
} // namespace Media
} // namespace OHOS