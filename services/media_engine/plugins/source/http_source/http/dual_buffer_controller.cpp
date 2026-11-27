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
#define HST_LOG_TAG "DualBufferController"

#include "http/dual_buffer_controller.h"
#include "http/http_media_downloader.h"
#include "common/media_core.h"
#include "avcodec_trace.h"
#include "osal/utils/util.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {
namespace {
constexpr int64_t SECONDARY_IDLE_THRESHOLD_MS = 10000; // 10 秒空闲回收
constexpr uint64_t SECONDARY_BUFFER_SIZE = 2 * 1024 * 1024; // 2MB
constexpr uint32_t SECONDARY_CHUNK_SIZE = 16 * 1024;  // 16KB
constexpr int32_t SAVE_DATA_LOG_FREQUENCY = 50;
constexpr uint64_t MAIN_DOWNLOAD_AHEAD_THRESHOLD = 512 * 1024; // 512KB
constexpr uint64_t SECONDARY_PREFILL_SIZE = 64 * 1024; // 64KB
constexpr uint32_t SECONDARY_PREFILL_TIMEOUT_MS = 2000; // 2 秒
constexpr uint64_t FILE_TAIL_SKIP_RATIO = 20;
constexpr uint32_t DUAL_BUFFER_WAIT_POLL_MS = 5;      // 轮询间隔 5ms
constexpr uint32_t DUAL_BUFFER_WAIT_TIMEOUT_MS = 500;  // 等待数据到达最多 500ms
constexpr uint64_t MAIN_CACHE_CLEAR_THRESHOLD = 2 * 1024 * 1024; // 2MB 主缓冲区清理阈值
constexpr uint32_t MAIN_AREA_MISS_MAX_RETRY = 3; // HandleMainAreaMiss 最大重试次数
}

DualBufferController::DualBufferController(HttpMediaDownloader* owner) : owner_(owner) {}

DualBufferController::~DualBufferController()
{
    if (secondaryBuffer_) {
        secondaryBuffer_->Close(true);
        secondaryBuffer_.reset();
    }
}

void DualBufferController::SetUrlAndHeader(const std::string& url,
    const std::map<std::string, std::string>& header)
{
    url_ = url;
    httpHeader_ = header;
}

void DualBufferController::OnInternalSeekMiss(int64_t offset)
{
    if (isDualBufferMode_.load()) {
        return;
    }
    uint64_t writeOff = owner_->writeOffset_.load();
    if (offset >= static_cast<int64_t>(writeOff)) {
        size_t bufferSize = owner_->totalBufferSize_;
        if (bufferSize > 0 && static_cast<uint64_t>(offset) - writeOff < bufferSize) {
            MEDIA_LOG_I("HTTP OnInternalSeekMiss, forward seek offset=%{public}" PRId64
                " within bufferSize=%{public}zu of writeOffset=%{public}" PRIu64 ", wait for main buffer",
                offset, bufferSize, writeOff);
            return;
        }
        // 大跨度前进 seek（超出 bufferSize）：demuxer 跳到新文件区域顺序读取，
        // 不是非交织回跳。让主缓冲区重定向到新位置，不启用副缓冲区。
        // 典型场景：交织区（音频视频交替排列，顺序读取无回跳）。
        MEDIA_LOG_I("HTTP OnInternalSeekMiss, forward seek offset=%{public}" PRId64
            " beyond bufferSize=%{public}zu of writeOffset=%{public}" PRIu64
            ", let main buffer redirect", offset, bufferSize, writeOff);
        return;
    }
    // 应用提供了 MediaSourceLoader 时，主下载器经 AppClient 走 App 的数据通道（可能是本地 fd 或
    // App 自管网络），而副下载器始终是直连 URL 的独立连接，二者通道不一致：直连可能 DNS 失败或
    // 无响应，prefill 必然超时并固定阻塞起播 2s/次。此场景不启用副缓冲区，由主下载器
    // ChangeDownloadPos 处理回跳。
    if (owner_->HasAppSourceLoader()) {
        MEDIA_LOG_I("HTTP OnInternalSeekMiss, app source loader in use, skip dual buffer, offset=%{public}" PRId64,
            offset);
        return;
    }
    // backward seek：回跳到主缓冲区已下载位置之前 → 非交织回跳，启用副缓冲区
    size_t fileLength = owner_->GetContentLength();
    if (fileLength > 0 && static_cast<uint64_t>(offset) >= fileLength - fileLength / FILE_TAIL_SKIP_RATIO) {
        MEDIA_LOG_I("HTTP OnInternalSeekMiss, offset=%{public}" PRId64 " near file tail (fileLength=%{public}zu),"
            " skip dual buffer, let main downloader handle", offset, fileLength);
        return;
    }
    MEDIA_LOG_I("HTTP OnInternalSeekMiss, backward seek offset=%{public}" PRId64
        ", writeOffset=%{public}" PRIu64 ", enabling secondary buffer", offset, writeOff);
    Enable(offset);
}

void DualBufferController::Enable(int64_t offset)
{
    if (!TryMarkEnabling()) {
        return;
    }
    MEDIA_LOG_I("HTTP EnableDualBufferMode Begin, offset=%{public}" PRId64, offset);

    auto sb = std::make_shared<SecondaryBuffer>();
    if (!sb->Init(SECONDARY_BUFFER_SIZE, SECONDARY_CHUNK_SIZE)) {
        MEDIA_LOG_E("HTTP EnableDualBufferMode: SecondaryBuffer Init failed");
        AutoLock lk(dualBufferMutex_);
        isDualBufferMode_.store(false);
        return;
    }
    if (!sb->Open(url_, httpHeader_, offset, owner_->statusCallback_)) {
        MEDIA_LOG_E("HTTP EnableDualBufferMode: SecondaryBuffer Open failed");
        AutoLock lk(dualBufferMutex_);
        isDualBufferMode_.store(false);
        return;
    }
    // WaitForPrefill 最多阻塞 2 秒，在锁外执行避免阻塞 Disable/CheckSecondaryBufferIdle
    bool prefillOk = sb->WaitForPrefill(SECONDARY_PREFILL_SIZE, SECONDARY_PREFILL_TIMEOUT_MS);
    uint64_t downloadedBytes = sb->GetDownloadedBytes();
    MEDIA_LOG_I("HTTP EnableDualBufferMode, prefill %{public}s, downloaded=%{public}" PRIu64
        " bytes, offset=%{public}" PRId64, prefillOk ? "ok" : "timeout/partial", downloadedBytes, offset);

    AutoLock lk(dualBufferMutex_);
    // 并发 Disable 可能在 WaitForPrefill 期间发生，此时放弃启用
    if (!isDualBufferMode_.load()) {
        std::shared_ptr<SecondaryBuffer> aborted = std::move(sb);
        AbortSecondaryBuffer(aborted);
        return;
    }
    // prefill 超时且 0 字节下载：副下载器无法建立连接（如本地服务器不支持并发连接），
    // 启用双缓冲区只会导致后续读取永久卡在等待数据。回退到单缓冲区，
    // 让主下载器通过 ChangeDownloadPos 处理此 backward seek。
    if (!prefillOk && downloadedBytes == 0) {
        MEDIA_LOG_W("HTTP EnableDualBufferMode, prefill timeout with 0 bytes downloaded,"
            " falling back to single buffer, offset=%{public}" PRId64, offset);
        isDualBufferMode_.store(false);
        std::shared_ptr<SecondaryBuffer> aborted = std::move(sb);
        AbortSecondaryBuffer(aborted);
        return;
    }
    secondaryBuffer_ = std::move(sb);
    secondaryStartOffset_ = offset;
    lastSecondaryReadTime_ = owner_->steadyClock_.ElapsedMilliseconds();
    MEDIA_LOG_I("HTTP EnableDualBufferMode End, offset=%{public}" PRId64, offset);
}

bool DualBufferController::TryMarkEnabling()
{
    AutoLock lk(dualBufferMutex_);
    if (isDualBufferMode_.load()) {
        return false;
    }
    // 标记正在启用，防止并发 Enable
    isDualBufferMode_.store(true);
    return true;
}

void DualBufferController::AbortSecondaryBuffer(const std::shared_ptr<SecondaryBuffer>& sb)
{
    sb->Pause();
    sb->Close(true);
}

void DualBufferController::Disable()
{
    std::shared_ptr<SecondaryBuffer> sb;
    {
        AutoLock lk(dualBufferMutex_);
        if (!isDualBufferMode_.load()) {
            return;
        }
        isDualBufferMode_.store(false);
        sb = std::move(secondaryBuffer_);
        secondaryStartOffset_ = -1;
        maxMainReadOffset_ = 0;
        mainAreaMissRetryCount_ = 0;
    }
    if (sb) {
        sb->Pause();
        sb->Close(true);
    }
    MEDIA_LOG_I("HTTP DisableDualBufferMode, secondary buffer reclaimed");
}

bool DualBufferController::IsSecondaryBufferArea(int64_t offset)
{
    if (secondaryBuffer_ == nullptr || secondaryStartOffset_ < 0) {
        return false;
    }
    if (owner_->cacheMediaBuffer_ != nullptr &&
        owner_->cacheMediaBuffer_->GetBufferSize(static_cast<uint64_t>(offset)) > 0) {
        return false;
    }
    uint64_t writeOff = owner_->writeOffset_.load();
    if (writeOff > 0 && offset >= static_cast<int64_t>(writeOff) &&
        static_cast<uint64_t>(offset) - writeOff < MAIN_DOWNLOAD_AHEAD_THRESHOLD) {
        return false;
    }
    int64_t distToSecondary = offset > secondaryStartOffset_
        ? offset - secondaryStartOffset_
        : secondaryStartOffset_ - offset;
    int64_t distToMain = static_cast<int64_t>(writeOff) > offset
        ? static_cast<int64_t>(writeOff) - offset
        : offset - static_cast<int64_t>(writeOff);
    return distToSecondary < distToMain;
}

bool DualBufferController::Seek(int64_t offset, bool& isSeekHit)
{
    if (secondaryBuffer_ == nullptr) {
        return owner_->SeekCacheBuffer(offset, isSeekHit);
    }
    MEDIA_LOG_I("HTTP SeekDualBuffer, offset=%{public}" PRId64, offset);
    owner_->readOffset_ = static_cast<size_t>(offset);

    if (secondaryBuffer_->HasDataAt(offset)) {
        isSeekHit = true;
        MEDIA_LOG_I("HTTP SeekDualBuffer, secondary buffer hit, offset=%{public}" PRId64, offset);
        secondaryBuffer_->SeekToPos(offset);
        return true;
    }
    if (owner_->cacheMediaBuffer_ != nullptr &&
        owner_->cacheMediaBuffer_->GetBufferSize(static_cast<uint64_t>(offset)) > 0) {
        isSeekHit = true;
        MEDIA_LOG_I("HTTP SeekDualBuffer, main buffer hit, offset=%{public}" PRId64, offset);
        owner_->cacheMediaBuffer_->Seek(static_cast<uint64_t>(offset));
        return true;
    }
    if (IsSecondaryBufferArea(offset)) {
        isSeekHit = false;
        MEDIA_LOG_I("HTTP SeekDualBuffer, miss, secondary buffer handles, offset=%{public}" PRId64, offset);
        secondaryBuffer_->SeekToPos(offset);
        return true;
    }
    uint64_t writeOff = owner_->writeOffset_.load();
    if (writeOff > static_cast<uint64_t>(offset) && secondaryBuffer_->HasDataAt(static_cast<uint64_t>(offset))) {
        isSeekHit = false;
        MEDIA_LOG_I("HTTP SeekDualBuffer, miss, writeOff > offset but secondary has data, "
            "offset=%{public}" PRId64 ", writeOff=%{public}" PRIu64, offset, writeOff);
        secondaryBuffer_->SeekToPos(offset);
        return true;
    }
    isSeekHit = false;
    MEDIA_LOG_I("HTTP SeekDualBuffer, miss, main buffer handles, offset=%{public}" PRId64, offset);
    return owner_->SeekCacheBuffer(offset, isSeekHit);
}

bool DualBufferController::WaitForData(uint64_t readOffset)
{
    // 数据即将到达但尚未写入缓冲区时，短暂等待而非立即返回 ERROR_AGAIN。
    // 非交织流 zig-zag 读取时，writeOffset 可能仅落后 readOffset 几百字节，
    // 立即返回 ERROR_AGAIN 会导致 demuxer 帧读取线程超时 (ret=61451)，
    // 连续超时后音频解码器 underrun，播放恢复后无声音。
    // 等待最多 500ms（与 ReadCacheBuffer 的 retry loop 行为一致但更短），
    // 期间轮询两个缓冲区，数据到达后返回 true。
    for (uint32_t waited = 0; waited < DUAL_BUFFER_WAIT_TIMEOUT_MS;
         waited += DUAL_BUFFER_WAIT_POLL_MS) {
        if (owner_->isInterruptNeeded_.load() || owner_->isInterrupt_.load() ||
            owner_->GetDownloadErrorState()) {
            return false;
        }
        if (secondaryBuffer_ != nullptr && secondaryBuffer_->HasDataAt(readOffset)) {
            return true;
        }
        if (owner_->cacheMediaBuffer_ != nullptr &&
            owner_->cacheMediaBuffer_->GetBufferSize(readOffset) > 0) {
            return true;
        }
        OSAL::SleepFor(DUAL_BUFFER_WAIT_POLL_MS);
    }
    return false;
}

Status DualBufferController::HandleWaitNoData(ReadDataInfo& readDataInfo)
{
    readDataInfo.realReadLength_ = 0;
    // 等待期间下载链路进入终态错误：数据不会再到达，返回 ERROR_UNKNOWN 终止上游重试。
    // 区别于超时/中断场景的可重试 ERROR_AGAIN，避免错误上报晚一拍、多一轮无效重试。
    if (owner_->GetDownloadErrorState()) {
        MEDIA_LOG_W("HTTP ReadDualBuffer, wait ends with download terminal error, readOffset=" PUBLIC_LOG_U64,
            owner_->readOffset_.load());
        return Status::ERROR_UNKNOWN;
    }
    return Status::ERROR_AGAIN;
}

Status DualBufferController::ReadFromSecondary(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    size_t realRead = secondaryBuffer_->Read(buff, static_cast<uint64_t>(owner_->readOffset_),
        readDataInfo.wantReadLength_);
    if (realRead > 0) {
        owner_->readOffset_ += realRead;
        lastSecondaryReadTime_ = owner_->steadyClock_.ElapsedMilliseconds();
        mainAreaMissRetryCount_ = 0;
    }
    MEDIA_LOGI_LIMIT(SAVE_DATA_LOG_FREQUENCY, "HTTP ReadDualBuffer from secondary, readOffset="
        PUBLIC_LOG_U64 ", realRead=" PUBLIC_LOG_ZU, owner_->readOffset_.load(), realRead);
    if (realRead == 0 && readDataInfo.isEos_) {
        return Status::END_OF_STREAM;
    }
    readDataInfo.realReadLength_ = realRead;
    CheckSecondaryBufferIdle();
    return Status::OK;
}

Status DualBufferController::ReadFromMainCache(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    MEDIA_LOG_I("HTTP ReadDualBuffer from main cache, readOffset=" PUBLIC_LOG_U64, owner_->readOffset_.load());
    if (owner_->readOffset_ > maxMainReadOffset_) {
        maxMainReadOffset_ = owner_->readOffset_;
    }
    // 清除旧数据回收缓冲区空间：
    // - 基准用 maxMainReadOffset_ - 2MB 回收高水位线之前的旧数据，避免缓冲区满死锁
    // - zig-zag 读取时 readOffset_ 可能远小于 maxMainReadOffset_，
    //   clearOffset 不能超过 readOffset_，否则 ClearChunksOfFragment 会清除当前读取位置的数据
    // - 两个清理函数都是开区间清理（fragment.end <= offset / chunk.end < offset），
    //   clearOffset = readOffset_ 时不会清除 readOffset_ 处的数据
    if (maxMainReadOffset_ > MAIN_CACHE_CLEAR_THRESHOLD) {
        uint64_t clearOffset = maxMainReadOffset_ - MAIN_CACHE_CLEAR_THRESHOLD;
        if (static_cast<uint64_t>(owner_->readOffset_) < clearOffset) {
            clearOffset = static_cast<uint64_t>(owner_->readOffset_);
        }
        owner_->cacheMediaBuffer_->ClearFragmentBeforeOffset(clearOffset);
        owner_->cacheMediaBuffer_->ClearChunksOfFragment(clearOffset);
    }
    // 非阻塞读取：双缓冲区模式下主下载器可能在不同的 offset，
    // ReadCacheBuffer 的 while 循环会阻塞等待 wantReadLength_ 字节全部到达，
    // 但数据可能在主下载器的其他区域，永远等不到 → 死锁。
    // 直接调用 cacheMediaBuffer_->Read 做单次读取，返回已缓存的数据即可。
    // demuxer 收到部分数据后会在下次 SeekTo+Read 中继续读取剩余部分。
    owner_->wantedReadLength_.store(static_cast<size_t>(readDataInfo.wantReadLength_));
    size_t hasRead = owner_->cacheMediaBuffer_->Read(buff, owner_->readOffset_,
        readDataInfo.wantReadLength_);
    readDataInfo.realReadLength_ = hasRead;
    owner_->readOffset_ += hasRead;
    if (hasRead > 0) {
        owner_->canWrite_.store(true);
        owner_->isMinAndMaxOffsetUpdate_.store(false);
        owner_->isSeekWait_.store(false);
        mainAreaMissRetryCount_ = 0;
    } else {
        // GetBufferSize > 0 但 Read 返回 0：数据可能在碎片边界，
        // 返回 ERROR_AGAIN 让 demuxer 重试，避免返回 0 字节造成歧义。
        owner_->HandleDownloadWaterLine();
        CheckSecondaryBufferIdle();
        return Status::ERROR_AGAIN;
    }
    owner_->HandleDownloadWaterLine();
    CheckSecondaryBufferIdle();
    return Status::OK;
}

Status DualBufferController::HandleSecondaryAreaMiss(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    // 下载链路已进入终态错误：缓冲区无数据且不会再到达，直接返回错误码终止上游重试
    if (owner_->GetDownloadErrorState()) {
        MEDIA_LOG_W("HTTP ReadDualBuffer, secondary area miss with download error, readOffset=" PUBLIC_LOG_U64,
            owner_->readOffset_.load());
        readDataInfo.realReadLength_ = 0;
        return Status::ERROR_UNKNOWN;
    }
    // 新设计：SeekToPos 内部判断 cache hit / within download range / out of range，
    // 超出 2MB 范围时自动触发 ChangeDownloadPos 重新下载。
    secondaryBuffer_->SeekToPos(static_cast<int64_t>(owner_->readOffset_));
    // 等待数据到达，避免立即返回 ERROR_AGAIN 导致 demuxer 帧读取线程超时。
    // 副缓冲区的 writeOffset 可能正好等于 readOffset（数据正在网络传输中），
    // SeekToPos 判定 "within download range" 不做任何操作，需要等待数据写入。
    if (WaitForData(owner_->readOffset_)) {
        return Read(buff, readDataInfo);
    }
    MEDIA_LOG_I("HTTP ReadDualBuffer, secondary area no data after wait, readOffset=" PUBLIC_LOG_U64,
        owner_->readOffset_.load());
    return HandleWaitNoData(readDataInfo);
}

void DualBufferController::CheckAndDisableIfThrashing()
{
    if (secondaryBuffer_ == nullptr || !isDualBufferMode_.load()) {
        return;
    }
    if (secondaryBuffer_->IsThrashing()) {
        MEDIA_LOG_W("HTTP ReadDualBuffer, secondary buffer thrashing detected, disabling dual buffer mode");
        Disable();
    }
}

Status DualBufferController::HandleMainAreaMiss(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    // 检查是否已到文件末尾（EOS 判定优先于终态错误判定）
    auto downloadRequest = owner_->GetDownloadRequest();
    if (downloadRequest != nullptr && downloadRequest->IsEos() &&
        owner_->isDownloadFinish_.load() &&
        owner_->readOffset_ >= static_cast<size_t>(downloadRequest->GetFileContentLength())) {
        MEDIA_LOG_I("HTTP ReadDualBuffer, EOS at readOffset=" PUBLIC_LOG_U64, owner_->readOffset_.load());
        readDataInfo.realReadLength_ = 0;
        return Status::END_OF_STREAM;
    }
    // 主下载链路已进入终态错误：缓冲区无数据且不会再到达，直接返回错误码终止上游重试
    if (owner_->GetDownloadErrorState()) {
        MEDIA_LOG_W("HTTP ReadDualBuffer, main area miss with download error, readOffset=" PUBLIC_LOG_U64
            " writeOffset=" PUBLIC_LOG_ZU, owner_->readOffset_.load(), owner_->writeOffset_.load());
        readDataInfo.realReadLength_ = 0;
        return Status::ERROR_UNKNOWN;
    }
    // 主下载器已超过 readOffset，但主缓冲区无数据
    uint64_t writeOff = owner_->writeOffset_.load();
    if (writeOff > static_cast<uint64_t>(owner_->readOffset_) &&
        secondaryBuffer_->HasDataAt(static_cast<uint64_t>(owner_->readOffset_))) {
        MEDIA_LOG_I("HTTP ReadDualBuffer, writeOff > readOffset but secondary has data, "
            "readOffset=" PUBLIC_LOG_U64 " writeOffset=" PUBLIC_LOG_ZU, owner_->readOffset_.load(), writeOff);
        secondaryBuffer_->SeekToPos(static_cast<int64_t>(owner_->readOffset_));
        if (WaitForData(owner_->readOffset_)) {
            return Read(buff, readDataInfo);
        }
        return HandleWaitNoData(readDataInfo);
    }
    // 主区域 miss：由主下载器处理
    // 增加重试上限，避免 CheckDownloadPos + WaitForData 无限循环。
    // 当数据持续无法到达 readOffset 时，主下载器可能已被重定向到其他区域，
    // 反复重试无意义，返回 ERROR_AGAIN 让上层重试或超时处理。
    if (mainAreaMissRetryCount_ >= MAIN_AREA_MISS_MAX_RETRY) {
        MEDIA_LOG_W("HTTP ReadDualBuffer, main area miss max retry reached, readOffset=" PUBLIC_LOG_U64
            " writeOffset=" PUBLIC_LOG_ZU, owner_->readOffset_.load(), owner_->writeOffset_.load());
        mainAreaMissRetryCount_ = 0;
        readDataInfo.realReadLength_ = 0;
        return Status::ERROR_AGAIN;
    }
    mainAreaMissRetryCount_++;
    owner_->CheckDownloadPos(readDataInfo.wantReadLength_);
    // 等待主缓冲区数据到达。writeOffset 可能仅落后 readOffset 几百字节，
    // 网络数据马上就到，立即返回 ERROR_AGAIN 会导致 Frame reading thread error 风暴。
    if (WaitForData(owner_->readOffset_)) {
        mainAreaMissRetryCount_ = 0;
        return Read(buff, readDataInfo);
    }
    MEDIA_LOG_I("HTTP ReadDualBuffer, main area no data after wait, readOffset=" PUBLIC_LOG_U64
        " writeOffset=" PUBLIC_LOG_ZU, owner_->readOffset_.load(), owner_->writeOffset_.load());
    return HandleWaitNoData(readDataInfo);
}

Status DualBufferController::Read(unsigned char* buff, ReadDataInfo& readDataInfo)
{
    if (secondaryBuffer_ == nullptr) {
        return owner_->HandleCacheBuffer(buff, readDataInfo);
    }
    // 交织访问检测：副缓冲区频繁 ChangeDownloadPos 说明 2MB 窗口无法覆盖 zig-zag 跨度，
    // 禁用双缓冲区回退到主缓冲区，避免缓存 thrashing 导致读取失败。
    CheckAndDisableIfThrashing();
    if (secondaryBuffer_ == nullptr) {
        return owner_->HandleCacheBuffer(buff, readDataInfo);
    }
    // 驱动副链路挂起的网络重试：HandleNetworkError 在网络回调线程只置位（回调内抢
    // operatorMutex_ 会与下载任务循环互等成死锁），重试动作由本读线程在退避到点后执行。
    secondaryBuffer_->ProcessPendingRetry();
    // 副缓冲区有数据：从副缓冲区读取
    if (secondaryBuffer_->HasDataAt(owner_->readOffset_)) {
        return ReadFromSecondary(buff, readDataInfo);
    }
    // 主缓冲区有数据：回收已读数据 + 读取
    if (owner_->cacheMediaBuffer_ != nullptr &&
        owner_->cacheMediaBuffer_->GetBufferSize(owner_->readOffset_) > 0) {
        return ReadFromMainCache(buff, readDataInfo);
    }
    // 副链路自身重试超限：降级为单缓冲区，由主下载器通过 CheckDownloadPos 继续服务，
    // 不把辅助链路失败升级为整个 HTTP source 的终态错误。
    if (secondaryBuffer_->IsTerminalError()) {
        MEDIA_LOG_W("HTTP ReadDualBuffer, secondary buffer terminal error, fall back to single buffer,"
            " readOffset=" PUBLIC_LOG_U64, owner_->readOffset_.load());
        Disable();
        return owner_->HandleCacheBuffer(buff, readDataInfo);
    }
    // 两个缓冲区都没有数据
    // 副缓冲区区域：触发副缓冲区下载
    if (IsSecondaryBufferArea(owner_->readOffset_)) {
        return HandleSecondaryAreaMiss(buff, readDataInfo);
    }
    return HandleMainAreaMiss(buff, readDataInfo);
}

void DualBufferController::CheckSecondaryBufferIdle()
{
    if (!isDualBufferMode_.load()) {
        return;
    }
    int64_t nowMs = static_cast<int64_t>(owner_->steadyClock_.ElapsedMilliseconds());
    if (nowMs - static_cast<int64_t>(lastSecondaryReadTime_) > SECONDARY_IDLE_THRESHOLD_MS) {
        Disable();
    }
}

void DualBufferController::Close(bool isAsync)
{
    if (secondaryBuffer_) {
        secondaryBuffer_->Close(isAsync);
    }
}

void DualBufferController::SetInterruptState(bool isInterruptNeeded)
{
    if (secondaryBuffer_) {
        secondaryBuffer_->SetInterruptState(isInterruptNeeded);
    }
}

uint64_t DualBufferController::GetSecondaryBufferSize() const
{
    if (isDualBufferMode_.load() && secondaryBuffer_) {
        return secondaryBuffer_->GetBufferSize();
    }
    return 0;
}

bool DualBufferController::ResetForManualSeek(int64_t offset)
{
    (void)offset;
    if (isDualBufferMode_.load()) {
        Disable();
        return true;
    }
    return false;
}

} // namespace HttpPlugin
} // namespace Plugins
} // namespace Media
} // namespace OHOS
