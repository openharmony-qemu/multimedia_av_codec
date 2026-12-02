/*
 * Copyright (c) 2023-2026 Huawei Device Co., Ltd.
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

#include "surface_encoder_adapter.h"
#include <ctime>
#include "avcodec_info.h"
#include "avcodec_common.h"
#include "meta/format.h"
#include "media_description.h"
#include "native_avcapability.h"
#include "native_avcodec_base.h"
#include "avcodec_trace.h"
#include "avcodec_sysevent.h"
#include "avcodec_info.h"
#include "codec_capability_adapter.h"
#include "common/log.h"
#include "parameter.h"

namespace {
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = { LOG_CORE, LOG_DOMAIN_RECORDER, "SurfaceEncoderAdapter" };
}

constexpr uint32_t TIME_OUT_MS = 1000;
constexpr uint32_t NS_PER_US = 1000;
constexpr int64_t SEC_TO_NS = 1000000000;
constexpr int64_t PTS_CLAMP_STEP_NS = SEC_TO_NS / 1000; // PTS 单调钳位步长
constexpr uint32_t STOP_TIME_OUT_MS = 2000;
constexpr uint32_t MAX_STOPPED_FRAMES_FOR_BOOST = 2;
constexpr uint32_t MAX_SQR_FACTOR = 51;
namespace OHOS {
namespace Media {

using namespace OHOS::MediaAVCodec;
class SurfaceEncoderAdapterCallback : public MediaAVCodec::MediaCodecCallback {
public:
    explicit SurfaceEncoderAdapterCallback(std::shared_ptr<SurfaceEncoderAdapter> surfaceEncoderAdapter)
        : surfaceEncoderAdapter_(std::move(surfaceEncoderAdapter))
    {
    }

    void OnError(MediaAVCodec::AVCodecErrorType errorType, int32_t errorCode) override
    {
        if (auto surfaceEncoderAdapter = surfaceEncoderAdapter_.lock()) {
            if (surfaceEncoderAdapter->GetIsTransCoderMode() && transCoderErrorCbOnce_) {
                return;
            }
            if (surfaceEncoderAdapter->GetIsTransCoderMode()) {
                transCoderErrorCbOnce_ = true;
            }
            surfaceEncoderAdapter->encoderAdapterCallback_->OnError(errorType, errorCode);
        } else {
            MEDIA_LOG_I("invalid surfaceEncoderAdapter");
        }
    }

    void OnOutputFormatChanged(const MediaAVCodec::Format &format) override
    {
    }

    void OnInputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer) override
    {
    }

    void OnOutputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer) override
    {
        if (auto surfaceEncoderAdapter = surfaceEncoderAdapter_.lock()) {
            surfaceEncoderAdapter->OnOutputBufferAvailable(index, buffer);
        } else {
            MEDIA_LOG_I("invalid surfaceEncoderAdapter");
        }
    }

private:
    std::weak_ptr<SurfaceEncoderAdapter> surfaceEncoderAdapter_;
    bool transCoderErrorCbOnce_ = false;
};

class DroppedFramesCallback : public MediaAVCodec::MediaCodecParameterWithAttrCallback {
public:
    explicit DroppedFramesCallback(std::shared_ptr<SurfaceEncoderAdapter> surfaceEncoderAdapter)
        : surfaceEncoderAdapter_(std::move(surfaceEncoderAdapter))
    {
    }

    void OnInputParameterWithAttrAvailable(uint32_t index, std::shared_ptr<Format> attribute,
        std::shared_ptr<Format> parameter) override
    {
        if (auto surfaceEncoderAdapter = surfaceEncoderAdapter_.lock()) {
            surfaceEncoderAdapter->OnInputParameterWithAttrAvailable(index, attribute, parameter);
        } else {
            MEDIA_LOG_I("invalid surfaceEncoderAdapter");
        }
    }

private:
    std::weak_ptr<SurfaceEncoderAdapter> surfaceEncoderAdapter_;
};

SurfaceEncoderAdapter::SurfaceEncoderAdapter()
{
    MEDIA_LOG_I("encoder adapter create");
}

SurfaceEncoderAdapter::~SurfaceEncoderAdapter()
{
    MEDIA_LOG_I("encoder adapter destroy");
    Release();
}

Status SurfaceEncoderAdapter::Init(const std::string &mime, bool isEncoder)
{
    MEDIA_LOG_I("Init mime: " PUBLIC_LOG_S, mime.c_str());
    codecMimeType_ = mime;
    Format format;
    std::shared_ptr<Media::Meta> callerInfo = std::make_shared<Media::Meta>();
    callerInfo->SetData(Media::Tag::AV_CODEC_FORWARD_CALLER_PID, appPid_);
    callerInfo->SetData(Media::Tag::AV_CODEC_FORWARD_CALLER_UID, appUid_);
    callerInfo->SetData(Media::Tag::AV_CODEC_FORWARD_CALLER_PROCESS_NAME, bundleName_);
    format.SetMeta(callerInfo);
    int32_t ret = MediaAVCodec::VideoEncoderFactory::CreateByMime(mime, format, codecServer_);
    MEDIA_LOG_I("AVCodecVideoEncoderImpl::Init CreateByMime errorCode %{public}d", ret);
    if (!codecServer_) {
        MEDIA_LOG_I("Create codecServer failed");
        SetFaultEvent("SurfaceEncoderAdapter::Init Create codecServer failed", ret);
        return Status::ERROR_UNKNOWN;
    }
    Format codecInfo;
    if (codecServer_->GetCodecInfo(codecInfo) == 0) {
        int32_t isHardware = 0;
        codecInfo.GetIntValue(Media::Tag::MEDIA_IS_HARDWARE, isHardware);
        isHardwareCodec_ = (isHardware == 1);
    }
    if (!releaseBufferTask_) {
        releaseBufferTask_ = std::make_shared<Task>("SurfaceEncoder");
        releaseBufferTask_->RegisterJob([weakSelf = weak_from_this()] {
            auto self = weakSelf.lock();
            if (self == nullptr) {
                MEDIA_LOG_E("SurfaceEncoderAdapter destroyed before task execution.");
                return 0;
            }
            self->ReleaseBuffer();
            return 0;
        });
    }
    return Status::OK;
}

void SurfaceEncoderAdapter::ConfigureGeneralFormat(MediaAVCodec::Format &format, const std::shared_ptr<Meta> &meta)
{
    MEDIA_LOG_I("ConfigureGeneralFormat");
    if (meta->Find(Tag::VIDEO_WIDTH) != meta->end()) {
        int32_t videoWidth = 0;
        if (meta->Get<Tag::VIDEO_WIDTH>(videoWidth)) {
            videoWidth_ = videoWidth;
            format.PutIntValue(MediaAVCodec::MediaDescriptionKey::MD_KEY_WIDTH, videoWidth);
        }
    }
    if (meta->Find(Tag::VIDEO_HEIGHT) != meta->end()) {
        int32_t videoHeight = 0;
        if (meta->Get<Tag::VIDEO_HEIGHT>(videoHeight)) {
            videoHeight_ = videoHeight;
            format.PutIntValue(MediaAVCodec::MediaDescriptionKey::MD_KEY_HEIGHT, videoHeight);
        }
    }
    if (meta->Find(Tag::VIDEO_CAPTURE_RATE) != meta->end()) {
        double videoCaptureRate = 0.0;
        if (meta->Get<Tag::VIDEO_CAPTURE_RATE>(videoCaptureRate)) {
            format.PutDoubleValue(MediaAVCodec::MediaDescriptionKey::MD_KEY_CAPTURE_RATE, videoCaptureRate);
        }
    }
    if (meta->Find(Tag::MEDIA_BITRATE) != meta->end()) {
        int64_t mediaBitrate = 0;
        if (meta->Get<Tag::MEDIA_BITRATE>(mediaBitrate)) {
            format.PutLongValue(MediaAVCodec::MediaDescriptionKey::MD_KEY_BITRATE, mediaBitrate);
        }
    }
    ConfigureFrameRate(format, meta);
    if (meta->Find(Tag::MIME_TYPE) != meta->end()) {
        std::string mimeType;
        if (meta->Get<Tag::MIME_TYPE>(mimeType)) {
            format.PutStringValue(MediaAVCodec::MediaDescriptionKey::MD_KEY_CODEC_MIME, mimeType);
        }
    }
    if (meta->Find(Tag::VIDEO_H265_PROFILE) != meta->end()) {
        Plugins::HEVCProfile h265Profile = Plugins::HEVCProfile::HEVC_PROFILE_MAIN;
        if (meta->Get<Tag::VIDEO_H265_PROFILE>(h265Profile)) {
            format.PutIntValue(MediaAVCodec::MediaDescriptionKey::MD_KEY_PROFILE, h265Profile);
        }
    }
}

void SurfaceEncoderAdapter::ConfigureFrameRate(MediaAVCodec::Format &format, const std::shared_ptr<Meta> &meta)
{
    if (meta->Find(Tag::VIDEO_FRAME_RATE) != meta->end()) {
        double videoFrameRate = 0.0;
        if (meta->Get<Tag::VIDEO_FRAME_RATE>(videoFrameRate)) {
            if (videoFrameRate <= 0) {
                MEDIA_LOG_E("videoFrameRate get invalid");
            }
            videoFrameRate_.store(static_cast<int32_t>(videoFrameRate));
        }
        MEDIA_LOG_I("videoFrameRate_: %{public}d", videoFrameRate_.load());
        format.PutDoubleValue(MediaAVCodec::MediaDescriptionKey::MD_KEY_FRAME_RATE, videoFrameRate);
    }
}

void SurfaceEncoderAdapter::ConfigureEnableFormat(MediaAVCodec::Format &format, const std::shared_ptr<Meta> &meta)
{
    MEDIA_LOG_I("ConfigureEnableFormat");
    if (meta->Find(Tag::VIDEO_ENCODER_ENABLE_WATERMARK) != meta->end()) {
        bool enableWatermark = false;
        if (meta->Get<Tag::VIDEO_ENCODER_ENABLE_WATERMARK>(enableWatermark)) {
            format.PutIntValue(Tag::VIDEO_ENCODER_ENABLE_WATERMARK, enableWatermark);
        }
    }
    if (meta->Find(Tag::VIDEO_ENCODER_IGNORE_ROI_PARAMS) != meta->end()) {
        bool ignoreRoiParams = false;
        if (meta->Get<Tag::VIDEO_ENCODER_IGNORE_ROI_PARAMS>(ignoreRoiParams)) {
            MEDIA_LOG_I("ConfigureEnableFormat set ignoreRoiParams(%{public}d)", ignoreRoiParams);
            format.PutIntValue(Tag::VIDEO_ENCODER_IGNORE_ROI_PARAMS, ignoreRoiParams);
        }
    }
}

Status SurfaceEncoderAdapter::Configure(const std::shared_ptr<Meta> &meta)
{
    MEDIA_LOG_I("Configure");
    if (!meta) {
        SetFaultEvent("SurfaceEncoderAdapter::Configure, meta is null");
        return Status::ERROR_NULL_POINTER;
    }
    if (!codecServer_) {
        SetFaultEvent("SurfaceEncoderAdapter::Configure, CodecServer is null");
        return Status::ERROR_UNKNOWN;
    }
    MediaAVCodec::AVCodecTrace trace("SurfaceEncoderAdapter::Configure");
    MediaAVCodec::Format format = MediaAVCodec::Format();
    ConfigureGeneralFormat(format, meta);
    ConfigureAboutRGBA(format, meta);
    ConfigureAboutEnableTemporalScale(format, meta);
    ConfigureEnableFormat(format, meta);

    int32_t ret = static_cast<int32_t>(Status::OK);
    // Register parameter callback for both transcoder and non-transcoder modes.
    // In transcoder mode, this enables per-frame VIDEO_REQUEST_I_FRAME and
    // VIDEO_ENCODER_PER_FRAME_DISCARD through HandleTranscoderMode().
    std::shared_ptr<MediaAVCodec::MediaCodecParameterWithAttrCallback> droppedFramesCallback =
        std::make_shared<DroppedFramesCallback>(shared_from_this());
    ret = codecServer_->SetCallback(droppedFramesCallback);
    if (ret != 0) {
        MEDIA_LOG_I("Set dropped Frames Callback failed");
        SetFaultEvent("DroppedFramesCallback::DroppedFramesCallback error", ret);
        return Status::ERROR_UNKNOWN;
    }
    if (!isTransCoderMode) {
        format.PutIntValue(Tag::VIDEO_ENCODER_ENABLE_B_FRAME, enableBFrame_);
    } else {
        ConfigureSQRMode(format, meta);
        format.PutIntValue(Tag::VIDEO_FRAME_RATE_ADAPTIVE_MODE, true);
        bool isSetEnable = meta->Get<Tag::AV_TRANSCODER_ENABLE_B_FRAME>(enableBFrame_);
        MEDIA_LOG_I("Transcoder enable B frame: %{public}d", static_cast<int32_t>(enableBFrame_));
        if (isSetEnable) {
            format.PutIntValue(Tag::VIDEO_ENCODER_ENABLE_B_FRAME, static_cast<int32_t>(enableBFrame_));
        }
        Status capRet = CheckTransCoderResolution();
        FALSE_RETURN_V_MSG(capRet == Status::OK, capRet, "CheckTransCoderResolution failed");
    }
    ret = codecServer_->Configure(format);
    if (ret != 0) {
        SetFaultEvent("SurfaceEncoderAdapter::Configure error", ret);
    }
    return ret == 0 ? Status::OK : Status::ERROR_UNKNOWN;
}

void SurfaceEncoderAdapter::ConfigureSQRMode(MediaAVCodec::Format &format, const std::shared_ptr<Meta> &meta)
{
    bool isSqrMode = false;
    int32_t bitrateMode = -1;
    format.GetIntValue(MediaAVCodec::MediaDescriptionKey::MD_KEY_VIDEO_ENCODE_BITRATE_MODE, bitrateMode);
    isSqrMode = (bitrateMode == static_cast<int32_t>(MediaAVCodec::VideoEncodeBitrateMode::SQR));
    MEDIA_LOG_I("Transcoder mode, bitrateMode: %{public}d, isSqrMode: %{public}d", bitrateMode, isSqrMode);
    format.PutIntValue(Tag::VIDEO_FRAME_RATE_ADAPTIVE_MODE, true);
    if (isSqrMode) {
        int32_t sqrFactor = 25; // default recommended value
        int32_t userSqrFactor = -1;
        if (meta->Get<Tag::VIDEO_ENCODER_SQR_FACTOR>(userSqrFactor) &&
            userSqrFactor >= 0 && userSqrFactor <= MAX_SQR_FACTOR) {
            sqrFactor = userSqrFactor;
            MEDIA_LOG_I("Use user-specified SQR_FACTOR: %{public}d", sqrFactor);
        } else {
            MEDIA_LOG_I("Use default SQR_FACTOR: 25");
        }
        format.PutIntValue(MediaAVCodec::MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_SQR_FACTOR, sqrFactor);
    }
}

Status SurfaceEncoderAdapter::CheckTransCoderResolution()
{
    auto capAdapter = std::make_shared<Pipeline::CodecCapabilityAdapter>();
    capAdapter->Init();
    MediaAVCodec::CapabilityData* capData = nullptr;
    MediaAVCodec::AVCodecCategory category = isHardwareCodec_
        ? MediaAVCodec::AVCodecCategory::AVCODEC_HARDWARE
        : MediaAVCodec::AVCodecCategory::AVCODEC_SOFTWARE;
    Status capRet = capAdapter->GetCapabilityByMime(codecMimeType_, true, category, capData);
    if (capRet == Status::OK && capData != nullptr) {
        MediaAVCodec::VideoCaps videoCaps(capData);
        if (!videoCaps.IsSizeSupported(transCoderWidth_, transCoderHeight_)) {
            MEDIA_LOG_E("Encoder does not support resolution in transcoder mode, "
                "width: %{public}d, height: %{public}d", transCoderWidth_, transCoderHeight_);
            return Status::ERROR_VID_ENC_RESOLUTION_UNSUPPORTED;
        }
    }
    return Status::OK;
}

Status SurfaceEncoderAdapter::SetWatermark(std::shared_ptr<AVBuffer> &waterMarkBuffer)
{
    MEDIA_LOG_I("SetWaterMark");
    if (!codecServer_) {
        MEDIA_LOG_E("CodecServer is null");
        SetFaultEvent("SurfaceEncoderAdapter::setWatermark, CodecServer is null");
        return Status::ERROR_UNKNOWN;
    }
    int ret = codecServer_->SetCustomBuffer(waterMarkBuffer);
    if (ret != 0) {
        MEDIA_LOG_E("SetCustomBuffer error");
        return Status::ERROR_UNKNOWN;
    }
    return Status::OK;
}

Status SurfaceEncoderAdapter::SetVideoEnableBFrame(bool &enableBFrame)
{
    MEDIA_LOG_I("SurfaceEncoderAdapter::SetVideoEnableBFrame in, enableBFrame is: %{public}d", enableBFrame);
    if (!codecServer_) {
        MEDIA_LOG_I("CodecServer is null");
        SetFaultEvent("SurfaceEncoderAdapter::SetVideoEnableBFrame, CodecServer is null");
        return Status::ERROR_UNKNOWN;
    }
    enableBFrame_ = enableBFrame;
    return Status::OK;
}

Status SurfaceEncoderAdapter::SetStopTime()
{
    GetCurrentTime(stopTime_);
    MEDIA_LOG_I("SetStopTime: " PUBLIC_LOG_D64, stopTime_);
    return Status::OK;
}

Status SurfaceEncoderAdapter::SetOutputBufferQueue(const sptr<AVBufferQueueProducer> &bufferQueueProducer)
{
    FALSE_RETURN_V_MSG(bufferQueueProducer != nullptr, Status::ERROR_INVALID_PARAMETER,
        "bufferQueueProducer is nullptr");
    MEDIA_LOG_I("SetOutputBufferQueue");
    {
        std::lock_guard<std::mutex> lock(producerMutex_);
        outputBufferQueueProducer_ = bufferQueueProducer;
    }
    return Status::OK;
}

Status SurfaceEncoderAdapter::SetEncoderAdapterCallback(
    const std::shared_ptr<EncoderAdapterCallback> &encoderAdapterCallback)
{
    MEDIA_LOG_I("SetEncoderAdapterCallback");
    if (encoderAdapterCallback == nullptr) {
        SetFaultEvent("SurfaceEncoderAdapter::SetEncoderAdapterCallback, callback is null");
        return Status::ERROR_INVALID_PARAMETER;
    }
    std::shared_ptr<MediaAVCodec::MediaCodecCallback> surfaceEncoderAdapterCallback =
        std::make_shared<SurfaceEncoderAdapterCallback>(shared_from_this());
    encoderAdapterCallback_ = encoderAdapterCallback;
    if (!codecServer_) {
        SetFaultEvent("SurfaceEncoderAdapter::SetEncoderAdapterCallback, CodecServer is null");
        return Status::ERROR_UNKNOWN;
    }
    int32_t ret = codecServer_->SetCallback(surfaceEncoderAdapterCallback);
    if (ret == 0) {
        return Status::OK;
    } else {
        SetFaultEvent("SurfaceEncoderAdapter::SetEncoderAdapterCallback error", ret);
        return Status::ERROR_UNKNOWN;
    }
}

Status SurfaceEncoderAdapter::SetEncoderAdapterKeyFramePtsCallback(
    const std::shared_ptr<EncoderAdapterKeyFramePtsCallback> &encoderAdapterKeyFramePtsCallback)
{
    MEDIA_LOG_I("SetEncoderAdapterKeyFramePtsCallback");
    encoderAdapterKeyFramePtsCallback_ = encoderAdapterKeyFramePtsCallback;
    return Status::OK;
}

Status SurfaceEncoderAdapter::SetInputSurface(sptr<Surface> surface)
{
    return Status::OK;
}

Status SurfaceEncoderAdapter::SetTransCoderMode()
{
    MEDIA_LOG_I("SetTransCoderMode");
    isTransCoderMode = true;
    return Status::OK;
}

void SurfaceEncoderAdapter::SetClipStartTime(int64_t clipStartRelativeUs)
{
    MEDIA_LOG_I("SetClipStartTime: " PUBLIC_LOG_D64, clipStartRelativeUs);
    clipStartRelativeUs_ = clipStartRelativeUs;
}

void SurfaceEncoderAdapter::SetClipEndTime(int64_t clipEndRelativeUs)
{
    MEDIA_LOG_I("SetClipEndTime: " PUBLIC_LOG_D64, clipEndRelativeUs);
    clipEndRelativeUs_ = clipEndRelativeUs;
}

Status SurfaceEncoderAdapter::SetWatermarkMode()
{
    MEDIA_LOG_I("SetWatermarkMode");
    isWatermarkMode_ = true;
    return Status::OK;
}

Status SurfaceEncoderAdapter::SetStabilizationMode(bool enableStabilization)
{
    MEDIA_LOG_I("SetStabilizationMode, enableStabilization is: %{public}d", enableStabilization);
    enableStabilization_ = enableStabilization;
    return Status::OK;
}

sptr<Surface> SurfaceEncoderAdapter::GetInputSurface()
{
    FALSE_RETURN_V_MSG(codecServer_ != nullptr, nullptr, "codecServer_ is nullptr");
    return codecServer_->CreateInputSurface();
}

Status SurfaceEncoderAdapter::Start()
{
    MEDIA_LOG_I("Start");
    MediaAVCodec::AVCodecTrace trace("SurfaceEncoderAdapter::Start");
    if (!codecServer_) {
        SetFaultEvent("SurfaceEncoderAdapter::Start, CodecServer is null");
        MEDIA_LOG_E("CodecServer is null");
        return Status::ERROR_FRAMEWORK_ERR;
    }
    Clear();
    int32_t ret;
    isThreadExit_ = false;
    hasReceivedEOS_ = false;
    if (releaseBufferTask_) {
        releaseBufferTask_->Start();
    }
    ret = codecServer_->Start();
    if (ret == 0) {
        {
            // isStartKeyFramePts_ 与编码回调线程 AddStartPts(持 checkFramesMutex_ 读) 交叉
            std::lock_guard<std::mutex> lock(checkFramesMutex_);
            isStartKeyFramePts_ = true;
        }
        curState_ = ProcessStateCode::RECORDING;
        return Status::OK;
    } else {
        StopReleaseBufferTask();
        SetFaultEvent("SurfaceEncoderAdapter::Start error", ret);
        MEDIA_LOG_E("CodecServer start failed");
        curState_ = ProcessStateCode::ERROR;
        return Status::ERROR_VID_ENC_START_FAILED;
    }
}

void SurfaceEncoderAdapter::StopReleaseBufferTask()
{
    if (!releaseBufferTask_) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(releaseBufferMutex_);
        isThreadExit_ = true;
    }
    releaseBufferCondition_.notify_all();
    releaseBufferTask_->Stop();
    MEDIA_LOG_I("releaseBufferTask_ Stop");
}

Status SurfaceEncoderAdapter::Stop()
{
    MEDIA_LOG_I("Stop");
    MediaAVCodec::AVCodecTrace trace("SurfaceEncoderAdapter::Stop");
    if (stopTime_ < 0) {
        GetCurrentTime(stopTime_);
    }
    bool supportBoostFrameRate = IsSupportBoostFrameRate();
    // isSupportBoostFrameRate_/isStopKeyFramePts_/stopTime_/recordVideoFrameCount_ 与编码回调线程
    // (OnInputParameterWithAttrAvailable 持 checkFramesMutex_ 读) 并发交叉，须同锁保护
    {
        std::lock_guard<std::mutex> lock(checkFramesMutex_);
        isSupportBoostFrameRate_ = supportBoostFrameRate;
        isStopKeyFramePts_ = true;
        MEDIA_LOG_I("Stop time: " PUBLIC_LOG_D64 " recordVideoFrameCount_: " PUBLIC_LOG_D64,
            stopTime_, recordVideoFrameCount_);
    }
    // operate stop when it is paused state.
    if (curState_ == ProcessStateCode::PAUSED && !isTransCoderMode) {
        StopInPausedState();
    }
    // operate stop when it is recording state.
    if (curState_ == ProcessStateCode::RECORDING && !isTransCoderMode) {
        StopInRecordingState();
    }

    StopReleaseBufferTask();
    FALSE_RETURN_V_MSG(codecServer_, Status::OK, "codecServer_ is nullptr");
    MEDIA_LOG_I("CodecServer Stop start");
    int32_t ret = codecServer_->Stop();
    if (ret == 0) {
        curState_ = ProcessStateCode::STOPPED;
        MEDIA_LOG_I("CodecServer Stop successfully");
        return Status::OK;
    } else {
        SetFaultEvent("SurfaceEncoderAdapter::Stop error", ret);
        MEDIA_LOG_E("CodecServer stop failed");
        curState_ = ProcessStateCode::ERROR;
        return Status::ERROR_VID_ENC_STOP_FAILED;
    }
}

void SurfaceEncoderAdapter::StopInPausedState()
{
    // current frame is not the last frame before the pause time, wait for stop
    int32_t frameRate = videoFrameRate_.load();
    bool needWaitForStop = false;
    {
        std::lock_guard<std::mutex> lock(checkFramesMutex_);
        stopTime_ = pauseTime_;
        needWaitForStop = frameRate > 0 && enableStabilization_ &&
            currentKeyFramePts_ <= pauseTime_ - (SEC_TO_NS / frameRate);
    }
    if (needWaitForStop) {
        MEDIA_LOG_D("paused state -> stop, wait for stop.");
        HandleWaitforStop();
    }
    // else stop directly
    std::string stopPts;
    {
        std::lock_guard<std::mutex> lock(checkFramesMutex_);
        stopPts = AddStopPts();
    }
    // 回调必须在 checkFramesMutex_ 外执行：OnReportKeyFramePts 会取 mediaCodecMutex_，
    // 而 filter 生命周期方法持 mediaCodecMutex_ 调 adapter(Start/Pause/Resume/Reset)，
    // 锁内回调会形成 ABBA 锁序反转死锁。
    ReportStopPts(stopPts);
}

void SurfaceEncoderAdapter::StopInRecordingState()
{
    if (enableStabilization_) {
        MEDIA_LOG_D("recording state -> stop, wait for stop.");
        HandleWaitforStop();
    }
    std::string stopPts;
    {
        std::lock_guard<std::mutex> lock(checkFramesMutex_);
        stopPts = AddStopPts();
    }
    // 同上：回调移到 checkFramesMutex_ 锁外，避免与 mediaCodecMutex_ 形成 ABBA。
    ReportStopPts(stopPts);
}

Status SurfaceEncoderAdapter::Pause()
{
    MEDIA_LOG_I("Pause");
    MediaAVCodec::AVCodecTrace trace("SurfaceEncoderAdapter::Pause");
    if (isTransCoderMode) {
        return Status::OK;
    }
    std::lock_guard<std::mutex> lock(checkFramesMutex_);
    GetCurrentTime(pauseTime_);
    FALSE_RETURN_V_MSG(pauseTime_ > 0, Status::ERROR_INVALID_TIMESTAMP, "GetCurrentTime pauseTime_ <= 0");
    MEDIA_LOG_I("Pause time: " PUBLIC_LOG_D64 " recordVideoFrameCount_: " PUBLIC_LOG_D64,
        pauseTime_, recordVideoFrameCount_);
    if (pauseResumeQueue_.empty() ||
        (pauseResumeQueue_.back().second == StateCode::RESUME && pauseResumeQueue_.back().first <= pauseTime_)) {
        pauseResumeQueue_.push_back({pauseTime_, StateCode::PAUSE});
        pauseResumeQueue_.push_back({std::numeric_limits<int64_t>::max(), StateCode::RESUME});
        pauseResumePts_.push_back({pauseTime_, StateCode::PAUSE});
        pauseResumePts_.push_back({std::numeric_limits<int64_t>::max(), StateCode::RESUME});
    }
    checkFramesPauseTime_ = 0; // 重置 checkFramesPauseTime_: 防止跨 pause/resume 周期累积负值。
    curState_ = ProcessStateCode::PAUSED;
    return Status::OK;
}

Status SurfaceEncoderAdapter::Resume()
{
    MEDIA_LOG_I("Resume");
    MediaAVCodec::AVCodecTrace trace("SurfaceEncoderAdapter::Resume");
    if (isTransCoderMode) {
        return Status::OK;
    }
    std::lock_guard<std::mutex> lock(checkFramesMutex_);
    GetCurrentTime(resumeTime_);
    FALSE_RETURN_V_MSG(resumeTime_ > 0, Status::ERROR_INVALID_TIMESTAMP, "GetCurrentTime resumeTime_ <= 0");
    MEDIA_LOG_I("resume time: " PUBLIC_LOG_D64, resumeTime_);
    if (pauseResumeQueue_.empty()) {
        MEDIA_LOG_I("Status Error, no pause before resume");
        return Status::ERROR_UNKNOWN;
    }
    if (pauseResumeQueue_.back().second == StateCode::RESUME) {
        pauseResumeQueue_.back().first = std::min(resumeTime_, pauseResumeQueue_.back().first);
        pauseResumePts_.back().first = std::min(resumeTime_, pauseResumePts_.back().first);
    }
    if (pauseTime_ != -1) {
        totalPauseTime_ = totalPauseTime_ + resumeTime_ - pauseTime_;
        MEDIA_LOG_I("total pause time: " PUBLIC_LOG_D64, totalPauseTime_);
        // total pause time (without checkFramesPauseTime)
        totalPauseTimeQueue_.push_back(totalPauseTime_);
    }

    curState_ = ProcessStateCode::RECORDING;
    pauseTime_ = -1;
    resumeTime_ = -1;
    return Status::OK;
}

Status SurfaceEncoderAdapter::Flush()
{
    MEDIA_LOG_I("Flush");
    if (!codecServer_) {
        SetFaultEvent("SurfaceEncoderAdapter::Flush, CodecServer is null");
        return Status::ERROR_UNKNOWN;
    }
    int32_t ret = codecServer_->Flush();
    if (ret == 0) {
        return Status::OK;
    } else {
        SetFaultEvent("SurfaceEncoderAdapter::Flush error", ret);
        curState_ = ProcessStateCode::ERROR;
        return Status::ERROR_UNKNOWN;
    }
}

Status SurfaceEncoderAdapter::Reset()
{
    MEDIA_LOG_I("Reset");
    MediaAVCodec::AVCodecTrace trace("SurfaceEncoderAdapter::Reset");
    if (!codecServer_) {
        return Status::OK;
    }
    int32_t ret = codecServer_->Reset();
    Clear();
    if (ret == 0) {
        curState_ = ProcessStateCode::IDLE;
        return Status::OK;
    } else {
        SetFaultEvent("SurfaceEncoderAdapter::Reset error", ret);
        curState_ = ProcessStateCode::ERROR;
        return Status::ERROR_UNKNOWN;
    }
}

Status SurfaceEncoderAdapter::Release()
{
    MEDIA_LOG_I("Release");
    MediaAVCodec::AVCodecTrace trace("SurfaceEncoderAdapter::Release");
    StopReleaseBufferTask();
    if (!codecServer_) {
        return Status::OK;
    }
    int32_t ret = codecServer_->Release();
    codecServer_ = nullptr;
    isWatermarkMode_ = false;
    if (ret == 0) {
        return Status::OK;
    } else {
        SetFaultEvent("SurfaceEncoderAdapter::Release error", ret);
        return Status::ERROR_FRAMEWORK_ERR;
    }
}

Status SurfaceEncoderAdapter::NotifyEos(int64_t pts)
{
    MEDIA_LOG_I("NotifyEos");
    if (!codecServer_) {
        SetFaultEvent("SurfaceEncoderAdapter::NotifyEos, CodecServer is null");
        return Status::ERROR_UNKNOWN;
    }
    // 裁剪结束逻辑已发送 EOS，抑制重复的上游 EOS，避免向编码器发送第二次 EOS
    if (clipEndEosSent_.load()) {
        MEDIA_LOG_I("Clip-end EOS already sent, skip upstream NotifyEos");
        return Status::OK;
    }
    int32_t ret = 0;
    MEDIA_LOG_I("lastBuffer PTS: " PUBLIC_LOG_D64 " current PTS: " PUBLIC_LOG_D64, pts, currentPts_.load());
    eosPts_ = pts;
    ret = codecServer_->NotifyEos();
    if (ret == 0) {
        return Status::OK;
    } else {
        SetFaultEvent("SurfaceEncoderAdapter::NotifyEos error", ret);
        return Status::ERROR_UNKNOWN;
    }
}

Status SurfaceEncoderAdapter::SetParameter(const std::shared_ptr<Meta> &parameter)
{
    MEDIA_LOG_I("SetParameter");
    MediaAVCodec::AVCodecTrace trace("SurfaceEncoderAdapter::SetParameter");
    if (!codecServer_) {
        SetFaultEvent("SurfaceEncoderAdapter::SetParameter, CodecServer is null");
        return Status::ERROR_UNKNOWN;
    }
    MediaAVCodec::Format format = MediaAVCodec::Format();
    int32_t ret = codecServer_->SetParameter(format);
    if (ret == 0) {
        return Status::OK;
    } else {
        SetFaultEvent("SurfaceEncoderAdapter::SetParameter error", ret);
        return Status::ERROR_UNKNOWN;
    }
}

std::shared_ptr<Meta> SurfaceEncoderAdapter::GetOutputFormat()
{
    MEDIA_LOG_I("GetOutputFormat is not supported");
    return nullptr;
}

void SurfaceEncoderAdapter::TransCoderOnOutputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer)
{
    FALSE_RETURN_MSG(buffer != nullptr, "buffer is nullptr");
    FALSE_RETURN_MSG(buffer->memory_ != nullptr, "buffer->memory_ is nullptr");
    sptr<AVBufferQueueProducer> producer;
    {
        std::lock_guard<std::mutex> lock(producerMutex_);
        producer = outputBufferQueueProducer_;
    }
    FALSE_RETURN_MSG(producer != nullptr, "outputBufferQueueProducer_ is nullptr");
    int32_t size = buffer->memory_->GetSize();
    std::shared_ptr<AVBuffer> emptyOutputBuffer;
    AVBufferConfig avBufferConfig;
    avBufferConfig.size = size;
    avBufferConfig.memoryType = MemoryType::SHARED_MEMORY;
    avBufferConfig.memoryFlag = MemoryFlag::MEMORY_READ_WRITE;
    Status status = producer->RequestBuffer(emptyOutputBuffer, avBufferConfig, TIME_OUT_MS);
    if (status != Status::OK) {
        MEDIA_LOG_I("RequestBuffer failed.");
        return;
    }
    if (emptyOutputBuffer == nullptr) {
        MEDIA_LOG_I("emptyOutputBuffer is nullptr");
        return;
    }
    std::shared_ptr<AVMemory> &bufferMem = emptyOutputBuffer->memory_;
    if (emptyOutputBuffer->memory_ == nullptr) {
        MEDIA_LOG_I("emptyOutputBuffer->memory_ is nullptr");
        return;
    }
    if (buffer->meta_ != nullptr && emptyOutputBuffer->meta_ != nullptr) {
        *(emptyOutputBuffer->meta_) = *(buffer->meta_);
    }
    bufferMem->Write(buffer->memory_->GetAddr(), size, 0);
    bufferMem->SetSize(size);
    emptyOutputBuffer->pts_ = buffer->pts_;
    emptyOutputBuffer->flag_ = buffer->flag_;
    producer->PushBuffer(emptyOutputBuffer, true);
    {
        std::lock_guard<std::mutex> lock(releaseBufferMutex_);
        indexs_.push_back(index);
    }
    releaseBufferCondition_.notify_all();
    MEDIA_LOG_D("OnOutputBufferAvailable end");
}

void SurfaceEncoderAdapter::OnOutputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer)
{
    FALSE_RETURN_MSG(buffer != nullptr, "buffer is nullptr, OnOutputBufferAvailable fail");
    MEDIA_LOG_D("OnOutputBufferAvailable buffer->pts" PUBLIC_LOG_D64, buffer->pts_);
    currentPts_ = currentPts_.load() < buffer->pts_? buffer->pts_ : currentPts_.load();
    MediaAVCodec::AVCodecTrace trace("SurfaceEncoderAdapter::OnOutputBufferAvailable");
    FALSE_RETURN_MSG(buffer->memory_ != nullptr, "buffer->memory_ is nullptr, OnOutputBufferAvailable fail");
    if (isTransCoderMode) {
        TransCoderOnOutputBufferAvailable(index, buffer);
        return;
    }
    FALSE_RETURN_MSG(buffer->memory_ != nullptr, "buffer->memory_ is nullptr, OnOutputBufferAvailable failed");
    sptr<AVBufferQueueProducer> producer;
    {
        std::lock_guard<std::mutex> lock(producerMutex_);
        producer = outputBufferQueueProducer_;
    }
    FALSE_RETURN_MSG(producer != nullptr,
        "outputBufferQueueProducer_ is nullptr, OnOutputBufferAvailable fail");
    int32_t size = buffer->memory_->GetSize();
    std::shared_ptr<AVBuffer> outputBuffer;
    AVBufferConfig avBufferConfig;
    avBufferConfig.size = size;
    avBufferConfig.memoryType = MemoryType::SHARED_MEMORY;
    avBufferConfig.memoryFlag = MemoryFlag::MEMORY_READ_WRITE;
    Status status = producer->RequestBuffer(outputBuffer, avBufferConfig, TIME_OUT_MS);
    FALSE_RETURN_MSG(status == Status::OK, "RequestBuffer failed.");
    FALSE_RETURN_MSG(outputBuffer != nullptr, "outputBuffer is nullptr.");
    std::shared_ptr<AVMemory> &bufferMem = outputBuffer->memory_;
    FALSE_RETURN_MSG(outputBuffer->memory_ != nullptr, "outputBuffer->memory_ is nullptr");
    bufferMem->Write(buffer->memory_->GetAddr(), size, 0);
    if (buffer->meta_ != nullptr && outputBuffer->meta_ != nullptr) {
        *(outputBuffer->meta_) = *(buffer->meta_);
    }
    outputBuffer->pts_ = buffer->pts_ / NS_PER_US;
    outputBuffer->flag_ = buffer->flag_;
    producer->PushBuffer(outputBuffer, true);
    {
        std::lock_guard<std::mutex> lock(releaseBufferMutex_);
        indexs_.push_back(index);
    }
    releaseBufferCondition_.notify_all();
    if (buffer->flag_ == AVCODEC_BUFFER_FLAG_EOS) {
        MEDIA_LOG_I("EOS received, ready to stop.");
        std::unique_lock<std::mutex> lock(stopMutex_);
        hasReceivedEOS_ = true;
        stopCondition_.notify_all();
    }
}

void SurfaceEncoderAdapter::ReleaseBuffer()
{
    MEDIA_LOG_I("ReleaseBuffer");
    while (true) {
        if (isThreadExit_) {
            MEDIA_LOG_I("Exit ReleaseBuffer thread.");
            break;
        }
        std::vector<uint32_t> indexs;
        {
            std::unique_lock<std::mutex> lock(releaseBufferMutex_);
            releaseBufferCondition_.wait(lock, [this] {
                return isThreadExit_ || !indexs_.empty();
            });
            indexs = indexs_;
            indexs_.clear();
        }
        for (auto &index : indexs) {
            codecServer_->ReleaseOutputBuffer(index);
        }
    }
    MEDIA_LOG_I("ReleaseBuffer end");
}

void SurfaceEncoderAdapter::ConfigureAboutRGBA(MediaAVCodec::Format &format, const std::shared_ptr<Meta> &meta)
{
    Plugins::VideoPixelFormat pixelFormat = Plugins::VideoPixelFormat::NV12;
    if (meta->Find(Tag::VIDEO_PIXEL_FORMAT) != meta->end()) {
        meta->Get<Tag::VIDEO_PIXEL_FORMAT>(pixelFormat);
    }
    bool isHdrVivid = false;
    if (isTransCoderMode && meta->GetData(Tag::VIDEO_IS_HDR_VIVID, isHdrVivid) && isHdrVivid) {
        format.PutIntValue(MediaAVCodec::MediaDescriptionKey::MD_KEY_PIXEL_FORMAT,
            static_cast<int32_t>(MediaAVCodec::VideoPixelFormat::SURFACE_FORMAT));
        MEDIA_LOG_I("TransCoder HDR->HDR, set pixel format P010");
    } else {
        format.PutIntValue(MediaAVCodec::MediaDescriptionKey::MD_KEY_PIXEL_FORMAT, static_cast<int32_t>(pixelFormat));
    }

    if (meta->Find(Tag::VIDEO_ENCODE_BITRATE_MODE) != meta->end()) {
        Plugins::VideoEncodeBitrateMode videoEncodeBitrateMode = Plugins::VideoEncodeBitrateMode::VBR;
        if (meta->Get<Tag::VIDEO_ENCODE_BITRATE_MODE>(videoEncodeBitrateMode)) {
            MEDIA_LOG_I("ConfigureAboutRGBA BitrateMode(%{public}d)", static_cast<int32_t>(videoEncodeBitrateMode));
            format.PutIntValue(MediaAVCodec::MediaDescriptionKey::MD_KEY_VIDEO_ENCODE_BITRATE_MODE,
                videoEncodeBitrateMode);
        }
    }
    if (meta->Find(Tag::VIDEO_ENCODER_SQR_FACTOR) != meta->end()) {
        int32_t sqrFactor = 0;
        if (meta->Get<Tag::VIDEO_ENCODER_SQR_FACTOR>(sqrFactor)) {
            MEDIA_LOG_I("ConfigureAboutRGBA set sqrFactor(%{public}d)", sqrFactor);
            format.PutIntValue(MediaAVCodec::MediaDescriptionKey::MD_KEY_VIDEO_ENCODER_SQR_FACTOR, sqrFactor);
        }
    }
}

void SurfaceEncoderAdapter::ConfigureAboutEnableTemporalScale(MediaAVCodec::Format &format,
    const std::shared_ptr<Meta> &meta)
{
    if (meta->Find(Tag::VIDEO_ENCODER_ENABLE_TEMPORAL_SCALABILITY) != meta->end()) {
        bool enableTemporalScale = false;
        if (!meta->Get<Tag::VIDEO_ENCODER_ENABLE_TEMPORAL_SCALABILITY>(enableTemporalScale)) {
            MEDIA_LOG_E("Get VIDEO_ENCODER_ENABLE_TEMPORAL_SCALABILITY failed");
            return;
        }
        if (!enableTemporalScale) {
            MEDIA_LOG_I("video encoder enableTemporalScale is false!");
            return;
        }
        bool isSupported = true;
        if (isSupported) {
            MEDIA_LOG_I("VIDEO_ENCODER_TEMPORAL_SCALABILITY is supported!");
            format.PutIntValue(MediaAVCodec::MediaDescriptionKey::OH_MD_KEY_VIDEO_ENCODER_ENABLE_TEMPORAL_SCALABILITY,
                1);
        } else {
            MEDIA_LOG_I("VIDEO_ENCODER_TEMPORAL_SCALABILITY is not supported!");
        }
    }
}

void SurfaceEncoderAdapter::SetFaultEvent(const std::string &errMsg, int32_t ret)
{
    SetFaultEvent(errMsg + ", ret = " + std::to_string(ret));
}

void SurfaceEncoderAdapter::SetFaultEvent(const std::string &errMsg)
{
    VideoCodecFaultInfo videoCodecFaultInfo;
    videoCodecFaultInfo.appName = bundleName_;
    videoCodecFaultInfo.instanceId = std::to_string(instanceId_);
    videoCodecFaultInfo.callerType = "player_framework";
    videoCodecFaultInfo.videoCodec = codecMimeType_;
    videoCodecFaultInfo.errMsg = errMsg;
    FaultVideoCodecEventWrite(videoCodecFaultInfo);
}

void SurfaceEncoderAdapter::SetCallingInfo(int32_t appUid, int32_t appPid,
    const std::string &bundleName, uint64_t instanceId)
{
    appUid_ = appUid;
    appPid_ = appPid;
    bundleName_ = bundleName;
    instanceId_ = instanceId;
}

void SurfaceEncoderAdapter::OnInputParameterWithAttrAvailable(uint32_t index, std::shared_ptr<Format> &attribute,
    std::shared_ptr<Format> &parameter)
{
    MediaAVCodec::AVCodecTrace trace("SurfaceEncoderAdapter::OnInputParameterWithAttrAvailable");
    FALSE_RETURN_MSG(codecServer_ != nullptr, "codecServer_ is nullptr.");
    if (isTransCoderMode) {
        HandleTranscoderMode(index, attribute, parameter);
        return;
    }
    std::lock_guard<std::mutex> lock(checkFramesMutex_);
    CheckAndAdjustFrameRate();
    int64_t currentPts = 0;
    attribute->GetLongValue(Tag::MEDIA_TIME_STAMP, currentPts);
    if (isWatermarkMode_ && currentPts <= 0) {
        MEDIA_LOG_W("OnInputParameterWithAttrAvailable currentPts = " PUBLIC_LOG_D64, currentPts);
        return;
    }
    bool isDroppedFrames = CheckFrames(currentPts, checkFramesPauseTime_);
    MEDIA_LOG_D("currentPts: " PUBLIC_LOG_D64 " checkFramesPauseTime_: " PUBLIC_LOG_D64
        " isDroppedFrames: " PUBLIC_LOG_S, currentPts, checkFramesPauseTime_, isDroppedFrames ? "true" : "false");
    HandlePtsMapping(currentPts, isDroppedFrames, parameter);
    parameter->PutIntValue(Tag::VIDEO_ENCODER_PER_FRAME_DISCARD, isDroppedFrames);
    codecServer_->QueueInputParameter(index);
    recordVideoFrameCount_++;
    int32_t frameRate = videoFrameRate_.load();
    FALSE_RETURN_MSG(frameRate != 0, "videoFrameRate_ is 0, invalid value.");
    if (stopTime_ != -1 && frameRate > 0 && currentPts > stopTime_ - (SEC_TO_NS / frameRate)) {
        MEDIA_LOG_I("currentPts > stopTime, send EOS.");
        int32_t ret = codecServer_->NotifyEos();
        if (ret != 0) {
            MEDIA_LOG_E("OnInputParameterWithAttrAvailable codecServer_->NotifyEos() failed!");
        }
    }
}

void SurfaceEncoderAdapter::HandlePtsMapping(int64_t currentPts, bool isDroppedFrames,
    std::shared_ptr<Format> &parameter)
{
    // caller must hold checkFramesMutex_: 本函数由 OnInputParameterWithAttrAvailable 在
    // checkFramesMutex_ 临界区内调用，totalPauseTimeQueue_ 与 CheckFrames/Resume 共用该锁保护，
    // 此处不可再加锁（同线程二次加锁会死锁）
    int64_t totalPauseTimeFront = totalPauseTimeQueue_.empty() ? 0 : totalPauseTimeQueue_[0];
    int64_t adjustPts = currentPts - totalPauseTimeFront + checkFramesPauseTime_;
    MEDIA_LOG_D("HandlePtsMapping adjustPts: " PUBLIC_LOG_D64
        " totalPauseTimeQueue_[0]:" PUBLIC_LOG_D64, adjustPts, totalPauseTimeFront);
    if (!isDroppedFrames) {
        if (startBufferTime_ == -1) {
            startBufferTime_ = currentPts;
        }
        int64_t mappingTime = adjustPts - startBufferTime_;
        if (lastWriteMappingTime_ != INT64_MIN && mappingTime <= lastWriteMappingTime_) {
            MEDIA_LOG_W("HandlePtsMapping clamped: mappingTime:" PUBLIC_LOG_D64 " currentPts:" PUBLIC_LOG_D64
                " adjustPts:" PUBLIC_LOG_D64 " lastWriteMappingTime_:" PUBLIC_LOG_D64
                " checkFramesPauseTime_:" PUBLIC_LOG_D64,
                mappingTime, currentPts, adjustPts, lastWriteMappingTime_, checkFramesPauseTime_);
            mappingTime = lastWriteMappingTime_ + PTS_CLAMP_STEP_NS;
        }
        lastWriteMappingTime_ = mappingTime;
        MEDIA_LOG_D("HandlePtsMapping mappingTime: " PUBLIC_LOG_D64, mappingTime);
        if (mappingTime < 0) {
            MEDIA_LOG_W("mappingTime is invalid, mappingTime: " PUBLIC_LOG_D64 " currentPts: " PUBLIC_LOG_D64
                " totalPauseTimeQueue_[0]: " PUBLIC_LOG_D64 " checkFramesPauseTime_: " PUBLIC_LOG_D64,
                mappingTime, currentPts, totalPauseTimeFront, checkFramesPauseTime_);
        }
        preKeyFramePts_ = currentKeyFramePts_;
        currentKeyFramePts_ = currentPts;
        AddStartPts(currentPts);
        AddPauseResumePts(currentPts);
        parameter->PutLongValue(Tag::VIDEO_ENCODE_SET_FRAME_PTS, mappingTime);
    }
    lastBufferTime_ = currentPts;
}

void SurfaceEncoderAdapter::HandleTranscoderMode(uint32_t index, std::shared_ptr<Format> &attribute,
    std::shared_ptr<Format> &parameter)
{
    MEDIA_LOG_D("isTransCoderMode");
    FALSE_RETURN_MSG(parameter != nullptr, "HandleTranscoderMode parameter is nullptr");
    FALSE_RETURN_MSG(codecServer_ != nullptr, "codecServer_ is nullptr in HandleTranscoderMode");

    // 裁剪结束 EOS 已发送：丢弃后续所有输入帧，编码器排空重排序输出后向下游发送 EOS
    if (clipEndEosSent_.load()) {
        parameter->PutIntValue(Tag::VIDEO_ENCODER_PER_FRAME_DISCARD, 1);
        codecServer_->QueueInputParameter(index);
        return;
    }

    bool shouldDiscard = false;
    int64_t currentPts = 0;
    if (attribute != nullptr) {
        attribute->GetLongValue(Tag::MEDIA_TIME_STAMP, currentPts);
    }
    // 非裁剪模式（clipStartRelativeUs_ <= 0）或无 attribute：保持 shouldDiscard=false，不请求 IDR
    if (clipStartRelativeUs_ > 0 && attribute != nullptr) {
        // clipStartRelativeUs_ 为相对 transcoderStartPts_ 的裁剪起始时间（us）
        // currentPts（经 TranscoderUpdateOutputBufferPts 处理后）同样相对 transcoderStartPts_
        shouldDiscard = DecideFrameDiscardAndRequestIdr(currentPts, parameter);
    }

    // 裁剪结束：帧 PTS 超过裁剪结束点时通知编码器 EOS
    if (HandleClipEndAtEncoderInput(shouldDiscard, currentPts, index, parameter)) {
        return;
    }

    parameter->PutIntValue(Tag::VIDEO_ENCODER_PER_FRAME_DISCARD, shouldDiscard);
    codecServer_->QueueInputParameter(index);
}

bool SurfaceEncoderAdapter::HandleClipEndAtEncoderInput(bool shouldDiscard, int64_t currentPts, uint32_t index,
    const std::shared_ptr<Format> &parameter)
{
    if (clipEndRelativeUs_ <= 0 || shouldDiscard || currentPts <= clipEndRelativeUs_) {
        return false;
    }
    MEDIA_LOG_I("Clip end time reached at encoder input, pts: " PUBLIC_LOG_D64
        " clipEndTime: " PUBLIC_LOG_D64 ", sending EOS to encoder", currentPts, clipEndRelativeUs_);
    parameter->PutIntValue(Tag::VIDEO_ENCODER_PER_FRAME_DISCARD, 1);
    codecServer_->QueueInputParameter(index);
    bool expected = false;
    if (clipEndEosSent_.compare_exchange_strong(expected, true)) {
        int32_t ret = codecServer_->NotifyEos();
        if (ret != 0) {
            MEDIA_LOG_E("HandleClipEndAtEncoderInput codecServer_->NotifyEos() failed, ret: " PUBLIC_LOG_D32, ret);
        }
    }
    return true;
}

bool SurfaceEncoderAdapter::DecideFrameDiscardAndRequestIdr(int64_t currentPts,
    std::shared_ptr<Format> &parameter)
{
    // Frame before clip start: discard. Guard returns true when currentPts < clipStartRelativeUs_.
    FALSE_RETURN_V_MSG_D(currentPts >= clipStartRelativeUs_, true,
        "HandleTranscoderMode discard frame, pts: " PUBLIC_LOG_D64
        ", clipStartRelativeUs: " PUBLIC_LOG_D64, currentPts, clipStartRelativeUs_);
    // First non-discard frame - request IDR to ensure output starts with key frame.
    // Use compare_exchange_strong to guarantee only one thread enters this branch.
    bool expected = false;
    if (firstNonDiscardFrameProcessed_.compare_exchange_strong(expected, true)) {
        parameter->PutIntValue(Tag::VIDEO_REQUEST_I_FRAME, 1);
        MEDIA_LOG_I("Request IDR for first non-discard frame, pts: " PUBLIC_LOG_D64, currentPts);
    }
    return false;
}

bool SurfaceEncoderAdapter::CheckFrames(int64_t currentPts, int64_t &checkFramesPauseTime)
{
    if (pauseResumeQueue_.empty()) {
        return false;
    }
    auto stateCode = pauseResumeQueue_[0].second;
    MEDIA_LOG_D("CheckFrames stateCode: " PUBLIC_LOG_D32
        " time:" PUBLIC_LOG_D64, static_cast<int32_t>(stateCode), pauseResumeQueue_[0].first);
    // means not dropped frames when less than pause time
    if (stateCode == StateCode::PAUSE && currentPts < pauseResumeQueue_[0].first) {
        return false;
    }
    // means dropped frames when less than resume time
    if (stateCode == StateCode::RESUME && currentPts < pauseResumeQueue_[0].first) {
        return true;
    }
    // pop expire nodes
    // currentpts bigger than the first two node, it means the pause and resume node are useless
    if (pauseResumeQueue_.size() > 1
        && currentPts >= pauseResumeQueue_[0].first
        && currentPts >= pauseResumeQueue_[1].first) {
        if (pauseResumeQueue_[0].second == StateCode::RESUME && !totalPauseTimeQueue_.empty()) {
            // pop totalPauseTime
            totalPauseTimeQueue_.pop_front();
        }
        pauseResumeQueue_.pop_front();
        MEDIA_LOG_I("pauseResumeQueue_ pop expire nodes");
        return CheckFrames(currentPts, checkFramesPauseTime);
    }
    if (stateCode == StateCode::RESUME && currentPts >= pauseResumeQueue_[0].first) {
        if (!totalPauseTimeQueue_.empty()) {
            // after resume pop totalPauseTime
            totalPauseTimeQueue_.pop_front();
        }
        // resumetime之后第一帧与resumetime的差
        checkFramesPauseTime = checkFramesPauseTime - (currentPts - pauseResumeQueue_[0].first);
        MEDIA_LOG_I("CheckFrames RESUME branch: currentPts:" PUBLIC_LOG_D64
            " resumeTime:" PUBLIC_LOG_D64 " checkFramesPauseTime:" PUBLIC_LOG_D64,
            currentPts, pauseResumeQueue_[0].first, checkFramesPauseTime);
    }
    pauseResumeQueue_.pop_front();
    return CheckFrames(currentPts, checkFramesPauseTime);
}

void SurfaceEncoderAdapter::GetCurrentTime(int64_t &currentTime)
{
    struct timespec timestamp = {0, 0};
    clock_gettime(CLOCK_MONOTONIC, &timestamp);
    currentTime = static_cast<int64_t>(timestamp.tv_sec) * SEC_TO_NS + static_cast<int64_t>(timestamp.tv_nsec);
}

void SurfaceEncoderAdapter::AddStartPts(int64_t currentPts)
{
    // start time
    if (isStartKeyFramePts_) {
        keyFramePts_ += std::to_string(currentPts / NS_PER_US) + ",";
        isStartKeyFramePts_ = false;
        if (encoderAdapterKeyFramePtsCallback_) {
            encoderAdapterKeyFramePtsCallback_->OnReportFirstFramePts(currentPts);
        } else {
            MEDIA_LOG_E("encoderAdapterKeyFramePtsCallback_ is null, can't report firstFramePts");
        }
        MEDIA_LOG_I("AddStartPts success %{public}s end", keyFramePts_.c_str());
    }
}

std::string SurfaceEncoderAdapter::AddStopPts()
{
    // stop time
    // caller must hold checkFramesMutex_: 本函数只做状态读写与 pts 拼接，不回调外部，
    // 回调由调用方在锁外通过 ReportStopPts 触发，避免 ABBA 锁序反转。
    MEDIA_LOG_D("AddStopPts enter");
    std::string stopPts;
    if (isStopKeyFramePts_) {
        if (currentKeyFramePts_ > stopTime_) {
            keyFramePts_ += std::to_string(preKeyFramePts_ / NS_PER_US);
            MEDIA_LOG_I("AddStopPts preKeyFramePts_ %{public}s end", keyFramePts_.c_str());
        } else {
            keyFramePts_ += std::to_string(currentKeyFramePts_ / NS_PER_US);
            MEDIA_LOG_I("AddStopPts currentKeyFramePts_ %{public}s end", keyFramePts_.c_str());
        }
        isStopKeyFramePts_ = false;
        stopPts = keyFramePts_;
        keyFramePts_.clear();
    }
    return stopPts;
}

void SurfaceEncoderAdapter::ReportStopPts(const std::string &stopPts)
{
    if (stopPts.empty() || encoderAdapterKeyFramePtsCallback_ == nullptr) {
        return;
    }
    encoderAdapterKeyFramePtsCallback_->OnReportKeyFramePts(stopPts);
}

bool SurfaceEncoderAdapter::AddPauseResumePts(int64_t currentPts)
{
    if (pauseResumePts_.empty()) {
        return false;
    }
    auto stateCode = pauseResumePts_[0].second;
    MEDIA_LOG_D("CheckFrames stateCode: " PUBLIC_LOG_D32
        " time:" PUBLIC_LOG_D64, static_cast<int32_t>(stateCode), pauseResumePts_[0].first);
    // means not dropped frames when less than pause time
    if (stateCode == StateCode::PAUSE && currentPts < pauseResumePts_[0].first) {
        return false;
    }
    // means dropped frames when less than resume time
    if (stateCode == StateCode::RESUME && currentPts < pauseResumePts_[0].first) {
        return true;
    }
    if (stateCode == StateCode::PAUSE) {
        MEDIA_LOG_D("AddPausePts %{public}s start", keyFramePts_.c_str());
        keyFramePts_ += std::to_string(preKeyFramePts_ / NS_PER_US) + ",";
        MEDIA_LOG_D("AddPausePts %{public}s end", keyFramePts_.c_str());
    }
    if (stateCode == StateCode::RESUME) {
        MEDIA_LOG_D("AddResumePts %{public}s start", keyFramePts_.c_str());
        keyFramePts_ += std::to_string(currentKeyFramePts_ / NS_PER_US) + ",";
        if (encoderAdapterKeyFramePtsCallback_) {
            encoderAdapterKeyFramePtsCallback_->OnReportFirstFramePts(currentKeyFramePts_);
        } else {
            MEDIA_LOG_E("encoderAdapterKeyFramePtsCallback_ is null, can't report firstFramePts");
        }
        MEDIA_LOG_D("AddResumePts %{public}s end", keyFramePts_.c_str());
    }
    pauseResumePts_.pop_front();
    return AddPauseResumePts(currentPts);
}

void SurfaceEncoderAdapter::HandleWaitforStop()
{
    // Determine whether to end directly or wait STOP_TIME_OUT_MS
    std::unique_lock<std::mutex> lock(stopMutex_);
    if (hasReceivedEOS_) {
        MEDIA_LOG_I("SurfaceEncoderAdapter::HandleWaitforStop, EOS has received, directly stop");
        return;
    }
    std::cv_status waitStatus = stopCondition_.wait_for(lock, std::chrono::milliseconds(STOP_TIME_OUT_MS));
    // Waiting timeout with no video frame received
    if (waitStatus == std::cv_status::timeout && currentKeyFramePts_ == -1) {
        MEDIA_LOG_E("Codec wait timeout with no video frame received");
        encoderAdapterCallback_->OnError(AVCodecErrorType::AVCODEC_ERROR_INTERNAL,
                                         static_cast<int32_t>(Status::ERROR_AVCODEC_TIMEOUT_NO_VIDEO_FRAMES_RECEIVED));
    }
}

Status SurfaceEncoderAdapter::CheckAndAdjustFrameRate()
{
    bool shouldNotAdjustFrameRate = !isStopKeyFramePts_ || !isSupportBoostFrameRate_ || hasBoostVideoFrameRate_;
    if (shouldNotAdjustFrameRate) {
        return Status::OK;
    }

    stoppedVideoFrameCount_++;
    if (stoppedVideoFrameCount_ <= MAX_STOPPED_FRAMES_FOR_BOOST) {
        return Status::OK;
    }

    Status ret = BoostVideoFrameRate();
    if (ret != Status::OK) {
        MEDIA_LOG_E("BoostVideoFrameRate failed, count: %{public}d, ret: %{public}d",
            stoppedVideoFrameCount_, ret);
    }
    return ret;
}

bool SurfaceEncoderAdapter::IsSupportBoostFrameRate()
{
    constexpr const char* BOOST_FEATURE_KEY = "const.camera.video.shot2see.speedup";
    constexpr int32_t MAX_PARAM_LEN = 6;
    char result[MAX_PARAM_LEN] = {0};

    // 获取系统参数
    int32_t len = GetParameter(BOOST_FEATURE_KEY, "false", result, static_cast<uint32_t>(MAX_PARAM_LEN));
    if (len <= 0 || len >= MAX_PARAM_LEN) {
        MEDIA_LOG_W("GetParameter failed or invalid length: %{public}d, result: %{public}s", len, result);
        return false;
    }

    if (strcmp(result, "true") == 0) {
        MEDIA_LOG_I("Current product supports frame rate boosting.");
        return true;
    }

    MEDIA_LOG_W("Current product does not support frame rate boosting, result: %{public}s.", result);
    return false;
}

Status SurfaceEncoderAdapter::BoostVideoFrameRate()
{
    MEDIA_LOG_I("BoostVideoFrameRate");
    MediaAVCodec::AVCodecTrace trace("SurfaceEncoderAdapter::BoostVideoFrameRate");
    if (!codecServer_) {
        SetFaultEvent("SurfaceEncoderAdapter::BoostVideoFrameRate, CodecServer is null");
        MEDIA_LOG_E("BoostVideoFrameRate, CodecServer is null");
        return Status::ERROR_NULL_POINTER;
    }
    int32_t maxFrameRate = 0;
    Status res = GetMaxFrameRate(maxFrameRate);
    if (res != Status::OK) {
        MEDIA_LOG_E("No valid frame rate available, res: %{public}d", res);
        return res;
    }

    MediaAVCodec::Format format = MediaAVCodec::Format();
    format.PutDoubleValue(Tag::VIDEO_OPERATING_RATE, static_cast<double>(maxFrameRate));
    int32_t ret = codecServer_->SetParameter(format);
    if (ret == 0) {
        MEDIA_LOG_I("BoostVideoFrameRate success");
        hasBoostVideoFrameRate_ = true;
        return Status::OK;
    } else {
        SetFaultEvent("SurfaceEncoderAdapter::BoostVideoFrameRate error", ret);
        return Status::ERROR_UNKNOWN;
    }
}

Status SurfaceEncoderAdapter::GetMaxFrameRate(int32_t &maxFrameRate)
{
    OH_AVCapability* capability = OH_AVCodec_GetCapability(codecMimeType_.c_str(), true);
    if (!capability) {
        MEDIA_LOG_E("No codec capability found for mime type");
        return Status::ERROR_UNSUPPORTED_FORMAT;
    }
    OH_AVRange frameRateRange = {-1, -1};
    int32_t ret = OH_AVCapability_GetVideoFrameRateRangeForSize(capability, videoWidth_,
        videoHeight_, &frameRateRange);
    if (ret != AV_ERR_OK || frameRateRange.maxVal <= 0) {
        MEDIA_LOG_E("GetVideoFrameRateRangeForSize failed, ret: %{public}d", ret);
        return Status::ERROR_INVALID_DATA;
    }
    MEDIA_LOG_I("GetMaxFrameRate, frameRate: %{public}d", frameRateRange.maxVal);
    maxFrameRate = frameRateRange.maxVal;
    return Status::OK;
}

void SurfaceEncoderAdapter::Clear()
{
    MEDIA_LOG_I("SurfaceEncoderAdapter::Clear enter");
    // CheckFrames/Resume/OnInputParameterWithAttrAvailable 回调线程在 checkFramesMutex_ 域内读写
    // 以下字段，Start/Reset 清理须与该锁互斥，避免数据撕裂/半更新状态
    {
        std::lock_guard<std::mutex> lock(checkFramesMutex_);
        startBufferTime_ = -1;
        lastWriteMappingTime_ = INT64_MIN;
        stopTime_ = -1;
        totalPauseTime_ = 0;
        pauseTime_ = -1;
        resumeTime_ = -1;
        pauseResumeQueue_.clear();
        pauseResumePts_.clear();
        totalPauseTimeQueue_ = {0};
        checkFramesPauseTime_ = 0;
        currentKeyFramePts_ = -1;
        preKeyFramePts_ = -1;
        isStartKeyFramePts_ = false;
        isStopKeyFramePts_ = false;
        keyFramePts_.clear();
        recordVideoFrameCount_ = 0;
        // CheckAndAdjustFrameRate 在编码回调线程持 checkFramesMutex_ 读写以下 3 个字段
        stoppedVideoFrameCount_ = 0;
        hasBoostVideoFrameRate_ = false;
        isSupportBoostFrameRate_ = false;
    }
    // currentPts_/firstNonDiscardFrameProcessed_/clipEndEosSent_ 为 atomic，无需该锁
    currentPts_ = -1;
    firstNonDiscardFrameProcessed_ = false;
    clipEndEosSent_ = false;
}

bool SurfaceEncoderAdapter::GetIsTransCoderMode()
{
    return isTransCoderMode;
}

void SurfaceEncoderAdapter::SetTransCoderCapabilityCheckInfo(int32_t width, int32_t height)
{
    MEDIA_LOG_I("SetTransCoderCapabilityCheckInfo width: %{public}d, height: %{public}d", width, height);
    transCoderWidth_ = width;
    transCoderHeight_ = height;
}
} // namespace MEDIA
} // namespace OHOS
