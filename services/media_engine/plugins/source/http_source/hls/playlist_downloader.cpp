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
#define HST_LOG_TAG "PlayListDownloader"
#include <unistd.h>
#include <fstream>
#include <iostream>
#include <regex>
#include <limits>
#include "playlist_downloader.h"
#include "utils/fd_source.h"
#include "network/network_typs.h"
#include "osal/filesystem/file_system.h"
#include "utils/string_utils.h"
#include "safe_arithmetic.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {
constexpr int PLAYLIST_UPDATE_RATE = 1000 * 1000;
constexpr int MIN_PRE_PARSE_CONTENT_LEN = 10 * 1024; // 10k
constexpr int RETRY_DELTA_TIME_TO_REPORT_ERROR = 5 * 1000; // 5s
constexpr int RETRY_TIME_TO_REPORT_ERROR = 10; // 10
constexpr int HTTP_SERVER_ERROR_410 = 410; // 410 表示请求的资源已经从服务器上永久删除，不再可用
constexpr int MAX_FILE_SIZE = 20 * 1024 * 1024; // 20M
constexpr uint32_t PLAYLIST_MAX_SIZE = 100 * 1024 * 1024;

void PlayListDownloader::Init()
{
    auto weakDownloader = weak_from_this();
    dataSave_ = [weakDownloader] (uint8_t*&& data, uint32_t&& len, bool&& notBlock) -> uint32_t {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_V_MSG(shareDownloader != nullptr, 0u, "dataSave, playlist downloader already destructed.");
        return shareDownloader->SaveData(std::forward<decltype(data)>(data), std::forward<decltype(len)>(len),
            std::forward<decltype(notBlock)>(notBlock));
    };
    // this is default callback
    statusCallback_ = [weakDownloader] (DownloadStatus&& status, std::shared_ptr<Downloader> d,
            std::shared_ptr<DownloadRequest>& request) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "statusCb, playlist downloader already destructed.");
        shareDownloader->OnDownloadStatus(std::forward<decltype(status)>(status), shareDownloader->downloader_,
            std::forward<decltype(request)>(request));
    };
    updateTask_ = std::make_shared<Task>(std::string("OS_FragmentListUpdate"), "", TaskType::SINGLETON);
    auto weakSelf = weak_from_this();
    updateTask_->RegisterJob([weakSelf] {
        auto self = weakSelf.lock();
        FALSE_RETURN_V_MSG_E(self != nullptr, static_cast<int64_t>(PLAYLIST_UPDATE_RATE),
            "job, playlist downloader already destructed.");
        self->UpdateManifest();
        size_t updateTime = self->GetLiveUpdateGap();
        if (updateTime > 0 && updateTime > static_cast<size_t>(PLAYLIST_UPDATE_RATE)) {
            return static_cast<int64_t>(updateTime);
        }
        return static_cast<int64_t>(PLAYLIST_UPDATE_RATE);
    });
    if (downloader_ != nullptr && downloadCallback_ != nullptr) {
        downloader_->SetDownloadCallback(downloadCallback_);
    }
}

void PlayListDownloader::SetDownloadCallback(const std::shared_ptr<DownloadMetricsInfo> &callback)
{
    downloadCallback_ = callback;
}

void PlayListDownloader::SetDownloader(std::shared_ptr<Downloader> downloader)
{
    if (downloader == nullptr) {
        // Fallback: restore the self-built downloader saved during the prior inject.
        if (selfDownloader_ != nullptr) {
            downloader_ = selfDownloader_;
            if (downloadCallback_ != nullptr) {
                downloader_->SetDownloadCallback(downloadCallback_);
            }
        }
        return;
    }
    // Save self-built downloader for potential fallback before replacing it.
    selfDownloader_ = downloader_;
    downloader_ = downloader;
    // The injected downloader was already Init'd during sniffing; rebind the metrics callback.
    if (downloadCallback_ != nullptr) {
        downloader_->SetDownloadCallback(downloadCallback_);
    }
}

PlayListDownloader::PlayListDownloader(const std::map<std::string, std::string>& httpHeader,
    std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader)
{
    sourceLoader_ = sourceLoader;
    if (sourceLoader != nullptr) {
        downloader_ = std::make_shared<Downloader>("hlsPlayList", sourceLoader);
    } else {
        downloader_ = std::make_shared<Downloader>("hlsPlayList");
    }
    downloader_->Init();
    httpHeader_ = httpHeader;
}

std::shared_ptr<MediaSourceLoaderCombinations> PlayListDownloader::GetSourceLoader()
{
    return sourceLoader_;
}

void PlayListDownloader::SetSourceLoader(std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader)
{
    sourceLoader_ = sourceLoader;
}

PlayListDownloader::PlayListDownloader(std::shared_ptr<Downloader> downloader,
    const std::map<std::string, std::string>& httpHeader) noexcept
{
    downloader_ = downloader;
    httpHeader_ = httpHeader;
}

void PlayListDownloader::SaveHttpHeader(const std::map<std::string, std::string>& httpHeader)
{
    httpHeader_ = httpHeader;
}

StatusCallbackFunc PlayListDownloader::CreateRealStatusCallback(
    std::weak_ptr<PlayListDownloader> weakDownloader)
{
    return [weakDownloader] (DownloadStatus&& status, std::shared_ptr<Downloader>& downloader,
        std::shared_ptr<DownloadRequest>& request) {
        FALSE_RETURN(request != nullptr);
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "realStatusCb, playlist downloader already destructed.");
        if (request->GetServerError() == HTTP_SERVER_ERROR_410) {
            shareDownloader->ReOpen();
            return;
        }
        if (shareDownloader->retryStartTime_ == 0) {
            shareDownloader->retryStartTime_ = request->GetNowTime();
        }
        int64_t nowTime = request->GetNowTime();
        bool isNeedReportError = (nowTime - shareDownloader->retryStartTime_) >= RETRY_DELTA_TIME_TO_REPORT_ERROR
                                  || request->GetRetryTimes() >= RETRY_TIME_TO_REPORT_ERROR;
        auto eventCallback = shareDownloader->eventCallback_.lock();
        if (isNeedReportError && eventCallback) {
            MEDIA_LOG_E("fail to download m3u8.");
            eventCallback->OnEvent({PluginEventType::CLIENT_ERROR,
                {NetworkClientErrorCode::ERROR_TIME_OUT}, "errorMessage:HLS download m3u8 fail"});
            return;
        }
        {
            std::lock_guard<std::mutex> lock(shareDownloader->playListMutex_);
            shareDownloader->playList_.clear();
        }
        shareDownloader->statusCallback_(status, shareDownloader->downloader_,
            std::forward<decltype(request)>(request));
    };
}

DownloadDoneCbFunc PlayListDownloader::CreateDownloadDoneCallback(
    std::weak_ptr<PlayListDownloader> weakDownloader)
{
    return [weakDownloader] (const std::string& url, const std::string& location) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "handleResponseCb, PlayListDownloader is nullptr!");
        shareDownloader->UpdateDownloadFinished(url, location);
    };
}

void PlayListDownloader::DoOpen(const std::string& url)
{
    {
        std::lock_guard<std::mutex> lock(playListMutex_);
        playList_.clear();
    }
    auto weakDownloader = weak_from_this();
    auto realStatusCallback = CreateRealStatusCallback(weakDownloader);

    RequestInfo requestInfo;
    requestInfo.url = url;
    requestInfo.httpHeader = httpHeader_;
    downloadRequest_ = std::make_shared<DownloadRequest>(dataSave_, realStatusCallback, requestInfo, true);
    if (downloadRequest_ == nullptr) {
        MEDIA_LOG_E("no enough memory downloadRequest_ is nullptr");
        return;
    }
    auto downloadDoneCallback = CreateDownloadDoneCallback(weakDownloader);
    downloadRequest_->SetRequestProtocolType(RequestProtocolType::HLS);
    downloadRequest_->SetDownloadDoneCb(downloadDoneCallback);
    downloadRequest_->SetIsIndexM3u8Request(true);
    downloadRequest_->SetRequestType(RequestType::HLS_PLAYLIST);
    if (downloader_ != nullptr) {
        downloader_->Download(downloadRequest_, -1);
        downloader_->Start();
    }
}

void PlayListDownloader::DoOpenNative(const std::string& url)
{
    std::string uri = url;
    FALSE_RETURN_MSG(ParseUriInfo(uri), "ParseUriInfo error.");
    size_ = size_ > MAX_FILE_SIZE ? 0 : size_;
    char* buf = new(std::nothrow) char[size_ + 1];
    FALSE_RETURN_MSG(buf != nullptr, "ParseUriInfo error, no memory.");

    auto ret = read(fd_, buf, size_);
    if (ret < 0) {
        MEDIA_LOG_E("Failed to read, errno " PUBLIC_LOG_D32, static_cast<int32_t>(errno));
        delete[] buf;
        return;
    }
    size_t validLen = static_cast<size_t>(ret);
    if (validLen > size_) {
        validLen = static_cast<size_t>(size_);
    }
    buf[validLen] = '\0';
    std::string m3u8(buf, validLen);
    MEDIA_LOG_I("Read success.");
    {
        std::lock_guard<std::mutex> lock(playListMutex_);
        playList_ = m3u8;
    }
    ParseManifest(m3u8);
    delete[] buf;
}

bool PlayListDownloader::ParseUriInfo(const std::string& uri)
{
    FdSource source;
    FALSE_RETURN_V_MSG_E(FdSource::Parse(uri, source), false, "Invalid fd source");
    fd_ = source.fd;
    offset_ = source.offset;
    size_ = static_cast<uint64_t>(source.size);
    size_ = size_ > MAX_FILE_SIZE ? 0 : size_;
    position_ = static_cast<uint64_t>(offset_);
    seekable_ = FileSystem::IsSeekable(fd_) ? Seekable::SEEKABLE : Seekable::UNSEEKABLE;
    if (seekable_ == Seekable::SEEKABLE) {
        return SeekTo(0);
    }
    return true;
}

bool PlayListDownloader::SeekTo(uint64_t offset)
{
    if (fd_ == -1) {
        return false;
    }
    uint64_t base = static_cast<uint64_t>(offset_);
    uint64_t target = 0;
    if (!SafeAdd(offset, base, target)) {
        MEDIA_LOG_E("seek offset " PUBLIC_LOG_U64 " + base " PUBLIC_LOG_U64 " overflow", offset, base);
        return false;
    }
    int32_t ret = lseek(fd_, static_cast<off_t>(target), SEEK_SET);
    if (ret == -1) {
        MEDIA_LOG_E("seek to " PUBLIC_LOG_U64 " failed due to " PUBLIC_LOG_S, target, strerror(errno));
        return false;
    }
    position_ = target;
    MEDIA_LOG_D("now seek to " PUBLIC_LOG_D32, ret);
    return true;
}

bool PlayListDownloader::GetPlayListDownloadStatus()
{
    return startedDownloadStatus_;
}

uint32_t PlayListDownloader::SaveData(uint8_t* data, uint32_t len, bool notBlock)
{
    if (data == nullptr || len == 0 || len > PLAYLIST_MAX_SIZE) {
        return 0;
    }
    // 限制 playList_ 累计总量，避免服务器持续下发导致内存无界增长
    {
        std::lock_guard<std::mutex> lock(playListMutex_);
        if (playList_.size() > PLAYLIST_MAX_SIZE || len > PLAYLIST_MAX_SIZE - playList_.size()) {
            MEDIA_LOG_E("playList_ exceeds max size, drop data, current " PUBLIC_LOG_ZU ", incoming " PUBLIC_LOG_U32,
                playList_.size(), len);
            return 0;
        }
        playList_.reserve(playList_.size() + len);
        playList_.append(reinterpret_cast<const char*>(data), len);
    }
    startedDownloadStatus_ = true;
    FALSE_RETURN_V_MSG_E(downloader_ != nullptr, 0, "downloader nullptr");
    auto currentRequest = downloader_->GetCurrentRequest();
    FALSE_RETURN_V_MSG_E(currentRequest != nullptr, 0, "current request nullptr");
    int64_t contentlen = currentRequest->GetFileContentLengthNoWait();
    std::string location;
    currentRequest->GetLocation(location);
    if (contentlen > MIN_PRE_PARSE_CONTENT_LEN) {
        PreParseManifest(location);
    }
    return len;
}

void PlayListDownloader::UpdateDownloadFinished(const std::string& url, const std::string& location)
{
    size_t playListLen = 0;
    {
        std::lock_guard<std::mutex> lock(playListMutex_);
        playListLen = playList_.length();
    }
    MEDIA_LOG_I("HLS PlayList Download done: %{public}zu", playListLen);
    ParseManifest(location);
    {
        std::lock_guard<std::mutex> lock(playListMutex_);
        playList_.clear();
    }
    retryStartTime_ = 0;
    if (isAppBackground_) {
        downloader_->Pause(true);
    }
}

void PlayListDownloader::OnDownloadStatus(DownloadStatus status, std::shared_ptr<Downloader>&,
                                          std::shared_ptr<DownloadRequest>& request)
{
    FALSE_RETURN(request != nullptr);

    // This should not be called normally
    MEDIA_LOG_D("Should not call this OnDownloadStatus, should call monitor.");
    if (request->GetClientError() != 0 || request->GetServerError() != 0) {
        MEDIA_LOG_E("OnDownloadStatus " PUBLIC_LOG_D32, status);
    }
}

void PlayListDownloader::SetStatusCallback(StatusCallbackFunc cb)
{
    statusCallback_ = cb;
}

void PlayListDownloader::ParseManifest(const std::string& location, bool isPreParse)
{
    MEDIA_LOG_E("Should not call this ParseManifest");
}

void PlayListDownloader::Resume()
{
    MEDIA_LOG_I("PlayListDownloader::Resume.");
    if (IsLive() && updateTask_ != nullptr) {
        MEDIA_LOG_I("updateTask_ Start.");
        updateTask_->Start();
    }
}

void PlayListDownloader::Pause(bool isAsync)
{
    MEDIA_LOG_I("PlayListDownloader::Pause.");
    if (updateTask_ == nullptr) {
        return;
    }
    if (IsLive()) {
        MEDIA_LOG_I("updateTask_ Pause.");
        if (isAsync) {
            updateTask_->PauseAsync();
        } else {
            updateTask_->Pause();
        }
    }
}

void PlayListDownloader::Close()
{
    if (IsLive()) {
        MEDIA_LOG_I("updateTask_ Close.");
        updateTask_->StopAsync();
    }
    Stop();
}

void PlayListDownloader::Stop()
{
    if (downloader_ != nullptr) {
        MEDIA_LOG_I("PlayListDownloader::Stop.");
        downloader_->Stop(true);
    }
}

void PlayListDownloader::Start()
{
    MEDIA_LOG_I("PlayListDownloader::Start.");
    if (downloader_ != nullptr) {
        downloader_->Start();
    }
}

void PlayListDownloader::Cancel()
{
    MEDIA_LOG_I("PlayListDownloader::Cancel.");
    if (downloader_ != nullptr) {
        downloader_->Cancel();
    }
    {
        std::lock_guard<std::mutex> lock(playListMutex_);
        playList_.clear();
    }
}

std::map<std::string, std::string> PlayListDownloader::GetHttpHeader()
{
    return httpHeader_;
}

void PlayListDownloader::SetCallback(const std::shared_ptr<Callback>& cb)
{
    eventCallback_ = cb;
}

void PlayListDownloader::SetInterruptState(bool isInterruptNeeded)
{
    isInterruptNeeded_ = isInterruptNeeded;
    if (downloader_ != nullptr) {
        downloader_->SetInterruptState(isInterruptNeeded);
    }
    InterruptM3U8Parse(isInterruptNeeded);
}

void PlayListDownloader::SetAppUid(int32_t appUid)
{
    if (downloader_) {
        downloader_->SetAppUid(appUid);
    }
}

void PlayListDownloader::StopBufferring(bool isAppBackground)
{
    MEDIA_LOG_I("PlayListDownloader::StopBufferring.");
    if (downloader_ == nullptr) {
        MEDIA_LOG_E("PlayListDownloader:StopBufferring error.");
        return;
    }
    isAppBackground_ = isAppBackground;
    downloader_->SetAppState(isAppBackground);
    downloader_->StopBufferring();
}

AesDecryptorManager::AesDecryptorManager()
{
}

AesDecryptorManager::~AesDecryptorManager()
{
    std::unique_lock<std::shared_mutex> lock(aesDecryptorsMapMutex_);
    aesDecryptorsMap_.clear();
}

std::shared_ptr<AesDecryptor> AesDecryptorManager::GetAesDecryptorByKeyIndex(uint64_t keyIndex)
{
    std::shared_lock<std::shared_mutex> lock(aesDecryptorsMapMutex_);
    auto it = aesDecryptorsMap_.find(keyIndex);
    return (it != aesDecryptorsMap_.end()) ? it->second : nullptr;
}

void AesDecryptorManager::CreateAesDecryptorByKeyInfos(const std::unordered_map<uint64_t, KeyInfo>& keyInfos)
{
    std::unique_lock<std::shared_mutex> lock(aesDecryptorsMapMutex_);
    for (const auto& [index, keyInfo] : keyInfos) {
        if (aesDecryptorsMap_.find(index) != aesDecryptorsMap_.end()) {
            continue;
        }
        if (keyInfo.keyLen_ == 0) {
            hasExplicitIvMap_[index] = keyInfo.hasExplicitIv_;
            continue;
        }
        std::shared_ptr<AesDecryptor> tempAesDecryptor = std::make_shared<AesDecryptor>();
        tempAesDecryptor->OnSourceKeyChange(keyInfo.key_, keyInfo.keyLen_, keyInfo.iv_);
        aesDecryptorsMap_[index] = tempAesDecryptor;
        hasExplicitIvMap_[index] = keyInfo.hasExplicitIv_;
    }
}

void AesDecryptorManager::CreateOneAesDecryptor(const KeyInfo& keyInfo)
{
    std::shared_ptr<AesDecryptor> tempAesDecryptor = std::make_shared<AesDecryptor>();
    tempAesDecryptor->OnSourceKeyChange(keyInfo.key_, keyInfo.keyLen_, keyInfo.iv_);
    std::unique_lock<std::shared_mutex> lock(aesDecryptorsMapMutex_);
    aesDecryptorsMap_[keyInfo.index_] = tempAesDecryptor;
    hasExplicitIvMap_[keyInfo.index_] = keyInfo.hasExplicitIv_;
}

bool AesDecryptorManager::HasExplicitIv(uint64_t keyIndex)
{
    std::shared_lock<std::shared_mutex> lock(aesDecryptorsMapMutex_);
    auto it = hasExplicitIvMap_.find(keyIndex);
    return (it != hasExplicitIvMap_.end()) ? it->second : false;
}
}
}
}
}
