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
#define HST_LOG_TAG "SecondaryBuffer"

#include "http/secondary_buffer.h"
#include "common/log.h"
#include "network/network_typs.h"
#include "utils/string_utils.h"
#include "osal/utils/util.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {
namespace {
constexpr uint32_t SAVE_DATA_LOG_FREQUENCY = 50;
constexpr int32_t MAX_RETRY_TIMES = 4;
constexpr int32_t RETRY_BASE_DELAY_MS = 1000; // 1s, 2s, 4s, 8s
constexpr int32_t THRASHING_WINDOW_MS = 5000;    // 5 秒窗口
constexpr int32_t THRASHING_THRESHOLD = 10;      // 5 秒内 ChangeDownloadPos 超过 10 次判定为交织 thrashing
}

SecondaryBuffer::SecondaryBuffer()
{
    steadyClock_.Reset();
}

SecondaryBuffer::~SecondaryBuffer()
{
    Close(false);
}

bool SecondaryBuffer::Init(uint64_t totalBuffSize, uint32_t chunkSize)
{
    totalBuffSize_ = totalBuffSize;
    cacheBuffer_ = std::make_shared<CacheMediaChunkBufferImpl>();
    bool ok = cacheBuffer_->Init(totalBuffSize, chunkSize);
    MEDIA_LOG_I("SecondaryBuffer Init, totalBuffSize=%{public}" PRIu64 ", chunkSize=%{public}u, ok=%{public}d",
        totalBuffSize, chunkSize, ok);
    return ok;
}

bool SecondaryBuffer::Open(const std::string& url, const std::map<std::string, std::string>& httpHeader,
    int64_t startOffset, StatusCallbackFunc parentStatusCallback)
{
    MEDIA_LOG_I("SecondaryBuffer Open, url=%{public}s, startOffset=%{public}" PRId64,
        StringUtil::MaskUrl(url).c_str(), startOffset);
    if (cacheBuffer_ == nullptr) {
        MEDIA_LOG_E("SecondaryBuffer cacheBuffer_ is null, Init not called");
        return false;
    }
    isDownloadFinish_.store(false);
    isInterrupt_.store(false);
    isTerminalError_.store(false);
    (void)parentStatusCallback;

    downloadRequest_ = CreateDownloadRequest(url, httpHeader);
    downloader_ = std::make_shared<Downloader>("http_secondary");
    downloader_->Init();
    isServerAcceptRange_.store(true);

    // 设置下载范围：从 startOffset 开始下载 totalBuffSize_ 字节
    // endPos 是 inclusive 的（Downloader 中 remaining = endPos_ - startPos_ + 1）
    int64_t endPos = startOffset + static_cast<int64_t>(totalBuffSize_) - 1;
    downloadRequest_->SetRangePos(startOffset, endPos);
    writeOffset_.store(static_cast<uint64_t>(startOffset));
    downloadStartOffset_.store(static_cast<uint64_t>(startOffset));
    downloadEndOffset_.store(static_cast<uint64_t>(startOffset) + totalBuffSize_);
    MEDIA_LOG_I("SecondaryBuffer Open, SetRangePos startOffset=%{public}" PRId64 ", endPos=%{public}" PRId64
        ", downloadSize=%{public}" PRIu64, startOffset, endPos, totalBuffSize_);

    downloader_->Download(downloadRequest_, -1);
    downloader_->Start();
    MEDIA_LOG_I("SecondaryBuffer Open, download started");
    return true;
}

std::shared_ptr<DownloadRequest> SecondaryBuffer::CreateDownloadRequest(const std::string& url,
    const std::map<std::string, std::string>& httpHeader)
{
    auto weakThis = weak_from_this();
    auto saveData = [weakThis] (uint8_t*&& data, uint32_t&& len, bool&& notBlock) -> uint32_t {
        auto self = weakThis.lock();
        FALSE_RETURN_V_MSG(self != nullptr, 0u, "SecondaryBuffer saveData, already destructed.");
        return self->SaveData(std::forward<decltype(data)>(data), std::forward<decltype(len)>(len),
            std::forward<decltype(notBlock)>(notBlock));
    };

    auto realStatusCallback = [weakThis] (DownloadStatus&& status,
        std::shared_ptr<Downloader>& downloader, std::shared_ptr<DownloadRequest>& request) {
        auto self = weakThis.lock();
        FALSE_RETURN_MSG(self != nullptr, "SecondaryBuffer statusCb, already destructed.");
        if (status == DownloadStatus::PARTTAL_DOWNLOAD) {
            self->HandleNetworkError();
        }
    };

    RequestInfo requestInfo;
    requestInfo.url = url;
    requestInfo.httpHeader = httpHeader;
    auto downloadRequest = std::make_shared<DownloadRequest>(saveData, realStatusCallback, requestInfo);
    downloadRequest->SetDownloadDoneCb(
        [weakThis] (const std::string& url, const std::string& location) {
            auto self = weakThis.lock();
            FALSE_RETURN_MSG(self != nullptr, "SecondaryBuffer downloadDoneCb, already destructed.");
            self->isDownloadFinish_.store(true);
            (void)url;
            (void)location;
        });
    downloadRequest->SetRequestType(RequestType::HTTP_MEDIA_DATA);
    return downloadRequest;
}

bool SecondaryBuffer::WaitForPrefill(uint64_t minBytes, uint32_t timeoutMs)
{
    uint64_t startOff = downloadStartOffset_.load();
    int64_t startTime = static_cast<int64_t>(steadyClock_.ElapsedMilliseconds());
    while (true) {
        if (isInterruptNeeded_.load() || isInterrupt_.load()) {
            MEDIA_LOG_W("SecondaryBuffer WaitForPrefill interrupted, downloaded=%{public}" PRIu64
                " bytes, minBytes=%{public}" PRIu64, writeOffset_.load() - startOff, minBytes);
            return false;
        }
        uint64_t downloaded = writeOffset_.load() - startOff;
        if (downloaded >= minBytes) {
            MEDIA_LOG_I("SecondaryBuffer WaitForPrefill ok, downloaded=%{public}" PRIu64
                " bytes in %{public}" PRId64 "ms", downloaded,
                static_cast<int64_t>(steadyClock_.ElapsedMilliseconds()) - startTime);
            return true;
        }
        if (isDownloadFinish_.load()) {
            MEDIA_LOG_I("SecondaryBuffer WaitForPrefill, download finished, downloaded=%{public}" PRIu64, downloaded);
            return downloaded > 0;
        }
        int64_t elapsed = static_cast<int64_t>(steadyClock_.ElapsedMilliseconds()) - startTime;
        if (elapsed >= static_cast<int64_t>(timeoutMs)) {
            MEDIA_LOG_W("SecondaryBuffer WaitForPrefill timeout, downloaded=%{public}" PRIu64
                " bytes in %{public}" PRId64 "ms", downloaded, elapsed);
            return downloaded > 0;
        }
        // Enable 阶段尚无读线程，挂起的网络重试必须由此轮询驱动，
        // 否则副下载器首次请求失败后重试永远不执行，prefill 必然 0 字节超时。
        ProcessPendingRetry();
        OSAL::SleepFor(10); /* 10ms poll interval */
    }
}

void SecondaryBuffer::Pause()
{
    isInterrupt_.store(true);
    if (downloader_) {
        downloader_->Pause();
    }
}

void SecondaryBuffer::Resume()
{
    isInterrupt_.store(false);
    if (downloader_) {
        downloader_->Resume();
    }
}

void SecondaryBuffer::Close(bool isAsync)
{
    isInterrupt_.store(true);
    if (downloader_) {
        downloader_->Stop(isAsync);
    }
    if (downloadRequest_) {
        downloadRequest_->Close();
    }
}

void SecondaryBuffer::SetInterruptState(bool isInterruptNeeded)
{
    isInterruptNeeded_.store(isInterruptNeeded);
    if (downloader_) {
        downloader_->SetInterruptState(isInterruptNeeded);
    }
}

uint32_t SecondaryBuffer::SaveData(uint8_t* data, uint32_t len, bool notBlock)
{
    if (notBlock) {
        return len;
    }
    if (ShouldDropDataDuringSeek()) {
        return 0;
    }
    if (cacheBuffer_ == nullptr || isInterruptNeeded_.load() || isInterrupt_.load()) {
        return 0;
    }

    // 数据到达，重置重试计数
    retryCount_.store(0);
    isRetrying_.store(false);

    // 下载量 = 缓存区大小，永远不会写满，直接写入即可
    size_t hasWriteSize = 0;
    while (hasWriteSize < len && !isInterruptNeeded_.load() && !isInterrupt_.load()) {
        if (ShouldDropDataDuringSeek()) {
            return 0;
        }
        uint64_t currentOffset = writeOffset_.load();
        size_t res = cacheBuffer_->Write(data + hasWriteSize, currentOffset, len - hasWriteSize);
        writeOffset_.store(currentOffset + res);
        hasWriteSize += res;
        MEDIA_LOGI_LIMIT(SAVE_DATA_LOG_FREQUENCY, "SecondaryBuffer SaveData writeOffset %{public}" PRIu64
            " res %{public}zu hasWriteSize %{public}zu len %{public}u", writeOffset_.load(), res, hasWriteSize, len);
        if (res == 0 && hasWriteSize < len) {
            // 理论上不会发生（下载量 = 缓存区大小），但防御性处理
            MEDIA_LOG_W("SecondaryBuffer SaveData, write returned 0, unexpected. writeOffset=%{public}" PRIu64,
                writeOffset_.load());
            break;
        }
    }
    if (isInterruptNeeded_.load() || isInterrupt_.load()) {
        MEDIA_LOG_W("SecondaryBuffer SaveData, interrupted, returning 0");
        return 0;
    }
    return len;
}

bool SecondaryBuffer::ShouldDropDataDuringSeek() const
{
    return isNeedClean_.load() || isNeedDropData_.load() || isHitSeeking_.load();
}

void SecondaryBuffer::HandleNetworkError()
{
    if (isChangingDownloadPos_.load()) {
        MEDIA_LOG_I("SecondaryBuffer HandleNetworkError, ChangeDownloadPos in progress, skip");
        return;
    }
    if (isRetrying_.load()) {
        MEDIA_LOG_D("SecondaryBuffer HandleNetworkError, already retrying, skip");
        return;
    }
    if (isInterrupt_.load() || isInterruptNeeded_.load() || isDownloadFinish_.load()) {
        return;
    }
    int32_t count = retryCount_.fetch_add(1) + 1;
    if (count > MAX_RETRY_TIMES) {
        MEDIA_LOG_E("SecondaryBuffer HandleNetworkError, max retry times reached, count=%{public}d", count);
        isTerminalError_.store(true);
        return;
    }
    int32_t delayMs = RETRY_BASE_DELAY_MS << (count - 1); // 1s, 2s, 4s, 8s
    // 先写 offset/deadline，最后以 release 发布 isRetrying_；读线程 ProcessPendingRetry 以 acquire
    // 读该标志后才消费这两个值。否则读线程可能在置位后、两值写入前进入，读到旧 offset
    // （初值 0 或上次值）→ RetryDownload 按错误位置 SetRangePos/Seek，而 SaveData 仍按
    // writeOffset_ 写入 → 数据与偏移错位，且退避被旧 deadline 跳过。
    pendingRetryOffset_.store(writeOffset_.load(), std::memory_order_relaxed);
    retryDeadlineMs_.store(static_cast<int64_t>(steadyClock_.ElapsedMilliseconds()) + delayMs,
        std::memory_order_relaxed);
    isRetrying_.store(true, std::memory_order_release);
    MEDIA_LOG_W("SecondaryBuffer HandleNetworkError, retry=%{public}d delay=%{public}dms writeOffset=%{public}" PRIu64,
        count, delayMs, writeOffset_.load());
    // 只置位，不在本线程执行重试：本函数在网络回调线程中执行，
    // 重试动作 RetryDownload 的 Seek/Resume 需要获取 operatorMutex_，
    // 而下载任务循环 HttpDownloadLoop 全程持有 operatorMutex_ 且在锁内等待请求完成，
    // 请求完成的收尾又依赖本回调返回——回调线程内抢 operatorMutex_ 构成环形等待（死锁）。
    // 真正的重试由读线程通过 ProcessPendingRetry 在退避到点后驱动。
}

void SecondaryBuffer::ProcessPendingRetry()
{
    if (!isRetrying_.load(std::memory_order_acquire) || isTerminalError_.load()) {
        return;
    }
    int64_t now = static_cast<int64_t>(steadyClock_.ElapsedMilliseconds());
    if (now < retryDeadlineMs_.load()) {
        return; // 退避未到点
    }
    // CAS 抢占本次重试：同一时刻只允许一个线程执行 RetryDownload（读线程与 WaitForPrefill
    // 可能并发调用）。抢占即清除挂起标志，RetryDownload 结束时不再清标志——否则会丢弃
    // 执行期间新发布的挂起重试（SaveData 复位标志后新错误可再次置位）。
    bool expected = true;
    if (!isRetrying_.compare_exchange_strong(expected, false)) {
        return;
    }
    RetryDownload(pendingRetryOffset_.load());
}

void SecondaryBuffer::RetryDownload(uint64_t resumeOffset)
{
    // 从 writeOffset 断点续传：保持相同的 endPos 限制。
    // 仅可由读线程（ProcessPendingRetry/WaitForPrefill）调用，禁止在网络回调线程执行。
    if (!downloader_ || !downloadRequest_) {
        // 防御分支：挂起标志已由 ProcessPendingRetry 的 CAS 抢占清除，此处直接返回即可。
        MEDIA_LOG_E("SecondaryBuffer RetryDownload, downloader or request is null");
        return;
    }
    isNeedDropData_.store(true);
    isHitSeeking_.store(true);
    // 异步暂停：HandleNetworkError 在下载回调线程中执行，
    // 同步 Pause(false) 会调用 WaitLoopPause 等待下载循环停止，但下载循环正在执行此回调 → 自死锁。
    downloader_->Pause(true);
    int64_t endPos = static_cast<int64_t>(downloadEndOffset_.load()) - 1;
    // clamp 到文件末尾，避免超出文件大小导致 416 错误
    int64_t fileLen = downloadRequest_->GetFileContentLengthNoWait();
    if (fileLen > 0 && endPos >= fileLen) {
        endPos = fileLen - 1;
        MEDIA_LOG_I("SecondaryBuffer HandleNetworkError, clamped endPos to fileLen=%{public}" PRId64, fileLen);
    }
    downloadRequest_->SetRangePos(static_cast<int64_t>(resumeOffset), endPos);
    // 重试是一个新请求，必须 reset 响应头状态（对齐 HandleResponseCb 首请求超界分支 :905-913 的先例）：
    // - HandleContentRange(:1332) 仅在 fileContentLen==0 时接受新值，不 reset 则重试响应的
    //   Content-Range 永远无法恢复 fileContentLen，后续窗口 endPos 无法 clamp → 416 循环；
    // - isHeaderUpdated_=true 会让 RxHeaderData(:1433)/UpdateHeaderInfo(:1039) 早退，
    //   重试响应头（含 302 Location）整体被丢弃，SaveHeader 不再调用。
    // reset 后 Seek/Resume 传 waitHeaderUpdated=false（NoWait 版），避免锁内 WaitHeaderUpdated
    // 空转 6000×5ms=30s；Seek 内 GetRangeLength 回退分支保证 requestSize_ 仍为正。
    downloadRequest_->ResetHeaderState();
    downloader_->Seek(static_cast<int64_t>(resumeOffset), false);
    isNeedDropData_.store(false);
    isHitSeeking_.store(false);
    if (isChangingDownloadPos_.load() || isInterrupt_.load()) {
        MEDIA_LOG_I("SecondaryBuffer HandleNetworkError, aborted during backoff");
        return;
    }
    downloader_->Resume(false);
    MEDIA_LOG_I("SecondaryBuffer HandleNetworkError, retry resumed from offset=%{public}" PRIu64, resumeOffset);
}

void SecondaryBuffer::DetectThrashing()
{
    // 交织访问检测：短时间内频繁 ChangeDownloadPos 说明 zig-zag 跨度超过 2MB 窗口，
    // 缓存反复清空无法命中。标记 thrashing 后由 DualBufferController 禁用双缓冲区。
    if (isThrashing_.load()) {
        return;
    }
    int64_t nowMs = static_cast<int64_t>(steadyClock_.ElapsedMilliseconds());
    int64_t firstTime = firstChangePosTimeMs_.load();
    if (firstTime == 0 || nowMs - firstTime > THRASHING_WINDOW_MS) {
        firstChangePosTimeMs_.store(nowMs);
        changePosCount_.store(1);
        return;
    }
    int32_t count = changePosCount_.fetch_add(1) + 1;
    if (count >= THRASHING_THRESHOLD) {
        isThrashing_.store(true);
        MEDIA_LOG_W("SecondaryBuffer DetectThrashing, thrashing detected, count=%{public}d"
            " in %{public}" PRId64 "ms, dual buffer will be disabled", count, nowMs - firstTime);
    }
}

bool SecondaryBuffer::ChangeDownloadPos(uint64_t offset)
{
    MEDIA_LOG_I("SecondaryBuffer ChangeDownloadPos Begin, offset=%{public}" PRIu64, offset);
    DetectThrashing();
    if (!downloader_ || !downloadRequest_) {
        MEDIA_LOG_E("SecondaryBuffer ChangeDownloadPos, downloader_ or request_ is null");
        return false;
    }
    isNeedClean_.store(true);
    isChangingDownloadPos_.store(true);
    isNeedDropData_.store(true);
    isHitSeeking_.store(true);
    isDownloadFinish_.store(false);
    // 异步暂停：同步 Pause(false) 会调用 WaitLoopPause 等待下载循环停止，
    // 但下载循环正在 curl_easy_perform 中阻塞在网络 I/O 上，持有 operatorMutex_ 不释放，
    // 而 Close(false) 也需要获取 mutex_ → 死锁。
    // 异步 Pause(true) 只设置 closeRequested_=true 和 CURLOPT_TIMEOUT_MS=1，
    // curl 会在 1ms 后超时退出，下载循环随后释放锁并停止。
    // 期间 isNeedDropData_/isHitSeeking_ 标志确保旧数据被丢弃。
    downloader_->Pause(true);
    // 清空缓存：新 offset 与旧数据不连续
    if (cacheBuffer_ != nullptr) {
        cacheBuffer_->Clear();
        MEDIA_LOG_I("SecondaryBuffer ChangeDownloadPos, cacheBuffer cleared for new download pos");
    }
    retryCount_.store(0);
    isRetrying_.store(false);
    isTerminalError_.store(false);
    // 设置新的下载范围：从 offset 开始下载 totalBuffSize_ 字节
    // clamp 到文件末尾，避免超出文件大小导致 416 错误
    int64_t endPos = static_cast<int64_t>(offset + totalBuffSize_) - 1;
    int64_t fileLen = downloadRequest_->GetFileContentLengthNoWait();
    if (fileLen > 0 && endPos >= fileLen) {
        endPos = fileLen - 1;
        MEDIA_LOG_I("SecondaryBuffer ChangeDownloadPos, clamped endPos to fileLen=%{public}" PRId64, fileLen);
    }
    downloadRequest_->SetRangePos(static_cast<int64_t>(offset), endPos);
    downloader_->Seek(static_cast<int64_t>(offset));
    writeOffset_.store(offset);
    downloadStartOffset_.store(offset);
    downloadEndOffset_.store(offset + totalBuffSize_);
    downloadRequest_->isHeaderUpdated_.store(true);
    isNeedClean_.store(false);
    isNeedDropData_.store(false);
    isHitSeeking_.store(false);
    isChangingDownloadPos_.store(false);
    downloader_->Resume();
    MEDIA_LOG_I("SecondaryBuffer ChangeDownloadPos End, offset=%{public}" PRIu64
        ", endPos=%{public}" PRId64 ", downloadSize=%{public}" PRIu64, offset, endPos, totalBuffSize_);
    return true;
}

size_t SecondaryBuffer::Read(void* buff, uint64_t offset, size_t readSize)
{
    if (cacheBuffer_ == nullptr) {
        return 0;
    }
    size_t remain = cacheBuffer_->GetBufferSize(offset);
    if (remain == 0) {
        MEDIA_LOG_D("SecondaryBuffer Read, no data at offset=%{public}" PRIu64, offset);
        return 0;
    }
    size_t toRead = std::min(static_cast<size_t>(remain), readSize);
    size_t realRead = cacheBuffer_->Read(buff, offset, toRead);
    readOffset_.store(offset + realRead);
    // 新设计：不在此处回收已读数据。
    // 下载量 = 缓存区大小 (2MB)，缓冲区永远不会写满，无需滑动窗口回收。
    // 保留全部 2MB 数据供非交织流 zig-zag seek 反复命中。
    // 当 ChangeDownloadPos 切换到新 2MB 范围时，cacheBuffer_->Clear() 会整体清空。
    MEDIA_LOG_I("SecondaryBuffer Read, offset=%{public}" PRIu64 ", readSize=%{public}zu, realRead=%{public}zu",
        offset, readSize, realRead);
    return realRead;
}

bool SecondaryBuffer::HasDataAt(uint64_t offset)
{
    if (cacheBuffer_ == nullptr) {
        return false;
    }
    return cacheBuffer_->GetBufferSize(offset) > 0;
}

bool SecondaryBuffer::IsInRange(uint64_t offset) const
{
    uint64_t startOff = downloadStartOffset_.load();
    uint64_t endOff = downloadEndOffset_.load();
    return offset >= startOff && offset < endOff;
}

void SecondaryBuffer::SeekToPos(int64_t offset)
{
    MEDIA_LOG_I("SecondaryBuffer SeekToPos, offset=%{public}" PRId64, offset);
    readOffset_.store(static_cast<uint64_t>(offset));
    if (cacheBuffer_ == nullptr) {
        MEDIA_LOG_W("SecondaryBuffer SeekToPos, cacheBuffer_ is null");
        return;
    }
    // cache hit：数据已在缓存中
    if (cacheBuffer_->GetBufferSize(static_cast<uint64_t>(offset)) > 0) {
        cacheBuffer_->Seek(static_cast<uint64_t>(offset));
        MEDIA_LOG_I("SecondaryBuffer SeekToPos, cache hit");
        return;
    }
    // 数据不在缓存中，但在当前下载范围内且尚未下载到 → 等待数据到达
    // （Downloader 会按顺序下载到此 offset）
    if (IsInRange(static_cast<uint64_t>(offset)) && !isDownloadFinish_.load()) {
        MEDIA_LOG_I("SecondaryBuffer SeekToPos, within download range, waiting for data, "
            "offset=%{public}" PRId64 ", range=[%{public}" PRIu64 ", %{public}" PRIu64 ")",
            offset, downloadStartOffset_.load(), downloadEndOffset_.load());
        return;
    }
    // 不在当前 2MB 范围内，或已下载完成但数据已被回收 → 重新下载
    MEDIA_LOG_I("SecondaryBuffer SeekToPos, cache miss, out of range, triggering ChangeDownloadPos, "
        "offset=%{public}" PRId64 ", range=[%{public}" PRIu64 ", %{public}" PRIu64 ")",
        offset, downloadStartOffset_.load(), downloadEndOffset_.load());
    ChangeDownloadPos(static_cast<uint64_t>(offset));
}

uint64_t SecondaryBuffer::GetBufferSize()
{
    if (cacheBuffer_ == nullptr) {
        return 0;
    }
    return cacheBuffer_->GetBufferSize(readOffset_.load());
}

void SecondaryBuffer::ForceReDownload(uint64_t offset)
{
    MEDIA_LOG_I("SecondaryBuffer ForceReDownload, offset=%{public}" PRIu64
        ", writeOffset=%{public}" PRIu64 ", downloadStart=%{public}" PRIu64,
        offset, writeOffset_.load(), downloadStartOffset_.load());
    ChangeDownloadPos(offset);
}

bool SecondaryBuffer::CanServe(uint64_t offset) const
{
    // 副缓冲区能服务此 offset 的情况：
    // 1. 已有数据（HasDataAt）
    // 2. 在当前下载范围内且尚未下载完成（数据即将到达）
    if (cacheBuffer_ != nullptr && cacheBuffer_->GetBufferSize(offset) > 0) {
        return true;
    }
    if (IsInRange(offset) && !isDownloadFinish_.load()) {
        return true;
    }
    return false;
}

} // namespace HttpPlugin
} // namespace Plugins
} // namespace Media
} // namespace OHOS
