/*
 * Copyright (c) 2023-2025 Huawei Device Co., Ltd.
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

#ifndef TYPE_FINDER_H
#define TYPE_FINDER_H

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include "osal/task/task.h"
#include "buffer/avbuffer.h"
#include "plugin/plugin_buffer.h"
#include "plugin/plugin_info.h"
#include <mutex>

namespace OHOS {
namespace Media {
using namespace Plugins;
class TypeFinder : public std::enable_shared_from_this<TypeFinder>, public Plugins::DataSource {
public:
    struct StreamContext {
        int32_t streamId = -1;
        Plugins::Seekable seekable = Plugins::Seekable::INVALID;
        // Rewrites a sniffed native MP4 hit to the FFmpeg mov family, see RouteMpeg4PluginName.
        bool preferFfmpegMpeg4 = false;
    };

    TypeFinder();

    ~TypeFinder() override;

    void Init(std::string uri, uint64_t mediaDataSize, std::function<Status(int32_t, uint64_t, size_t)> checkRange,
        std::function<Status(int32_t, uint64_t, size_t, std::shared_ptr<Buffer>&, bool)> peekRange,
        StreamContext streamContext);

    std::string FindMediaType();

    // A sniffed native MP4 hit is served by the FFmpeg mov family when preferFfmpegMpeg4 is set; any other
    // plugin name is returned unchanged.
    static std::string RouteMpeg4PluginName(const std::string& pluginName, bool preferFfmpegMpeg4);

    uint64_t GetSniffSize() override;

    void SetSniffSize(uint64_t sniffSize) override;

    Status ReadAt(int64_t offset, std::shared_ptr<Buffer>& buffer, size_t expectedLen) override;

    Status GetSize(uint64_t& size) override;

    Plugins::Seekable GetSeekable() override;

    int32_t GetStreamID() override;

    void SetInterruptState(bool isInterruptNeeded);

    bool IsDash() override { return false; }

private:
    std::string SniffMediaType();

    Status ReadSniffData(std::shared_ptr<Buffer> &buffer, size_t expectSize, size_t &getDataSize);

    void ReportDemuxerFormat(const std::string &pluginName);

    bool IsOffsetValid(int64_t offset) const;

    bool IsSniffNeeded(std::string uri);

    bool sniffNeeded_;
    std::string uri_;
    uint64_t mediaDataSize_;
    std::string pluginName_;
    std::vector<std::shared_ptr<Plugins::PluginInfo>> plugins_;
    std::atomic<bool> pluginRegistryChanged_;
    std::shared_ptr<Task> task_;
    std::function<Status(int32_t, uint64_t, size_t)> checkRange_;
    std::function<Status(int32_t, uint64_t, size_t, std::shared_ptr<Buffer>&, bool)> peekRange_;
    std::function<void(std::string)> typeFound_;
    int32_t streamID_ = -1;
    Plugins::Seekable seekable_ {Plugins::Seekable::INVALID};
    bool preferFfmpegMpeg4_ = false;
    std::atomic<uint64_t> sniffSize_ {0};
    std::mutex mutex_;
    std::condition_variable readCond_;
    std::atomic<bool> isInterruptNeeded_{false};
};
} // namespace Media
} // namespace OHOS
#endif // TYPE_FINDER_H
