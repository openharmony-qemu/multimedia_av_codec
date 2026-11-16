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

#ifndef CODECBASE_MOCK_H
#define CODECBASE_MOCK_H

#include <gmock/gmock.h>
#include <map>
#include <string>
#include "avcodec_common.h"
#include "avcodec_errors.h"
#include "avcodec_info.h"
#include "buffer/avbuffer.h"
#include "buffer/avbuffer_queue.h"
#include "buffer/avbuffer_queue_consumer.h"
#include "buffer/avbuffer_queue_define.h"
#include "buffer/avbuffer_queue_producer.h"
#include "buffer/avsharedmemorybase.h"
#include "surface.h"

namespace OHOS {
namespace DrmStandard {
class IMediaKeySessionService;
}
}

namespace OHOS {
namespace MediaAVCodec {
enum class StatisticsEventType : uint32_t;
enum class CallbackFlag : uint8_t {
    MEMORY_CALLBACK = 1,
    BUFFER_CALLBACK,
    INVALID_CALLBACK,
};
const OHOS::MediaAVCodec::Range DEFAULT_RANGE = {96, 4096};
const OHOS::MediaAVCodec::Range HEVC_DECODER_RANGE = {2, 1920};
const OHOS::MediaAVCodec::Range DEFALUT_BITRATE_RANGE = {1, 40000000};
const OHOS::MediaAVCodec::Range DEFALUT_FRAMERATE_RANGE = {1, 60};
const OHOS::MediaAVCodec::Range DEFALUT_CHANNELS_RANGE = {1, 30};
const std::vector<int32_t> DEFALUT_PIXFORMAT = {1, 2, 3};
const std::vector<int32_t> HEVC_DECODER_PIXFORMAT = {2, 3};
const std::vector<int32_t> DEFALUT_SAMPLE_RATE = {1, 2, 3, 4, 5};
constexpr int32_t DEFALUT_MAX_INSTANCE = 16;

const std::string DEFAULT_LOCK_FREE_QUEUE_NAME = "decodedBufferInfoQueue";
const std::string POST_PROCESSING_LOCK_FREE_QUEUE_NAME = "postProcessingBufferInfoQueue";
const std::string DEFAULT_TASK_NAME = "PostProcessing";
const std::string CODEC_MIME_MOCK_00 = "video/codec_mime_00";
const std::string CODEC_MIME_MOCK_01 = "video/codec_mime_01";
const std::vector<CapabilityData> FCODEC_CAPS = {{.codecName = "video.F.Decoder.Name.00",
                                                  .codecType = AVCODEC_TYPE_VIDEO_DECODER,
                                                  .mimeType = CODEC_MIME_MOCK_00,
                                                  .isVendor = false,
                                                  .width = DEFAULT_RANGE,
                                                  .height = DEFAULT_RANGE,
                                                  .pixFormat = DEFALUT_PIXFORMAT,
                                                  .maxInstance = DEFALUT_MAX_INSTANCE},
                                                 {.codecName = "video.F.Decoder.Name.00",
                                                  .codecType = AVCODEC_TYPE_VIDEO_ENCODER,
                                                  .mimeType = CODEC_MIME_MOCK_00,
                                                  .isVendor = false,
                                                  .width = DEFAULT_RANGE,
                                                  .height = DEFAULT_RANGE,
                                                  .pixFormat = DEFALUT_PIXFORMAT,
                                                  .maxInstance = DEFALUT_MAX_INSTANCE},
                                                 {.codecName = "video.F.Decoder.Name.01",
                                                  .codecType = AVCODEC_TYPE_VIDEO_DECODER,
                                                  .mimeType = CODEC_MIME_MOCK_01,
                                                  .isVendor = false,
                                                  .width = DEFAULT_RANGE,
                                                  .height = DEFAULT_RANGE,
                                                  .pixFormat = DEFALUT_PIXFORMAT,
                                                  .maxInstance = DEFALUT_MAX_INSTANCE},
                                                 {.codecName = "video.F.Decoder.Name.01",
                                                  .codecType = AVCODEC_TYPE_VIDEO_ENCODER,
                                                  .mimeType = CODEC_MIME_MOCK_01,
                                                  .isVendor = false,
                                                  .width = DEFAULT_RANGE,
                                                  .height = DEFAULT_RANGE,
                                                  .pixFormat = DEFALUT_PIXFORMAT,
                                                  .maxInstance = DEFALUT_MAX_INSTANCE}};
const std::vector<CapabilityData> HEVC_DECODER_CAPS = {{.codecName = "video.Hevc.Decoder.Name.00",
                                                        .codecType = AVCODEC_TYPE_VIDEO_DECODER,
                                                        .mimeType = CODEC_MIME_MOCK_00,
                                                        .isVendor = false,
                                                        .width = HEVC_DECODER_RANGE,
                                                        .height = HEVC_DECODER_RANGE,
                                                        .pixFormat = HEVC_DECODER_PIXFORMAT,
                                                        .maxInstance = DEFALUT_MAX_INSTANCE},
                                                       {.codecName = "video.Hevc.Decoder.Name.01",
                                                        .codecType = AVCODEC_TYPE_VIDEO_DECODER,
                                                        .mimeType = CODEC_MIME_MOCK_01,
                                                        .isVendor = false,
                                                        .width = HEVC_DECODER_RANGE,
                                                        .height = HEVC_DECODER_RANGE,
                                                        .pixFormat = HEVC_DECODER_PIXFORMAT,
                                                        .maxInstance = DEFALUT_MAX_INSTANCE}};
const std::vector<CapabilityData> HCODEC_CAPS = {{.codecName = "video.H.Decoder.Name.00",
                                                  .codecType = AVCODEC_TYPE_VIDEO_DECODER,
                                                  .mimeType = CODEC_MIME_MOCK_00,
                                                  .isVendor = true,
                                                  .width = DEFAULT_RANGE,
                                                  .height = DEFAULT_RANGE,
                                                  .pixFormat = DEFALUT_PIXFORMAT,
                                                  .maxInstance = DEFALUT_MAX_INSTANCE},
                                                 {.codecName = "video.H.Encoder.Name.00",
                                                  .codecType = AVCODEC_TYPE_VIDEO_ENCODER,
                                                  .mimeType = CODEC_MIME_MOCK_00,
                                                  .isVendor = true,
                                                  .width = DEFAULT_RANGE,
                                                  .height = DEFAULT_RANGE,
                                                  .pixFormat = DEFALUT_PIXFORMAT,
                                                  .maxInstance = DEFALUT_MAX_INSTANCE},
                                                 {.codecName = "video.H.Decoder.Name.01",
                                                  .codecType = AVCODEC_TYPE_VIDEO_DECODER,
                                                  .mimeType = CODEC_MIME_MOCK_01,
                                                  .isVendor = true,
                                                  .width = DEFAULT_RANGE,
                                                  .height = DEFAULT_RANGE,
                                                  .pixFormat = DEFALUT_PIXFORMAT,
                                                  .maxInstance = DEFALUT_MAX_INSTANCE},
                                                 {.codecName = "video.H.Encoder.Name.01",
                                                  .codecType = AVCODEC_TYPE_VIDEO_ENCODER,
                                                  .mimeType = CODEC_MIME_MOCK_01,
                                                  .isVendor = true,
                                                  .width = DEFAULT_RANGE,
                                                  .height = DEFAULT_RANGE,
                                                  .pixFormat = DEFALUT_PIXFORMAT,
                                                  .maxInstance = DEFALUT_MAX_INSTANCE},
                                                 {.codecName = "video.H.Decoder.Name.02",
                                                  .codecType = AVCODEC_TYPE_VIDEO_DECODER,
                                                  .bitrate = DEFALUT_BITRATE_RANGE,
                                                  .frameRate = DEFALUT_FRAMERATE_RANGE,
                                                  .channels = DEFALUT_CHANNELS_RANGE,
                                                  .sampleRate = DEFALUT_SAMPLE_RATE,
                                                  .mimeType = CODEC_MIME_MOCK_00,
                                                  .isVendor = false,
                                                  .width = DEFAULT_RANGE,
                                                  .height = DEFAULT_RANGE,
                                                  .pixFormat = DEFALUT_PIXFORMAT,
                                                  .maxInstance = DEFALUT_MAX_INSTANCE}};

class CodecBase;
using RetAndCaps = std::pair<int32_t, std::vector<CapabilityData>>;
class MediaCodecCallbackMock : public MediaCodecCallback {
public:
    MediaCodecCallbackMock() = default;
    ~MediaCodecCallbackMock() = default;

    MOCK_METHOD(void, OnError, (AVCodecErrorType errorType, int32_t errorCode), (override));
    MOCK_METHOD(void, OnOutputFormatChanged, (const Format &format), (override));
    MOCK_METHOD(void, OnInputBufferAvailable, (uint32_t index, std::shared_ptr<AVBuffer> buffer), (override));
    MOCK_METHOD(void, OnOutputBufferAvailable, (uint32_t index, std::shared_ptr<AVBuffer> buffer), (override));
};

class CodecBaseMock {
public:
    CodecBaseMock() = default;
    ~CodecBaseMock() = default;

    MOCK_METHOD(std::shared_ptr<CodecBase>, CreateFCodecByName, (const std::string &name));
    MOCK_METHOD(std::shared_ptr<CodecBase>, CreateHevcDecoderByName, (const std::string &name));
    MOCK_METHOD(std::shared_ptr<CodecBase>, CreateHCodecByName, (const std::string &name));
    MOCK_METHOD(std::shared_ptr<CodecBase>, CreateAvcEncoderByName, (const std::string &name));
#if defined(SUPPORT_CODEC_VP8) || defined(SUPPORT_CODEC_VP9)
    MOCK_METHOD(std::shared_ptr<CodecBase>, CreateVpxDecoderByName, (const std::string &name));
#endif
#ifdef SUPPORT_CODEC_AV1
    MOCK_METHOD(std::shared_ptr<CodecBase>, CreateAv1DecoderByName, (const std::string &name));
#endif
    MOCK_METHOD(RetAndCaps, GetHCapabilityList, ());
    MOCK_METHOD(RetAndCaps, GetFCapabilityList, ());
    MOCK_METHOD(RetAndCaps, GetHevcDecoderCapabilityList, ());
    MOCK_METHOD(RetAndCaps, GetAvcEncoderCapabilityList, ());
#if defined(SUPPORT_CODEC_VP8) || defined(SUPPORT_CODEC_VP9)
    MOCK_METHOD(RetAndCaps, GetVpxDecoderCapabilityList, ());
#endif
#ifdef SUPPORT_CODEC_AV1
    MOCK_METHOD(RetAndCaps, GetAv1DecoderCapabilityList, ());
#endif
    MOCK_METHOD(void, CodecBaseCtor, ());
    MOCK_METHOD(int32_t, SetCallback, (const std::shared_ptr<AVCodecCallback> &callback));
    MOCK_METHOD(int32_t, SetCallback, (const std::shared_ptr<MediaCodecCallback> &callback));
    MOCK_METHOD(int32_t, Configure, ());
    MOCK_METHOD(int32_t, Start, (uint32_t *));
    MOCK_METHOD(int32_t, Stop, ());
    MOCK_METHOD(int32_t, Flush, ());
    MOCK_METHOD(int32_t, Reset, ());
    MOCK_METHOD(int32_t, Release, ());
    MOCK_METHOD(int32_t, SetParameter, ());
    MOCK_METHOD(int32_t, GetOutputFormat, ());
    MOCK_METHOD(int32_t, QueueInputBuffer, (uint32_t index, const AVCodecBufferInfo &info, AVCodecBufferFlag flag));
    MOCK_METHOD(int32_t, QueueInputBuffer, (uint32_t index));
    MOCK_METHOD(int32_t, QueueInputParameter, (uint32_t index));
    MOCK_METHOD(int32_t, ReleaseOutputBuffer, (uint32_t index));

    MOCK_METHOD(int32_t, NotifyEos, ());
    MOCK_METHOD(sptr<Surface>, CreateInputSurface, ());
    MOCK_METHOD(int32_t, SetInputSurface, (sptr<Surface> surface));
    MOCK_METHOD(int32_t, SetOutputSurface, (sptr<Surface> surface));
    MOCK_METHOD(int32_t, RenderOutputBuffer, (uint32_t index));
    MOCK_METHOD(int32_t, SignalRequestIDRFrame, ());
    MOCK_METHOD(int32_t, GetInputFormat, (Format & format));
    MOCK_METHOD(std::string, GetHidumperInfo, ());
    MOCK_METHOD(int32_t, Init, ());

    /* API11 audio codec interface */
    MOCK_METHOD(int32_t, CreateCodecByName, (const std::string &name));
    MOCK_METHOD(int32_t, Configure, (const std::shared_ptr<Media::Meta> &meta));
    MOCK_METHOD(int32_t, SetParameter, (const std::shared_ptr<Media::Meta> &parameter));
    MOCK_METHOD(int32_t, GetOutputFormat, (std::shared_ptr<Media::Meta> & parameter));
    MOCK_METHOD(int32_t, SetOutputBufferQueue, (const sptr<Media::AVBufferQueueProducer> &bufferQueueProducer));
    MOCK_METHOD(int32_t, Prepare, ());
    MOCK_METHOD(sptr<Media::AVBufferQueueProducer>, GetInputBufferQueue, ());
    MOCK_METHOD(sptr<Media::AVBufferQueueConsumer>, GetInputBufferQueueConsumer, ());
    MOCK_METHOD(sptr<Media::AVBufferQueueProducer>, GetOutputBufferQueueProducer, ());
    MOCK_METHOD(void, ProcessInputBufferInner, (int32_t triggerSource, bool isFlushed, uint32_t &bufferStatus));
    MOCK_METHOD(void, ProcessInputBuffer, ());
    MOCK_METHOD(int32_t, SetLowPowerPlayerMode, (const bool isLpp));
    MOCK_METHOD(int32_t, GetChannelId, (int32_t &channelId));
    MOCK_METHOD(int32_t, SetAudioDecryptionConfig,
                (const sptr<DrmStandard::IMediaKeySessionService> &keySession, const bool svpFlag));
    MOCK_METHOD(int32_t, SetCustomBuffer, (std::shared_ptr<AVBuffer> buffer));
    MOCK_METHOD(int32_t, NotifyMemoryRecycle, ());
    MOCK_METHOD(int32_t, NotifyMemoryWriteBack, ());
    MOCK_METHOD(int32_t, NotifySuspend, ());
    MOCK_METHOD(int32_t, NotifyResume, ());
    std::weak_ptr<AVCodecCallback> codecCb_;
    std::weak_ptr<MediaCodecCallback> videoCb_;
};

class CodecBase {
public:
    static void RegisterMock(std::shared_ptr<CodecBaseMock> &mock);

    CodecBase();
    virtual ~CodecBase();
    virtual int32_t SetCallback(const std::shared_ptr<AVCodecCallback> &callback);
    virtual int32_t SetCallback(const std::shared_ptr<MediaCodecCallback> &callback);
    virtual int32_t Configure(const Format &format);
    virtual int32_t Start(uint32_t *lackSize = nullptr);
    virtual int32_t Stop();
    virtual int32_t Flush();
    virtual int32_t Reset();
    virtual int32_t Release();
    virtual int32_t SetParameter(const Format &format);
    virtual int32_t GetOutputFormat(Format &format);
    virtual int32_t QueueInputBuffer(uint32_t index, const AVCodecBufferInfo &info, AVCodecBufferFlag flag);
    virtual int32_t QueueInputBuffer(uint32_t index);
    virtual int32_t QueueInputParameter(uint32_t index);
    virtual int32_t ReleaseOutputBuffer(uint32_t index);

    virtual int32_t NotifyEos();
    virtual sptr<Surface> CreateInputSurface();
    virtual int32_t SetInputSurface(sptr<Surface> surface);
    virtual int32_t SetOutputSurface(sptr<Surface> surface);
    virtual int32_t RenderOutputBuffer(uint32_t index);
    virtual int32_t SignalRequestIDRFrame();
    virtual int32_t GetInputFormat(Format &format);
    virtual std::string GetHidumperInfo();
    virtual int32_t Init(Media::Meta &meta);
    virtual int32_t SetCustomBuffer(std::shared_ptr<AVBuffer> buffer);
    virtual int32_t NotifyMemoryRecycle();
    virtual int32_t NotifyMemoryWriteBack();
    virtual int32_t NotifySuspend();
    virtual int32_t NotifyResume();

    /* API11 audio codec interface */
    virtual int32_t CreateCodecByName(const std::string &name);
    virtual int32_t Configure(const std::shared_ptr<Media::Meta> &meta);
    virtual int32_t SetParameter(const std::shared_ptr<Media::Meta> &parameter);
    virtual int32_t GetOutputFormat(std::shared_ptr<Media::Meta> &parameter);
    virtual int32_t SetOutputBufferQueue(const sptr<Media::AVBufferQueueProducer> &bufferQueueProducer);
    virtual int32_t Prepare();
    virtual sptr<Media::AVBufferQueueProducer> GetInputBufferQueue();
    virtual void ProcessInputBuffer();
    virtual int32_t SetLowPowerPlayerMode(const bool isLpp);
    virtual int32_t GetChannelId(int32_t &channelId);
    virtual int32_t ChangePlugin(const std::string &mime, bool isEncoder, const std::shared_ptr<Media::Meta> &meta)
    {
        (void)mime;
        (void)isEncoder;
        (void)meta;
        return AVCODEC_ERROR_EXTEND_START;
    }

    virtual void SetDumpInfo(bool isDump, uint64_t instanceId)
    {
        (void)isDump;
        (void)instanceId;
    }

    /* API12 audio codec interface for drm*/
    virtual int32_t SetAudioDecryptionConfig(const sptr<DrmStandard::IMediaKeySessionService> &keySession,
                                             const bool svpFlag);

    virtual sptr<Media::AVBufferQueueConsumer> GetInputBufferQueueConsumer()
    {
        return nullptr;
    }

    virtual sptr<Media::AVBufferQueueProducer> GetOutputBufferQueueProducer()
    {
        return nullptr;
    }

    virtual void ProcessInputBufferInner(bool isTriggeredByOutPort, bool isFlushed, uint32_t &bufferStatus)
    {
        (void)isTriggeredByOutPort;
        (void)isFlushed;
        (void)bufferStatus;
    }

    using StatisticsEventReporter = std::function<void(StatisticsEventType, std::shared_ptr<Media::Meta> &)>;
    void SetStatisticsEventReporter(StatisticsEventReporter reporter)
    {
        statisticsEventReporter_ = std::move(reporter);
    }

    virtual void ReportStatisticsEvent(StatisticsEventType type, std::shared_ptr<Media::Meta> &meta)
    {
        if (statisticsEventReporter_) {
            statisticsEventReporter_(type, meta);
        }
    }

private:
    StatisticsEventReporter statisticsEventReporter_;
};
} // namespace MediaAVCodec
} // namespace OHOS
#endif // CODECBASE_MOCK_H