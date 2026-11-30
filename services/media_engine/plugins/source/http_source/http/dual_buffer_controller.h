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

#ifndef HISTREAMER_DUAL_BUFFER_CONTROLLER_H
#define HISTREAMER_DUAL_BUFFER_CONTROLLER_H

#include <string>
#include <map>
#include <memory>
#include <atomic>
#include "http/secondary_buffer.h"
#include "osal/task/mutex.h"
#include "common/media_core.h"
#include "media_downloader.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {

class HttpMediaDownloader;

/**
 * 双缓冲区控制器（简化按需模型）。
 *
 * 核心逻辑：
 * - 内部 seek（非手动 seek）请求的 offset 超出主缓冲区覆盖范围时，
 *   启用副缓冲区从该 offset 下载 2MB 数据。
 * - 主缓冲区不暂停，继续顺序下载。
 * - 副缓冲区 2MB 数据读完后，从新 readOffset 重新下载。
 * - 副缓冲区 10 秒无读取，自动回收。
 * - 手动 seek 关闭双缓冲区。
 */
class DualBufferController {
public:
    explicit DualBufferController(HttpMediaDownloader* owner);
    ~DualBufferController();

    bool IsActive() const { return isDualBufferMode_.load(); }
    void SetUrlAndHeader(const std::string& url, const std::map<std::string, std::string>& header);

    // 内部 seek 处理：判断是否需要启用副缓冲区
    void OnInternalSeekMiss(int64_t offset);
    void Disable();

    // 双区域路由
    bool Seek(int64_t offset, bool& isSeekHit);
    Status Read(unsigned char* buff, ReadDataInfo& readDataInfo);

    // 生命周期辅助
    void CheckSecondaryBufferIdle();
    void Close(bool isAsync);
    void SetInterruptState(bool isInterruptNeeded);
    uint64_t GetSecondaryBufferSize() const;
    bool ResetForManualSeek(int64_t offset);

private:
    void Enable(int64_t offset);
    bool TryMarkEnabling();
    void AbortSecondaryBuffer(const std::shared_ptr<SecondaryBuffer>& sb);
    bool IsSecondaryBufferArea(int64_t offset);
    bool WaitForData(uint64_t readOffset);
    Status HandleWaitNoData(ReadDataInfo& readDataInfo);
    Status ReadFromSecondary(unsigned char* buff, ReadDataInfo& readDataInfo);
    Status ReadFromMainCache(unsigned char* buff, ReadDataInfo& readDataInfo);
    Status HandleSecondaryAreaMiss(unsigned char* buff, ReadDataInfo& readDataInfo);
    Status HandleMainAreaMiss(unsigned char* buff, ReadDataInfo& readDataInfo);
    void CheckAndDisableIfThrashing();

    HttpMediaDownloader* owner_;
    std::string url_;
    std::map<std::string, std::string> httpHeader_;

    std::atomic<bool> isDualBufferMode_ {false};
    int64_t secondaryStartOffset_ {-1};  // 副缓冲区服务的起始 offset
    uint64_t maxMainReadOffset_ {0};     // 主缓冲区已读的最大 offset
    uint64_t lastSecondaryReadTime_ {0};
    std::shared_ptr<SecondaryBuffer> secondaryBuffer_;
    Mutex dualBufferMutex_;
    uint32_t mainAreaMissRetryCount_ {0}; // HandleMainAreaMiss 连续重试计数
};

} // namespace HttpPlugin
} // namespace Plugins
} // namespace Media
} // namespace OHOS

#endif // HISTREAMER_DUAL_BUFFER_CONTROLLER_H
