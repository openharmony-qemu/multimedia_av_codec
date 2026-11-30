/*
 * Copyright (c) 2024-2025 Huawei Device Co., Ltd.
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
 
#ifndef HISTREAMER_DOWNLOADER_H
#define HISTREAMER_DOWNLOADER_H

#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <chrono>
#include "avcodec_dfx_component.h"
#include "securec.h"
#include "osal/task/task.h"
#include "osal/task/mutex.h"
#include "osal/utils/util.h"
#include "osal/task/condition_variable.h"
#include "osal/task/blocking_queue.h"
#include "network/network_client.h"
#include "network/network_typs.h"
#include "common/media_source.h"
#include "media_source_loading_request.h"
#include "download_metrics_info.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {

enum struct DownloadStatus {
    PARTTAL_DOWNLOAD,
};

struct HeaderInfo {
    char contentType[32] = {}; // 32 chars
    int64_t fileContentLen {0};
    mutable size_t retryTimes {0};
    const static size_t maxRetryTimes {100};
    const static int sleepTime {10};
    int64_t contentLen {0};
    bool isChunked {false};
    std::atomic<bool> isClosed {false};
    bool isServerAcceptRange {false};

    void Update(const HeaderInfo* info)
    {
        NZERO_LOG(memcpy_s(contentType, sizeof(contentType), info->contentType, sizeof(contentType)));
        fileContentLen = info->fileContentLen;
        contentLen = info->contentLen;
        isChunked = info->isChunked;
    }

    int64_t GetFileContentLength() const
    {
        while (fileContentLen == 0 && !isChunked && !isClosed && retryTimes < maxRetryTimes) {
            OSAL::SleepFor(sleepTime);
            retryTimes++;
        }
        return fileContentLen;
    }
};

// Value snapshot of the parsed response header, used for cross-session header inheritance:
// the probe session's parsed header (fileContentLen/contentLen) is transferred to the formal
// downloader as a missing-field fallback, so a headerless second session (legacy
// MediaSourceLoader loaders only respond headers on the first loading request) does not
// fall into the chunked premature-EOS path. Pure value type, no lifetime coupling.
struct HeaderInfoSnapshot {
    char contentType[32] = {}; // 32 chars
    int64_t fileContentLen {0};
    int64_t contentLen {0};
    bool isServerAcceptRange {false};
};

// uint8_t* : the data should save
// uint32_t : length
using DataSaveFunc = std::function<uint32_t(uint8_t*, uint32_t, bool)>;
using KeyDataSaveFunc = std::function<uint32_t(uint8_t*, uint32_t, bool, uint64_t)>;
class Downloader;
class DownloadRequest;
using StatusCallbackFunc = std::function<void(DownloadStatus, std::shared_ptr<Downloader>&,
    std::shared_ptr<DownloadRequest>&)>;
using DownloadDoneCbFunc = std::function<void(const std::string&, const std::string&)>;

enum class RequestType : int32_t {
    DEFAULT = 0,
    HTTP_MEDIA_DATA = 1,
    HLS_MEDIA_DATA = 2,
    HLS_PLAYLIST = 3,
    HLS_KEY = 4,
    HLS_MAP = 5,
    DASH_MPD = 6,
    DASH_MEDIA_DATA = 7,
};

enum  class RequestProtocolType : int32_t {
    HTTP = 0,
    HLS = 1,
    DASH = 2,
};

class DownloadRequest {
public:
    DownloadRequest(const std::string& url, DataSaveFunc saveData, StatusCallbackFunc statusCallback,
                    bool requestWholeFile = false);
    DownloadRequest(const std::string& url, uint64_t duration, DataSaveFunc saveData, StatusCallbackFunc statusCallback,
                    bool requestWholeFile = false);
    DownloadRequest(DataSaveFunc saveData, StatusCallbackFunc statusCallback, RequestInfo requestInfo,
                    bool requestWholeFile = false);
    DownloadRequest(uint64_t duration, DataSaveFunc saveData, StatusCallbackFunc statusCallback,
                    RequestInfo requestInfo, bool requestWholeFile = false);
    DownloadRequest(uint64_t keyIndex, KeyDataSaveFunc keySaveData, StatusCallbackFunc statusCallback,
        RequestInfo requestInfo, bool requestWholeFile = false);
    ~DownloadRequest();
    int64_t GetFileContentLength() const;
    int64_t GetFileContentLengthNoWait() const;
    void SaveHeader(const HeaderInfo* header);
    // Take a value snapshot of the currently parsed header. Safe to call cross-thread once the
    // request is in flight; fields are read as plain values.
    HeaderInfoSnapshot GetHeaderInfoSnapshot() const;
    // Stash the sniffer session's header snapshot for later fallback. Does NOT write headerInfo_:
    // the values are applied only by ApplyInheritedHeaderIfHeaderless, i.e. strictly when body
    // data arrives without this session having observed any response header. A real header keeps
    // the stash dormant forever, so inherited values can never block or leak into real headers.
    void PreSeedHeaderInfo(const HeaderInfoSnapshot& inherited);
    // Header-inheritance fallback trigger, called from the first-body path (UpdateHeaderInfo):
    // if this session received no header at all (no RxHeaderData commit and no SaveHeader) but a
    // sniffer snapshot was stashed, fill the still-zero headerInfo_ fields from it. Returns
    // whether any field was filled. No LIVE-length guard by design decision.
    bool ApplyInheritedHeaderIfHeaderless();
    // 重试发请求前复位响应头状态，使新响应头可被重新解析：
    // HandleContentRange 仅在 fileContentLen==0 时更新，且 isHeaderUpdated_ 为 true 时
    // RxHeaderData/UpdateHeaderInfo 会早退（响应头整体丢弃）。
    void ResetHeaderState();
    Seekable IsChunked(bool isInterruptNeeded);
    bool IsEos() const;
    int GetRetryTimes() const;
    int32_t GetClientError() const;
    int32_t GetServerError() const;
    bool IsSame(const std::shared_ptr<DownloadRequest>& other) const
    {
        return url_ == other->url_ && startPos_ == other->startPos_;
    }
    const std::string GetUrl() const
    {
        return url_;
    }
    const std::map<std::string, std::string>& GetHttpHeader() const
    {
        return httpHeader_;
    }
    void SetUrl(const std::string& url)
    {
        url_ = url;
    }
    void SetIsFlv(bool isFlv) { isFlv_ = isFlv; }
    void SetIsAuthRequest(bool isAuthRequest)
    {
        isAuthRequest_ = isAuthRequest;
    }
    bool IsAuthRequest() const
    {
        return isAuthRequest_;
    }
    void SetIsIndexM3u8Request(bool isIndexM3u8Request)
    {
        isIndexM3u8Request_ = isIndexM3u8Request;
    }
    bool IsIndexM3u8Request() const
    {
        return isIndexM3u8Request_;
    }
    bool IsClosed() const;
    void Close();
    uint64_t GetDuration() const;
    void SetStartTimePos(int64_t startTimePos);
    void SetRangePos(int64_t startPos, int64_t endPos);
    int64_t GetRangeLength() const;
    void SetDownloadDoneCb(DownloadDoneCbFunc downloadDoneCallback);
    int64_t GetNowTime();
    int64_t GetDownloadStartTime() const { return downloadStartTime_; }
    int64_t GetDownloadStartSteadyTime() const { return downloadStartSteadyTime_; }
    uint32_t GetBitRate() const;
    bool IsChunkedVod() const;
    bool IsM3u8Request() const;
    std::string GetDownloaderName() const;
    bool IsServerAcceptRange() const;
    void GetLocation(std::string& location) const;
    void SetRequestProtocolType(RequestProtocolType protocolType);
    void SetBitRateToRequestSize(const int32_t videoBitrate);
    std::atomic<bool> isHeaderUpdated_ {false};
    std::atomic<bool> haveRedirectRetry_ {false};
    void SetRequestType(RequestType requestType);
    RequestType GetRequestType();
private:
    void WaitHeaderUpdated() const;
    std::string url_;
    uint64_t duration_ {0};  // nanoseconds
    DataSaveFunc saveData_;
    KeyDataSaveFunc keySaveData_;
    StatusCallbackFunc statusCallback_;
    DownloadDoneCbFunc downloadDoneCallback_;
    mutable std::atomic<bool> isHeaderUpdating_ {false};
    HeaderInfo headerInfo_;
    // Header-inheritance fallback state: snapshot stashed by PreSeedHeaderInfo, applied once by
    // ApplyInheritedHeaderIfHeaderless only for a genuinely headerless session.
    HeaderInfoSnapshot inheritedHeaderSnapshot_ {};
    bool hasInheritedHeader_ {false};
    bool rxHeaderSeen_ {false}; // any response header line received (RxHeaderData commit)
    std::map<std::string, std::string> httpHeader_;
    RequestInfo requestInfo_ {};
    std::atomic<bool> isEos_ {false}; // file download finished
    int64_t startPos_ {0};
    int64_t endPos_ {-1};
    int64_t startTimePos_ {0};
    std::atomic<bool> isDownloading_ {false};
    bool requestWholeFile_ {false};
    bool isFlv_ {false};
    int requestSize_ {0};
    int preRequestSize_ {0};
    std::atomic<int> retryTimes_ {0};
    int32_t clientError_ {0};
    int32_t serverError_ {0};
    std::atomic<bool> shouldSaveData_ {true};
    int64_t downloadStartTime_ {0};
    int64_t downloadDoneTime_ {0};
    int64_t downloadStartSteadyTime_ {0};  // steady_clock时间，用于DFX上报
    int64_t realRecvContentLen_ {0};
    friend class Downloader;
    std::string location_;
    mutable std::atomic<size_t> times_ {0};
    std::atomic<bool> isInterruptNeeded_{false};
    std::atomic<bool> retryOnGoing_ {false};
    int64_t dropedDataLen_ {0};
    std::atomic<bool> isFirstRangeRequestReady_ {false};
    bool isIndexM3u8Request_ {false};
    bool isAuthRequest_ {false};
    RequestProtocolType protocolType_ {RequestProtocolType::HTTP};
    std::string downloaderName_;
    int32_t bitRateToRequestSize_ {0};
    uint64_t keyIndex_ {0};
    RequestType requestType_ {RequestType::DEFAULT};
};

class Downloader : public std::enable_shared_from_this<Downloader> {
public:
    explicit Downloader(const std::string& name) noexcept;
    explicit Downloader(const std::string& name, std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader) noexcept;
    virtual ~Downloader();

    // Serialized by the owner, outside callbacks. Stops the task before releasing resources.
    void ForceClose();
    std::shared_ptr<NetworkClient> GetClient() const;
    uint64_t GetUniqueId() const { return avcodecUniqueId_; }
    void SetClient(std::shared_ptr<NetworkClient> client);
    void Init();
    bool Download(const std::shared_ptr<DownloadRequest>& request, int32_t waitMs);
    void Start();
    void Pause(bool isAsync = false);
    void Resume(bool waitHeaderUpdated = true);
    void Stop(bool isAsync = false);
    bool Seek(int64_t offset, bool waitHeaderUpdated = true);
    void Cancel();
    bool Retry(const std::shared_ptr<DownloadRequest>& request);
    bool RetryCore(const std::shared_ptr<DownloadRequest>& request);
    void SetRequestSize(size_t downloadRequestSize);
    void GetIp(std::string &ip);
    void SetAppUid(int32_t appUid);
    const std::shared_ptr<DownloadRequest>& GetCurrentRequest();
    // Snapshot of the current request's parsed header (zero snapshot if no request started).
    // Same serialization contract as GetCurrentRequest; reads stable value fields only.
    HeaderInfoSnapshot GetHeaderInfoSnapshot() const;
    void SetInterruptState(bool isInterruptNeeded);
    void SetAppState(bool isAppBackground);
    void StopBufferring();
    std::string GetContentType();
    void ReStart();
    void SetDownloadCallback(const std::shared_ptr<DownloadMetricsInfo> &callback);
    std::string GetCertIssuerNames();

private:
    uint64_t avcodecUniqueId_ = MediaAVCodec::AllocateUniqueId();
    bool BeginDownload();
    void HttpDownloadLoop();
    void RequestData();
    void HandlePlayingFinish();
    void HandleRetOK();
    void HandleResponseCb(int32_t clientCode, int32_t serverCode, const std::string &cb, Status& ret);
    static size_t RxBodyData(void* buffer, size_t size, size_t nitems, void* userParam);
    static size_t SaveBodyData(Downloader* mediaDownloader, void* buffer, size_t dataLen);
    static size_t RxHeaderData(void* buffer, size_t size, size_t nitems, void* userParam);
    static bool HandleContentRange(HeaderInfo* info, char* key, char* next, size_t size, size_t nitems);
    static bool HandleContentType(HeaderInfo* info, char* key, char* next, size_t headerSize,
                                  Downloader* mediaDownloader);
    static bool HandleContentEncode(HeaderInfo* info, char* key, char* next, size_t size, size_t nitems);
    static bool HandleContentLength(HeaderInfo* info, char* key, char* next, Downloader* mediaDownloader);
    static bool HandleRange(HeaderInfo* info, char* key, char* next, size_t size, size_t nitems);
    static bool HandleTransferEncoding(HeaderInfo* info, char* key, char* next, Downloader* mediaDownloader);
    static void UpdateHeaderInfo(Downloader* mediaDownloader);
    static size_t DropRetryData(void* buffer, size_t dataLen, Downloader* mediaDownloader);
    static bool HandleDropPartialWrite(void* buffer, size_t dataLen, int64_t writeOffSet,
        Downloader* mediaDownloader, uint32_t& writeLen);
    static void HandleDropFinished(Downloader* mediaDownloader, int64_t writeOffSet,
        size_t dataLen);
    static void HandleDropFailed(Downloader* mediaDownloader, uint32_t writeLen);
    static bool IsDropDataRetryRequest(Downloader* mediaDownloader);
    static void UpdateCurRequest(Downloader* mediaDownloader, HeaderInfo* header);
    static void HandleFileContentLen(HeaderInfo* header);
    static void UpdateRequestSize(Downloader* mediaDownloader);
    static void ToLower(char* str);
    void PauseLoop(bool isAsync = false);
    void WaitLoopPause();
    void NotifyLoopPause();
    void HandleRetErrorCode();
    void OpenAppUri();
    void HandleRedirect(Status& ret);
    int64_t GetCurrentMillisecond();
    static void UpdateDownloadInfo(Downloader *downloader, size_t dataLen);

    bool forceClosed_ {false};
    std::string name_;
    mutable std::shared_mutex clientMutex_;
    std::shared_ptr<NetworkClient> client_;
    std::shared_ptr<BlockingQueue<std::shared_ptr<DownloadRequest>>> requestQue_;
    FairMutex operatorMutex_{};
    std::shared_ptr<DownloadRequest> currentRequest_;
    std::atomic<bool> shouldStartNextRequest_ {false};
    int32_t noTaskLoopTimes_ {0};
    size_t downloadRequestSize_ {0};
    std::shared_ptr<Task> task_;
    std::atomic<bool> isDestructor_ {false};
    std::atomic<bool> isClientClose_ {false};
    std::atomic<bool> isInterruptNeeded_{false};
    std::atomic<bool> isCancelling_{false};

    enum struct LoopStatus {
        IDLE,
        START,
        PAUSE,
    };
    std::atomic<LoopStatus> loopStatus_ {LoopStatus::IDLE};
    FairMutex loopPauseMutex_ {};
    ConditionVariable loopPauseCond_;
    std::atomic<bool> isAppBackground_ {false};

    int64_t sourceId_ {0};
    FairMutex closeMutex_ {};
    std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader_;
    std::shared_ptr<IMediaSourceLoadingRequest> loadingReques_;
    bool isNotBlock_ {false};
    std::string appPreviousRequestUrl_ {};
    std::string contentType_;
    std::atomic<bool> isContentTypeUpdated_{false};
    ConditionVariable sleepCond_;
    FairMutex sleepMutex_;
    bool isFirstDownload_ {false};
    int64_t lastDownloadTime_ {0};
    int64_t startDownTime_ {0};
    std::shared_ptr<DownloadMetricsInfo> downloadCallback_ {nullptr};
    std::string ca_;
    FairMutex caMutex_ {};
};
}
}
}
}
#endif
