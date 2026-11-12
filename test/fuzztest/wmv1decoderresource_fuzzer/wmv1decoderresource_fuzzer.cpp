/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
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

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fuzzer/FuzzedDataProvider.h>
#include "native_avcodec_base.h"
#include "native_avcodec_videodecoder.h"
#include "native_averrors.h"
#include "videodec_sample.h"

#define FUZZ_PROJECT_NAME "wmv1decoderresource_fuzzer"

using namespace std;
using namespace OHOS;
using namespace OHOS::Media;

static VDecFuzzSample *vDecSample = nullptr;

namespace OHOS {
namespace {
// WMV1 解码器能力：宽高 [16, 4096] 且 2 对齐，帧率 [1, 60]
constexpr uint32_t MIN_LENGTH = 16;
constexpr uint32_t MAX_LENGTH = 4096;
constexpr double MIN_FRAME_RATE = 1.0;
constexpr double MAX_FRAME_RATE = 60.0;
constexpr uint32_t ALIGNMENT = 2;
constexpr const char *WMV1_DECODER_NAME = "OH.Media.Codec.Decoder.Video.WMV1";

uint32_t AlignToEven(uint32_t value)
{
    return (value % ALIGNMENT != 0U) ? (value - 1U) : value;
}

void Release()
{
    vDecSample->Release();
    delete vDecSample;
    vDecSample = nullptr;
}
} // namespace

bool Wmv1decoderResourceFuzzTest(const uint8_t *data, size_t size)
{
    FuzzedDataProvider fdp(data, size);
    if (vDecSample == nullptr) {
        vDecSample = new VDecFuzzSample();
        // WMV1 无 profile/level 信息，码流头自带全部解码参数，这里只按能力范围构造宽高
        vDecSample->defaultWidth =
            AlignToEven(std::clamp(fdp.ConsumeIntegral<uint32_t>(), MIN_LENGTH, MAX_LENGTH));
        vDecSample->defaultHeight =
            AlignToEven(std::clamp(fdp.ConsumeIntegral<uint32_t>(), MIN_LENGTH, MAX_LENGTH));
        vDecSample->defaultFrameRate = static_cast<uint32_t>(
            std::clamp(fdp.ConsumeFloatingPoint<double>(), MIN_FRAME_RATE, MAX_FRAME_RATE));
        if (vDecSample->CreateVideoDecoder(WMV1_DECODER_NAME) != AV_ERR_OK) {
            Release();
            return false;
        }
        int32_t ret = vDecSample->ConfigureVideoDecoder();
        if (ret != AV_ERR_OK) {
            Release();
            return false;
        }
        ret = vDecSample->SetVideoDecoderCallback();
        if (ret != AV_ERR_OK) {
            Release();
            return false;
        }
        ret = vDecSample->Start();
        if (ret != AV_ERR_OK) {
            Release();
            return false;
        }
    }
    auto remainingData = fdp.ConsumeRemainingBytes<uint8_t>();
    OH_AVErrCode ret = vDecSample->InputFuncFUZZ(remainingData.data(), remainingData.size());
    if (ret != AV_ERR_OK) {
        vDecSample->Flush();
        vDecSample->Stop();
        vDecSample->Reset();
        Release();
        return false;
    }
    return true;
}
} // namespace OHOS

/* Fuzzer entry point */
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    /* Run your code on data */
    OHOS::Wmv1decoderResourceFuzzTest(data, size);
    return 0;
}
