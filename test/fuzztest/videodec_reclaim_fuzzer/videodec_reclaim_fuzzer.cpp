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

#include <unistd.h>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <fuzzer/FuzzedDataProvider.h>
#include "avcodec_common.h"
#include "avcodec_errors.h"
#include "avcodec_external_comm.h"
#include "i_codec_service.h"
#include "avcodec_service_proxy.h"
#include "avcodec_video_decoder_impl.h"
#include "native_avcodec_base.h"
#include "native_avcodec_videodecoder.h"
#include "native_avcodec_videoencoder.h"
#include "native_avformat.h"
#include "native_averrors.h"
#include "surface.h"
#include "thread_utils.h"

#define FUZZ_PROJECT_NAME "videodec_reclaim_fuzzer"

namespace OHOS {
namespace MediaAVCodec {
namespace {
/* ------------------------------- fuzz limits ------------------------------- */

constexpr int32_t RECLAIM_WAIT_MAX_POLLS = 500;
constexpr int32_t RECLAIM_WAIT_SLICE_US = 1000;
constexpr int32_t MAX_OP_COUNT = 12;
constexpr int32_t MAX_THREAD_COUNT = 4;
constexpr int32_t MAX_PID_COUNT = 8;
constexpr int32_t MAX_EXTERNAL_INSTANCE_COUNT = 32;
constexpr int32_t MIN_WIDTH = 16;
constexpr int32_t MAX_WIDTH = 1920;
constexpr int32_t MIN_HEIGHT = 16;
constexpr int32_t MAX_HEIGHT = 1088;
constexpr int32_t MIN_FRAME_RATE = 1;
constexpr int32_t MAX_FRAME_RATE = 60;
constexpr int64_t MIN_TIMEOUT_US = 0;
constexpr int64_t MAX_TIMEOUT_US = 2000;
constexpr size_t MAX_MIME_LEN = 32;
constexpr size_t MAX_BUNDLE_NAME_LEN = 24;
constexpr int32_t MAX_RANDOM_PID = 1024;

/* ----------------------------- scenario indexes ---------------------------- */

enum ScenarioId : int32_t {
    SCENARIO_CAPI_REGISTER = 0,
    SCENARIO_INNER_RECLAIM,
    SCENARIO_EXTERNAL_NOTIFY,
    SCENARIO_CAPI_ORDERING,
    SCENARIO_CAPI_LIFECYCLE,
    SCENARIO_INNER_NO_OWNER,
    SCENARIO_CAPI_MATRIX,
};

constexpr int32_t FIRST_SCENARIO = static_cast<int32_t>(SCENARIO_CAPI_REGISTER);
constexpr int32_t LAST_SCENARIO = static_cast<int32_t>(SCENARIO_CAPI_MATRIX);

/* -------------------------- consumed value indexes ------------------------- */

enum MimeKind : int32_t {
    MIME_KIND_AVC = 0,
    MIME_KIND_HEVC,
    MIME_KIND_MPEG4,
    MIME_KIND_VP8,
    MIME_KIND_INVALID,
};

enum PidKind : int32_t {
    PID_KIND_SELF = 0,
    PID_KIND_SMALL,
    PID_KIND_INVALID,
    PID_KIND_RANDOM,
};

enum CapiOp : int32_t {
    CAPI_OP_PREPARE = 0,
    CAPI_OP_START,
    CAPI_OP_QUERY_INPUT,
    CAPI_OP_PUSH_INPUT,
    CAPI_OP_QUERY_OUTPUT,
    CAPI_OP_RENDER_OUTPUT,
    CAPI_OP_FREE_OUTPUT,
    CAPI_OP_SET_PARAMETER,
    CAPI_OP_FLUSH,
};

std::atomic<int32_t> g_capiReclaimCount{0};

/*
 * A remote object that answers every request locally, it is used to drive AVCodecServiceProxy
 * without the codec service and to cover both the accepted and the rejected IPC path.
 */
class FuzzRemoteObject : public IRemoteObject {
public:
    explicit FuzzRemoteObject(bool failRequest = false)
        : IRemoteObject(u"videodec_reclaim_fuzz"), failRequest_(failRequest)
    {
    }

    int32_t GetObjectRefCount() override
    {
        return 1;
    }

    int SendRequest(uint32_t, MessageParcel &, MessageParcel &, MessageOption &) override
    {
        return failRequest_ ? 1 : 0;
    }

    bool AddDeathRecipient(const sptr<DeathRecipient> &) override
    {
        return false;
    }

    bool RemoveDeathRecipient(const sptr<DeathRecipient> &) override
    {
        return false;
    }

    int Dump(int, const std::vector<std::u16string> &) override
    {
        return 0;
    }

private:
    bool failRequest_ = false;
};

/*
 * Drives the default (empty) implementations that the reclaim feature added to the callback
 * interface, so that a user defined callback which does not override them keeps working.
 */
class FuzzMediaCodecCallback : public MediaCodecCallback {
public:
    void OnError(AVCodecErrorType errorType, int32_t errorCode) override
    {
        (void)errorType;
        (void)errorCode;
    }

    void OnOutputFormatChanged(const Format &format) override
    {
        (void)format;
    }

    void OnInputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer) override
    {
        (void)index;
        (void)buffer;
    }

    void OnOutputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer) override
    {
        (void)index;
        (void)buffer;
    }
};

/* ------------------------------ C interfaces ------------------------------ */

void OnCapiReclaim(OH_AVCodec *codec, void *userData)
{
    (void)codec;
    (void)userData;
    g_capiReclaimCount.fetch_add(1);
}

void OnCapiError(OH_AVCodec *codec, int32_t errorCode, void *userData)
{
    (void)codec;
    (void)errorCode;
    (void)userData;
}

void OnCapiStreamChanged(OH_AVCodec *codec, OH_AVFormat *format, void *userData)
{
    (void)codec;
    (void)format;
    (void)userData;
}

void OnCapiNeedInputBuffer(OH_AVCodec *codec, uint32_t index, OH_AVBuffer *buffer, void *userData)
{
    (void)codec;
    (void)index;
    (void)buffer;
    (void)userData;
}

void OnCapiNewOutputBuffer(OH_AVCodec *codec, uint32_t index, OH_AVBuffer *buffer, void *userData)
{
    (void)codec;
    (void)index;
    (void)buffer;
    (void)userData;
}

void OnCapiNeedInputData(OH_AVCodec *codec, uint32_t index, OH_AVMemory *data, void *userData)
{
    (void)codec;
    (void)index;
    (void)data;
    (void)userData;
}

void OnCapiNewOutputData(OH_AVCodec *codec, uint32_t index, OH_AVMemory *data, OH_AVCodecBufferAttr *attr,
                         void *userData)
{
    (void)codec;
    (void)index;
    (void)data;
    (void)attr;
    (void)userData;
}

/* ------------------------------ fuzz helpers ------------------------------ */

std::string ConsumeMime(FuzzedDataProvider &fdp)
{
    auto kind = static_cast<MimeKind>(fdp.ConsumeIntegralInRange<int32_t>(MIME_KIND_AVC, MIME_KIND_INVALID));
    switch (kind) {
        case MIME_KIND_AVC:
            return "video/avc";
        case MIME_KIND_HEVC:
            return "video/hevc";
        case MIME_KIND_MPEG4:
            return "video/mp4v-es";
        case MIME_KIND_VP8:
            return "video/x-vnd.on2.vp8";
        default:
            // an unsupported mime makes the create call fail, the error path is part of the fuzz scope
            return fdp.ConsumeRandomLengthString(MAX_MIME_LEN);
    }
}

pid_t ConsumePid(FuzzedDataProvider &fdp)
{
    auto kind = static_cast<PidKind>(fdp.ConsumeIntegralInRange<int32_t>(PID_KIND_SELF, PID_KIND_RANDOM));
    switch (kind) {
        case PID_KIND_SELF:
            return getpid();
        case PID_KIND_SMALL:
            return static_cast<pid_t>(fdp.ConsumeIntegralInRange<int32_t>(0, MAX_RANDOM_PID));
        case PID_KIND_INVALID:
            return static_cast<pid_t>(-1);
        default:
            return static_cast<pid_t>(fdp.ConsumeIntegral<int32_t>());
    }
}

OH_AVFormat *ConsumeFormat(FuzzedDataProvider &fdp)
{
    OH_AVFormat *format = OH_AVFormat_Create();
    if (format == nullptr) {
        return nullptr;
    }
    int32_t width = fdp.ConsumeIntegralInRange<int32_t>(MIN_WIDTH, MAX_WIDTH);
    int32_t height = fdp.ConsumeIntegralInRange<int32_t>(MIN_HEIGHT, MAX_HEIGHT);
    (void)OH_AVFormat_SetIntValue(format, OH_MD_KEY_WIDTH, width);
    (void)OH_AVFormat_SetIntValue(format, OH_MD_KEY_HEIGHT, height);
    (void)OH_AVFormat_SetIntValue(format, OH_MD_KEY_PIXEL_FORMAT, static_cast<int32_t>(AV_PIXEL_FORMAT_NV12));
    if (fdp.ConsumeBool()) {
        int32_t frameRate = fdp.ConsumeIntegralInRange<int32_t>(MIN_FRAME_RATE, MAX_FRAME_RATE);
        (void)OH_AVFormat_SetIntValue(format, OH_MD_KEY_FRAME_RATE, frameRate);
    }
    return format;
}

void WaitForCallback(FuzzedDataProvider &fdp, const std::shared_ptr<std::atomic<int32_t>> &counter,
                     int32_t expectAtLeast)
{
    if (counter == nullptr) {
        return;
    }
    auto maxPolls = fdp.ConsumeIntegralInRange<int32_t>(0, RECLAIM_WAIT_MAX_POLLS);
    for (int32_t i = 0; i < maxPolls && counter->load() < expectAtLeast; ++i) {
        std::this_thread::sleep_for(std::chrono::microseconds(RECLAIM_WAIT_SLICE_US));
    }
}

/* --------------------- scenario 0: C registration matrix ------------------- */

void RunCapiReclaimRegisterMatrix(FuzzedDataProvider &fdp)
{
    const std::string mime = ConsumeMime(fdp);
    OH_AVCodec *codec = OH_VideoDecoder_CreateByMime(mime.c_str());

    (void)OH_VideoDecoder_RegisterReclaimCallback(nullptr, OnCapiReclaim, nullptr);
    if (codec != nullptr) {
        (void)OH_VideoDecoder_RegisterReclaimCallback(codec, nullptr, nullptr);
    }

    if (fdp.ConsumeBool()) {
        OH_AVCodec *encoder = OH_VideoEncoder_CreateByMime(mime.c_str());
        if (encoder != nullptr) {
            (void)OH_VideoDecoder_RegisterReclaimCallback(encoder, OnCapiReclaim, nullptr);
            (void)OH_VideoEncoder_Destroy(encoder);
        }
    }
    if (codec == nullptr) {
        return;
    }

    OH_AVErrCode ret = OH_VideoDecoder_RegisterReclaimCallback(codec, OnCapiReclaim, &g_capiReclaimCount);
    if (ret == AV_ERR_OK) {
        (void)OH_VideoDecoder_RegisterReclaimCallback(codec, OnCapiReclaim, nullptr);
        (void)OH_VideoDecoder_RegisterReclaimCallback(codec, nullptr, &g_capiReclaimCount);
    }
    bool isValid = false;
    (void)OH_VideoDecoder_IsValid(codec, &isValid);
    (void)OH_VideoDecoder_Destroy(codec);
}

/* ------------------- scenario 1: inner reclaim state machine --------------- */

void ExerciseNormalInterfaces(AVCodecVideoDecoderImpl &decoder)
{
    Format format;
    AVCodecBufferInfo info;
    uint32_t index = 0;
    int32_t channelId = 0;

    (void)decoder.Configure(format);
    (void)decoder.Prepare();
    (void)decoder.Start();
    (void)decoder.QueueInputBuffer(index, info, AVCODEC_BUFFER_FLAG_NONE);
    (void)decoder.QueueInputBuffer(index);
    (void)decoder.QueryInputBuffer(index, 0);
    (void)decoder.GetInputBuffer(index);
    (void)decoder.QueryOutputBuffer(index, 0);
    (void)decoder.GetOutputBuffer(index);
    (void)decoder.SetParameter(format);
    (void)decoder.GetOutputFormat(format);
    (void)decoder.SetLowPowerPlayerMode(true);
    (void)decoder.NotifyMemoryExchange(true);
    (void)decoder.NotifyMemoryExchange(false);
    (void)decoder.SetOutputSurface(nullptr);
    (void)decoder.GetCodecInfo(format);
    (void)decoder.Flush();
    (void)decoder.Stop();
    (void)decoder.Reset();
    (void)decoder.GetChannelId(channelId);
}

void CheckReclaimedInterfaces(AVCodecVideoDecoderImpl &decoder)
{
    Format format;
    AVCodecBufferInfo info;
    uint32_t index = 0;
    std::shared_ptr<AVBuffer> buffer = nullptr;
    std::shared_ptr<AVCodecCallback> nullCallback = nullptr;
    std::shared_ptr<MediaCodecCallback> nullMediaCallback = nullptr;
    sptr<Surface> surface = nullptr;
    int32_t channelId = 0;

    (void)decoder.Configure(format);
    (void)decoder.Prepare();
    (void)decoder.Start();
    (void)decoder.Stop();
    (void)decoder.Flush();
    (void)decoder.Reset();
    (void)decoder.SetOutputSurface(surface);
    (void)decoder.QueueInputBuffer(index, info, AVCODEC_BUFFER_FLAG_CODEC_DATA);
    (void)decoder.QueueInputBuffer(index);
    (void)decoder.GetOutputFormat(format);
    (void)decoder.GetDecodedBuffer(index, buffer);
    (void)decoder.ReleaseOutputBuffer(index, false);
    (void)decoder.RenderOutputBufferAtTime(index, 0);
    (void)decoder.QueryInputBuffer(index, 0);
    (void)decoder.QueryOutputBuffer(index, 0);
    (void)decoder.GetInputBuffer(index);
    (void)decoder.GetOutputBuffer(index);
    (void)decoder.SetParameter(format);
    (void)decoder.SetCallback(nullCallback);
    (void)decoder.SetCallback(nullMediaCallback);
    (void)decoder.GetCodecInfo(format);
    (void)decoder.GetChannelId(channelId);
    (void)decoder.SetLowPowerPlayerMode(true);
    (void)decoder.NotifyMemoryExchange(true);
    (void)decoder.NotifyMemoryExchange(false);
    (void)decoder.SetReclaimCallback([]() {});
}

std::shared_ptr<AVCodecVideoDecoderImpl> CreateInnerDecoder(FuzzedDataProvider &fdp, const std::string &mime)
{
    std::shared_ptr<AVCodecVideoDecoderImpl> decoder = nullptr;
    if (fdp.ConsumeBool()) {
        auto byMime = VideoDecoderFactory::CreateByMime(mime);
        if (byMime != nullptr) {
            decoder = std::static_pointer_cast<AVCodecVideoDecoderImpl>(byMime);
        }
    } else {
        auto byName = VideoDecoderFactory::CreateByName(mime);
        if (byName != nullptr) {
            decoder = std::static_pointer_cast<AVCodecVideoDecoderImpl>(byName);
        }
    }
    if (decoder != nullptr) {
        return decoder;
    }
    decoder = std::make_shared<AVCodecVideoDecoderImpl>();
    if (decoder == nullptr) {
        return nullptr;
    }
    Format format;
    (void)decoder->Init(AVCODEC_TYPE_VIDEO_DECODER, true, mime, format);
    return decoder;
}

void RunReclaimNotifications(AVCodecVideoDecoderImpl &decoder, FuzzedDataProvider &fdp)
{
    if (fdp.ConsumeBool()) {
        decoder.OnReclaim();
    }

    int32_t threadCount = fdp.ConsumeIntegralInRange<int32_t>(1, MAX_THREAD_COUNT);
    std::vector<std::thread> threads;
    for (int32_t i = 0; i < threadCount; ++i) {
        threads.emplace_back([&decoder]() { decoder.OnReclaim(); });
    }
    for (auto &thread : threads) {
        thread.join();
    }
}

void RunNoCallbackDecoder(const std::string &mime)
{
    Format format;
    auto noCallbackDecoder = std::make_shared<AVCodecVideoDecoderImpl>();
    (void)noCallbackDecoder->Init(AVCODEC_TYPE_VIDEO_DECODER, true, mime, format);
    noCallbackDecoder->OnReclaim();
    (void)noCallbackDecoder->Release();
}

void RunInnerReclaimScenario(FuzzedDataProvider &fdp)
{
    const std::string mime = ConsumeMime(fdp);
    auto decoder = CreateInnerDecoder(fdp, mime);
    if (decoder == nullptr) {
        return;
    }

    auto userCallback = std::make_shared<FuzzMediaCodecCallback>();
    if (userCallback != nullptr) {
        userCallback->OnReclaim();
        userCallback->OnMemoryChanged(0);
        (void)decoder->SetCallback(userCallback);
    }

    (void)decoder->SetReclaimCallback(nullptr);
    (void)decoder->SetReclaimCallback(std::function<void()>());

    auto counter = std::make_shared<std::atomic<int32_t>>(0);
    int32_t ret = decoder->SetReclaimCallback([counter]() { counter->fetch_add(1); });
    if (ret == AVCS_ERR_OK) {
        (void)decoder->SetReclaimCallback([counter]() { counter->fetch_add(1); });
    }

    ExerciseNormalInterfaces(*decoder);
    decoder->OnReclaim();
    WaitForCallback(fdp, counter, 1);
    CheckReclaimedInterfaces(*decoder);
    RunReclaimNotifications(*decoder, fdp);
    (void)decoder->Release();
    RunNoCallbackDecoder(mime);
}

/* ----------------- scenario 2: external instance notification -------------- */

void RunNotifyExternalHDecInstances(FuzzedDataProvider &fdp)
{
    (void)ThreadUtils::StartDetachedTask([]() {});

    ExternalHDecInstances instances;
    instances.triggerPid = ConsumePid(fdp);
    int32_t pidCount = fdp.ConsumeIntegralInRange<int32_t>(0, MAX_PID_COUNT);
    for (int32_t i = 0; i < pidCount; ++i) {
        instances.pids.push_back(ConsumePid(fdp));
        instances.bundleNames.push_back(fdp.ConsumeRandomLengthString(MAX_BUNDLE_NAME_LEN));
        instances.appIndexes.push_back(fdp.ConsumeIntegral<int32_t>());
        instances.instanceCounts.push_back(
            fdp.ConsumeIntegralInRange<uint32_t>(0, MAX_EXTERNAL_INSTANCE_COUNT));
    }

    if (!instances.instanceCounts.empty() && fdp.ConsumeBool()) {
        instances.instanceCounts.pop_back();
    }
    if (!instances.appIndexes.empty() && fdp.ConsumeBool()) {
        instances.appIndexes.push_back(fdp.ConsumeIntegral<int32_t>());
    }
    if (!instances.bundleNames.empty() && fdp.ConsumeBool()) {
        instances.pids.clear();
    }
    (void)AVCodecExternalComm::NotifyExternalHDecInstances(instances);

    sptr<FuzzRemoteObject> remoteObject(new FuzzRemoteObject());
    AVCodecServiceProxy proxy(remoteObject);
    (void)proxy.NotifyExternalHDecInstances(instances);

    sptr<FuzzRemoteObject> failedRemoteObject(new FuzzRemoteObject(true));
    AVCodecServiceProxy failedProxy(failedRemoteObject);
    (void)failedProxy.NotifyExternalHDecInstances(instances);

    ExternalHDecInstances selfSnapshot;
    selfSnapshot.triggerPid = getpid();
    selfSnapshot.pids.push_back(getpid());
    selfSnapshot.bundleNames.push_back("com.avcodec.reclaim.fuzz");
    selfSnapshot.appIndexes.push_back(fdp.ConsumeIntegral<int32_t>());
    selfSnapshot.instanceCounts.push_back(
        fdp.ConsumeIntegralInRange<uint32_t>(0, MAX_EXTERNAL_INSTANCE_COUNT));
    (void)AVCodecExternalComm::NotifyExternalHDecInstances(selfSnapshot);

    ExternalHDecInstances emptySnapshot;
    emptySnapshot.triggerPid = getpid();
    (void)AVCodecExternalComm::NotifyExternalHDecInstances(emptySnapshot);
}

/* ------------- scenario 3: callback ordering and state gating -------------- */

void RunCapiRegistrationOrdering(FuzzedDataProvider &fdp)
{
    const std::string mime = ConsumeMime(fdp);
    OH_AVCodec *codec = OH_VideoDecoder_CreateByMime(mime.c_str());
    if (codec == nullptr) {
        return;
    }
    struct OH_AVCodecCallback bufferCallback = {
        OnCapiError, OnCapiStreamChanged, OnCapiNeedInputBuffer, OnCapiNewOutputBuffer
    };
    struct OH_AVCodecAsyncCallback memoryCallback = {
        OnCapiError, OnCapiStreamChanged, OnCapiNeedInputData, OnCapiNewOutputData
    };
    OH_AVFormat *format = ConsumeFormat(fdp);

    if (fdp.ConsumeBool()) {
        if (format != nullptr) {
            (void)OH_VideoDecoder_Configure(codec, format);
        }
        (void)OH_VideoDecoder_RegisterCallback(codec, bufferCallback, nullptr);
        (void)OH_VideoDecoder_Prepare(codec);
        (void)OH_VideoDecoder_Start(codec);
        (void)OH_VideoDecoder_RegisterReclaimCallback(codec, OnCapiReclaim, nullptr);
        (void)OH_VideoDecoder_RegisterReclaimCallback(codec, OnCapiReclaim, nullptr);
        (void)OH_VideoDecoder_Stop(codec);
        (void)OH_VideoDecoder_Reset(codec);
        (void)OH_VideoDecoder_RegisterReclaimCallback(codec, OnCapiReclaim, nullptr);
        (void)OH_VideoDecoder_RegisterReclaimCallback(codec, OnCapiReclaim, nullptr);
    } else {
        (void)OH_VideoDecoder_RegisterReclaimCallback(codec, OnCapiReclaim, nullptr);
        (void)OH_VideoDecoder_SetCallback(codec, memoryCallback, nullptr);
        (void)OH_VideoDecoder_SetCallback(codec, memoryCallback, nullptr);
        (void)OH_VideoDecoder_RegisterCallback(codec, bufferCallback, nullptr);
        (void)OH_VideoDecoder_RegisterReclaimCallback(codec, OnCapiReclaim, nullptr);
        if (format != nullptr) {
            (void)OH_VideoDecoder_Configure(codec, format);
        }
        (void)OH_VideoDecoder_Prepare(codec);
        (void)OH_VideoDecoder_Start(codec);
        (void)OH_VideoDecoder_Stop(codec);
        (void)OH_VideoDecoder_Flush(codec);
        (void)OH_VideoDecoder_Reset(codec);
        (void)OH_VideoDecoder_RegisterReclaimCallback(codec, OnCapiReclaim, nullptr);
    }
    if (format != nullptr) {
        OH_AVFormat_Destroy(format);
    }
    (void)OH_VideoDecoder_Destroy(codec);
}

/* ------------- scenario 4: fuzzed operation sequence on a decoder ---------- */

void RunSingleCapiOp(OH_AVCodec *codec, OH_AVFormat *format, CapiOp op, uint32_t index, int64_t timeoutUs)
{
    switch (op) {
        case CAPI_OP_PREPARE:
            (void)OH_VideoDecoder_Prepare(codec);
            break;
        case CAPI_OP_START:
            (void)OH_VideoDecoder_Start(codec);
            break;
        case CAPI_OP_QUERY_INPUT:
            (void)OH_VideoDecoder_QueryInputBuffer(codec, &index, timeoutUs);
            break;
        case CAPI_OP_PUSH_INPUT:
            (void)OH_VideoDecoder_PushInputBuffer(codec, index);
            break;
        case CAPI_OP_QUERY_OUTPUT:
            (void)OH_VideoDecoder_QueryOutputBuffer(codec, &index, timeoutUs);
            break;
        case CAPI_OP_RENDER_OUTPUT:
            (void)OH_VideoDecoder_RenderOutputBuffer(codec, index);
            break;
        case CAPI_OP_FREE_OUTPUT:
            (void)OH_VideoDecoder_FreeOutputBuffer(codec, index);
            break;
        case CAPI_OP_SET_PARAMETER:
            if (format != nullptr) {
                (void)OH_VideoDecoder_SetParameter(codec, format);
            }
            break;
        default:
            (void)OH_VideoDecoder_Flush(codec);
            break;
    }
}

void RunCapiLifecycle(FuzzedDataProvider &fdp)
{
    const std::string mime = ConsumeMime(fdp);
    OH_AVCodec *codec = OH_VideoDecoder_CreateByMime(mime.c_str());
    if (codec == nullptr) {
        return;
    }
    (void)OH_VideoDecoder_RegisterReclaimCallback(codec, OnCapiReclaim, &g_capiReclaimCount);
    struct OH_AVCodecCallback bufferCallback = {
        OnCapiError, OnCapiStreamChanged, OnCapiNeedInputBuffer, OnCapiNewOutputBuffer
    };
    (void)OH_VideoDecoder_RegisterCallback(codec, bufferCallback, nullptr);
    OH_AVFormat *format = ConsumeFormat(fdp);
    if (format != nullptr) {
        (void)OH_VideoDecoder_Configure(codec, format);
    }

    int32_t opCount = fdp.ConsumeIntegralInRange<int32_t>(0, MAX_OP_COUNT);
    for (int32_t i = 0; i < opCount; ++i) {
        uint32_t index = fdp.ConsumeIntegral<uint32_t>();
        int64_t timeoutUs = fdp.ConsumeIntegralInRange<int64_t>(MIN_TIMEOUT_US, MAX_TIMEOUT_US);
        auto op = static_cast<CapiOp>(fdp.ConsumeIntegralInRange<int32_t>(CAPI_OP_PREPARE, CAPI_OP_FLUSH));
        RunSingleCapiOp(codec, format, op, index, timeoutUs);
    }

    (void)OH_VideoDecoder_Stop(codec);
    (void)OH_VideoDecoder_Reset(codec);
    if (format != nullptr) {
        OH_AVFormat_Destroy(format);
    }
    (void)OH_VideoDecoder_Destroy(codec);
}

/* --------------- scenario 6: C API full interface matrix ------------------- */

void RunCapiFullInterfaceMatrix(FuzzedDataProvider &fdp)
{
    const std::string mime = ConsumeMime(fdp);
    OH_AVCodec *codec = OH_VideoDecoder_CreateByMime(mime.c_str());
    if (codec == nullptr) {
        return;
    }
    struct OH_AVCodecAsyncCallback memoryCallback = {
        OnCapiError, OnCapiStreamChanged, OnCapiNeedInputData, OnCapiNewOutputData
    };
    (void)OH_VideoDecoder_SetCallback(codec, memoryCallback, nullptr);
    (void)OH_VideoDecoder_RegisterReclaimCallback(codec, OnCapiReclaim, &g_capiReclaimCount);
    OH_AVFormat *format = ConsumeFormat(fdp);
    if (format != nullptr) {
        (void)OH_VideoDecoder_Configure(codec, format);
    }
    (void)OH_VideoDecoder_SetSurface(codec, nullptr);
    (void)OH_VideoDecoder_SetDecryptionConfig(codec, nullptr, false);
    (void)OH_VideoDecoder_Prepare(codec);
    (void)OH_VideoDecoder_Start(codec);

    OH_AVCodecBufferAttr attr = {0, 1, 0, AVCODEC_BUFFER_FLAG_NONE};
    (void)OH_VideoDecoder_PushInputData(codec, 0, attr);
    uint32_t index = 0;
    (void)OH_VideoDecoder_QueryInputBuffer(codec, &index, 0);
    (void)OH_VideoDecoder_QueryOutputBuffer(codec, &index, 0);
    (void)OH_VideoDecoder_GetInputBuffer(codec, 0);
    (void)OH_VideoDecoder_GetOutputBuffer(codec, 0);
    (void)OH_VideoDecoder_RenderOutputData(codec, 0);
    (void)OH_VideoDecoder_FreeOutputData(codec, 0);
    (void)OH_VideoDecoder_RenderOutputBufferAtTime(codec, 0, 0);
    OH_AVFormat *outputFormat = OH_VideoDecoder_GetOutputDescription(codec);
    if (outputFormat != nullptr) {
        OH_AVFormat_Destroy(outputFormat);
    }

    (void)OH_VideoDecoder_Flush(codec);
    (void)OH_VideoDecoder_Stop(codec);
    (void)OH_VideoDecoder_Reset(codec);
    if (format != nullptr) {
        (void)OH_VideoDecoder_SetParameter(codec, format);
        OH_AVFormat_Destroy(format);
    }
    (void)OH_VideoDecoder_Destroy(codec);
}

/* ---------- scenario 5: reclaim notification of a decoder without owner ---- */

void RunInnerReclaimWithoutOwner(FuzzedDataProvider &fdp)
{
    const std::string mime = ConsumeMime(fdp);
    Format format;
    AVCodecVideoDecoderImpl decoder;
    (void)decoder.Init(AVCODEC_TYPE_VIDEO_DECODER, true, mime, format);
    auto counter = std::make_shared<std::atomic<int32_t>>(0);
    int32_t ret = decoder.SetReclaimCallback([counter]() { counter->fetch_add(1); });
    if (ret == AVCS_ERR_OK) {
        ExerciseNormalInterfaces(decoder);
        decoder.OnReclaim();
        WaitForCallback(fdp, counter, 1);
        CheckReclaimedInterfaces(decoder);
    } else {
        decoder.OnReclaim();
        WaitForCallback(fdp, counter, 1);
    }
    (void)decoder.Release();
}
} // namespace

void DispatchScenario(FuzzedDataProvider &fdp)
{
    int32_t scenario = fdp.ConsumeIntegralInRange<int32_t>(FIRST_SCENARIO, LAST_SCENARIO);
    switch (static_cast<ScenarioId>(scenario)) {
        case SCENARIO_CAPI_REGISTER:
            RunCapiReclaimRegisterMatrix(fdp);
            break;
        case SCENARIO_INNER_RECLAIM:
            RunInnerReclaimScenario(fdp);
            break;
        case SCENARIO_EXTERNAL_NOTIFY:
            RunNotifyExternalHDecInstances(fdp);
            break;
        case SCENARIO_CAPI_ORDERING:
            RunCapiRegistrationOrdering(fdp);
            break;
        case SCENARIO_CAPI_LIFECYCLE:
            RunCapiLifecycle(fdp);
            break;
        case SCENARIO_INNER_NO_OWNER:
            RunInnerReclaimWithoutOwner(fdp);
            break;
        default:
            RunCapiFullInterfaceMatrix(fdp);
            break;
    }
}
} // namespace MediaAVCodec
} // namespace OHOS

/* Fuzzer entry point */
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (data == nullptr || size == 0) {
        return 0;
    }
    FuzzedDataProvider fdp(data, size);
    OHOS::MediaAVCodec::DispatchScenario(fdp);
    return 0;
}
