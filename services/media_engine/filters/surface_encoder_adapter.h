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

#ifndef FILTERS_SURFACE_ENCODER_ADAPTER_H
#define FILTERS_SURFACE_ENCODER_ADAPTER_H

#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <shared_mutex>
#include <deque>
#include <utility>
#include "surface.h"
#include "meta/meta.h"
#include "buffer/avbuffer.h"
#include "buffer/avallocator.h"
#include "buffer/avbuffer_queue.h"
#include "buffer/avbuffer_queue_producer.h"
#include "buffer/avbuffer_queue_consumer.h"
#include "common/status.h"
#include "osal/task/task.h"
#include "avcodec_common.h"
#include "osal/task/condition_variable.h"
#include "avcodec_video_encoder.h"

namespace OHOS {
namespace MediaAVCodec {
class ICodecService;
}

namespace Media {
enum class StateCode {
    PAUSE,
    RESUME,
};

enum class ProcessStateCode {
    IDLE,
    // operate start, resume
    RECORDING,
    // operate pause
    PAUSED,
    // operate stop
    STOPPED,
    ERROR,
};

class EncoderAdapterCallback {
public:
    virtual ~EncoderAdapterCallback() = default;
    virtual void OnError(MediaAVCodec::AVCodecErrorType type, int32_t errorCode) = 0;
    virtual void OnOutputFormatChanged(const std::shared_ptr<Meta> &format) = 0;
};

class EncoderAdapterKeyFramePtsCallback {
public:
    virtual ~EncoderAdapterKeyFramePtsCallback() = default;
    virtual void OnReportKeyFramePts(std::string KeyFramePts) = 0;
    // report the first video frame pts when start() or resume().
    virtual void OnReportFirstFramePts(int64_t firstFramePts) = 0;
};

class SurfaceEncoderAdapter : public std::enable_shared_from_this<SurfaceEncoderAdapter>  {
public:
    explicit SurfaceEncoderAdapter();
    ~SurfaceEncoderAdapter();
public:
    Status Init(const std::string &mime, bool isEncoder);
    Status Configure(const std::shared_ptr<Meta> &meta);
    Status SetWatermark(std::shared_ptr<AVBuffer> &waterMarkBuffer);
    Status SetVideoEnableBFrame(bool &enableBFrame);
    Status SetStopTime();
    Status SetOutputBufferQueue(const sptr<AVBufferQueueProducer> &bufferQueueProducer);
    Status SetEncoderAdapterCallback(const std::shared_ptr<EncoderAdapterCallback> &encoderAdapterCallback);
    Status SetEncoderAdapterKeyFramePtsCallback(
        const std::shared_ptr<EncoderAdapterKeyFramePtsCallback> &encoderAdapterKeyFramePtsCallback);
    Status SetInputSurface(sptr<Surface> surface);
    Status SetTransCoderMode();
    void SetClipStartTime(int64_t clipStartRelativeUs);
    void SetClipEndTime(int64_t clipEndRelativeUs);
    Status SetWatermarkMode();
    Status SetStabilizationMode(bool enableStabilization);
    sptr<Surface> GetInputSurface();
    Status Start();
    Status Stop();
    Status Pause();
    Status Resume();
    Status Flush();
    Status Reset();
    Status Release();
    Status NotifyEos(int64_t pts);
    Status SetParameter(const std::shared_ptr<Meta> &parameter);
    std::shared_ptr<Meta> GetOutputFormat();
    void TransCoderOnOutputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer);
    void OnOutputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer);
    void SetFaultEvent(const std::string &errMsg);
    void SetFaultEvent(const std::string &errMsg, int32_t ret);
    void SetCallingInfo(int32_t appUid, int32_t appPid, const std::string &bundleName, uint64_t instanceId);
    void OnInputParameterWithAttrAvailable(uint32_t index, std::shared_ptr<Format> &attribute,
        std::shared_ptr<Format> &parameter);

    std::shared_ptr<EncoderAdapterCallback> encoderAdapterCallback_;
    std::shared_ptr<EncoderAdapterKeyFramePtsCallback> encoderAdapterKeyFramePtsCallback_;
    bool GetIsTransCoderMode();
    void SetTransCoderCapabilityCheckInfo(int32_t width, int32_t height);

private:
    void ReleaseBuffer();
    void StopReleaseBufferTask();
    void ConfigureGeneralFormat(MediaAVCodec::Format &format, const std::shared_ptr<Meta> &meta);
    void ConfigureFrameRate(MediaAVCodec::Format &format, const std::shared_ptr<Meta> &meta);
    void ConfigureAboutRGBA(MediaAVCodec::Format &format, const std::shared_ptr<Meta> &meta);
    void ConfigureEnableFormat(MediaAVCodec::Format &format, const std::shared_ptr<Meta> &meta);
    void ConfigureSQRMode(MediaAVCodec::Format &format, const std::shared_ptr<Meta> &meta);
    void ConfigureAboutEnableTemporalScale(MediaAVCodec::Format &format, const std::shared_ptr<Meta> &meta);
    bool CheckFrames(int64_t currentPts, int64_t &checkFramesPauseTime);
    void HandlePtsMapping(int64_t currentPts, bool isDroppedFrames, std::shared_ptr<Format> &parameter);
    void GetCurrentTime(int64_t &currentTime);
    void AddStartPts(int64_t currentPts);
    std::string AddStopPts();
    void ReportStopPts(const std::string &stopPts);
    void StopInPausedState();
    void StopInRecordingState();
    bool AddPauseResumePts(int64_t currentPts);
    void HandleWaitforStop();
    Status BoostVideoFrameRate();
    Status GetMaxFrameRate(int32_t &maxFrameRate);
    Status CheckAndAdjustFrameRate();
    bool IsSupportBoostFrameRate();
    void HandleTranscoderMode(uint32_t index, std::shared_ptr<Format> &attribute,
        std::shared_ptr<Format> &parameter);
    bool DecideFrameDiscardAndRequestIdr(int64_t currentPts, std::shared_ptr<Format> &parameter);
    // 转码裁剪结束时刻：当帧 PTS 超过裁剪结束点时通知编码器 EOS，
    // 使其按显示顺序排空重排序缓冲（B 帧）后再向 muxer 输出 EOS。
    // 必须在编码器输入侧处理而非 muxer 侧，因为含 B 帧时编码器输出到达 muxer 的顺序与显示 PTS 不一致。
    // 返回 true 表示已处理（调用方应直接 return）。
    bool HandleClipEndAtEncoderInput(bool shouldDiscard, int64_t currentPts, uint32_t index,
        const std::shared_ptr<Format> &parameter);
    Status CheckTransCoderResolution();
    void Clear();

    std::shared_ptr<MediaAVCodec::AVCodecVideoEncoder> codecServer_;
    sptr<AVBufferQueueProducer> outputBufferQueueProducer_;
    std::mutex producerMutex_; // 保护 outputBufferQueueProducer_ 的跨线程读写

    std::shared_ptr<Task> releaseBufferTask_{nullptr};
    std::mutex releaseBufferMutex_;
    std::condition_variable releaseBufferCondition_;
    std::vector<uint32_t> indexs_;
    std::deque<std::pair<int64_t, StateCode>> pauseResumeQueue_;
    std::deque<int64_t> totalPauseTimeQueue_{0};
    int64_t checkFramesPauseTime_{0};
    std::atomic<bool> isThreadExit_ = true;
    bool isTransCoderMode = false;
    int64_t clipStartRelativeUs_ = -1;
    int64_t clipEndRelativeUs_ = -1;
    std::atomic<bool> firstNonDiscardFrameProcessed_ = false;
    std::atomic<bool> clipEndEosSent_ = false;

    std::mutex checkFramesMutex_;
    std::mutex stopMutex_;
    std::condition_variable stopCondition_;
    int64_t stopTime_{-1};
    int64_t pauseTime_{-1};
    int64_t resumeTime_{-1};
    std::atomic<int64_t> eosPts_{UINT32_MAX};
    std::atomic<int64_t> currentPts_{-1};
    int64_t totalPauseTime_{0};
    ProcessStateCode curState_{ProcessStateCode::IDLE};

    int64_t startBufferTime_{-1};
    int64_t lastBufferTime_{-1};
    int64_t lastWriteMappingTime_{INT64_MIN}; // 最后一个实际写入帧的 mappingTime, 单调下限保护用
    std::string codecMimeType_;
    std::string bundleName_;
    uint64_t instanceId_{0};
    int32_t appUid_ {0};
    int32_t appPid_ {0};
    int64_t recordVideoFrameCount_{0};

    std::string keyFramePts_;
    bool isStartKeyFramePts_ = false;
    bool isStopKeyFramePts_ = false;
    int64_t currentKeyFramePts_{-1};
    int64_t preKeyFramePts_{-1};
    std::atomic<int32_t> videoFrameRate_{-1};
    std::deque<std::pair<int64_t, StateCode>> pauseResumePts_;
    bool enableBFrame_ {false};
    bool hasReceivedEOS_ = false;
    int32_t videoWidth_{0};
    int32_t videoHeight_{0};
    uint32_t stoppedVideoFrameCount_{0};
    bool hasBoostVideoFrameRate_ = false;
    bool isSupportBoostFrameRate_ = false;
    bool isWatermarkMode_ = false;
    bool enableStabilization_ = true;
    int32_t transCoderWidth_ = 0;
    int32_t transCoderHeight_ = 0;
    bool isHardwareCodec_ = false;
};
} // namespace MediaAVCodec
} // namespace OHOS
#endif // FILTERS_SURFACE_ENCODER_ADAPTER_H
