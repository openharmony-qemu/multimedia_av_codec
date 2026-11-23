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
#include <cstddef>
#include <cstdint>
#include "native_avcodec_base.h"
#include "native_avformat.h"
#include "videodec_sample.h"
#include <fuzzer/FuzzedDataProvider.h>

#define FUZZ_PROJECT_NAME "wmv1decodersetparameter_fuzzer"

using namespace std;
using namespace OHOS;
using namespace OHOS::Media;

static VDecFuzzSample *vDecSample = nullptr;
constexpr int32_t DEFAULT_WIDTH = 720;
constexpr int32_t DEFAULT_HEIGHT = 480;
constexpr double DEFAULT_FRAME_RATE = 30.0;
constexpr const char *WMV1_DECODER_NAME = "OH.Media.Codec.Decoder.Video.WMV1";

namespace {
OH_AVFormat *format = nullptr;

void SetFormatValue(const uint8_t *data, size_t size)
{
    format = OH_AVFormat_CreateVideoFormat(OH_AVCODEC_MIMETYPE_VIDEO_WMV1, DEFAULT_WIDTH, DEFAULT_HEIGHT);
    FuzzedDataProvider fdp(data, size);
    int32_t bitrate = fdp.ConsumeIntegral<int32_t>();
    int32_t maxInputSize = fdp.ConsumeIntegral<int32_t>();
    int32_t width = fdp.ConsumeIntegral<int32_t>();
    int32_t height = fdp.ConsumeIntegral<int32_t>();
    int32_t pixelFormat = fdp.ConsumeIntegral<int32_t>();
    int32_t rotation = fdp.ConsumeIntegral<int32_t>();
    int32_t scalingMode = fdp.ConsumeIntegral<int32_t>();
    int32_t outputColorSpace = fdp.ConsumeIntegral<int32_t>();
    int64_t duration = fdp.ConsumeIntegral<int64_t>();
    double frameRate = fdp.ConsumeFloatingPoint<double>();

    OH_AVFormat_SetIntValue(format, OH_MD_KEY_BITRATE, bitrate);
    OH_AVFormat_SetIntValue(format, OH_MD_KEY_MAX_INPUT_SIZE, maxInputSize);
    OH_AVFormat_SetIntValue(format, OH_MD_KEY_WIDTH, width);
    OH_AVFormat_SetIntValue(format, OH_MD_KEY_HEIGHT, height);
    OH_AVFormat_SetIntValue(format, OH_MD_KEY_PIXEL_FORMAT, pixelFormat);
    OH_AVFormat_SetIntValue(format, OH_MD_KEY_ROTATION, rotation);
    OH_AVFormat_SetIntValue(format, OH_MD_KEY_SCALING_MODE, scalingMode);
    OH_AVFormat_SetIntValue(format, OH_MD_KEY_VIDEO_DECODER_OUTPUT_COLOR_SPACE, outputColorSpace);
    OH_AVFormat_SetLongValue(format, OH_MD_KEY_DURATION, duration);
    OH_AVFormat_SetDoubleValue(format, OH_MD_KEY_FRAME_RATE, frameRate);
}
} // namespace

namespace OHOS {
bool Wmv1decoderSetParameterFuzzTest(const uint8_t *data, size_t size)
{
    if (size < sizeof(int64_t)) {
        return false;
    }
    if (vDecSample == nullptr) {
        vDecSample = new VDecFuzzSample();
        vDecSample->defaultWidth = DEFAULT_WIDTH;
        vDecSample->defaultHeight = DEFAULT_HEIGHT;
        vDecSample->defaultFrameRate = DEFAULT_FRAME_RATE;
        vDecSample->isSurfMode = true;
        // WMV1 只有单一 profile/level，运行期只下发解码相关参数
        if (vDecSample->CreateVideoDecoder(WMV1_DECODER_NAME) != AV_ERR_OK) {
            delete vDecSample;
            vDecSample = nullptr;
            return false;
        }
        if (vDecSample->ConfigureVideoDecoder() != AV_ERR_OK) {
            delete vDecSample;
            vDecSample = nullptr;
            return false;
        }
        if (vDecSample->SetVideoDecoderCallback() != AV_ERR_OK) {
            delete vDecSample;
            vDecSample = nullptr;
            return false;
        }
        if (vDecSample->Start() != AV_ERR_OK) {
            delete vDecSample;
            vDecSample = nullptr;
            return false;
        }
    }

    SetFormatValue(data, size);
    vDecSample->SetParameter(format);
    OH_AVFormat_Destroy(format);
    format = nullptr;
    delete vDecSample;
    vDecSample = nullptr;
    return true;
}
} // namespace OHOS

/* Fuzzer entry point */
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    /* Run your code on data */
    OHOS::Wmv1decoderSetParameterFuzzTest(data, size);
    return 0;
}
