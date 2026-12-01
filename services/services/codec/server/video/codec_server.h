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

#ifndef CODEC_SERVER_H
#define CODEC_SERVER_H

#include <atomic>
#include <functional>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <vector>
#include "avcodec_sysevent.h"
#include "codecbase.h"
#include "i_codec_service.h"
#include "nocopyable.h"
#include "codec_drm_decrypt.h"
#include "temporal_scalability.h"
#include "task_thread.h"
#include "codec_param_checker.h"
#include "lock_free_queue.h"
#include "post_processing.h"
#include "instance_info.h"
#include "adaptive_framerate_controller.h"
#include "smart_fluency_decoding_manager.h"

namespace OHOS {
namespace MediaAVCodec {
class CodecServer : public std::enable_shared_from_this<CodecServer>,
                    public ICodecService,
                    public NoCopyable {
public:
    static std::shared_ptr<ICodecService> Create(int32_t instanceId = INVALID_INSTANCE_ID);
    CodecServer();
    virtual ~CodecServer();

    enum CodecStatus {
        UNINITIALIZED = 0,
        INITIALIZED,
        CONFIGURED,
        RUNNING,
        FLUSHED,
        END_OF_STREAM,
        ERROR,
    };

    typedef struct {
        std::shared_ptr<AVBuffer> inBuf;
        std::shared_ptr<AVBuffer> outBuf;
    } DrmDecryptVideoBuf;

    int32_t Init(AVCodecType type, bool isMimeType, const std::string &name, Meta &callerInfo) override;
    int32_t Configure(const Format &format) override;
    int32_t Start() override;
    int32_t Stop() override;
    int32_t Flush() override;
    int32_t Reset() override;
    int32_t SetReclaimCallback(const std::function<void()> &onReclaim) override;
    bool IsReclaimRegistered();
    int32_t Release() override;
    int32_t GetChannelId(int32_t &channelId) override;
    int32_t NotifyEos() override;
    sptr<Surface> CreateInputSurface() override;
    int32_t SetInputSurface(sptr<Surface> surface);
    int32_t SetOutputSurface(sptr<Surface> surface) override;
    int32_t SetLowPowerPlayerMode(bool isLpp) override;
    int32_t QueueInputBuffer(uint32_t index, AVCodecBufferInfo info, AVCodecBufferFlag flag) override;
    int32_t QueueInputBuffer(uint32_t index) override;
    int32_t QueueInputParameter(uint32_t index) override;
    int32_t GetOutputFormat(Format &format) override;
    int32_t GetDecodedBuffer(uint32_t index, std::shared_ptr<AVBuffer> &buffer) override;
    int32_t ReleaseOutputBuffer(uint32_t index, bool render) override;
    int32_t RenderOutputBufferAtTime(uint32_t index, int64_t renderTimestampNs) override;
    int32_t SetParameter(const Format &format) override;
    int32_t SetCallback(const std::shared_ptr<AVCodecCallback> &callback) override;
    int32_t SetCallback(const std::shared_ptr<MediaCodecCallback> &callback) override;
    int32_t SetCallback(const std::shared_ptr<MediaCodecParameterCallback> &callback) override;
    int32_t SetCallback(const std::shared_ptr<MediaCodecParameterWithAttrCallback> &callback) override;
    int32_t GetInputFormat(Format &format) override;
    int32_t GetCodecInfo(Format &format) override;
    void SetDumpInfo(bool isDump, uint64_t instanceId) override;
    bool HasUserHeldBuffers() const;
#ifdef SUPPORT_DRM
    int32_t SetDecryptConfig(const sptr<DrmStandard::IMediaKeySessionService> &keySession,
        const bool svpFlag) override;
#endif
    int32_t SetCustomBuffer(std::shared_ptr<AVBuffer> buffer) override;
    void SetInstanceInfo(AVCodecType type, bool isMimeType, const std::string &name, Meta &callerInfo);
    void GetHiDumperInfo(std::string &statusStr, std::string &lastErrorStr, std::string &codecBaseHiDumperInfo);
    std::shared_ptr<Media::Meta> GetCallerInfo();

    void OnError(int32_t errorType, int32_t errorCode);
    void OnOutputFormatChanged(const Format &format);
    void OnMemoryChanged(uint32_t dmaSize);
    void OnFrameDropped(int64_t pts);
    void OnInputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer);
    void OnOutputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer);
    int32_t CalculateLayerIdByTemporalInfo(int32_t poc);

    void OnOutputBufferBinded(std::map<uint32_t, sptr<SurfaceBuffer>> &bufferMap);
    void OnOutputBufferUnbinded();

    int32_t Configure(const std::shared_ptr<Media::Meta> &meta) override;
    int32_t SetParameter(const std::shared_ptr<Media::Meta> &parameter) override;
    int32_t GetOutputFormat(std::shared_ptr<Media::Meta> &parameter) override;
    int32_t Prepare() override;
    void ProcessInputBufferInner(bool isTriggeredByOutPort, bool isFlushed, uint32_t &bufferStatus) override;
    void ProcessInputBuffer() override;
    bool CheckRunning() override;
    int32_t NotifyMemoryExchange(const bool exchangeFlag) override;

    // post processing callback
    void PostProcessingOnError(int32_t errorCode);
    void PostProcessingOnOutputBufferAvailable(uint32_t index, [[maybe_unused]] int32_t flag);
    void PostProcessingOnOutputFormatChanged(const Format &format);

    int32_t NotifyMemoryRecycle();
    int32_t NotifyMemoryWriteBack();
    int32_t NotifySuspend();
    int32_t NotifyResume();
    int32_t SetCodecPerformance(CodecPerformanceLevel level) override;

private:
    int32_t InitByName(const std::string &codecName, Meta &callerInfo);
    int32_t InitByMime(AVCodecType type, const std::string &codecMime, Meta &callerInfo);
    int32_t InitServer(int32_t instanceId = INVALID_INSTANCE_ID);
    int32_t ConfigureCodecScenario(Format &config, int32_t &paramCheckRet);
    void UpdateConfiguredFramerate(const Format &format);
    void UpdateCodecParamsFromFormat(const Format &format);
    int32_t CheckOnlyIFrameConfig(const Format &config);
    void ConfigureSfdManager(Format &config);
    void ReportResolutionInfo(const Format &config);
    int32_t CodecScenarioInit(Format &config);
    int32_t StartCodecBaseWithReclaim(uint32_t &lackSize);
    void StartInputParamTask();
    const std::string &GetStatusDescription(OHOS::MediaAVCodec::CodecServer::CodecStatus status);
    void StatusChanged(CodecStatus newStatus, bool printLog = true);
    void SetFreeStatus(bool isFree);
    int32_t GetCodecDfxInfo(CodecDfxInfo &codecDfxInfo);
    int32_t DrmVideoCencDecrypt(uint32_t index);
    int32_t CheckDrmSvpConsistency(const sptr<DrmStandard::IMediaKeySessionService> &keySession, bool svpFlag);
    int32_t QueueInputBufferIn(uint32_t index);
    int32_t ReleaseOutputBufferOfCodec(uint32_t index, bool render);
    void OnInstanceMemoryUpdateEvent(std::shared_ptr<Media::Meta> meta = nullptr);
    void OnInstanceMemoryResetEvent(std::shared_ptr<Media::Meta> meta = nullptr);
    void OnInstanceEncodeBeginEvent(std::shared_ptr<Media::Meta> meta = nullptr);
    void OnInstanceEncodeEndEvent(std::shared_ptr<Media::Meta> meta = nullptr);
    void SetInstanceEncodeEventInfo(std::shared_ptr<Media::Meta> &meta);
    void OnInstanceAdvancedFeatureEvent(std::string feature, std::shared_ptr<Media::Meta> meta = nullptr);
    void InitFramerateCalculator(Meta &callerInfo);
    void UpdateInstanceInfo(int32_t codecWidth, int32_t codecHeight, int32_t codecBitrate, int32_t codecLowpower);

    CodecStatus status_ = UNINITIALIZED;
    bool reclaimRegistered_ = false;
    std::atomic<uint32_t> inflightInputBuffers_ = 0;
    std::atomic<uint32_t> inflightOutputBuffers_ = 0;

    std::shared_ptr<CodecBase> codecBase_;
    std::shared_ptr<MediaCodecCallback> videoCb_;
    std::shared_mutex mutex_;
    std::shared_mutex cbMutex_;
    std::string lastErrMsg_;
    std::string codecMime_;
    std::string codecName_;
    AVCodecType codecType_ = AVCODEC_TYPE_NONE;
    VideoCodecType vcodecType_ = VideoCodecType::UNKNOWN;
    int32_t instanceId_ = INVALID_INSTANCE_ID;
    CallerInfo caller_, forwardCaller_;
    bool isSurfaceMode_ = false;
    uint64_t surfaceId_ = -1;
    int32_t pushBlankBufferOnShutdown_ = false;
    bool isModeConfirmed_ = false;
    bool isCreateSurface_ = false;
    bool isSetParameterCb_ = false;
    bool isLpp_ = false;
    std::shared_ptr<TemporalScalability> temporalScalability_ = nullptr;
    std::shared_ptr<CodecDrmDecrypt> drmDecryptor_ = nullptr;
    std::mutex decryptVideoBufsMutex_;
    std::unordered_map<uint32_t, DrmDecryptVideoBuf> decryptVideoBufs_;
    std::shared_mutex freeMutex_;
    bool isFree_ = false;
    std::shared_ptr<TaskThread> inputParamTask_ = nullptr;
    CodecScenario scenario_ = CodecScenario::CODEC_SCENARIO_ENC_NORMAL;
    std::mutex outPtsMutex_;
    std::unordered_map<uint32_t, int64_t> outPtsMap_;
    std::condition_variable releaseBufferCondition_;
    std::vector<std::pair<uint32_t, std::shared_ptr<AVBuffer>>> indexs_;
    std::atomic<int64_t> lastBufferPts_ = INT64_MIN;
    std::mutex releaseBufferMutex_;
    std::atomic<bool> isReleaseFree_ = false;
    bool isLocalReleaseMode_ = false;
    std::shared_ptr<TaskThread> releaseBufferTask_{nullptr};
    void HandleOutputBufferAvailability(uint32_t index, std::shared_ptr<AVBuffer> buffer);
    void InitDecodedOutputPublishing();
    void InvalidateDecodedOutputs(bool closePublication, bool clearBindings);
    static std::shared_ptr<AVBuffer> CreateDecodedSnapshot(const std::shared_ptr<AVBuffer> &attributes,
        const sptr<SurfaceBuffer> &surface);
    sptr<SurfaceBuffer> ResolveDecodedSurface(const std::shared_ptr<AVBuffer> &buffer, uint64_t generation);
    void CacheDecodedOutput(uint32_t index, const std::shared_ptr<AVBuffer> &buffer,
        const sptr<SurfaceBuffer> &surface, uint64_t generation);
    struct DecodedSurfaceBinding {
        std::weak_ptr<AVBuffer> source;
        sptr<SurfaceBuffer> surface;
    };
    std::mutex decodedOutputMutex_;
    std::unordered_map<uint64_t, DecodedSurfaceBinding> decodedSurfaceBindings_;
    // A null value denotes a published output with no exportable image.
    std::unordered_map<uint32_t, std::shared_ptr<AVBuffer>> decodedOutputFrames_;
    uint64_t decodedOutputGeneration_ = 0;
    bool decodedOutputPublishing_ = false;
    void ReleaseBuffer();

    // post processing, video decoder and surface mode only
    int32_t SetCallbackForPostProcessing();
    int32_t CreatePostProcessing(const Format& format);
    int32_t SetOutputSurfaceForPostProcessing(sptr<Surface> surface);
    int32_t PreparePostProcessing();
    int32_t StartPostProcessing();
    int32_t StopPostProcessing();
    int32_t FlushPostProcessing();
    int32_t ResetPostProcessing();
    int32_t ReleasePostProcessing();
    int32_t GetPostProcessingOutputFormat(Format& format);
    int32_t ReleaseOutputBufferOfPostProcessing(uint32_t index, bool render);
    int32_t PushDecodedBufferInfo(uint32_t index, std::shared_ptr<AVBuffer> buffer);
    int32_t StartPostProcessingTask();
    void PostProcessingTask();
    void DeactivatePostProcessingQueue();
    void CleanPostProcessingResource();
    using PostProcessingType = PostProcessing::DynamicPostProcessing;
    std::unique_ptr<PostProcessingType> postProcessing_{nullptr};
    void* postProcessingUserData_{nullptr};
    PostProcessing::Callback postProcessingCallback_;
    struct DecodedBufferInfo {
        uint32_t index;
        int64_t pts;
        uint32_t flag;

        DecodedBufferInfo() : index(0), pts(0), flag(AVCODEC_BUFFER_FLAG_NONE) {}
        DecodedBufferInfo(uint32_t index, AVBuffer &buffer);
        std::shared_ptr<AVBuffer> CreateAVBuffer();
    };
    using DecodedBufferInfoQueue = LockFreeQueue<DecodedBufferInfo, 20>;       // 20: QueueSize
    using PostProcessingBufferInfoQueue = LockFreeQueue<DecodedBufferInfo, 8>; // 8: QueueSize
    std::shared_ptr<DecodedBufferInfoQueue> decodedBufferInfoQueue_{nullptr};
    std::shared_ptr<PostProcessingBufferInfoQueue> postProcessingInputBufferInfoQueue_{nullptr};
    std::unique_ptr<TaskThread> postProcessingTask_{nullptr};
    Format outputFormatChanged_;
    std::shared_ptr<MediaCodecCallback> codecBaseCb_ = nullptr;
    std::shared_ptr<FramerateCalculator> framerateCalculator_ = nullptr;
    int32_t codecWidth_ = 0;
    int32_t codecHeight_ = 0;
    int32_t codecBitrate_ = 0;
    int32_t oldcodecLowpower_ = -1;

    // smart flency decoding, video decoder only
    void InitSfdManager();
    std::unique_ptr<SFD::SmartFluencyDecodingManager> sfdManager_ = nullptr;

    bool isSVC_ = false;
    int32_t temporalGopSize_ = 0;
    int32_t temporalGopReferenceMode_ = 0;
};

class CodecBaseCallback : public MediaCodecCallback, public NoCopyable {
public:
    explicit CodecBaseCallback(const std::shared_ptr<CodecServer> &codec);
    virtual ~CodecBaseCallback();

    void OnError(AVCodecErrorType errorType, int32_t errorCode) override;
    void OnOutputFormatChanged(const Format &format) override;
    void OnMemoryChanged(uint32_t dmaSize) override;
    void OnFrameDropped(int64_t pts) override;
    void OnInputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer) override;
    void OnOutputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer) override;
    void OnOutputBufferBinded(std::map<uint32_t, sptr<SurfaceBuffer>> &bufferMap) override;
    void OnOutputBufferUnbinded() override;
    void OnXperfEvent(int eventType, const std::string& msg) override;

private:
    std::weak_ptr<CodecServer> weakCodec_;
};
} // namespace MediaAVCodec
} // namespace OHOS
#endif // CODEC_SERVER_H
