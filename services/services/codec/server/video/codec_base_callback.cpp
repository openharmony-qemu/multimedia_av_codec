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

#include "codec_server.h"
#include "avcodec_log.h"
#include "xperf_service_action_type.h"
#include "xperf_service_client.h"

namespace OHOS {
namespace MediaAVCodec {
namespace {
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = {LOG_CORE, LOG_DOMAIN_FRAMEWORK, "CodecServer"};
} // namespace
using OHOS::HiviewDFX::XperfServiceClient;
using OHOS::HiviewDFX::DomainId;

CodecBaseCallback::CodecBaseCallback(const std::shared_ptr<CodecServer> &codec) : weakCodec_(codec)
{
    AVCODEC_LOGD("Instances create");
}

CodecBaseCallback::~CodecBaseCallback()
{
    AVCODEC_LOGD("Instances destroy");
}

void CodecBaseCallback::OnError(AVCodecErrorType errorType, int32_t errorCode)
{
    std::shared_ptr<CodecServer> codec = weakCodec_.lock();
    CHECK_AND_RETURN_LOG(codec != nullptr, "codec is nullptr!");
    codec->OnError(errorType, errorCode);
}

void CodecBaseCallback::OnOutputFormatChanged(const Format &format)
{
    std::shared_ptr<CodecServer> codec = weakCodec_.lock();
    CHECK_AND_RETURN_LOG(codec != nullptr, "codec is nullptr!");
    codec->OnOutputFormatChanged(format);
}

void CodecBaseCallback::OnMemoryChanged(uint32_t dmaSize)
{
    std::shared_ptr<CodecServer> codec = weakCodec_.lock();
    CHECK_AND_RETURN_LOG(codec != nullptr, "codec is nullptr!");
    codec->OnMemoryChanged(dmaSize);
}

void CodecBaseCallback::OnFrameDropped(int64_t pts)
{
    std::shared_ptr<CodecServer> codec = weakCodec_.lock();
    CHECK_AND_RETURN_LOG(codec != nullptr, "codec is nullptr!");
    codec->OnFrameDropped(pts);
}

void CodecBaseCallback::OnInputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer)
{
    std::shared_ptr<CodecServer> codec = weakCodec_.lock();
    CHECK_AND_RETURN_LOG(codec != nullptr, "codec is nullptr!");
    codec->OnInputBufferAvailable(index, buffer);
}

void CodecBaseCallback::OnOutputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer)
{
    std::shared_ptr<CodecServer> codec = weakCodec_.lock();
    CHECK_AND_RETURN_LOG(codec != nullptr, "codec is nullptr!");
    codec->OnOutputBufferAvailable(index, buffer);
}

void CodecBaseCallback::OnOutputBufferBinded(std::map<uint32_t, sptr<SurfaceBuffer>> &bufferMap)
{
    std::shared_ptr<CodecServer> codec = weakCodec_.lock();
    CHECK_AND_RETURN_LOG(codec != nullptr, "codec is nullptr!");
    codec->OnOutputBufferBinded(bufferMap);
}

void CodecBaseCallback::OnOutputBufferUnbinded()
{
    std::shared_ptr<CodecServer> codec = weakCodec_.lock();
    CHECK_AND_RETURN_LOG(codec != nullptr, "codec is nullptr!");
    codec->OnOutputBufferUnbinded();
}

void CodecBaseCallback::OnXperfEvent(int eventType, const std::string& msg)
{
    AVCODEC_LOGD("type:%{public}d msg:%{public}s", eventType, msg.c_str());
    XperfServiceClient::GetInstance().NotifyToXperf(DomainId::AVCODEC, eventType, msg);
}
} // namespace MediaAVCodec
} // namespace OHOS
