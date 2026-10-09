/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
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

#include "reclaim_inner_callback.h"
#include "av_common.h"
#include "media_description.h"
#include "videodec_reclaim_sample.h"

using namespace OHOS::Media;
using namespace ReclaimTest;

namespace OHOS {
namespace MediaAVCodec {
void TestVideoDecCallback::OnError(AVCodecErrorType errorType, int32_t errorCode)
{
    (void)errorType;
    (void)errorCode;
}

void TestVideoDecCallback::OnOutputFormatChanged(const Format &format)
{
    (void)format;
}

void TestVideoDecCallback::OnInputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer)
{
    (void)index;
    (void)buffer;
}

void TestVideoDecCallback::OnOutputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer)
{
    (void)index;
    (void)buffer;
}

Format MakeDefaultFormat()
{
    Format format;
    format.PutIntValue(MediaDescriptionKey::MD_KEY_WIDTH, TEST_WIDTH);
    format.PutIntValue(MediaDescriptionKey::MD_KEY_HEIGHT, TEST_HEIGHT);
    format.PutIntValue(MediaDescriptionKey::MD_KEY_PIXEL_FORMAT, static_cast<int32_t>(VideoPixelFormat::NV12));
    return format;
}
} // namespace MediaAVCodec
} // namespace OHOS
