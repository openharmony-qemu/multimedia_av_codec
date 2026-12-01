/*
 * Copyright (C) 2024 Huawei Device Co., Ltd.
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

#include "codec_param_checker.h"
#include <unordered_map>
#include <vector>
#include <memory>
#include <string>
#include <algorithm>
#include <cctype>
#include "avcodec_log.h"
#include "avcodec_errors.h"
#include "avcodec_trace.h"
#include "codec_ability_singleton.h"
#include "media_description.h"
#include "meta/meta_key.h"
#include "temporal_scalability.h"
#include "meta/video_types.h"
#include "surface_type.h"

namespace {
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = {LOG_CORE, LOG_DOMAIN_FRAMEWORK, "CodecParamChecker"};
using namespace OHOS::Media;
using namespace OHOS::MediaAVCodec;

constexpr int32_t DEFAULT_QUALITY = 50;
constexpr int32_t DEFAULT_I_FRAME_INTERVAL = 1000;

const std::unordered_map<CodecScenario, std::string_view> CODEC_SCENARIO_TO_STRING = {
    {CodecScenario::CODEC_SCENARIO_ENC_NORMAL, "encoder normal"},
    {CodecScenario::CODEC_SCENARIO_ENC_TEMPORAL_SCALABILITY, "encoder temporal scalability"},
    {CodecScenario::CODEC_SCENARIO_ENC_ENABLE_B_FRAME, "encoder enable b frame"},
    {CodecScenario::CODEC_SCENARIO_DEC_NORMAL, "decoder normal"},
};

template<class T> void PrintParam(bool paramExist, const std::string_view tag, T value)
{
    if (!paramExist) {
        return;
    }
    using namespace std::string_literals;
    std::string logMsg = "Param "s + tag.data() + " set, value: "s + std::to_string(value);
    AVCODEC_LOGI("%{public}s", logMsg.c_str());
}

template<class T> void PrintParam(bool paramExist, const std::string_view tag, T value1, T value2)
{
    if (!paramExist) {
        return;
    }
    using namespace std::string_literals;
    std::string logMsg = "Param "s + tag.data() + " set, value: "s +
        std::to_string(value1) + " - " + std::to_string(value2);
    AVCODEC_LOGI("%{public}s", logMsg.c_str());
}

inline void PrintCodecScenario(CodecScenario scenario)
{
    auto scenarioName = CODEC_SCENARIO_TO_STRING.find(scenario);
    if (scenarioName != CODEC_SCENARIO_TO_STRING.end()) {
        AVCODEC_LOGD("Codec scenario is %{public}s", scenarioName->second.data());
    } else {
        AVCODEC_LOGD("Codec scenario is %{public}d", scenario);
    }
}

template<class T> bool IsSupported(std::vector<T> cap, T value)
{
    return std::find(cap.begin(), cap.end(), value) != cap.end();
}

// Video scenario checker
std::optional<CodecScenario> TemporalScalabilityChecker(CapabilityData &capData, const Format &format,
                                                        AVCodecType codecType);
std::optional<CodecScenario> BFrameScenarioChecker(CapabilityData &capData, const Format &format,
                                                   AVCodecType codecType);

// Video codec checker
int32_t ResolutionChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t PixelFormatChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t FramerateChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t BitrateAndQualityChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t VideoProfileChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t RotationChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t QPChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t IFrameIntervalChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t TemporalGopSizeChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t TemporalGopReferenceModeChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t UniformlyScaledReferenceChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t ColorPrimariesChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t TransferCharacteristicsChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t MatrixCoefficientsChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t LTRFrameCountChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t ScalingModeChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t OutputInDecodingOrderChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t OnlyIFrameChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t PostProcessingChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t BFrameParamChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t OpenGopParamChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t TransformTypeChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t VideoCodecScenarioChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t MaxFrameDelayCountChecker(CapabilityData &capData, Format &format, CodecScenario scenario);
int32_t CodecDmaTagChecker(CapabilityData &capData, Format &format, CodecScenario scenario);

// Checkers list define
using ScenarioCheckerType =
    std::optional<CodecScenario> (*)(CapabilityData &capData, const Format &format, AVCodecType codecType);
using ParamCheckerType = int32_t (*)(CapabilityData &capData, Format &format, CodecScenario scenario);
using ScenarioCheckerListType = std::vector<ScenarioCheckerType>;
using ParamCheckerListType = std::vector<ParamCheckerType>;
const ParamCheckerListType VIDEO_ENCODER_CONFIGURE_CHECKER_LIST = {
    ResolutionChecker,
    PixelFormatChecker,
    FramerateChecker,
    BitrateAndQualityChecker,
    VideoProfileChecker,
    QPChecker,
    IFrameIntervalChecker,
    ColorPrimariesChecker,
    TransferCharacteristicsChecker,
    MatrixCoefficientsChecker,
    LTRFrameCountChecker,
    BFrameParamChecker,
    OpenGopParamChecker,
    VideoCodecScenarioChecker,
    MaxFrameDelayCountChecker,
    CodecDmaTagChecker,
};

const ParamCheckerListType VIDEO_ENCODER_TEMPORAL_SCALABILITY_CONFIGURE_CHECKER_LIST = {
    ResolutionChecker,
    PixelFormatChecker,
    FramerateChecker,
    BitrateAndQualityChecker,
    VideoProfileChecker,
    QPChecker,
    IFrameIntervalChecker,
    TemporalGopSizeChecker,
    TemporalGopReferenceModeChecker,
    UniformlyScaledReferenceChecker,
    ColorPrimariesChecker,
    TransferCharacteristicsChecker,
    MatrixCoefficientsChecker,
    LTRFrameCountChecker,
    OpenGopParamChecker,
    VideoCodecScenarioChecker,
    MaxFrameDelayCountChecker,
    CodecDmaTagChecker,
};

const ParamCheckerListType VIDEO_DECODER_CONFIGURE_CHECKER_LIST = {
    ResolutionChecker,
    PixelFormatChecker,
    FramerateChecker,
    RotationChecker,
    ScalingModeChecker,
    PostProcessingChecker,
    TransformTypeChecker,
    OutputInDecodingOrderChecker,
    OnlyIFrameChecker,
    CodecDmaTagChecker,
};

const ParamCheckerListType VIDEO_ENCODER_PARAMETER_CHECKER_LIST = {
    FramerateChecker,
    BitrateAndQualityChecker,
    QPChecker,
};

const ParamCheckerListType VIDEO_DECODER_PARAMETER_CHECKER_LIST = {
    TransformTypeChecker,
};

const ScenarioCheckerListType VIDEO_SCENARIO_CHECKER_LIST = {
    BFrameScenarioChecker,
    TemporalScalabilityChecker,
};

const std::vector<std::string_view> FORMAT_MERGE_LIST = {
    MediaDescriptionKey::MD_KEY_BITRATE,
    MediaDescriptionKey::MD_KEY_QUALITY,
    MediaDescriptionKey::MD_KEY_FRAME_RATE,
    Tag::VIDEO_ENCODER_QP_MIN,
    Tag::VIDEO_ENCODER_QP_MAX,
    // only for decoder
    Tag::VIDEO_ORIENTATION_TYPE,
};

// Checkers table
const std::unordered_map<CodecScenario, ParamCheckerListType> CONFIGURE_CHECKERS_TABLE = {
    {CodecScenario::CODEC_SCENARIO_ENC_NORMAL, VIDEO_ENCODER_CONFIGURE_CHECKER_LIST},
    {CodecScenario::CODEC_SCENARIO_ENC_TEMPORAL_SCALABILITY, VIDEO_ENCODER_TEMPORAL_SCALABILITY_CONFIGURE_CHECKER_LIST},
    {CodecScenario::CODEC_SCENARIO_ENC_ENABLE_B_FRAME, VIDEO_ENCODER_CONFIGURE_CHECKER_LIST},
    {CodecScenario::CODEC_SCENARIO_DEC_NORMAL, VIDEO_DECODER_CONFIGURE_CHECKER_LIST},
};

const std::unordered_map<CodecScenario, ParamCheckerListType> PARAMETER_CHECKERS_TABLE = {
    {CodecScenario::CODEC_SCENARIO_ENC_NORMAL, VIDEO_ENCODER_PARAMETER_CHECKER_LIST},
    {CodecScenario::CODEC_SCENARIO_ENC_TEMPORAL_SCALABILITY, VIDEO_ENCODER_PARAMETER_CHECKER_LIST},
    {CodecScenario::CODEC_SCENARIO_ENC_ENABLE_B_FRAME, VIDEO_ENCODER_PARAMETER_CHECKER_LIST},
    {CodecScenario::CODEC_SCENARIO_DEC_NORMAL, VIDEO_DECODER_PARAMETER_CHECKER_LIST},
};

// Checkers implementation
std::optional<CodecScenario> TemporalScalabilityChecker(CapabilityData &capData, const Format &format,
                                                        AVCodecType codecType)
{
    int32_t enable = 0;
    std::optional<CodecScenario> scenario = std::nullopt;
    bool enableExist = format.GetIntValue(Tag::VIDEO_ENCODER_ENABLE_TEMPORAL_SCALABILITY, enable);
    bool temporalGopSizeExist = format.ContainKey(Tag::VIDEO_ENCODER_TEMPORAL_GOP_SIZE);
    bool modeExist = format.ContainKey(Tag::VIDEO_ENCODER_TEMPORAL_GOP_REFERENCE_MODE);

    if (codecType == AVCODEC_TYPE_VIDEO_DECODER) {
        if (enableExist || temporalGopSizeExist || modeExist) {
            AVCODEC_LOGW("Temporal scalability is only supported in video encoder!");
        }
        return scenario;
    }
    if (!enableExist || !enable) {
        if (temporalGopSizeExist || modeExist) {
            AVCODEC_LOGW("Please enable key VIDEO_ENCODER_ENABLE_TEMPORAL_SCALABILITY!");
        }
        return scenario;
    }
    CHECK_AND_RETURN_RET_LOGW(capData.featuresMap.count(
        static_cast<int32_t>(AVCapabilityFeature::VIDEO_ENCODER_TEMPORAL_SCALABILITY)),
        scenario, "Not support temporal scalability");

    scenario = CodecScenario::CODEC_SCENARIO_ENC_TEMPORAL_SCALABILITY;
    return scenario;
}

std::optional<CodecScenario> BFrameScenarioChecker(CapabilityData &capData, const Format &format,
                                                   AVCodecType codecType)
{
    int32_t enable = 0;
    int32_t temporalEnable = 0;
    std::optional<CodecScenario> scenario = std::nullopt;
    bool enableExist = format.GetIntValue(Tag::VIDEO_ENCODER_ENABLE_B_FRAME, enable);
    bool temporalEnableExist = format.GetIntValue(Tag::VIDEO_ENCODER_ENABLE_TEMPORAL_SCALABILITY, temporalEnable);

    if (codecType == AVCODEC_TYPE_VIDEO_DECODER) {
        if (enableExist) {
            AVCODEC_LOGW("B-frame mode is only supported in video encoder!");
        }
        return scenario;
    }
    if (!enableExist || !enable) {
        return scenario;
    }
    CHECK_AND_RETURN_RET_LOGW(capData.featuresMap.count(
        static_cast<int32_t>(AVCapabilityFeature::VIDEO_ENCODER_B_FRAME)),
        scenario, "Not support B-frame");
    
    if (temporalEnableExist && temporalEnable) {
        AVCODEC_LOGW("B-frame and temporalscalability encoding are not compatible, using B-frame mode by default!");
    }
    scenario = CodecScenario::CODEC_SCENARIO_ENC_ENABLE_B_FRAME;
    return scenario;
}

int32_t ResolutionChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)scenario;
    int32_t width = 0;
    int32_t height = 0;
    bool widthExist = format.GetIntValue(MediaDescriptionKey::MD_KEY_WIDTH, width);
    bool heightExist = format.GetIntValue(MediaDescriptionKey::MD_KEY_HEIGHT, height);
    CHECK_AND_RETURN_RET_LOG(widthExist && heightExist, AVCS_ERR_INVALID_VAL, "Key param missing, width or height");

    bool resolutionValid = true;
    if (capData.supportSwapWidthHeight) {
        resolutionValid = (capData.width.InRange(width) && capData.height.InRange(height)) ||
                          (capData.width.InRange(height) && capData.height.InRange(width));
    } else {
        resolutionValid = capData.width.InRange(width) && capData.height.InRange(height);
    }
    CHECK_AND_RETURN_RET_LOG(resolutionValid, AVCS_ERR_INVALID_VAL,
        "Param invalid, resolution: %{public}d*%{public}d, range: [%{public}d*%{public}d]-[%{public}d*%{public}d]",
        width, height, capData.width.minVal, capData.height.minVal, capData.width.maxVal, capData.height.maxVal);
    return AVCS_ERR_OK;
}

int32_t PixelFormatChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)scenario;
    int32_t pixelFormat;
    bool paramExist = format.GetIntValue(MediaDescriptionKey::MD_KEY_PIXEL_FORMAT, pixelFormat);
    if (!paramExist || pixelFormat == static_cast<int32_t>(VideoPixelFormat::SURFACE_FORMAT)) {
        return AVCS_ERR_OK;
    }

    bool paramValid = IsSupported(capData.pixFormat, pixelFormat);
    CHECK_AND_RETURN_RET_LOG(paramValid, AVCS_ERR_UNSUPPORT,
        "Param invalid, %{public}s: %{public}d, please check codec capabilities",
        MediaDescriptionKey::MD_KEY_PIXEL_FORMAT.data(), pixelFormat);     // Invalid pixel format

    return AVCS_ERR_OK;
}

int32_t FramerateChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)capData;
    (void)scenario;
    double framerate;
    bool paramExist = format.GetDoubleValue(MediaDescriptionKey::MD_KEY_FRAME_RATE, framerate);
    if (paramExist == false) {
        return AVCS_ERR_OK;
    }

    bool paramValid = framerate > 0 ? true : false;
    CHECK_AND_RETURN_RET_LOG(paramValid, AVCS_ERR_CODEC_PARAM_INCORRECT,
        "Param invalid, %{public}s: %{public}.2f, should be greater than 0",
        MediaDescriptionKey::MD_KEY_FRAME_RATE.data(), framerate);     // Invalid framerate

    return AVCS_ERR_OK;
}

bool CheckBitrateAndQualityParamRange(CapabilityData &capData, Format &format)
{
    int64_t bitrate;
    int32_t quality;
    if (format.GetLongValue(MediaDescriptionKey::MD_KEY_BITRATE, bitrate)) {
        bool bitrateValid = capData.bitrate.InRange(bitrate);
        CHECK_AND_RETURN_RET_LOG(bitrateValid, false,
            "Param invalid, %{public}s: %{public}d, range: %{public}d-%{public}d",
            MediaDescriptionKey::MD_KEY_BITRATE.data(), static_cast<int32_t>(bitrate),
            capData.bitrate.minVal, capData.bitrate.maxVal);
    }

    if (format.GetIntValue(MediaDescriptionKey::MD_KEY_QUALITY, quality)) {
        bool qualityValid = capData.encodeQuality.InRange(quality);
        CHECK_AND_RETURN_RET_LOG(qualityValid, false,
            "Param invalid, %{public}s: %{public}d, range: %{public}d-%{public}d",
            MediaDescriptionKey::MD_KEY_QUALITY.data(), quality,
            capData.encodeQuality.minVal, capData.encodeQuality.maxVal);
    }
    return true;
}

void ReplaceMaxBitrateWithBitrate(Format &format)
{
    int64_t bitrate;
    bool bitrateExist = format.GetLongValue(MediaDescriptionKey::MD_KEY_BITRATE, bitrate);
    if (bitrateExist) {
        AVCODEC_LOGW("Param %{public}s invalid in SQR bitrate mode, param %{public}s will be used instead",
            MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_MAX_BITRATE.data(),
            MediaDescriptionKey::MD_KEY_BITRATE.data());
        format.PutLongValue(MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_MAX_BITRATE, bitrate);
    }
}

/*
return
false: SQR is not set successfully. If the mode is SQR, convert to VBR and ignore sqrfactor、max_bitrate
true : SQR is set successfully
*/
bool CheckSqrMode(CapabilityData &capData, Format &format)
{
    int64_t bitrate;
    int64_t maxBitrate;
    int32_t quality;
    int32_t sqrFactor;
    int32_t bitrateMode;
    bool bitrateExist = format.GetLongValue(MediaDescriptionKey::MD_KEY_BITRATE, bitrate);
    bool maxBitrateExist = format.GetLongValue(MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_MAX_BITRATE, maxBitrate);
    bool qualityExist = format.GetIntValue(MediaDescriptionKey::MD_KEY_QUALITY, quality);
    bool sqrFactorExist = format.GetIntValue(MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_SQR_FACTOR, sqrFactor);
    bool bitrateModeExist = format.GetIntValue(MediaDescriptionKey::MD_KEY_VIDEO_ENCODE_BITRATE_MODE, bitrateMode);
    if (!bitrateModeExist || bitrateMode != VideoEncodeBitrateMode::SQR) {
        return false;
    }

    if (IsSupported(capData.bitrateMode, static_cast<int32_t>(VideoEncodeBitrateMode::SQR))) {
        if (sqrFactorExist && !capData.sqrFactor.InRange(sqrFactor)) {
            AVCODEC_LOGW("Param invalid, %{public}s: %{public}d, range: %{public}d-%{public}d",
                MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_SQR_FACTOR.data(), static_cast<int32_t>(sqrFactor),
                capData.sqrFactor.minVal, capData.sqrFactor.maxVal);
        } else {
            if (bitrateExist && !capData.bitrate.InRange(bitrate)) {
                AVCODEC_LOGW("Param invalid, %{public}s: %{public}d, range: %{public}d-%{public}d",
                    MediaDescriptionKey::MD_KEY_BITRATE.data(), static_cast<int32_t>(bitrate),
                    capData.bitrate.minVal, capData.bitrate.maxVal);
                format.RemoveKey(MediaDescriptionKey::MD_KEY_BITRATE);
            }
            if (maxBitrateExist && !capData.maxBitrate.InRange(maxBitrate)) {
                AVCODEC_LOGW("Param invalid, %{public}s: %{public}d, range: %{public}d-%{public}d",
                    MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_MAX_BITRATE.data(), static_cast<int32_t>(maxBitrate),
                    capData.maxBitrate.minVal, capData.maxBitrate.maxVal);
                format.RemoveKey(MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_MAX_BITRATE);
                ReplaceMaxBitrateWithBitrate(format);
            }
            if (qualityExist) {
                AVCODEC_LOGW("Param invalid, in SQR mode but set quality!");
                format.RemoveKey(MediaDescriptionKey::MD_KEY_QUALITY);
            }
            return true;
        }
    }
    format.RemoveKey(MediaDescriptionKey::MD_KEY_VIDEO_ENCODE_BITRATE_MODE);
    format.PutIntValue(MediaDescriptionKey::MD_KEY_VIDEO_ENCODE_BITRATE_MODE, VideoEncodeBitrateMode::VBR);
    format.RemoveKey(MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_SQR_FACTOR);
    format.RemoveKey(MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_MAX_BITRATE);
    AVCODEC_LOGW("Param invalid, convert the mode to VBR!");
    return false;
}

/*
return
false: CBRHQ is not set successfully.
true: not CBRHQ or turned into CBR or CBRHQ is set successfully.
*/
bool CheckCBRHQMode(CapabilityData &capData, Format &format)
{
    int64_t maxBitrate;
    int32_t quality;
    int32_t sqrFactor;
    int32_t bitrateMode;
    bool maxBitrateExist = format.GetLongValue(MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_MAX_BITRATE, maxBitrate);
    bool qualityExist = format.GetIntValue(MediaDescriptionKey::MD_KEY_QUALITY, quality);
    bool sqrFactorExist = format.GetIntValue(MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_SQR_FACTOR, sqrFactor);
    bool bitrateModeExist = format.GetIntValue(MediaDescriptionKey::MD_KEY_VIDEO_ENCODE_BITRATE_MODE, bitrateMode);
    if (!bitrateModeExist || bitrateMode != VideoEncodeBitrateMode::CBR_HIGH_QUALITY) {
        return true;
    }

    if (IsSupported(capData.bitrateMode, static_cast<int32_t>(VideoEncodeBitrateMode::CBR_HIGH_QUALITY))) {
        if (sqrFactorExist) {
            AVCODEC_LOGE("Param invalid, in CBRHQ mode but set SQR factor!");
            return false;
        } else if (qualityExist) {
            AVCODEC_LOGE("Param invalid, in CBRHQ mode but set quality!");
            return false;
        } else if (maxBitrateExist) {
            AVCODEC_LOGW("Param invalid, in CBRHQ mode but set maxBitrate!");
            format.RemoveKey(MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_MAX_BITRATE);
            return true;
        }
        AVCODEC_LOGI("Param valid, set CBRHQ mode successfully!");
        return true;
    }
    format.RemoveKey(MediaDescriptionKey::MD_KEY_VIDEO_ENCODE_BITRATE_MODE);
    format.PutIntValue(MediaDescriptionKey::MD_KEY_VIDEO_ENCODE_BITRATE_MODE, VideoEncodeBitrateMode::CBR);
    AVCODEC_LOGW("Param invalid, convert the mode to CBR!");
    return true;
}

bool CheckBitrateModeSupport(CapabilityData &capData, Format &format)
{
    int32_t bitrateMode;
    int32_t quality;
    bool qualityExist = format.GetIntValue(MediaDescriptionKey::MD_KEY_QUALITY, quality);
    // 1) set mode which may be not supported
    if (format.GetIntValue(MediaDescriptionKey::MD_KEY_VIDEO_ENCODE_BITRATE_MODE, bitrateMode)) {
        CHECK_AND_RETURN_RET_LOG(IsSupported(capData.bitrateMode, bitrateMode),
            false, "Param invalid, %{public}s: %{public}d not supported",
            MediaDescriptionKey::MD_KEY_VIDEO_ENCODE_BITRATE_MODE.data(), bitrateMode);     // Invalid bitrate mode
        if (!qualityExist && bitrateMode == VideoEncodeBitrateMode::CQ) {
            format.PutIntValue(MediaDescriptionKey::MD_KEY_QUALITY, DEFAULT_QUALITY);
            AVCODEC_LOGW("In CQ mode but not set quality, set default quality: %{public}d", DEFAULT_QUALITY);
        }
    } else {  // 2) set params whose corresponding mode may be not supported
        if (qualityExist &&
            IsSupported(capData.bitrateMode, static_cast<int32_t>(VideoEncodeBitrateMode::CQ))) {
                format.PutIntValue(MediaDescriptionKey::MD_KEY_VIDEO_ENCODE_BITRATE_MODE, VideoEncodeBitrateMode::CQ);
        }
    }
    return true;
}

int32_t BitrateAndQualityChecker(CapabilityData &capData, Format &format, [[maybe_unused]] CodecScenario scenario)
{
    int64_t bitrate;
    int32_t quality;
    int32_t bitrateMode;
    bool bitrateExist = format.GetLongValue(MediaDescriptionKey::MD_KEY_BITRATE, bitrate);
    bool qualityExist = format.GetIntValue(MediaDescriptionKey::MD_KEY_QUALITY, quality);
    bool bitrateModeExist = format.GetIntValue(MediaDescriptionKey::MD_KEY_VIDEO_ENCODE_BITRATE_MODE, bitrateMode);

    /* CHECK: set SQR */
    if (CheckSqrMode(capData, format)) {
        return AVCS_ERR_OK;
    }

    /* CHECK: set CBRHQ */
    if (!CheckCBRHQMode(capData, format)) {
        return AVCS_ERR_CODEC_PARAM_INCORRECT;
    }

    /* CHECK: set VBR\CBR\CQ   or   set no mode */
    format.RemoveKey(MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_SQR_FACTOR);
    format.RemoveKey(MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_MAX_BITRATE);

    // 1. conflict
    // 1）conlict between (key)params
    CHECK_AND_RETURN_RET_LOG(!(qualityExist && (bitrateExist)),
        AVCS_ERR_CODEC_PARAM_INCORRECT, "Param invalid, quality and some other param mutually include");
    // 2）conlict between (key)params and mode
    if (bitrateModeExist) {
        CHECK_AND_RETURN_RET_LOG(!(bitrateExist && bitrateMode == VideoEncodeBitrateMode::CQ),
            AVCS_ERR_CODEC_PARAM_INCORRECT, "Param invalid, in CQ mode but set bitrate or max_bitrate!");

        CHECK_AND_RETURN_RET_LOG(!(qualityExist && bitrateMode != VideoEncodeBitrateMode::CQ),
            AVCS_ERR_CODEC_PARAM_INCORRECT, "Param invalid, not in CQ mode but set quality!");
    }

    // 2. not supported (no conflicts between params by default)
    CHECK_AND_RETURN_RET_LOG(CheckBitrateModeSupport(capData, format), AVCS_ERR_CODEC_PARAM_INCORRECT,
        "mode not supported!");

    // 3 param range
    CHECK_AND_RETURN_RET_LOG(CheckBitrateAndQualityParamRange(capData, format), AVCS_ERR_CODEC_PARAM_INCORRECT,
        "param val not in range!");

    return AVCS_ERR_OK;
}

int32_t VideoProfileChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)scenario;
    int32_t profile;
    bool paramExist = format.GetIntValue(MediaDescriptionKey::MD_KEY_PROFILE, profile);
    if (paramExist == false) {
        return AVCS_ERR_OK;
    }

    bool paramValid = IsSupported(capData.profiles, profile);
    CHECK_AND_RETURN_RET_LOG(paramValid, AVCS_ERR_CODEC_PARAM_INCORRECT,
        "Param invalid, %{public}s: %{public}d, please check codec capabilities",
        MediaDescriptionKey::MD_KEY_PROFILE.data(), profile);     // Invalid profile

    return AVCS_ERR_OK;
}

int32_t RotationChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)capData;
    (void)scenario;
    int32_t rotation;
    bool paramExist = format.GetIntValue(MediaDescriptionKey::MD_KEY_ROTATION_ANGLE, rotation);
    if (paramExist == false) {
        return AVCS_ERR_OK;
    }

    // valid rotation: 0, 90, 180, 270
    CHECK_AND_RETURN_RET_LOG(rotation == 0 || rotation == 90 || rotation == 180 || rotation == 270,
        AVCS_ERR_CODEC_PARAM_INCORRECT, "Param invalid, %{public}s: %{public}d, only support {0, 90, 180, 270}",
        MediaDescriptionKey::MD_KEY_ROTATION_ANGLE.data(), rotation);    //  Invalid rotation

    return AVCS_ERR_OK;
}

int32_t PostProcessingChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    if (scenario != CodecScenario::CODEC_SCENARIO_DEC_NORMAL) {
        return AVCS_ERR_OK;
    }
    int32_t colorSpace;
    bool hasColorSpace = format.GetIntValue(MediaDescriptionKey::MD_KEY_VIDEO_DECODER_OUTPUT_COLOR_SPACE, colorSpace);
    if (!hasColorSpace) {
        return AVCS_ERR_OK;
    }
    CHECK_AND_RETURN_RET_LOG((colorSpace >= 0) &&    // 0: OH_COLORSAPCE_NONE
                                 (colorSpace <= 31), // 31: OH_COLORSPACE_DISPLAY_BT2020_PQ
                             AVCS_ERR_INVALID_VAL, "The output color space %{public}d is invaild", colorSpace);
    CHECK_AND_RETURN_RET_LOG(capData.mimeType == CodecMimeType::VIDEO_HEVC,
                             AVCS_ERR_VIDEO_UNSUPPORT_COLOR_SPACE_CONVERSION,
                             "colorspace conversion is not available for the codec.");

    constexpr int32_t colorSpaceBt709Limited = 8; // see OH_COLORSPACE_BT709_LIMITED in native_buffer.h;
    constexpr int32_t colorSpaceP3Full = 12;      // see OH_COLORSPACE_P3_FULL in native_buffer.h;
    CHECK_AND_RETURN_RET_LOG(colorSpace == colorSpaceBt709Limited || colorSpace == colorSpaceP3Full,
                             AVCS_ERR_VIDEO_UNSUPPORT_COLOR_SPACE_CONVERSION,
                             "The output color space %{public}d is not supported", colorSpace);

    return AVCS_ERR_OK;
}

int32_t QPChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)capData;
    (void)scenario;
    constexpr int32_t maxQP = 51;
    int32_t qpMin;
    int32_t qpMax;
    bool qpMinExist = format.GetIntValue(Tag::VIDEO_ENCODER_QP_MIN, qpMin);
    bool qpMaxExist = format.GetIntValue(Tag::VIDEO_ENCODER_QP_MAX, qpMax);
    if (!qpMinExist && !qpMaxExist) {
        return AVCS_ERR_OK;
    }
    CHECK_AND_RETURN_RET_LOG(!(qpMinExist != qpMaxExist), AVCS_ERR_INVALID_VAL,
        "Param invalid, QPmin and QPmax are expected to be set in pairs in format");

    CHECK_AND_RETURN_RET_LOG(qpMin >= 0 && qpMin <= qpMax, AVCS_ERR_INVALID_VAL,
        "Param invalid, QP range: %{public}d-%{public}d", qpMin, qpMax);
    CHECK_AND_RETURN_RET_LOG(qpMax <= maxQP && qpMax >= qpMin, AVCS_ERR_INVALID_VAL,
        "Param invalid, QP range: %{public}d-%{public}d", qpMin, qpMax);
    
    return AVCS_ERR_OK;
}

int32_t IFrameIntervalChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)capData;
    (void)scenario;

    int32_t iFrameInterval;
    bool iFrameIntervalExist = format.GetIntValue(Tag::VIDEO_I_FRAME_INTERVAL, iFrameInterval);
    if (!iFrameIntervalExist) {
        format.PutIntValue(Tag::VIDEO_I_FRAME_INTERVAL, DEFAULT_I_FRAME_INTERVAL);
    }

    return AVCS_ERR_OK;
}

int32_t TemporalGopSizeChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)capData;
    (void)scenario;
    int32_t gopSize;
    int32_t temporalGopSize;
    double frameRate;
    int32_t iFrameInterval;

    bool frameRateExist = format.GetDoubleValue(Tag::VIDEO_FRAME_RATE, frameRate);
    bool iFrameIntervalExist = format.GetIntValue(Tag::VIDEO_I_FRAME_INTERVAL, iFrameInterval);
    CHECK_AND_RETURN_RET_LOG(!(iFrameIntervalExist && iFrameInterval == 0), AVCS_ERR_INVALID_VAL,
        "Not support all key frame in temporal scalability");
    
    if (!frameRateExist) {
        frameRate = DEFAULT_FRAMERATE;
        format.PutDoubleValue(Tag::VIDEO_FRAME_RATE, DEFAULT_FRAMERATE);
    }
    if (!iFrameIntervalExist) {
        iFrameInterval = DEFAULT_I_FRAME_INTERVAL;
        format.PutIntValue(Tag::VIDEO_I_FRAME_INTERVAL, DEFAULT_I_FRAME_INTERVAL);
    }
    gopSize = iFrameInterval < 0 ? INT32_MAX : static_cast<int32_t>(frameRate * iFrameInterval / 1000); // 1000: ms to s
    CHECK_AND_RETURN_RET_LOG(gopSize > MIN_TEMPORAL_GOPSIZE, AVCS_ERR_INVALID_VAL,
        "Unsuppoted gop size, should be greater than %{public}d!", MIN_TEMPORAL_GOPSIZE);
    format.PutIntValue("video_encoder_gop_size", gopSize);

    bool temporalGopSizeExist = format.GetIntValue(Tag::VIDEO_ENCODER_TEMPORAL_GOP_SIZE, temporalGopSize);
    if (!temporalGopSizeExist) {
        return AVCS_ERR_OK;
    }
    CHECK_AND_RETURN_RET_LOG(temporalGopSize >= MIN_TEMPORAL_GOPSIZE, AVCS_ERR_INVALID_VAL,
        "Param invalid, %{public}s: %{public}d, expect greater or equal than %{public}d",
        Tag::VIDEO_ENCODER_TEMPORAL_GOP_SIZE, temporalGopSize, MIN_TEMPORAL_GOPSIZE);
    CHECK_AND_RETURN_RET_LOG(temporalGopSize < gopSize, AVCS_ERR_INVALID_VAL,
        "Param invalid, %{public}s: %{public}d, expect less than gop_size: %{public}d",
        Tag::VIDEO_ENCODER_TEMPORAL_GOP_SIZE, temporalGopSize, gopSize);
    
    return AVCS_ERR_OK;
}

int32_t TemporalGopReferenceModeChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)capData;
    (void)scenario;
    int32_t mode;
    bool modeExist = format.GetIntValue(Tag::VIDEO_ENCODER_TEMPORAL_GOP_REFERENCE_MODE, mode);
    if (!modeExist) {
        return AVCS_ERR_OK;
    }

    using namespace OHOS::Media::Plugins;
    if (mode < static_cast<int32_t>(TemporalGopReferenceMode::ADJACENT_REFERENCE) ||
        mode >= static_cast<int32_t>(TemporalGopReferenceMode::UNKNOWN)) {
        AVCODEC_LOGE("Param invalid, %{public}s: %{public}d", Tag::VIDEO_ENCODER_TEMPORAL_GOP_REFERENCE_MODE, mode);
        return AVCS_ERR_INVALID_VAL;
    }
    return AVCS_ERR_OK;
}

int32_t UniformlyScaledReferenceChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)capData;
    (void)scenario;
    int32_t mode = -1;
    format.GetIntValue(Tag::VIDEO_ENCODER_TEMPORAL_GOP_REFERENCE_MODE, mode);
    using namespace OHOS::Media::Plugins;
    if (mode == static_cast<int32_t>(TemporalGopReferenceMode::UNIFORMLY_SCALED_REFERENCE)) {
        int32_t temporalGopSize;
        bool temporalGopSizeExist = format.GetIntValue(Tag::VIDEO_ENCODER_TEMPORAL_GOP_SIZE, temporalGopSize);
        if (!temporalGopSizeExist) {
            return AVCS_ERR_OK;
        }
        CHECK_AND_RETURN_RET_LOG(temporalGopSize == MIN_TEMPORAL_GOPSIZE || temporalGopSize == DEFAULT_TEMPORAL_GOPSIZE,
                                 AVCS_ERR_INVALID_VAL,
                                 "Current temporal reference mode param invalid, %{public}s: %{public}d, expect 2 or 4",
                                 Tag::VIDEO_ENCODER_TEMPORAL_GOP_SIZE, temporalGopSize);
    }
    return AVCS_ERR_OK;
}

int32_t ColorPrimariesChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)capData;
    (void)scenario;
    int32_t colorPrimaries;
    bool colorPrimariesExist = format.GetIntValue(Tag::VIDEO_COLOR_PRIMARIES, colorPrimaries);
    if (!colorPrimariesExist) {
        return AVCS_ERR_OK;
    }

    if (colorPrimaries < static_cast<int32_t>(ColorPrimary::COLOR_PRIMARY_BT709) ||
        colorPrimaries > static_cast<int32_t>(ColorPrimary::COLOR_PRIMARY_P3D65)) {
        AVCODEC_LOGE("Param invalid, %{public}s: %{public}d", Tag::VIDEO_COLOR_PRIMARIES, colorPrimaries);
        return AVCS_ERR_INVALID_VAL;
    }
    return AVCS_ERR_OK;
}

int32_t TransferCharacteristicsChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)capData;
    (void)scenario;
    int32_t transferCharacteristics;
    bool transferCharacteristicsExist = format.GetIntValue(Tag::VIDEO_COLOR_TRC, transferCharacteristics);
    if (!transferCharacteristicsExist) {
        return AVCS_ERR_OK;
    }

    if (transferCharacteristics < static_cast<int32_t>(TransferCharacteristic::TRANSFER_CHARACTERISTIC_BT709) ||
        transferCharacteristics > static_cast<int32_t>(TransferCharacteristic::TRANSFER_CHARACTERISTIC_HLG)) {
        AVCODEC_LOGE("Param invalid, %{public}s: %{public}d", Tag::VIDEO_COLOR_TRC, transferCharacteristics);
        return AVCS_ERR_INVALID_VAL;
    }
    return AVCS_ERR_OK;
}

int32_t MatrixCoefficientsChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)capData;
    (void)scenario;
    int32_t matrixCoefficients;
    bool matrixCoefficientsExist = format.GetIntValue(Tag::VIDEO_COLOR_MATRIX_COEFF, matrixCoefficients);
    if (!matrixCoefficientsExist) {
        return AVCS_ERR_OK;
    }

    if (matrixCoefficients < static_cast<int32_t>(MatrixCoefficient::MATRIX_COEFFICIENT_IDENTITY) ||
        matrixCoefficients > static_cast<int32_t>(MatrixCoefficient::MATRIX_COEFFICIENT_ICTCP)) {
        AVCODEC_LOGE("Param invalid, %{public}s: %{public}d", Tag::VIDEO_COLOR_MATRIX_COEFF, matrixCoefficients);
        return AVCS_ERR_INVALID_VAL;
    }
    return AVCS_ERR_OK;
}

int32_t LTRFrameCountChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    int32_t ltrFrameCount;
    bool ltrFrameCountExist = format.GetIntValue(Tag::VIDEO_ENCODER_LTR_FRAME_COUNT, ltrFrameCount);
    if (!ltrFrameCountExist) {
        return AVCS_ERR_OK;
    }

    CHECK_AND_RETURN_RET_LOG(scenario != CodecScenario::CODEC_SCENARIO_ENC_TEMPORAL_SCALABILITY,
        AVCS_ERR_UNSUPPORT, "Param invalid, not supported to set LTR frame count in temporal scalability scenario");

    auto ltrCap =
        capData.featuresMap.find(static_cast<int32_t>(AVCapabilityFeature::VIDEO_ENCODER_LONG_TERM_REFERENCE));
    if (ltrCap == capData.featuresMap.end()) {
        AVCODEC_LOGW("Not support LTR but set LTR frame count");
        format.RemoveKey(Tag::VIDEO_ENCODER_LTR_FRAME_COUNT);
        return AVCS_ERR_OK;
    }
    int32_t maxLTRFrameCount = 0;
    bool maxLTRFrameCountExist =
        ltrCap->second.GetIntValue(Tag::FEATURE_PROPERTY_VIDEO_ENCODER_MAX_LTR_FRAME_COUNT, maxLTRFrameCount);
    CHECK_AND_RETURN_RET_LOG(maxLTRFrameCountExist, AVCS_ERR_UNKNOWN, "Max LTR frame count not defined");

    CHECK_AND_RETURN_RET_LOG(ltrFrameCount >= 0 && ltrFrameCount <= maxLTRFrameCount, AVCS_ERR_INVALID_VAL,
        "Param invalid, LTR frame count range: %{public}d-%{public}d", 0, maxLTRFrameCount);

    return AVCS_ERR_OK;
}

int32_t ScalingModeChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)capData;
    (void)scenario;
    int32_t scalingMode;
    bool scalingModeExist = format.GetIntValue(Tag::VIDEO_SCALE_TYPE, scalingMode);
    if (!scalingModeExist) {
        return AVCS_ERR_OK;
    }

    if (scalingMode < static_cast<int32_t>(OHOS::ScalingMode::SCALING_MODE_SCALE_TO_WINDOW) ||
        scalingMode > static_cast<int32_t>(OHOS::ScalingMode::SCALING_MODE_SCALE_CROP)) {
        AVCODEC_LOGE("Param invalid, %{public}s: %{public}d", Tag::VIDEO_SCALE_TYPE, scalingMode);
        return AVCS_ERR_INVALID_VAL;
    }
    return AVCS_ERR_OK;
}

int32_t OutputInDecodingOrderChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)scenario;

    int32_t outputInDecodingOrder = 0;
    bool outputInDecodingOrderExist = format.GetIntValue(Tag::VIDEO_DECODER_OUTPUT_IN_DECODING_ORDER,
        outputInDecodingOrder);
    if (!outputInDecodingOrderExist || outputInDecodingOrder == 0) {
        return AVCS_ERR_OK;
    }
    auto cap =
        capData.featuresMap.find(static_cast<int32_t>(AVCapabilityFeature::VIDEO_DECODER_OUTPUT_IN_DECODING_ORDER));
    if (cap == capData.featuresMap.end()) {
        AVCODEC_LOGW("Not support AVCapabilityFeature::VIDEO_DECODER_OUTPUT_IN_DECODING_ORDER");
        return AVCS_ERR_INVALID_VAL;
    }
    return AVCS_ERR_OK;
}

int32_t OnlyIFrameChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)scenario;
    int32_t onlyIFrame = 0;
    bool onlyIFrameExist = format.GetIntValue(Tag::VIDEO_DECODER_ONLY_I_FRAME, onlyIFrame);
    if (!onlyIFrameExist || onlyIFrame == 0) {
        return AVCS_ERR_OK;
    }

    auto cap = capData.featuresMap.find(static_cast<int32_t>(AVCapabilityFeature::VIDEO_DECODER_ONLY_I_FRAME));
    CHECK_AND_RETURN_RET_LOG(cap != capData.featuresMap.end(), AVCS_ERR_INVALID_VAL,
        "Not support AVCapabilityFeature::VIDEO_DECODER_ONLY_I_FRAME");

    CHECK_AND_RETURN_RET_LOG(capData.mimeType == CodecMimeType::VIDEO_AVC ||
                                capData.mimeType == CodecMimeType::VIDEO_HEVC ||
                                capData.mimeType == CodecMimeType::VIDEO_VVC,
        AVCS_ERR_INVALID_VAL, "Param invalid, codec type not support decoder only i frame");

    AVCODEC_LOGI("AVCapabilityFeature::VIDEO_DECODER_ONLY_I_FRAME checked successful");

    int32_t syncMode = 0;
    if (format.GetIntValue(Tag::AV_CODEC_ENABLE_SYNC_MODE, syncMode) && syncMode != 0) {
        AVCODEC_LOGW("VIDEO_DECODER_ONLY_I_FRAME is ignored in sync mode, removing the key");
        format.RemoveKey(Tag::VIDEO_DECODER_ONLY_I_FRAME);
        return AVCS_ERR_OK;
    }
    for (const auto &key : {Tag::VIDEO_ENABLE_LOW_LATENCY, Tag::VIDEO_DECODER_OUTPUT_IN_DECODING_ORDER,
                            Tag::VIDEO_DECODER_FRAME_RETENTION_MODE, Tag::VIDEO_DECODER_FRAME_RETENTION_RATIO}) {
        if (format.ContainKey(key)) {
            AVCODEC_LOGW("VIDEO_DECODER_ONLY_I_FRAME conflicts with %{public}s, removing the key", key);
            format.RemoveKey(key);
        }
    }
    return AVCS_ERR_OK;
}

int32_t BFrameParamChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)scenario;
    int32_t mode;
    int32_t cond = -1;
    int32_t maxBFrameCount = -1;
    auto bFrameCap =
        capData.featuresMap.find(static_cast<int32_t>(AVCapabilityFeature::VIDEO_ENCODER_B_FRAME));
    if (bFrameCap == capData.featuresMap.end()) {
        AVCODEC_LOGW("Not support AVCapabilityFeature::VIDEO_ENCODER_B_FRAME");
        format.RemoveKey(Tag::VIDEO_ENCODE_B_FRAME_GOP_MODE);
        return AVCS_ERR_OK;
    }
    bool condExist = format.GetIntValue(Tag::VIDEO_ENCODER_ENABLE_B_FRAME, cond);
    if (!condExist || cond <= 0) {
        format.RemoveKey(Tag::VIDEO_ENCODE_B_FRAME_GOP_MODE);
        return AVCS_ERR_OK;
    }
    bool modeExist = format.GetIntValue(Tag::VIDEO_ENCODE_B_FRAME_GOP_MODE, mode);
    if (!modeExist) {
        AVCODEC_LOGW("undefine VIDEO_ENCODE_B_FRAME_GOP_MODE, default to ADAPTIVE_B_MODE");
        mode = static_cast<int32_t>(Plugins::VideoEncodeBFrameGopMode::VIDEO_ENCODE_GOP_ADAPTIVE_B_MODE);
    }
    format.PutIntValue(Tag::VIDEO_ENCODE_B_FRAME_GOP_MODE, mode);
    bool maxBFrameExist = format.GetIntValue(Tag::VIDEO_ENCODER_MAX_B_FRAME, maxBFrameCount);
    if (maxBFrameExist) {
        AVCODEC_LOGE("UnSupported config VIDEO_ENCODER_MAX_B_FRAME!");
        format.RemoveKey(Tag::VIDEO_ENCODER_MAX_B_FRAME);
    }
    return AVCS_ERR_OK;
}

int32_t OpenGopParamChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)scenario;
    int32_t enable = 0;
    bool enableExist =
        format.GetIntValue(Tag::VIDEO_ENCODER_ENABLE_OPEN_GOP, enable);
    if (!enableExist || enable <= 0) {
        return AVCS_ERR_OK;
    }

    auto openGopCap = capData.featuresMap.find(
        static_cast<int32_t>(AVCapabilityFeature::VIDEO_ENCODER_OPEN_GOP));
    if (openGopCap == capData.featuresMap.end()) {
        AVCODEC_LOGE("Unsupported config VIDEO_ENCODER_ENABLE_OPEN_GOP");
        return AVCS_ERR_INVALID_VAL;
    }
    return AVCS_ERR_OK;
}

void SQRDynamicParameterCheck(CapabilityData &capData, const Format &format, Format &oldFormat)
{
    int32_t bitrateMode;
    bool bitrateModeExist = oldFormat.GetIntValue(MediaDescriptionKey::MD_KEY_VIDEO_ENCODE_BITRATE_MODE, bitrateMode);
    if (!bitrateModeExist || bitrateMode != VideoEncodeBitrateMode::SQR) {
        return;
    }
    int64_t maxBitrate;
    int32_t sqrFactor;
    bool maxBitrateExist = format.GetLongValue(MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_MAX_BITRATE, maxBitrate);
    bool sqrFactorExist = format.GetIntValue(MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_SQR_FACTOR, sqrFactor);
    if (sqrFactorExist && !capData.sqrFactor.InRange(sqrFactor)) {
        AVCODEC_LOGW("Param invalid, %{public}s: %{public}d, range: %{public}d-%{public}d",
            MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_SQR_FACTOR.data(), static_cast<int32_t>(sqrFactor),
            capData.sqrFactor.minVal, capData.sqrFactor.maxVal);
    }
    if (maxBitrateExist && !capData.maxBitrate.InRange(maxBitrate)) {
        AVCODEC_LOGW("Param invalid, %{public}s: %{public}d, range: %{public}d-%{public}d",
            MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_MAX_BITRATE.data(), static_cast<int32_t>(maxBitrate),
            capData.maxBitrate.minVal, capData.maxBitrate.maxVal);
    }
}

int32_t TransformTypeChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)capData;
    (void)scenario;
    int32_t videoOrientationType;
    bool videoOrientationTypeExist = format.GetIntValue(Tag::VIDEO_ORIENTATION_TYPE, videoOrientationType);
    if (!videoOrientationTypeExist) {
        return AVCS_ERR_OK;
    }
    if (videoOrientationType < static_cast<int32_t>(OHOS::GraphicTransformType::GRAPHIC_ROTATE_NONE) ||
        videoOrientationType >= static_cast<int32_t>(OHOS::GraphicTransformType::GRAPHIC_ROTATE_BUTT)) {
        AVCODEC_LOGE("Param invalid, %{public}s: %{public}d", Tag::VIDEO_ORIENTATION_TYPE, videoOrientationType);
        return AVCS_ERR_INVALID_VAL;
    }
    return AVCS_ERR_OK;
}

int32_t VideoCodecScenarioChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)capData;
    (void)scenario;
    int32_t videoCodecScenario;
    bool videoCodecScenarioExist = format.GetIntValue(Tag::VIDEO_CODEC_SCENARIO, videoCodecScenario);
    if (!videoCodecScenarioExist) {
        return AVCS_ERR_OK;
    }

    if (videoCodecScenario < static_cast<int32_t>(Plugins::VideoCodecScenario::SCENARIO_RECORDING) ||
        videoCodecScenario >= static_cast<int32_t>(Plugins::VideoCodecScenario::SCENARIO_INVALID)) {
        AVCODEC_LOGE("Param invalid, %{public}s: %{public}d", Tag::VIDEO_CODEC_SCENARIO, videoCodecScenario);
        return AVCS_ERR_INVALID_VAL;
    }
    return AVCS_ERR_OK;
}

int32_t MaxFrameDelayCountChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)scenario;
    int32_t maxFrameDelayCount;
    bool maxFrameDelayCountExist = format.GetIntValue(
        Tag::VIDEO_ENCODER_MAX_FRAME_DELAY_COUNT, maxFrameDelayCount);
    if (!maxFrameDelayCountExist) {
        return AVCS_ERR_OK;
    }

    CHECK_AND_RETURN_RET_LOG(maxFrameDelayCount > 0 && maxFrameDelayCount <= 5, // 5: max buffer pool capacity
        AVCS_ERR_INVALID_VAL, "Param invalid, %{public}s: %{public}d, should be in range [1, 5]",
        Tag::VIDEO_ENCODER_MAX_FRAME_DELAY_COUNT, maxFrameDelayCount);

    if (!capData.isVendor) {
        AVCODEC_LOGW("Not support VIDEO_ENCODER_MAX_FRAME_DELAY_COUNT for software encoder");
        return AVCS_ERR_OK;
    }

    return AVCS_ERR_OK;
}

bool IsAsciiVisible(const std::string &tag)
{
    return std::all_of(tag.begin(), tag.end(), [](unsigned char ch) {
        // 仅接受 ASCII 可见字符（0x21~0x7E），非 ASCII 字符、空格及控制字符等不可见字符均非法
        return ch >= 0x21 && ch <= 0x7E;
    });
}

bool IsPureDigits(const std::string &tag)
{
    return !tag.empty() && std::all_of(tag.begin(), tag.end(), [](unsigned char ch) {
        return ch >= '0' && ch <= '9';  // 显式 ASCII 数字范围，避免 isdigit locale 依赖
    });
}

int32_t CodecDmaTagChecker(CapabilityData &capData, Format &format, CodecScenario scenario)
{
    (void)capData;
    (void)scenario;
    std::string tag;
    if (!format.GetStringValue(Tag::VIDEO_SET_DMABUF_NAME_SUFFIX, tag)) {
        return AVCS_ERR_OK;
    }
    AVCODEC_LOGI("input dmabuf tag: %{public}s", tag.c_str());

    // 输入包含非 ASCII 字符或不可见字符（空格、制表符、控制字符等）均直接报错，不做过滤
    if (!IsAsciiVisible(tag)) {
        AVCODEC_LOGE("Param invalid, %{public}s contains non-ascii or invisible character",
            Tag::VIDEO_SET_DMABUF_NAME_SUFFIX);
        return AVCS_ERR_INVALID_VAL;
    }
    // 必须至少包含一个非数字字符；空字符串或纯数字均无效
    if (tag.empty() || IsPureDigits(tag)) {
        AVCODEC_LOGE("Param invalid, %{public}s should contain at least one non-digit character",
            Tag::VIDEO_SET_DMABUF_NAME_SUFFIX);
        return AVCS_ERR_INVALID_VAL;
    }
    return AVCS_ERR_OK;
}
} // namespace

namespace OHOS {
namespace MediaAVCodec {
int32_t CodecParamChecker::CheckConfigureValid(Media::Format &format, const std::string &codecName,
                                               CodecScenario scenario)
{
    AVCODEC_SYNC_TRACE;
    auto capData = CodecAbilitySingleton::GetInstance().GetCapabilityByName(codecName);
    CHECK_AND_RETURN_RET_LOG(capData != std::nullopt,
        AVCS_ERR_INVALID_OPERATION, "Get codec capability from codec list failed");

    auto checkers = CONFIGURE_CHECKERS_TABLE.find(scenario);
    CHECK_AND_RETURN_RET_LOG(checkers != CONFIGURE_CHECKERS_TABLE.end(), AVCS_ERR_UNSUPPORT,
        "This scenario can not find any checkers");

    int32_t result = AVCS_ERR_OK;
    for (const auto &checker : checkers->second) {
        auto ret = checker(capData.value(), format, scenario);
        if (ret == AVCS_ERR_CODEC_PARAM_INCORRECT) {
            result = AVCS_ERR_CODEC_PARAM_INCORRECT;
        }
        CHECK_AND_RETURN_RET_LOG(ret == AVCS_ERR_OK || ret == AVCS_ERR_CODEC_PARAM_INCORRECT,
            ret, "Param check failed");
    }
    return result;
}

int32_t CodecParamChecker::CheckParameterValid(const Media::Format &format, Media::Format &oldFormat,
                                               const std::string &codecName, CodecScenario scenario)
{
    AVCODEC_SYNC_TRACE;
    auto capData = CodecAbilitySingleton::GetInstance().GetCapabilityByName(codecName);
    CHECK_AND_RETURN_RET_LOG(capData != std::nullopt,
        AVCS_ERR_INVALID_OPERATION, "Get codec capability from codec list failed");

    auto checkers = PARAMETER_CHECKERS_TABLE.find(scenario);
    CHECK_AND_RETURN_RET_LOG(checkers != PARAMETER_CHECKERS_TABLE.end(), AVCS_ERR_UNSUPPORT,
        "This scenario can not find any checkers");

    SQRDynamicParameterCheck(capData.value(), format, oldFormat);

    MergeFormat(format, oldFormat);

    for (const auto &checker : checkers->second) {
        auto ret = checker(capData.value(), oldFormat, scenario);
        CHECK_AND_RETURN_RET_LOG(ret == AVCS_ERR_OK, ret, "Param check failed");
    }
    return AVCS_ERR_OK;
}

std::optional<CodecScenario> CodecParamChecker::CheckCodecScenario(const Media::Format &format, AVCodecType codecType,
                                                                   const std::string &codecName)
{
    auto capData = CodecAbilitySingleton::GetInstance().GetCapabilityByName(codecName);
    CHECK_AND_RETURN_RET_LOG(capData != std::nullopt,
        std::nullopt, "Get codec capability from codec list failed");

    CodecScenario scenario = CodecScenario::CODEC_SCENARIO_DEC_NORMAL;
    if (codecType == AVCODEC_TYPE_VIDEO_ENCODER) {
        scenario = CodecScenario::CODEC_SCENARIO_ENC_NORMAL;
    }

    for (const auto& checker : VIDEO_SCENARIO_CHECKER_LIST) {
        auto ret = checker(capData.value(), format, codecType);
        if (ret == std::nullopt) {
            continue;
        }
        scenario = ret.value();
        break;
    }

    PrintCodecScenario(scenario);
    return scenario;
}

void CodecParamChecker::MergeFormat(const Media::Format &format, Media::Format &oldFormat)
{
    for (const auto& key : FORMAT_MERGE_LIST) {
        if (!format.ContainKey(key)) {
            continue;
        }
        auto keyType = format.GetValueType(key);
        switch (keyType) {
            case FORMAT_TYPE_INT32: {
                int32_t value;
                format.GetIntValue(key, value);
                oldFormat.PutIntValue(key, value);
                break;
            }
            case FORMAT_TYPE_INT64: {
                int64_t value;
                format.GetLongValue(key, value);
                oldFormat.PutLongValue(key, value);
                break;
            }
            case FORMAT_TYPE_FLOAT: {
                float value;
                format.GetFloatValue(key, value);
                oldFormat.PutFloatValue(key, value);
                break;
            }
            case FORMAT_TYPE_DOUBLE: {
                double value;
                format.GetDoubleValue(key, value);
                oldFormat.PutDoubleValue(key, value);
                break;
            }
            case FORMAT_TYPE_STRING: {
                std::string value;
                format.GetStringValue(key, value);
                oldFormat.PutStringValue(key, value);
                break;
            }
            default:
                break;
        }
    }
}
} // namespace MediaAVCodec
} // namespace OHOS
