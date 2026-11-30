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

#define MEDIA_PLUGIN
#define HST_LOG_TAG "Downloader"

#include "downloader.h"
#include <cstdint>
#include <cstring>
#include <cmath>
#include <limits>
#include "avcodec_trace.h"
#include "securec.h"
#include "plugin/plugin_time.h"
#include "syspara/parameter.h"
#include "utils/string_utils.h"
#include "utils/time_utils.h"
#include "safe_arithmetic.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {
namespace {
constexpr int32_t PER_REQUEST_SIZE = 2 * 1024 * 1024;
constexpr int32_t BITRATE_REQUEST_SIZE = 4;
constexpr uint64_t BYTES_TO_BIT = 8;                 // byte to bit
constexpr unsigned int SLEEP_TIME = 5;    // Sleep 5ms
constexpr size_t RETRY_TIMES = 6000;  // Retry 6000 times
constexpr int32_t CLIENT_RETRY_TIME_LIMIT = 4; // 3, 15, 75, 375
constexpr int32_t CLIENT_RETRY_TIME_FACTOR = 5;
constexpr int32_t CLIENT_RETRY_TIME = 3;
constexpr size_t REQUEST_QUEUE_SIZE = 50;
constexpr int64_t LIVE_CONTENT_LENGTH = 2147483646;
constexpr int64_t MAX_FILE_CONTENT_LEN_FROM_SERVER = 100LL * 1024 * 1024 * 1024;
constexpr int32_t DOWNLOAD_LOG_FEQUENCE = 10;
constexpr int32_t LOOP_TIMES = 5;
constexpr int32_t MAX_LEN = 128;
const std::string USER_AGENT = "User-Agent";
const std::string DISPLAYVERSION = "const.product.software.version";
constexpr int FIRST_REQUEST_SIZE = 8 * 1024;
constexpr int MIN_REQUEST_SIZE = 2;
constexpr int SERVER_RANGE_ERROR_CODE = 416;
constexpr int32_t LOOP_LOG_FEQUENCE = 50;
constexpr int REQUEST_OFTEN_ERROR_CODE = 500;
constexpr int SLEEP_TEN_MICRO_SEC = 10; // 10ms
constexpr int APP_OPEN_RETRY_TIMES = 10;
constexpr int32_t REDIRECT_CODE = 302;
constexpr uint32_t MAX_LOOP_TIMES = 100;
constexpr size_t MAX_HEADER_LINE_LEN = 16 * 1024;

std::string ResolveRedirectUrl(const std::string& baseUrl, const std::string& location)
{
    if (location.find("http://") == 0 || location.find("https://") == 0) {
        return location;
    }
    if (location.find("//") == 0) {
        std::string::size_type schemeEnd = baseUrl.find("://");
        if (schemeEnd == std::string::npos) {
            return location;
        }
        return baseUrl.substr(0, schemeEnd) + ":" + location;
    }
    if (location.find('/') == 0) {
        std::string::size_type schemeEnd = baseUrl.find("://");
        if (schemeEnd == std::string::npos) {
            return location;
        }
        std::string::size_type hostEnd = baseUrl.find('/', schemeEnd + 3);
        if (hostEnd == std::string::npos) {
            return baseUrl + location;
        }
        return baseUrl.substr(0, hostEnd) + location;
    }
    std::string::size_type queryPos = baseUrl.find('?');
    std::string baseMain = (queryPos != std::string::npos) ? baseUrl.substr(0, queryPos) : baseUrl;
    std::string::size_type lastSlash = baseMain.rfind('/');
    if (lastSlash == std::string::npos) {
        return location;
    }
    return baseMain.substr(0, lastSlash + 1) + location;
}
}

DownloadRequest::DownloadRequest(const std::string& url, DataSaveFunc saveData, StatusCallbackFunc statusCallback,
                                 bool requestWholeFile)
    : url_(url), saveData_(std::move(saveData)), statusCallback_(std::move(statusCallback)),
    requestWholeFile_(requestWholeFile)
{
    (void)memset_s(&headerInfo_, sizeof(HeaderInfo), 0x00, sizeof(HeaderInfo));
    headerInfo_.fileContentLen = 0;
    headerInfo_.contentLen = 0;
}

DownloadRequest::DownloadRequest(const std::string& url,
                                 uint64_t duration,
                                 DataSaveFunc saveData,
                                 StatusCallbackFunc statusCallback,
                                 bool requestWholeFile)
    : url_(url), duration_(duration), saveData_(std::move(saveData)), statusCallback_(std::move(statusCallback)),
    requestWholeFile_(requestWholeFile)
{
    (void)memset_s(&headerInfo_, sizeof(HeaderInfo), 0x00, sizeof(HeaderInfo));
    headerInfo_.fileContentLen = 0;
    headerInfo_.contentLen = 0;
}

DownloadRequest::DownloadRequest(DataSaveFunc saveData, StatusCallbackFunc statusCallback, RequestInfo requestInfo,
                                 bool requestWholeFile)
    : saveData_(std::move(saveData)), statusCallback_(std::move(statusCallback)), requestInfo_(requestInfo),
    requestWholeFile_(requestWholeFile)
{
    (void)memset_s(&headerInfo_, sizeof(HeaderInfo), 0x00, sizeof(HeaderInfo));
    headerInfo_.fileContentLen = 0;
    headerInfo_.contentLen = 0;
    url_ = requestInfo.url;
    httpHeader_ = requestInfo.httpHeader;
}

DownloadRequest::DownloadRequest(uint64_t duration,
                                 DataSaveFunc saveData,
                                 StatusCallbackFunc statusCallback,
                                 RequestInfo requestInfo,
                                 bool requestWholeFile)
    : duration_(duration), saveData_(std::move(saveData)), statusCallback_(std::move(statusCallback)),
    requestInfo_(requestInfo), requestWholeFile_(requestWholeFile)
{
    (void)memset_s(&headerInfo_, sizeof(HeaderInfo), 0x00, sizeof(HeaderInfo));
    headerInfo_.fileContentLen = 0;
    headerInfo_.contentLen = 0;
    url_ = requestInfo.url;
    httpHeader_ = requestInfo.httpHeader;
}

DownloadRequest::DownloadRequest(uint64_t keyIndex, KeyDataSaveFunc keySaveData, StatusCallbackFunc statusCallback,
    RequestInfo requestInfo, bool requestWholeFile) : keySaveData_(std::move(keySaveData)),
    statusCallback_(std::move(statusCallback)), requestInfo_(requestInfo), requestWholeFile_(requestWholeFile)
{
    NZERO_LOG(memset_s(&headerInfo_, sizeof(HeaderInfo), 0x00, sizeof(HeaderInfo)));
    headerInfo_.fileContentLen = 0;
    headerInfo_.contentLen = 0;
    url_ = requestInfo.url;
    httpHeader_ = requestInfo.httpHeader;
    keyIndex_ = keyIndex;
}

void DownloadRequest::SetRequestType(RequestType requestType)
{
    requestType_ = requestType;
}

RequestType DownloadRequest::GetRequestType()
{
    return requestType_;
}

int64_t DownloadRequest::GetFileContentLength() const
{
    WaitHeaderUpdated();
    return headerInfo_.GetFileContentLength();
}

int64_t DownloadRequest::GetFileContentLengthNoWait() const
{
    return headerInfo_.fileContentLen;
}

void DownloadRequest::SaveHeader(const HeaderInfo* header)
{
    MediaAVCodec::AVCodecTrace trace("DownloadRequest::SaveHeader");
    headerInfo_.Update(header);
    isHeaderUpdated_ = true;
}

HeaderInfoSnapshot DownloadRequest::GetHeaderInfoSnapshot() const
{
    HeaderInfoSnapshot snapshot;
    NZERO_LOG(memcpy_s(snapshot.contentType, sizeof(snapshot.contentType),
        headerInfo_.contentType, sizeof(headerInfo_.contentType)));
    snapshot.fileContentLen = headerInfo_.fileContentLen;
    snapshot.contentLen = headerInfo_.contentLen;
    snapshot.isServerAcceptRange = headerInfo_.isServerAcceptRange;
    return snapshot;
}

void DownloadRequest::PreSeedHeaderInfo(const HeaderInfoSnapshot& inherited)
{
    // Stash only: headerInfo_ is intentionally untouched here. The sniffer snapshot is applied
    // exclusively by ApplyInheritedHeaderIfHeaderless when body data proves this session is
    // headerless, so inherited values can never block a real header (HandleContentRange /
    // HandleFileContentLen only write fileContentLen when it is 0) nor leak into sessions that
    // received their own header.
    inheritedHeaderSnapshot_ = inherited;
    hasInheritedHeader_ = true;
    MEDIA_LOG_I("request=%{public}s event=inherit_header_stashed inheritedFileContentLen=" PUBLIC_LOG_D64
        " inheritedContentLen=" PUBLIC_LOG_D64 " inheritedAcceptRange=%{public}d", url_.c_str(),
        inherited.fileContentLen, inherited.contentLen, static_cast<int>(inherited.isServerAcceptRange));
}

bool DownloadRequest::ApplyInheritedHeaderIfHeaderless()
{
    if (isHeaderUpdated_ || rxHeaderSeen_ || !hasInheritedHeader_) {
        return false;
    }
    bool seeded = false;
    if (headerInfo_.fileContentLen == 0 && inheritedHeaderSnapshot_.fileContentLen > 0) {
        headerInfo_.fileContentLen = inheritedHeaderSnapshot_.fileContentLen;
        seeded = true;
    }
    if (headerInfo_.contentLen == 0 && inheritedHeaderSnapshot_.contentLen > 0) {
        headerInfo_.contentLen = inheritedHeaderSnapshot_.contentLen;
        seeded = true;
    }
    if (headerInfo_.contentType[0] == '\0' && inheritedHeaderSnapshot_.contentType[0] != '\0') {
        NZERO_LOG(memcpy_s(headerInfo_.contentType, sizeof(headerInfo_.contentType),
            inheritedHeaderSnapshot_.contentType, sizeof(inheritedHeaderSnapshot_.contentType)));
        seeded = true;
    }
    if (!headerInfo_.isServerAcceptRange && inheritedHeaderSnapshot_.isServerAcceptRange) {
        // The probe session observed "accept-ranges: bytes"; without this flag the formal session
        // skips range re-download on backward seek (SeekCacheBuffer/CheckDownloadPos gates) and the
        // demuxer reads a stale EOF window as EOS.
        headerInfo_.isServerAcceptRange = true;
        seeded = true;
    }
    MEDIA_LOG_I("request=%{public}s event=inherit_header_applied headerless=%{public}d seeded=%{public}d "
        "inheritedFileContentLen=" PUBLIC_LOG_D64 " inheritedAcceptRange=%{public}d", url_.c_str(), 1,
        static_cast<int>(seeded), inheritedHeaderSnapshot_.fileContentLen,
        static_cast<int>(inheritedHeaderSnapshot_.isServerAcceptRange));
    return seeded;
}

void DownloadRequest::ResetHeaderState()
{
    headerInfo_.fileContentLen = 0;
    isHeaderUpdated_.store(false);
}

Seekable DownloadRequest::IsChunked(bool isInterruptNeeded)
{
    isInterruptNeeded_ = isInterruptNeeded;
    WaitHeaderUpdated();
    if (isInterruptNeeded) {
        MEDIA_LOG_I("Canceled");
        return Seekable::INVALID;
    }
    if (headerInfo_.isChunked) {
        return GetFileContentLength() == LIVE_CONTENT_LENGTH ? Seekable::SEEKABLE : Seekable::UNSEEKABLE;
    } else {
        return Seekable::SEEKABLE;
    }
};

bool DownloadRequest::IsEos() const
{
    return isEos_.load();
}

int DownloadRequest::GetRetryTimes() const
{
    return retryTimes_.load();
}

int32_t DownloadRequest::GetClientError() const
{
    return clientError_;
}

int32_t DownloadRequest::GetServerError() const
{
    return serverError_;
}

bool DownloadRequest::IsClosed() const
{
    return headerInfo_.isClosed;
}

void DownloadRequest::Close()
{
    headerInfo_.isClosed = true;
}

void DownloadRequest::WaitHeaderUpdated() const
{
    isHeaderUpdating_ = true;
    MediaAVCodec::AVCodecTrace trace("DownloadRequest::WaitHeaderUpdated");
    // Wait Header(fileContentLen etc.) updated
    while (!isHeaderUpdated_ && times_ < RETRY_TIMES && !isInterruptNeeded_ && !headerInfo_.isClosed) {
        Task::SleepInTask(SLEEP_TIME);
        times_++;
    }
    MEDIA_LOG_D("isHeaderUpdated_ " PUBLIC_LOG_D32 ", times " PUBLIC_LOG_ZU ", isClosed " PUBLIC_LOG_D32,
        isHeaderUpdated_.load(), times_.load(), headerInfo_.isClosed.load());
    isHeaderUpdating_ = false;
}

uint64_t DownloadRequest::GetDuration() const
{
    return duration_;
}

void DownloadRequest::SetStartTimePos(int64_t startTimePos)
{
    startTimePos_ = startTimePos;
    if (startTimePos_ > 0) {
        shouldSaveData_.store(false);
    }
}

void DownloadRequest::SetRangePos(int64_t startPos, int64_t endPos)
{
    startPos_ = startPos;
    endPos_ = endPos;
}

int64_t DownloadRequest::GetRangeLength() const
{
    if (endPos_ <= 0 || startPos_ < 0) {
        return -1;  // 整文件模式或非法范围
    }
    // 不拦截 endPos_ < startPos_：范围已完成时算术结果为 0，下游依赖 0 触发 EOS。
    // SafeSub/SafeAdd 对 int64_t 不溢出（差值在 int64 值域内），自然返回 0。
    int64_t sub = 0;
    if (!SafeSub(endPos_, startPos_, sub)) {
        return -1;
    }
    int64_t total = 0;
    if (!SafeAdd<int64_t>(sub, 1, total)) {
        return std::numeric_limits<int32_t>::max();  // 加法溢出,用业务上限(INT32_MAX,requestSize_ 是 int)
    }
    return std::min(total, static_cast<int64_t>(std::numeric_limits<int32_t>::max()));
}

void DownloadRequest::SetDownloadDoneCb(DownloadDoneCbFunc downloadDoneCallback)
{
    downloadDoneCallback_ = downloadDoneCallback;
}

int64_t DownloadRequest::GetNowTime()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>
           (std::chrono::system_clock::now().time_since_epoch()).count();
}

uint32_t DownloadRequest::GetBitRate() const
{
    if ((downloadDoneTime_ == 0) || (downloadStartTime_ == 0) || (realRecvContentLen_ == 0)) {
        return 0;
    }
    int64_t timeGap = downloadDoneTime_ - downloadStartTime_;
    if (timeGap == 0) {
        return 0;
    }
    int64_t mulResult = 0;
    if (!SafeMul(realRecvContentLen_, static_cast<int64_t>(BYTES_TO_BIT * S_2_MS), mulResult)) {
        MEDIA_LOG_W("GetDownloadBitRate SafeMul overflow, return 0");
        return 0;
    }
    int64_t bitRateVal = mulResult / timeGap;
    if (bitRateVal > static_cast<int64_t>(std::numeric_limits<uint32_t>::max())) {
        bitRateVal = std::numeric_limits<uint32_t>::max();
    }
    uint32_t bitRate = static_cast<uint32_t>(bitRateVal);
    return bitRate;
}

bool DownloadRequest::IsChunkedVod() const
{
    return headerInfo_.isChunked && headerInfo_.GetFileContentLength() == LIVE_CONTENT_LENGTH;
}

bool DownloadRequest::IsM3u8Request() const
{
    return protocolType_ == RequestProtocolType::HLS;
}

void DownloadRequest::SetRequestProtocolType(RequestProtocolType protocolType)
{
    protocolType_ = protocolType;
}

std::string DownloadRequest::GetDownloaderName() const
{
    return downloaderName_;
}

bool DownloadRequest::IsServerAcceptRange() const
{
    if (headerInfo_.isChunked) {
        return false;
    }
    return headerInfo_.isServerAcceptRange;
}

DownloadRequest::~DownloadRequest()
{
    MEDIA_LOG_D("~DownloadRequest dtor in.");
    int sleepTmpTime = 0;
    while (isHeaderUpdating_.load() && sleepTmpTime < RETRY_TIMES) {
        Task::SleepInTask(SLEEP_TIME);
        sleepTmpTime++;
    }
}

void DownloadRequest::GetLocation(std::string& location) const
{
    location = location_;
}

void DownloadRequest::SetBitRateToRequestSize(const int32_t videoBitrate)
{
    bitRateToRequestSize_ = videoBitrate / BITRATE_REQUEST_SIZE;
}

Downloader::Downloader(const std::string& name) noexcept : Downloader(name, nullptr)
{
}

Downloader::Downloader(const std::string& name, std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader) noexcept
    : name_(name), sourceLoader_(std::move(sourceLoader))
{
    shouldStartNextRequest_ = true;
    isNotBlock_ = sourceLoader_ != nullptr;
    auto client = sourceLoader_ != nullptr ? NetworkClient::GetAppInstance(&RxHeaderData, &RxBodyData, this) :
        NetworkClient::GetInstance(&RxHeaderData, &RxBodyData, this);
    if (sourceLoader_ != nullptr) {
        client->SetLoader(sourceLoader_->loader_);
    }
    SetClient(std::move(client));
}

std::shared_ptr<NetworkClient> Downloader::GetClient() const
{
    std::shared_lock<std::shared_mutex> lock(clientMutex_);
    return client_;
}

void Downloader::SetClient(std::shared_ptr<NetworkClient> client)
{
    {
        std::unique_lock<std::shared_mutex> lock(clientMutex_);
        client_.swap(client);
    }
    // The replaced client is released after the pointer lock is unlocked.
}

void Downloader::ForceClose()
{
    if (forceClosed_) {
        return;
    }
    auto client = GetClient();
    isDestructor_.store(true);
    if (requestQue_ != nullptr) {
        requestQue_->SetActive(false, true);
    }
    if (client != nullptr) {
        client->Close(true);
        client->Deinit();
    }
    if (task_ != nullptr) {
        task_->Stop();
    }
    // No download job or transport callback can now touch the request or loader.
    if (sourceLoader_ != nullptr) {
        AutoLock lock(closeMutex_);
        if (sourceId_ != 0) {
            sourceLoader_->Close(sourceId_);
        }
        sourceId_ = 0;
        sourceLoader_.reset();
    }
    if (currentRequest_ != nullptr) {
        currentRequest_->Close();
    }
    SetClient(nullptr);
    forceClosed_ = true;
}

void Downloader::Init()
{
    auto client = GetClient();
    FALSE_RETURN_MSG(client != nullptr, "client is null");
    client->Init();
    requestQue_ = std::make_shared<BlockingQueue<std::shared_ptr<DownloadRequest>>>(name_ + "RequestQue",
        REQUEST_QUEUE_SIZE);
    task_ = std::make_shared<Task>(std::string("OS_" + name_ + "Downloader"));
    auto weakDownloader = weak_from_this();
    task_->RegisterJob([weakDownloader] {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_V_MSG(shareDownloader != nullptr, 0, "downloader is destructed");
        {
            AutoLock lk(shareDownloader->loopPauseMutex_);
            if (shareDownloader->loopStatus_ == LoopStatus::PAUSE) {
                MEDIA_LOG_I("%{public}" PRIu64 " loopStatus PAUSE to START", shareDownloader->avcodecUniqueId_);
            }
            shareDownloader->loopStatus_ = LoopStatus::START;
        }
        shareDownloader->HttpDownloadLoop();
        shareDownloader->NotifyLoopPause();
        return 0;
    });
    MEDIA_LOG_I("%{public}" PRIu64 " Downloader ctor", avcodecUniqueId_);
}

Downloader::~Downloader()
{
    auto client = GetClient();
    isDestructor_ = true;
    MEDIA_LOG_I("~Downloader In");
    {
        AutoLock lock(closeMutex_);
        if (sourceLoader_ != nullptr) {
            sourceLoader_->Close(sourceId_);
            sourceLoader_ = nullptr;
        }
    }
    Stop(false);
    if (task_ != nullptr) {
        task_ = nullptr;
    }
    if (client != nullptr) {
        client->Deinit();
        SetClient(nullptr);
    }
    MEDIA_LOG_I("%{public}" PRIu64 " ~Downloader dtor", avcodecUniqueId_);
}

bool Downloader::Download(const std::shared_ptr<DownloadRequest>& request, int32_t waitMs)
{
    MEDIA_LOG_I("In");
    if (isInterruptNeeded_) {
        request->isInterruptNeeded_ = true;
    }
    if (isDestructor_.load() || isCancelling_.load()) {
        MEDIA_LOG_W("Download skipped, stopped or cancelling");
        return false;
    }
    requestQue_->SetActive(true);
    if (waitMs == -1) { // wait until push success
        requestQue_->Push(request);
        return true;
    }
    return requestQue_->Push(request, static_cast<int>(waitMs));
}

std::string Downloader::GetContentType()
{
    if (isDestructor_) {
        MEDIA_LOG_E("Get " PUBLIC_LOG_S " content type failed, sourceId " PUBLIC_LOG_D64, name_.c_str(), sourceId_);
        return contentType_;
    }
    FALSE_RETURN_V_NOLOG(!isContentTypeUpdated_.load(), contentType_);
    AutoLock lock(sleepMutex_);
    MEDIA_LOG_I("GetContentType wait begin ");
    sleepCond_.WaitFor(lock, SLEEP_TIME * RETRY_TIMES, [this]() {
        return isInterruptNeeded_.load() || isContentTypeUpdated_.load();
    });
    MEDIA_LOG_I("ContentType: %{public}s", contentType_.c_str());
    return contentType_;
}

void Downloader::Start()
{
    MediaAVCodec::AVCodecTrace trace("Downloader::Start");
    MEDIA_LOG_I("start Begin");
    if (isDestructor_.load() || isCancelling_.load()) {
        MEDIA_LOG_W("Start skipped, stopped or cancelling");
        return;
    }
    requestQue_->SetActive(true);
    task_->Start();
    MEDIA_LOG_I("start End");
}

void Downloader::ReStart()
{
    MEDIA_LOG_I("Downloader::ReStart");
    shouldStartNextRequest_ = true;
}

void Downloader::Pause(bool isAsync)
{
    auto client = GetClient();
    MediaAVCodec::AVCodecTrace trace("Downloader::Pause");
    MEDIA_LOG_I("%{public}" PRIu64 " Pause Begin", avcodecUniqueId_);
    requestQue_->SetActive(false, false);
    if (client != nullptr) {
        isClientClose_ = true;
        int retryCount = 0;
        int retryTime = CLIENT_RETRY_TIME;
        while (client->Close(isAsync) != Status::OK && retryCount < CLIENT_RETRY_TIME_LIMIT) {
            MEDIA_LOG_W("client close failed, retry count: %{public}d, delay: %{public}d", retryCount, retryTime);
            if (!isAsync) {
                Task::SleepInTask(retryTime);
            }
            retryCount++;
            retryTime *= CLIENT_RETRY_TIME_FACTOR;
        }
        if (retryCount == CLIENT_RETRY_TIME_LIMIT) {
            MEDIA_LOG_E("client close failed, retry limited");
            return;
        }
    }
    PauseLoop(true);
    if (!isAsync) {
        WaitLoopPause();
    }
    MEDIA_LOG_I("%{public}" PRIu64 " Pause End", avcodecUniqueId_);
}

void Downloader::Cancel()
{
    auto client = GetClient();
    MEDIA_LOG_I("%{public}" PRIu64 " Cancel Begin", avcodecUniqueId_);
    isCancelling_.store(true);
    if (currentRequest_ != nullptr && currentRequest_->retryTimes_.load() > 0) {
        currentRequest_->retryTimes_.store(0);
    }
    requestQue_->SetActive(false, true);
    shouldStartNextRequest_ = true;
    if (client != nullptr) {
        client->Close(false);
    }
    PauseLoop(true);
    WaitLoopPause();
    isCancelling_.store(false);
    MEDIA_LOG_I("%{public}" PRIu64 " Cancel End", avcodecUniqueId_);
}


void Downloader::Resume(bool waitHeaderUpdated)
{
    auto client = GetClient();
    MediaAVCodec::AVCodecTrace trace("Downloader::Resume");
    FALSE_RETURN_MSG(!isDestructor_ && !isInterruptNeeded_, "not Resume. is Destructor or InterruptNeeded");
    {
        AutoLock lock(operatorMutex_);
        MEDIA_LOG_I("resume Begin");
        if (isClientClose_ && client != nullptr && currentRequest_ != nullptr) {
            isClientClose_ = false;
            client->Open(currentRequest_->url_, currentRequest_->httpHeader_, currentRequest_->requestInfo_.timeoutMs);
        }
        requestQue_->SetActive(true);
        if (currentRequest_ != nullptr) {
            currentRequest_->isEos_.store(false);

            // waitHeaderUpdated=false 时用 NoWait 版本：调用方（如 SecondaryBuffer::RetryDownload）
            // 已 reset isHeaderUpdated_ 以重新解析重试响应头，此处若等待头会锁内空转最多 30s。
            int64_t fileLength = waitHeaderUpdated ? currentRequest_->GetFileContentLength()
                : currentRequest_->GetFileContentLengthNoWait();
            if (currentRequest_->startPos_ + currentRequest_->requestSize_ > fileLength) {
                int correctRequestSize = fileLength - currentRequest_->startPos_;
                MEDIA_LOG_E("resume error startPos = " PUBLIC_LOG_D64 ", requestSize = " PUBLIC_LOG_D32
                    ", fileLength = " PUBLIC_LOG_D64 ", correct requestSize = " PUBLIC_LOG_D32,
                    currentRequest_->startPos_, currentRequest_->requestSize_, fileLength, correctRequestSize);
                if (currentRequest_->startPos_ < fileLength) {
                    currentRequest_->requestSize_ = correctRequestSize;
                }
            }
        }
    }
    Start();
    MEDIA_LOG_I("resume End");
}

void Downloader::Stop(bool isAsync)
{
    auto client = GetClient();
    MediaAVCodec::AVCodecTrace trace("Downloader::Stop");
    MEDIA_LOG_I("Stop Begin");
    isDestructor_ = true;
    if (requestQue_ != nullptr) {
        requestQue_->SetActive(false);
    }
    if (currentRequest_ != nullptr) {
        currentRequest_->isInterruptNeeded_ = true;
        currentRequest_->Close();
    }
    if (client != nullptr) {
        client->Close(isAsync);
        if (!isAsync) {
            client->Deinit();
        }
    }
    shouldStartNextRequest_ = true;
    if (task_ != nullptr) {
        if (isAsync) {
            task_->StopAsync();
        } else {
            task_->Stop();
        }
    }
    MEDIA_LOG_I("Stop End");
}

bool Downloader::Seek(int64_t offset, bool waitHeaderUpdated)
{
    MediaAVCodec::AVCodecTrace trace("Downloader::Seek, offset: " + std::to_string(offset));
    FALSE_RETURN_V_MSG(!isDestructor_ && !isInterruptNeeded_, false, "Seek fail, is Destructor or InterruptNeeded");
    AutoLock lock(operatorMutex_);
    FALSE_RETURN_V_MSG(currentRequest_ != nullptr, false, "Seek fail, currentRequest nullptr");
    // waitHeaderUpdated=false 时用 NoWait 版本：调用方（如 SecondaryBuffer::RetryDownload）
    // 已 reset isHeaderUpdated_ 以重新解析重试响应头，此处若等待头会锁内空转最多 30s。
    int64_t contentLength = waitHeaderUpdated ? currentRequest_->GetFileContentLength()
        : currentRequest_->GetFileContentLengthNoWait();
    MEDIA_LOG_I("Seek Begin, offset = " PUBLIC_LOG_D64 ", contentLength = " PUBLIC_LOG_D64, offset, contentLength);
    if (offset >= 0 && offset < contentLength) {
        currentRequest_->startPos_ = offset;
    }
    int64_t temp = contentLength - currentRequest_->startPos_;
    if (temp <= 0 && currentRequest_->endPos_ > 0 && currentRequest_->endPos_ >= currentRequest_->startPos_) {
        // contentLength 未知（如 SecondaryBuffer 首请求失败后重试，响应头尚未到达，fileContentLen=0）时，
        // 按 endPos_ 推算剩余长度，对齐 RetryCore 的 rangeLen 回退逻辑，避免产生负 requestSize_。
        temp = currentRequest_->GetRangeLength();
    }
    currentRequest_->requestSize_ = static_cast<int>(std::min(temp,
        static_cast<int64_t>(std::max(currentRequest_->bitRateToRequestSize_, PER_REQUEST_SIZE))));
    if (downloadRequestSize_ > 0) {
        currentRequest_->requestSize_ = std::min(currentRequest_->requestSize_,
            static_cast<int>(downloadRequestSize_));
        downloadRequestSize_ = 0;
    }
    currentRequest_->isEos_.store(false);
    shouldStartNextRequest_ = false; // Reuse last request when seek
    if (currentRequest_->retryTimes_.load() > 0) {
        currentRequest_->retryTimes_.store(0);
    }
    return true;
}

void Downloader::SetRequestSize(size_t downloadRequestSize)
{
    downloadRequestSize_ = downloadRequestSize;
}

void Downloader::GetIp(std::string &ip)
{
    auto client = GetClient();
    if (client != nullptr) {
        client->GetIp(ip);
    }
}

// Pause download thread before use currentRequest_
bool Downloader::RetryCore(const std::shared_ptr<DownloadRequest>& request)
{
    auto client = GetClient();
    AutoLock lock(operatorMutex_);
    FALSE_RETURN_V(client != nullptr && !shouldStartNextRequest_ && !isDestructor_ && !isInterruptNeeded_, false);
    client->Close(false);
    if (currentRequest_ != nullptr) {
        if (currentRequest_->IsSame(request) && !shouldStartNextRequest_) {
            currentRequest_->retryTimes_.fetch_add(1);
            currentRequest_->retryOnGoing_ = true;
            currentRequest_->dropedDataLen_ = 0;
        }
        client->Open(currentRequest_->url_, currentRequest_->httpHeader_, currentRequest_->requestInfo_.timeoutMs);
        requestQue_->SetActive(true);
        currentRequest_->isEos_.store(false);
        int64_t rangeLen = currentRequest_->GetRangeLength();
        if (rangeLen > 0) {
            currentRequest_->requestSize_ = static_cast<int>(rangeLen);
        }
    }
    return true;
}

bool Downloader::Retry(const std::shared_ptr<DownloadRequest>& request)
{
    auto client = GetClient();
    FALSE_RETURN_V_MSG(client != nullptr && !isDestructor_ && !isInterruptNeeded_, false,
        "not Retry, client null or isDestructor or isInterruptNeeded");
    if (isAppBackground_) {
        Pause(true);
        MEDIA_LOG_I("Retry avoid, forground to background.");
        return true;
    }
    {
        AutoLock lock(operatorMutex_);
        MEDIA_LOG_I("%{public}" PRIu64 " Retry Begin", avcodecUniqueId_);
        FALSE_RETURN_V(client != nullptr && !shouldStartNextRequest_ && !isDestructor_ && !isInterruptNeeded_, false);
        requestQue_->SetActive(false, false);
    }
    PauseLoop(true);
    WaitLoopPause();
    if (!RetryCore(request)) {
        return false;
    }
    task_->Start();
    MEDIA_LOG_I("Do retry.");
    return true;
}

std::string GetSystemParam(const std::string &key)
{
    char value[MAX_LEN] = {0};
    int32_t ret = GetParameter(key.c_str(), "", value, MAX_LEN);
    if (ret < 0) {
        return "";
    }
    return std::string(value);
}

std::string GetUserAgent()
{
    std::string displayVersion = GetSystemParam(DISPLAYVERSION);
    std::string userAgent = " AVPlayerLib " + displayVersion;
    return userAgent;
}

std::string Downloader::GetCertIssuerNames()
{
    AutoLock lock(caMutex_);
    return ca_;
}

bool Downloader::BeginDownload()
{
    auto client = GetClient();
    currentRequest_->downloaderName_ = name_;
    std::string url = currentRequest_->url_;
    MEDIA_LOG_I("BeginDownload %{public}s, url: %{private}s", name_.c_str(), url.c_str());
    std::map<std::string, std::string> httpHeader = currentRequest_->httpHeader_;

    if (currentRequest_->httpHeader_.count(USER_AGENT) <= 0) {
        currentRequest_->httpHeader_[USER_AGENT] = GetUserAgent();
        httpHeader[USER_AGENT] = GetUserAgent();
        MEDIA_LOG_I("Set default UA.");
    }
    
    int32_t timeoutMs = currentRequest_->requestInfo_.timeoutMs;
    FALSE_RETURN_V(!url.empty(), false);
    if (client) {
        client->Open(url, httpHeader, timeoutMs);
    }

    if (currentRequest_->endPos_ <= 0) {
        currentRequest_->startPos_ = 0;
        currentRequest_->requestSize_ = FIRST_REQUEST_SIZE;
    } else {
        int64_t rangeLen = currentRequest_->GetRangeLength();
        if (rangeLen < 0) {
            rangeLen = std::numeric_limits<int32_t>::max();  // 非法范围,用业务上限兜底
        }
        currentRequest_->requestSize_ = static_cast<int>(std::min(rangeLen,
            static_cast<int64_t>(std::max(currentRequest_->bitRateToRequestSize_, PER_REQUEST_SIZE))));
    }
    currentRequest_->isEos_.store(false);
    currentRequest_->retryTimes_.store(0);
    currentRequest_->downloadStartTime_ = currentRequest_->GetNowTime();
    currentRequest_->downloadStartSteadyTime_ = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    MEDIA_LOG_I("End");
    return true;
}

void Downloader::HttpDownloadLoop()
{
    auto client = GetClient();
    AutoLock lock(operatorMutex_);
    MEDIA_LOGI_LIMIT(LOOP_LOG_FEQUENCE, "Downloader loop shouldStartNextRequest %{public}d",
        shouldStartNextRequest_.load());
    if (shouldStartNextRequest_) {
        std::shared_ptr<DownloadRequest> tempRequest = requestQue_->Pop(1000); // 1000ms timeout limit.
        if (!tempRequest) {
            MEDIA_LOG_W("HttpDownloadLoop tempRequest is null.");
            noTaskLoopTimes_++;
            if (noTaskLoopTimes_ >= LOOP_TIMES) {
                PauseLoop(true);
            }
            return;
        }
        noTaskLoopTimes_ = 0;
        currentRequest_ = tempRequest;
        if (isInterruptNeeded_) {
            currentRequest_->isInterruptNeeded_ = true;
        }
        BeginDownload();
        shouldStartNextRequest_ = currentRequest_->IsClosed();
    }
    if (currentRequest_ == nullptr || client == nullptr) {
        MEDIA_LOG_I("currentRequest_ %{public}d client %{public}d nullptr",
                    currentRequest_ != nullptr, client != nullptr);
        PauseLoop(true);
        return;
    }
    RequestData();
    return;
}

void Downloader::OpenAppUri()
{
    auto client = GetClient();
    FALSE_RETURN_MSG(client != nullptr, "client is null");
    {
        AutoLock lock(closeMutex_);
        if (currentRequest_ != nullptr) {
            appPreviousRequestUrl_ = currentRequest_->GetUrl();
        }
        if (sourceLoader_ != nullptr && currentRequest_ != nullptr) {
            if (sourceId_ != 0) {
                sourceLoader_->Close(sourceId_);
                MEDIA_LOG_D("%{public}" PRIu64 "LoaderCombinations Close uuid " PUBLIC_LOG_D64,
                    avcodecUniqueId_, sourceId_);
            }

            int64_t uuid = 0;
            for (int i = 0; i < APP_OPEN_RETRY_TIMES; i++) {
                uuid = sourceLoader_->Open(appPreviousRequestUrl_, currentRequest_->GetHttpHeader(), client);
                if (uuid > 0) {
                    break;
                }
                MEDIA_LOG_D("%{public}" PRIu64 "Open retry " PUBLIC_LOG_D64 " retryTimes: " PUBLIC_LOG_D32,
                avcodecUniqueId_, uuid, i);
            }
            MEDIA_LOG_I("%{public}" PRIu64 "LoaderCombinations Open uuid " PUBLIC_LOG_D64,
                avcodecUniqueId_, uuid);
            if (uuid != 0) {
                client->SetUuid(uuid);
                sourceId_ = uuid;
            } else {
                MEDIA_LOG_E("%{public}" PRIu64 "Open faild, uuid " PUBLIC_LOG_D64,
                avcodecUniqueId_, uuid);
                std::shared_ptr<Downloader> unused;
                currentRequest_->statusCallback_(DownloadStatus::PARTTAL_DOWNLOAD, unused, currentRequest_);
            }
        }
    }
}

void Downloader::HandleRedirect(Status& ret)
{
    if (!currentRequest_->location_.empty() && !currentRequest_->haveRedirectRetry_.load()) {
        currentRequest_->clientError_ = 0;
        currentRequest_->serverError_ = REDIRECT_CODE;
        ret = Status::ERROR_SERVER;
        std::string originalUrl = currentRequest_->url_;
        std::string resolvedUrl = ResolveRedirectUrl(originalUrl, currentRequest_->location_);
        currentRequest_->url_ = resolvedUrl;
        currentRequest_->location_ = resolvedUrl;
        currentRequest_->haveRedirectRetry_.store(true);
        currentRequest_->headerInfo_.contentLen = 0;
        MEDIA_LOG_I("downloader=%{public}" PRIu64 " event=explicit_redirect server=%{public}d",
            avcodecUniqueId_, REDIRECT_CODE);
    }
}

void Downloader::HandleResponseCb(int32_t clientCode, int32_t serverCode, const std::string &ca, Status& ret)
{
    currentRequest_->clientError_ = clientCode;
    currentRequest_->serverError_ = serverCode;
    {
        AutoLock lock(caMutex_);
        ca_ = ca;
    }
    HandleRedirect(ret);

    if (isDestructor_) {
        return;
    }
    if (currentRequest_->preRequestSize_ == FIRST_REQUEST_SIZE && !currentRequest_->isFirstRangeRequestReady_
        && currentRequest_->serverError_ == SERVER_RANGE_ERROR_CODE) {
        MEDIA_LOG_I("first request is above filesize, need retry.");
        currentRequest_->startPos_ = 0;
        currentRequest_->requestSize_ = MIN_REQUEST_SIZE;
        currentRequest_->isHeaderUpdated_ = false;
        currentRequest_->isFirstRangeRequestReady_ = true;
        currentRequest_->headerInfo_.fileContentLen = 0;
        return;
    }
    if (ret == Status::OK) {
        MEDIA_LOG_I("Client request data OK. ret = " PUBLIC_LOG_D32 ", clientCode = " PUBLIC_LOG_D32
            ", request queue size: " PUBLIC_LOG_U64, static_cast<int32_t>(ret),
            static_cast<int32_t>(clientCode), static_cast<int64_t>(requestQue_->Size()));
        HandleRetOK();
    } else {
        PauseLoop(true);
        MEDIA_LOG_E("Client request data failed. ret = " PUBLIC_LOG_D32 ", clientCode = " PUBLIC_LOG_D32
            ", request queue size: " PUBLIC_LOG_U64, static_cast<int32_t>(ret),
            static_cast<int32_t>(clientCode), static_cast<int64_t>(requestQue_->Size()));
        HandleRetErrorCode();
        if (isCancelling_.load()) {
            MEDIA_LOG_I("Client request aborted by cancel, skip partial-download callback");
            return;
        }
        std::shared_ptr<Downloader> unused;
        currentRequest_->statusCallback_(DownloadStatus::PARTTAL_DOWNLOAD, unused, currentRequest_);
    }
}

void Downloader::RequestData()
{
    auto client = GetClient();
    FALSE_RETURN_MSG(client != nullptr, "client is null");
    MediaAVCodec::AVCodecTrace trace("Downloader::HttpDownloadLoop, startPos: "
        + std::to_string(currentRequest_->startPos_) + ", reqSize: " + std::to_string(currentRequest_->requestSize_));
    int64_t startPos = currentRequest_->startPos_;
    if (currentRequest_->requestWholeFile_ && currentRequest_->shouldSaveData_.load()) {
        startPos = -1;
    }
    RequestInfo sourceInfo;
    sourceInfo.url = currentRequest_->url_;
    sourceInfo.httpHeader = currentRequest_->httpHeader_;
    sourceInfo.timeoutMs = currentRequest_->requestInfo_.timeoutMs;

    if ((currentRequest_->protocolType_ == RequestProtocolType::HTTP && sourceId_ == 0) ||
        currentRequest_->protocolType_ == RequestProtocolType::HLS ||
        currentRequest_->protocolType_ == RequestProtocolType::DASH) {
        OpenAppUri();
    }

    std::weak_ptr<Downloader> weakDownloader = weak_from_this();
    auto handleResponseCb = [weakDownloader](int32_t clientCode, int32_t serverCode,
        const std::string &ca, Status ret) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "handleResponseCb, Downloader is nullptr!");
        shareDownloader->HandleResponseCb(clientCode, serverCode, ca, ret);
    };
    MEDIA_LOG_I("%{public}" PRIu64 " RequestData enter.", avcodecUniqueId_);

    int len = currentRequest_->requestSize_;
    if (currentRequest_->requestWholeFile_) {
        len = 0;
    }
    if (!isFirstDownload_) {
        startDownTime_ = GetCurrentMillisecond();
        isFirstDownload_ = true;
    }
    if (downloadCallback_ != nullptr) {
        downloadCallback_->UpdateTotalDownloadCount();
    }
    client->RequestData(startPos, len, sourceInfo, handleResponseCb);
    MEDIA_LOG_I("%{public}" PRIu64 " RequestData end.", avcodecUniqueId_);
}

void Downloader::HandleRetErrorCode()
{
    if (currentRequest_ && currentRequest_->serverError_ == REQUEST_OFTEN_ERROR_CODE) {
        int sleepTime = 0;
        while (!isInterruptNeeded_ && sleepTime <= 1000) { // 1000:sleep 1s
            Task::SleepInTask(SLEEP_TEN_MICRO_SEC);
            sleepTime += SLEEP_TEN_MICRO_SEC;
        }
    }
}
void Downloader::HandlePlayingFinish()
{
    if (requestQue_->Empty()) {
        PauseLoop(true);
    }
    shouldStartNextRequest_ = true;
    if (currentRequest_->downloadDoneCallback_ && !isDestructor_) {
        currentRequest_->downloadDoneTime_ = currentRequest_->GetNowTime();
        currentRequest_->downloadDoneCallback_(currentRequest_->GetUrl(), currentRequest_->location_);
        currentRequest_->isFirstRangeRequestReady_ = false;
    }
}

void Downloader::HandleRetOK()
{
    FALSE_RETURN_MSG(currentRequest_ != nullptr, "currentRequest is nullptr");
    if (currentRequest_->retryTimes_.load() > 0) {
        currentRequest_->retryTimes_.store(0);
    }
    if (currentRequest_->headerInfo_.isChunked && requestQue_->Empty()) {
        MEDIA_LOG_I("chunked request done, set eos. url: " PUBLIC_LOG_S ", startPos_ " PUBLIC_LOG_D64
            ", recv " PUBLIC_LOG_D64 ", contentLen " PUBLIC_LOG_D64, currentRequest_->url_.c_str(),
            currentRequest_->startPos_, currentRequest_->realRecvContentLen_,
            currentRequest_->headerInfo_.contentLen);
        currentRequest_->isEos_.store(true);
        PauseLoop(true);
        return;
    }
    int64_t remaining = 0;
    if (currentRequest_->endPos_ <= 0) {
        int64_t fileContentLenTmp = currentRequest_->headerInfo_.fileContentLen;
        remaining = fileContentLenTmp - std::min(fileContentLenTmp, currentRequest_->startPos_);
    } else {
        remaining = currentRequest_->GetRangeLength();
    }
    if (currentRequest_->headerInfo_.fileContentLen > 0 && remaining <= 0) { // Check whether the playback ends.
        MEDIA_LOG_I("http transfer reach end, startPos_ " PUBLIC_LOG_D64, currentRequest_->startPos_);
        currentRequest_->isEos_.store(true);
        HandlePlayingFinish();
        return;
    }
    if (currentRequest_->headerInfo_.fileContentLen == 0 && remaining <= 0) {
        currentRequest_->isEos_.store(true);
        currentRequest_->Close();
        HandlePlayingFinish();
        return;
    }
    currentRequest_->requestSize_ = static_cast<int>(std::min(remaining,
        static_cast<int64_t>(std::max(currentRequest_->bitRateToRequestSize_, PER_REQUEST_SIZE))));
}

void Downloader::UpdateHeaderInfo(Downloader* mediaDownloader)
{
    if (mediaDownloader->currentRequest_->isHeaderUpdated_) {
        return;
    }
    MEDIA_LOG_I("UpdateHeaderInfo enter.");
    // First-body fallback for a genuinely headerless session (legacy MediaSourceLoader demo:
    // RespondData arrives but RespondHeader never does). If this session never observed any
    // response header, fill the still-zero headerInfo_ fields from the stashed sniffer snapshot
    // before the isChunked derivation below — otherwise contentLen==0 would derive isChunked=true
    // and HandleRetOK would silently mark EOS after the first read block. A session that received
    // its own header returns above or keeps hasInheritedHeader_ dormant, so inherited values can
    // never block or distort a real header (e.g. FLV live fileContentLen==0 semantics).
    (void)mediaDownloader->currentRequest_->ApplyInheritedHeaderIfHeaderless();
    HeaderInfo* info = &(mediaDownloader->currentRequest_->headerInfo_);
    if (info->contentLen > 0 && info->contentLen < LIVE_CONTENT_LENGTH) {
        info->isChunked = false;
    }
    if (info->contentLen <= 0 && !mediaDownloader->currentRequest_->IsM3u8Request()) {
        info->isChunked = true;
    }
    if (info->fileContentLen > 0 && info->isChunked && !mediaDownloader->currentRequest_->IsM3u8Request()) {
        info->isChunked = false;
    }
    mediaDownloader->currentRequest_->SaveHeader(info);
    if (!mediaDownloader->isContentTypeUpdated_.load()) {
        {
            AutoLock lock(mediaDownloader->sleepMutex_);
            mediaDownloader->isContentTypeUpdated_.store(true);
            mediaDownloader->contentType_ = info->contentType;
        }
        mediaDownloader->sleepCond_.NotifyOne();
    }
}

bool Downloader::IsDropDataRetryRequest(Downloader* mediaDownloader)
{
    bool isWholeFileRetry = mediaDownloader->currentRequest_->requestWholeFile_ &&
        mediaDownloader->currentRequest_->shouldSaveData_.load() && mediaDownloader->currentRequest_->retryOnGoing_;
    if (!isWholeFileRetry) {
        return false;
    }
    if (mediaDownloader->currentRequest_->startPos_ > 0) {
        return true;
    } else {
        mediaDownloader->currentRequest_->retryOnGoing_ = false;
        return false;
    }
}

size_t Downloader::DropRetryData(void* buffer, size_t dataLen, Downloader* mediaDownloader)
{
    auto currentRequest = mediaDownloader->currentRequest_;
    int64_t needDropLen = currentRequest->startPos_ - currentRequest->dropedDataLen_;
    int64_t writeOffSet = -1;
    if (needDropLen > 0) {
        writeOffSet = needDropLen >= static_cast<int64_t>(dataLen) ? 0 : needDropLen; // 0:drop all
    }
    bool dropRet = false;
    uint32_t writeLen = 0;
    if (writeOffSet > 0) {
        dropRet = HandleDropPartialWrite(buffer, dataLen, writeOffSet, mediaDownloader, writeLen);
    } else if (writeOffSet == 0) {
        currentRequest->dropedDataLen_ += static_cast<int64_t>(dataLen);
        dropRet = true;
        MEDIA_LOG_D("DropRetryData: drop, droped len " PUBLIC_LOG_D64 ", startPos_ " PUBLIC_LOG_D64,
                    currentRequest->dropedDataLen_, currentRequest->startPos_);
    } else {
        MEDIA_LOG_E("drop data error");
    }
    if (dropRet && currentRequest->startPos_ == currentRequest->dropedDataLen_) {
        HandleDropFinished(mediaDownloader, writeOffSet, dataLen);
    }
    if (!dropRet && mediaDownloader->sourceLoader_ != nullptr) {
        HandleDropFailed(mediaDownloader, writeLen);
    }
    return dropRet ? dataLen : 0; // 0:save data failed or drop error
}

bool Downloader::HandleDropPartialWrite(void* buffer, size_t dataLen, int64_t writeOffSet,
    Downloader* mediaDownloader, uint32_t& writeLen)
{
    auto currentRequest = mediaDownloader->currentRequest_;
    int64_t secondParam = static_cast<int64_t>(dataLen) - writeOffSet;
    if (secondParam < 0) {
        secondParam = 0;
    }
    writeLen = (currentRequest->keyIndex_ > 0) ? currentRequest->keySaveData_(static_cast<uint8_t *>(buffer) +
        writeOffSet, static_cast<uint32_t>(secondParam), mediaDownloader->isNotBlock_, currentRequest->keyIndex_) :
        currentRequest->saveData_(static_cast<uint8_t *>(buffer) + writeOffSet, static_cast<uint32_t>(secondParam),
        mediaDownloader->isNotBlock_);
    currentRequest->dropedDataLen_ = currentRequest->dropedDataLen_ + writeOffSet;
    MEDIA_LOG_D("DropRetryData: last drop, droped len " PUBLIC_LOG_D64 ", startPos_ " PUBLIC_LOG_D64,
                currentRequest->dropedDataLen_, currentRequest->startPos_);
    return writeLen == secondParam;
}

void Downloader::HandleDropFinished(Downloader* mediaDownloader, int64_t writeOffSet, size_t dataLen)
{
    auto currentRequest = mediaDownloader->currentRequest_;
    currentRequest->retryOnGoing_ = false;
    currentRequest->dropedDataLen_ = 0;
    if (writeOffSet > 0) {
        int64_t delta = static_cast<int64_t>(dataLen) - writeOffSet;
        int64_t newPos = 0;
        if (!SafeAdd(currentRequest->startPos_, delta, newPos)) {
            MEDIA_LOG_W("DropRetryData startPos_ overflow, clamped to INT64_MAX");
            newPos = std::numeric_limits<int64_t>::max();
        }
        currentRequest->startPos_ = newPos;
    }
    MEDIA_LOG_I("drop data finished, startPos_ " PUBLIC_LOG_D64, currentRequest->startPos_);
}

void Downloader::HandleDropFailed(Downloader* mediaDownloader, uint32_t writeLen)
{
    int64_t newPos = 0;
    if (!SafeAdd(mediaDownloader->currentRequest_->startPos_, static_cast<int64_t>(writeLen), newPos)) {
        MEDIA_LOG_W("DropRetryData startPos_ overflow, clamped to INT64_MAX");
        newPos = std::numeric_limits<int64_t>::max();
    }
    mediaDownloader->currentRequest_->startPos_ = newPos;
    mediaDownloader->PauseLoop(true);
    mediaDownloader->currentRequest_->retryOnGoing_ = true;
    mediaDownloader->currentRequest_->dropedDataLen_ = 0;
}

void Downloader::UpdateCurRequest(Downloader* mediaDownloader, HeaderInfo* header)
{
    // GetDuration() now returns nanoseconds (HstTime base = ns), so no
    // HST_USECOND conversion is needed.
    int64_t hstTime = static_cast<int64_t>(mediaDownloader->currentRequest_->GetDuration());
    int64_t startTimePos = mediaDownloader->currentRequest_->startTimePos_;
    int64_t contenLen = header->fileContentLen;
    int64_t startPos = 0;
    if (hstTime != 0) {
        int64_t mulResult = 0;
        if (SafeMul(contenLen, startTimePos, mulResult)) {
            startPos = mulResult / hstTime;  // HstTime2Ns(hstTime) == hstTime (HST_NSECOND = 1)
        } else {
            MEDIA_LOG_W("UpdateCurRequest SafeMul overflow, startPos set to 0");
        }
    }
    mediaDownloader->currentRequest_->startPos_ = startPos;
    mediaDownloader->currentRequest_->shouldSaveData_.store(true);
    mediaDownloader->currentRequest_->requestWholeFile_ = false;
    mediaDownloader->currentRequest_->requestSize_ =
        static_cast<int>(std::max(mediaDownloader->currentRequest_->bitRateToRequestSize_, PER_REQUEST_SIZE));
    mediaDownloader->currentRequest_->startTimePos_ = 0;
}

void Downloader::HandleFileContentLen(HeaderInfo* header)
{
    if (header->fileContentLen == 0) {
        if (header->contentLen > 0) {
            MEDIA_LOG_W("Unsupported range, use content length as content file length, contentLen: " PUBLIC_LOG_D64,
                header->contentLen);
            header->fileContentLen = header->contentLen;
        } else {
            MEDIA_LOG_D("fileContentLen and contentLen are both zero.");
        }
    }
}

void Downloader::UpdateRequestSize(Downloader* mediaDownloader)
{
    int64_t remaining = 0;
    if (mediaDownloader->currentRequest_->endPos_ <= 0) {
        remaining = mediaDownloader->currentRequest_->headerInfo_.fileContentLen -
                    mediaDownloader->currentRequest_->startPos_;
    } else {
        remaining = mediaDownloader->currentRequest_->GetRangeLength();
        if (remaining < 0) {
            remaining = 1;
        }
    }

    mediaDownloader->currentRequest_->preRequestSize_ = mediaDownloader->currentRequest_->requestSize_;
    mediaDownloader->currentRequest_->requestSize_ = static_cast<int>(std::min(remaining,
        static_cast<int64_t>(std::max(mediaDownloader->currentRequest_->bitRateToRequestSize_, PER_REQUEST_SIZE))));
}

size_t Downloader::RxBodyData(void* buffer, size_t size, size_t nitems, void* userParam)
{
    FALSE_RETURN_V(userParam != nullptr, 0);
    auto mediaDownloader = static_cast<Downloader *>(userParam);
    if (size != 0 && nitems > std::numeric_limits<size_t>::max() / size) {
        MEDIA_LOG_E("RxBodyData: size overflow, size: " PUBLIC_LOG_ZU ", nitems: " PUBLIC_LOG_ZU, size, nitems);
        return 0;
    }
    size_t dataLen = size * nitems;
    int64_t curLen = mediaDownloader->currentRequest_->realRecvContentLen_;
    int64_t realRecvContentLen = static_cast<int64_t>(dataLen) + curLen;
    if (!mediaDownloader->currentRequest_->location_.empty() &&
        !mediaDownloader->currentRequest_->haveRedirectRetry_.load()) {
        MEDIA_LOG_W("downloader=%{public}" PRIu64 " event=redirect_body_rejected", mediaDownloader->avcodecUniqueId_);
        return 0;
    }
    UpdateHeaderInfo(mediaDownloader);
    MediaAVCodec::AVCodecTrace trace("Downloader::RxBodyData, dataLen: " + std::to_string(dataLen)
        + ", realRecvContentLen: " + std::to_string(realRecvContentLen));
    mediaDownloader->currentRequest_->realRecvContentLen_ = realRecvContentLen;
    if (IsDropDataRetryRequest(mediaDownloader) && !mediaDownloader->currentRequest_->IsIndexM3u8Request()) {
        return DropRetryData(buffer, dataLen, mediaDownloader);
    }
    HeaderInfo* header = &(mediaDownloader->currentRequest_->headerInfo_);
    if (!mediaDownloader->currentRequest_->shouldSaveData_.load()) {
        UpdateCurRequest(mediaDownloader, header);
        return dataLen;
    }
    HandleFileContentLen(header);
    if (!mediaDownloader->currentRequest_->isDownloading_.load()) {
        mediaDownloader->currentRequest_->isDownloading_.store(true);
    }
    UpdateDownloadInfo(mediaDownloader, dataLen);
    size_t ret = SaveBodyData(mediaDownloader, buffer, dataLen);
    if (ret == dataLen) {
        mediaDownloader->currentRequest_->isDownloading_.store(false);
    }
    return ret;
}

size_t Downloader::SaveBodyData(Downloader* mediaDownloader, void* buffer, size_t dataLen)
{
    uint64_t keyIndex = mediaDownloader->currentRequest_->keyIndex_;
    uint32_t writeLen = (keyIndex > 0) ? mediaDownloader->currentRequest_->keySaveData_(static_cast<uint8_t *>(buffer),
        static_cast<uint32_t>(dataLen), mediaDownloader->isNotBlock_, keyIndex) :
        mediaDownloader->currentRequest_->saveData_(static_cast<uint8_t *>(buffer), static_cast<uint32_t>(dataLen),
        mediaDownloader->isNotBlock_);
    MEDIA_LOGI_LIMIT(DOWNLOAD_LOG_FEQUENCE, "RxBodyData: dataLen " PUBLIC_LOG_ZU ", startPos_ " PUBLIC_LOG_D64, dataLen,
                     mediaDownloader->currentRequest_->startPos_);
    {
        int64_t newPos = 0;
        if (!SafeAdd(mediaDownloader->currentRequest_->startPos_, static_cast<int64_t>(writeLen), newPos)) {
            MEDIA_LOG_W("RxBodyData startPos_ overflow, clamped to INT64_MAX");
            newPos = std::numeric_limits<int64_t>::max();
        }
        mediaDownloader->currentRequest_->startPos_ = newPos;
    }
    UpdateRequestSize(mediaDownloader);
    if (writeLen != dataLen) {
        if (mediaDownloader->sourceLoader_ != nullptr) {
            mediaDownloader->PauseLoop(true);
            mediaDownloader->currentRequest_->retryOnGoing_ = true;
            mediaDownloader->currentRequest_->dropedDataLen_ = 0;
        }
        MEDIA_LOG_W("Save data failed.");
        return 0; // save data failed, make perform finished.
    }
    mediaDownloader->currentRequest_->isDownloading_.store(false);
    return dataLen;
}

namespace {
char* StringTrim(char* str)
{
    if (str == nullptr) {
        return nullptr;
    }
    char* p = str;
    char* p1 = p + strlen(str) - 1;

    while (*p && isspace(static_cast<int>(*p))) {
        p++;
    }
    while (p1 > p && isspace(static_cast<int>(*p1))) {
        *p1-- = 0;
    }
    return p;
}
}

bool Downloader::HandleContentRange(HeaderInfo* info, char* key, char* next, size_t size, size_t nitems)
{
    if (!strncmp(key, "content-range", strlen("content-range"))) {
        char* token = strtok_s(nullptr, ":", &next);
        FALSE_RETURN_V(token != nullptr, false);
        char* strRange = StringTrim(token);
        std::string rangeStr(strRange);
        if (rangeStr.find("bytes ") != 0) {
            MEDIA_LOG_W("Content-Range format invalid: " PUBLIC_LOG_S, rangeStr.c_str());
            return false;
        }
        rangeStr = rangeStr.substr(6); // skip "bytes " prefix length 6
        auto dashPos = rangeStr.find('-');
        auto slashPos = rangeStr.find('/');
        if (dashPos == std::string::npos || slashPos == std::string::npos) {
            MEDIA_LOG_W("Content-Range separators missing: " PUBLIC_LOG_S, rangeStr.c_str());
            return false;
        }
        int64_t start = 0;
        int64_t end = 0;
        int64_t fileLen = 0;
        FALSE_RETURN_V(StringUtil::SafeStoInt64(rangeStr.substr(0, dashPos), start), false);
        FALSE_RETURN_V(StringUtil::SafeStoInt64(rangeStr.substr(dashPos + 1, slashPos - dashPos - 1), end), false);
        FALSE_RETURN_V(StringUtil::SafeStoInt64(rangeStr.substr(slashPos + 1), fileLen), false);
        if (fileLen <= 0 || fileLen > MAX_FILE_CONTENT_LEN_FROM_SERVER) {
            MEDIA_LOG_E("Content-Range fileLen invalid: " PUBLIC_LOG_D64, fileLen);
            return false;
        }
        if (info->fileContentLen > 0 && info->fileContentLen != fileLen) {
            MEDIA_LOG_E("FileContentLen doesn't equal to fileLen");
        }
        if (info->fileContentLen == 0) {
            info->fileContentLen = fileLen;
        }
    }
    return true;
}

bool Downloader::HandleContentType(HeaderInfo* info, char* key, char* next, size_t headerSize,
                                   Downloader* mediaDownloader)
{
    if (!strncmp(key, "content-type", strlen("content-type"))) {
        char* token = strtok_s(nullptr, ":", &next);
        FALSE_RETURN_V(token != nullptr, false);
        char* type = StringTrim(token);
        std::string headStr = (std::string)token;
        MEDIA_LOG_I("content-type: " PUBLIC_LOG_S, headStr.c_str());
        size_t typeLen = strlen(type);
        size_t maxCopyLen = sizeof(info->contentType) - 1;
        size_t copyLen = (typeLen < maxCopyLen) ? typeLen : maxCopyLen;
        if (copyLen > 0) {
            NZERO_LOG(memcpy_s(info->contentType, sizeof(info->contentType), type, copyLen));
        }
        info->contentType[copyLen] = '\0';
    }
    return true;
}

bool Downloader::HandleContentEncode(HeaderInfo* info, char* key, char* next, size_t size, size_t nitems)
{
    if (!strncmp(key, "content-encode", strlen("content-encode"))) {
        char* token = strtok_s(nullptr, ":", &next);
        FALSE_RETURN_V(token != nullptr, false);
        std::string headStr = (std::string)token;
        MEDIA_LOG_I("content-encode: " PUBLIC_LOG_S, headStr.c_str());
    }
    return true;
}

bool Downloader::HandleContentLength(HeaderInfo* info, char* key, char* next, Downloader* mediaDownloader)
{
    FALSE_RETURN_V(key != nullptr, false);
    if (!strncmp(key, "content-length", strlen("content-length"))) {
        FALSE_RETURN_V(next != nullptr, false);
        char* token = strtok_s(nullptr, ":", &next);
        FALSE_RETURN_V(token != nullptr, false);
        if (info != nullptr && mediaDownloader != nullptr) {
            std::string strToken(StringTrim(token));
            int64_t tempContentLen;
            FALSE_RETURN_V(StringUtil::SafeStoInt64(strToken, tempContentLen), false);
            info->contentLen = tempContentLen;
            MEDIA_LOG_I("content-length: " PUBLIC_LOG_D64, info->contentLen);
            if (info->contentLen <= 0 && !mediaDownloader->currentRequest_->IsM3u8Request()) {
                info->isChunked = true;
            }
        }
    }
    return true;
}

// Check if this server supports range download. (HTTP)
bool Downloader::HandleRange(HeaderInfo* info, char* key, char* next, size_t size, size_t nitems)
{
    if (!strncmp(key, "accept-ranges", strlen("accept-ranges"))) {
        char* token = strtok_s(nullptr, ":", &next);
        FALSE_RETURN_V(token != nullptr, false);
        if (!strncmp(StringTrim(token), "bytes", strlen("bytes"))) {
            info->isServerAcceptRange = true;
            MEDIA_LOG_I("accept-ranges: bytes");
        }
    }
    if (!strncmp(key, "content-range", strlen("content-range"))) {
        char* token = strtok_s(nullptr, ":", &next);
        FALSE_RETURN_V(token != nullptr, false);
        std::string headStr = (std::string)token;
        if (headStr.find("bytes") != std::string::npos) {
            info->isServerAcceptRange = true;
            MEDIA_LOG_I("content-range: " PUBLIC_LOG_S, headStr.c_str());
        }
    }
    return true;
}

void Downloader::ToLower(char* str)
{
    FALSE_RETURN(str != nullptr);
    for (int i = 0; str[i] != '\0'; ++i) {
        if (i > MAX_LOOP_TIMES) {
            break;
        }
        if (str[i] >= 'A' && str[i] <= 'Z') {
            str[i] = tolower(static_cast<unsigned char>(str[i]));
        }
    }
}

size_t Downloader::RxHeaderData(void* buffer, size_t size, size_t nitems, void* userParam)
{
    FALSE_RETURN_V(userParam != nullptr, 0);
    MediaAVCodec::AVCodecTrace trace("Downloader::RxHeaderData");
    auto mediaDownloader = static_cast<Downloader *>(userParam);
    HeaderInfo* info = &(mediaDownloader->currentRequest_->headerInfo_);
    if (mediaDownloader->currentRequest_->isHeaderUpdated_) {
        return size * nitems;
    }
    // A real response header is being delivered for this session: from now on the headerless
    // fallback (ApplyInheritedHeaderIfHeaderless) must stay dormant — real headers take
    // precedence over any stashed sniffer snapshot.
    mediaDownloader->currentRequest_->rxHeaderSeen_ = true;
    if (size != 0 && nitems > std::numeric_limits<size_t>::max() / size) {
        MEDIA_LOG_E("RxHeaderData: size * nitems overflow");
        return 0;
    }
    size_t totalLen = size * nitems;
    if (totalLen == 0 || totalLen >= MAX_HEADER_LINE_LEN) {
        MEDIA_LOG_W("RxHeaderData: invalid header line length " PUBLIC_LOG_ZU, totalLen);
        return totalLen;
    }
    char headerBuf[MAX_HEADER_LINE_LEN] = {0};
    if (memcpy_s(headerBuf, sizeof(headerBuf) - 1, buffer, totalLen) != EOK) {
        return 0;
    }
    headerBuf[totalLen] = '\0';
    char* next = nullptr;
    char* key = strtok_s(headerBuf, ":", &next);
    FALSE_RETURN_V(key != nullptr, totalLen);
    ToLower(key);

    if (!strncmp(key, "transfer-encoding", strlen("transfer-encoding"))) {
        if (!HandleTransferEncoding(info, key, next, mediaDownloader)) {
            return size * nitems;
        }
    }
    if (!strncmp(key, "location", strlen("location"))) {
        FALSE_RETURN_V(next != nullptr, size * nitems);
        char* headTrim = StringTrim(next);
        MEDIA_LOG_I("downloader=%{public}" PRIu64 " event=redirect_header", mediaDownloader->avcodecUniqueId_);
        mediaDownloader->currentRequest_->location_ = headTrim;
    }

    if (!HandleContentRange(info, key, next, size, nitems) ||
        !HandleContentType(info, key, next, size * nitems, mediaDownloader) ||
        !HandleContentEncode(info, key, next, size, nitems) ||
        !HandleContentLength(info, key, next, mediaDownloader) ||
        !HandleRange(info, key, next, size, nitems)) {
        return size * nitems;
    }

    return size * nitems;
}

bool Downloader::HandleTransferEncoding(HeaderInfo* info, char* key, char* next, Downloader* mediaDownloader)
{
    (void)key;
    FALSE_RETURN_V(mediaDownloader != nullptr && mediaDownloader->currentRequest_ != nullptr, false);
    char* token = strtok_s(nullptr, ":", &next);
    FALSE_RETURN_V(token != nullptr, false);
    if (!strncmp(StringTrim(token), "chunked", strlen("chunked")) &&
        !mediaDownloader->currentRequest_->IsM3u8Request()) {
        info->isChunked = true;
        if (!mediaDownloader->currentRequest_->isFlv_) {
            info->contentLen = LIVE_CONTENT_LENGTH;
        } else {
            info->contentLen = 0;
        }
        std::string headStr = (std::string)token;
        MEDIA_LOG_I("transfer-encoding: " PUBLIC_LOG_S, headStr.c_str());
    }
    return true;
}

void Downloader::PauseLoop(bool isAsync)
{
    if (task_ == nullptr) {
        return;
    }
    if (isAsync) {
        task_->PauseAsync();
    } else {
        task_->Pause();
    }
}

void Downloader::SetAppUid(int32_t appUid)
{
    auto client = GetClient();
    if (client) {
        client->SetAppUid(appUid);
    }
}

const std::shared_ptr<DownloadRequest>& Downloader::GetCurrentRequest()
{
    return currentRequest_;
}

HeaderInfoSnapshot Downloader::GetHeaderInfoSnapshot() const
{
    // Same serialization contract as GetCurrentRequest: valid once a request is in flight;
    // reads stable value fields of the request's parsed header only.
    return currentRequest_ != nullptr ? currentRequest_->GetHeaderInfoSnapshot() : HeaderInfoSnapshot {};
}

void Downloader::SetInterruptState(bool isInterruptNeeded)
{
    auto client = GetClient();
    MEDIA_LOG_I("%{public}" PRIu64 " Downloader SetInterruptState %{public}d",
        avcodecUniqueId_, isInterruptNeeded);
    {
        AutoLock lk(loopPauseMutex_);
        AutoLock lock(sleepMutex_);
        isInterruptNeeded_ = isInterruptNeeded;
    }
    if (currentRequest_ != nullptr) {
        currentRequest_->isInterruptNeeded_ = isInterruptNeeded;
    }
    if (isInterruptNeeded) {
        MEDIA_LOG_I("SetInterruptState, Notify.");
        sleepCond_.NotifyOne();
    }
    if (sourceLoader_ != nullptr && client != nullptr) {
        client->Close(false);
    }
    NotifyLoopPause();
}

void Downloader::NotifyLoopPause()
{
    AutoLock lk(loopPauseMutex_);
    if (loopStatus_ == LoopStatus::PAUSE || isInterruptNeeded_) {
        MEDIA_LOG_I("%{public}" PRIu64 " Downloader NotifyLoopPause", avcodecUniqueId_);
        loopStatus_ = LoopStatus::IDLE;
        loopPauseCond_.NotifyAll();
    } else {
        loopStatus_ = LoopStatus::IDLE;
        MEDIA_LOG_I("Downloader not NotifyLoopPause loopStatus %{public}d isInterruptNeeded %{public}d",
            loopStatus_.load(), isInterruptNeeded_.load());
    }
}

void Downloader::WaitLoopPause()
{
    AutoLock lk(loopPauseMutex_);
    if (loopStatus_ == LoopStatus::IDLE) {
        MEDIA_LOG_I("%{public}" PRIu64 "Downloader not WaitLoopPause loopStatus is idle", avcodecUniqueId_);
        return;
    }
    MEDIA_LOG_I("%{public}" PRIu64 "Downloader WaitLoopPause task loopStatus_ %{public}d",
        avcodecUniqueId_, loopStatus_.load());
    loopStatus_ = LoopStatus::PAUSE;
    loopPauseCond_.Wait(lk, [this]() {
        MEDIA_LOG_I("%{public}" PRIu64 " WaitLoopPause wake loopStatus %{public}d",
            avcodecUniqueId_, loopStatus_.load());
        return loopStatus_ != LoopStatus::PAUSE || isInterruptNeeded_;
    });
}

void Downloader::SetAppState(bool isAppBackground)
{
    isAppBackground_ = isAppBackground;
}

void Downloader::StopBufferring()
{
    auto client = GetClient();
    MediaAVCodec::AVCodecTrace trace("Downloader::StopBufferring");
    FALSE_RETURN_MSG(task_ != nullptr && currentRequest_ != nullptr, "task or request is null");
    if (isAppBackground_) {
        FALSE_RETURN_NOLOG(client != nullptr);
        MEDIA_LOG_I("StopBufferring: is task not running.");
        client->Close(false);
        client->Deinit();
        {
            AutoLock lk(operatorMutex_);
            SetClient(nullptr);
        }
    } else {
        {
            AutoLock lk(operatorMutex_);
            if (client == nullptr) {
                MEDIA_LOG_I("StopBufferring: restart task.");
                client = NetworkClient::GetInstance(&RxHeaderData, &RxBodyData, this);
                client->Init();
                client->Open(currentRequest_->url_, currentRequest_->httpHeader_,
                    currentRequest_->requestInfo_.timeoutMs);
                SetClient(client);
                if (currentRequest_->startPos_ > 0 && currentRequest_->protocolType_ != RequestProtocolType::HTTP) {
                    currentRequest_->retryOnGoing_ = true;
                    currentRequest_->dropedDataLen_ = 0;
                }
                MEDIA_LOG_I("StopBufferring: begin pos " PUBLIC_LOG_U64, currentRequest_->startPos_);
            }
        }
        Start();
    }
}

void Downloader::SetDownloadCallback(const std::shared_ptr<DownloadMetricsInfo> &callback)
{
    downloadCallback_ = callback;
}

int64_t Downloader::GetCurrentMillisecond()
{
    auto duration = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
}

void Downloader::UpdateDownloadInfo(Downloader *downloader, size_t dataLen)
{
    if (downloader) {
        auto now = downloader->GetCurrentMillisecond();
        if (downloader->lastDownloadTime_ == 0) {
            int64_t firstDownloadTime = now - downloader->startDownTime_;
            downloader->lastDownloadTime_ = downloader->startDownTime_;
            if (downloader->downloadCallback_ != nullptr) {
                downloader->downloadCallback_->UpdateFirstDownloadTime(firstDownloadTime, now);
            }
        }
        int64_t downloadTime = now - downloader->lastDownloadTime_;
        downloader->lastDownloadTime_ = now;
        if (downloader->downloadCallback_ != nullptr) {
            downloader->downloadCallback_->UpdateTotalDownloadTimeAndBytes(downloadTime, dataLen);
        }
    }
}
}
}
}
}
