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

#include <limits>
#include "codec_server.h"
#include "buffer/avbuffer.h"
#include "meta/meta.h"

namespace OHOS {
namespace MediaAVCodec {
void CodecServer::InitDecodedOutputPublishing()
{
    std::lock_guard<std::mutex> cacheLock(decodedOutputMutex_);
    decodedOutputGeneration_ =
        decodedOutputGeneration_ == std::numeric_limits<uint64_t>::max() ? 0 : decodedOutputGeneration_ + 1;
    decodedOutputFrames_.clear();
    decodedOutputPublishing_ = codecType_ == AVCODEC_TYPE_VIDEO_DECODER && isSurfaceMode_ &&
        !postProcessing_ && !isLocalReleaseMode_ && drmDecryptor_ == nullptr &&
        codecName_.find(".secure") == std::string::npos;
}

std::shared_ptr<AVBuffer> CodecServer::CreateDecodedSnapshot(const std::shared_ptr<AVBuffer> &attributes,
    const sptr<SurfaceBuffer> &surface)
{
    if (attributes == nullptr || surface == nullptr) {
        return nullptr;
    }
    auto snapshot = AVBuffer::CreateAVBuffer(surface);
    if (snapshot != nullptr) {
        snapshot->pts_ = attributes->pts_;
        snapshot->dts_ = attributes->dts_;
        snapshot->duration_ = attributes->duration_;
        snapshot->flag_ = attributes->flag_;
        if (attributes->meta_ != nullptr) {
            snapshot->meta_ = std::make_shared<Media::Meta>(*attributes->meta_);
        }
    }
    return snapshot;
}
} // namespace MediaAVCodec
} // namespace OHOS
