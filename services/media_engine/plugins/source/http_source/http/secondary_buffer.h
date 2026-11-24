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

#ifndef HISTREAMER_SECONDARY_BUFFER_H
#define HISTREAMER_SECONDARY_BUFFER_H

#include <string>
#include <map>
#include <memory>
#include <atomic>
#include "download/downloader.h"
#include "utils/media_cached_buffer.h"
#include "osal/task/mutex.h"
#include "osal/task/condition_variable.h"
#include "osal/utils/steady_clock.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {

/**
 * 副缓冲区：按需下载固定大小数据的独立缓冲区。
 * 拥有独立的 CacheMediaChunkBufferImpl + Downloader + DownloadRequest，与主缓冲区完全隔离。
 *
 * 简化模型：
 * - 从指定 offset 下载 totalBuffSize (2MB) 数据，下完即停。
 * - 2MB 内的 seek 命中缓存直接读，保留全部 2MB 数据供 zig-zag 反复命中。
 * - seek 落在 2MB 之外时，清空缓存从新 offset 重新下载 2MB。
 * - 下载量 = 缓存区大小，永远不会写满，不需要 canWrite_ 阻塞逻辑。
 * - 不在 Read 中回收已读数据，仅在 ChangeDownloadPos 时整体清空。
 */
class SecondaryBuffer : public std::enable_shared_from_this<SecondaryBuffer> {
public:
    SecondaryBuffer();
    ~SecondaryBuffer();

    bool Init(uint64_t totalBuffSize, uint32_t chunkSize);
    bool Open(const std::string& url, const std::map<std::string, std::string>& httpHeader,
              int64_t startOffset, StatusCallbackFunc parentStatusCallback);
    void Pause();
    void Resume();
    void Close(bool isAsync);
    void SetInterruptState(bool isInterruptNeeded);
    size_t Read(void* buff, uint64_t offset, size_t readSize);
    bool HasDataAt(uint64_t offset);
    void SeekToPos(int64_t offset);
    uint64_t GetBufferSize();
    void ForceReDownload(uint64_t offset);
    bool CanServe(uint64_t offset) const;
    bool WaitForPrefill(uint64_t minBytes, uint32_t timeoutMs);
    // 驱动挂起的网络重试（退避到点后执行）。HandleNetworkError 只在网络回调线程置位，
    // 真正的重试动作（Seek/Resume 需获取 operatorMutex_）必须由读线程在此执行，见 RetryDownload 注释。
    void ProcessPendingRetry();
    bool IsDownloadFinished() const { return isDownloadFinish_.load(); }
    uint64_t GetDownloadEndOffset() const { return downloadEndOffset_.load(); }
    bool IsThrashing() const { return isThrashing_.load(); }
    // 副链路自身重试超限：由 DualBufferController 降级为单缓冲区，不影响主下载链路
    bool IsTerminalError() const { return isTerminalError_.load(); }
    uint64_t GetDownloadedBytes() const { return writeOffset_.load() - downloadStartOffset_.load(); }

private:
    uint32_t SaveData(uint8_t* data, uint32_t len, bool notBlock);
    bool ChangeDownloadPos(uint64_t offset);
    bool ShouldDropDataDuringSeek() const;
    void HandleNetworkError();
    void RetryDownload(uint64_t resumeOffset);
    void DetectThrashing();
    bool IsInRange(uint64_t offset) const;
    std::shared_ptr<DownloadRequest> CreateDownloadRequest(const std::string& url,
        const std::map<std::string, std::string>& httpHeader);

    std::shared_ptr<CacheMediaChunkBufferImpl> cacheBuffer_;
    std::shared_ptr<Downloader> downloader_;
    std::shared_ptr<DownloadRequest> downloadRequest_;
    std::atomic<uint64_t> readOffset_ {0};
    std::atomic<uint64_t> writeOffset_ {0};
    std::atomic<uint64_t> downloadStartOffset_ {0}; // 当前下载请求的起始 offset
    std::atomic<uint64_t> downloadEndOffset_ {0};   // 当前下载请求的结束 offset (exclusive)
    std::atomic<bool> isNeedClean_ {false};
    std::atomic<bool> isHitSeeking_ {false};
    std::atomic<bool> isNeedDropData_ {false};
    std::atomic<bool> isInterruptNeeded_ {false};
    std::atomic<bool> isDownloadFinish_ {false};
    std::atomic<bool> isServerAcceptRange_ {false};
    std::atomic<bool> isInterrupt_ {false};
    // 网络重试
    std::atomic<int32_t> retryCount_ {0};
    // 挂起重试标志：true=有到期待执行的退避重试（pendingRetryOffset_/retryDeadlineMs_ 已发布）。
    // ProcessPendingRetry 以 CAS(true→false) 抢占执行，执行期间为 false，执行结束不再清标志。
    std::atomic<bool> isRetrying_ {false};
    std::atomic<uint64_t> pendingRetryOffset_ {0}; // 挂起重试的续传 offset
    std::atomic<int64_t> retryDeadlineMs_ {0};     // 挂起重试的退避截止时间（steadyClock 毫秒）
    std::atomic<bool> isChangingDownloadPos_ {false};
    std::atomic<bool> isThrashing_ {false};       // 交织访问导致频繁 ChangeDownloadPos
    std::atomic<bool> isTerminalError_ {false};   // 副链路重试超限，需降级为单缓冲区
    std::atomic<int64_t> firstChangePosTimeMs_ {0}; // 窗口内首次 ChangeDownloadPos 时间
    std::atomic<int32_t> changePosCount_ {0};       // 窗口内 ChangeDownloadPos 次数
    Mutex mutex_;
    SteadyClock steadyClock_;
    uint64_t totalBuffSize_ {0};
};

} // namespace HttpPlugin
} // namespace Plugins
} // namespace Media
} // namespace OHOS

#endif // HISTREAMER_SECONDARY_BUFFER_H
