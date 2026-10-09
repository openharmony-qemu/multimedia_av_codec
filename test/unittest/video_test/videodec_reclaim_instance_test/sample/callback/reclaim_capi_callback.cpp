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

#include "reclaim_capi_callback.h"
#include "av_common.h"
#include "native_avcodec_videodecoder.h"
#include "native_averrors.h"
#include "native_avformat.h"

using namespace OHOS::Media;
using namespace OHOS::MediaAVCodec;

namespace ReclaimTest {
void CapiOnError(OH_AVCodec *codec, int32_t errorCode, void *userData)
{
    (void)codec;
    (void)errorCode;
    (void)userData;
}

void CapiOnStreamChanged(OH_AVCodec *codec, OH_AVFormat *format, void *userData)
{
    (void)codec;
    (void)format;
    (void)userData;
}

void CapiOnNeedInputBuffer(OH_AVCodec *codec, uint32_t index, OH_AVBuffer *buffer, void *userData)
{
    (void)codec;
    (void)index;
    (void)buffer;
    (void)userData;
}

void CapiOnNewOutputBuffer(OH_AVCodec *codec, uint32_t index, OH_AVBuffer *buffer, void *userData)
{
    (void)codec;
    (void)index;
    (void)buffer;
    (void)userData;
}

int32_t RegisterNoopCallback(OH_AVCodec *codec)
{
    OH_AVCodecCallback callback = {CapiOnError, CapiOnStreamChanged, CapiOnNeedInputBuffer, CapiOnNewOutputBuffer};
    return OH_VideoDecoder_RegisterCallback(codec, callback, nullptr);
}

void CapiReclaimCallback(OH_AVCodec *codec, void *userData)
{
    auto *ctx = static_cast<CapiCbCtx *>(userData);
    ctx->cbCount.fetch_add(1);
    ctx->threadName = ThreadNameOfCurrent();
    ctx->udOk.store(userData == ctx->expectUserData);
    OH_AVFormat *format = MakeCapiFormat();
    if (format != nullptr) {
        ctx->entryConfigure.store(OH_VideoDecoder_Configure(codec, format));
        OH_AVFormat_Destroy(format);
    }
    {
        std::lock_guard<std::mutex> lock(ctx->mtx);
        ctx->fired = true;
    }
    ctx->cv.notify_all();
}

void CapiDestroyInCallback(OH_AVCodec *codec, void *userData)
{
    auto *ctx = static_cast<CapiCbCtx *>(userData);
    ctx->cbCount.fetch_add(1);
    ctx->threadName = ThreadNameOfCurrent();
    ctx->udOk.store(userData == ctx->expectUserData);
    ctx->destroyRet.store(OH_VideoDecoder_Destroy(codec)); // 回调内最后一个动作
    {
        std::lock_guard<std::mutex> lock(ctx->mtx);
        ctx->fired = true;
    }
    ctx->cv.notify_all();
}

void CapiOrderingCallback(OH_AVCodec *codec, void *userData)
{
    (void)codec;
    auto *ctx = static_cast<CapiCbCtx *>(userData);
    ctx->cbCount.fetch_add(1);
    ctx->entryNs.store(NowNs());
    {
        std::lock_guard<std::mutex> lock(ctx->mtx);
        ctx->fired = true;
    }
    ctx->cv.notify_all();
}

OH_AVFormat *MakeCapiFormat()
{
    OH_AVFormat *format = OH_AVFormat_Create();
    if (format != nullptr) {
        OH_AVFormat_SetIntValue(format, OH_MD_KEY_WIDTH, TEST_WIDTH);
        OH_AVFormat_SetIntValue(format, OH_MD_KEY_HEIGHT, TEST_HEIGHT);
        OH_AVFormat_SetIntValue(format, OH_MD_KEY_PIXEL_FORMAT, static_cast<int32_t>(VideoPixelFormat::NV12));
    }
    return format;
}
} // namespace ReclaimTest
