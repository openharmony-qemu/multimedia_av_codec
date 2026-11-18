/*
 * Copyright (C) 2026 Huawei Device Co., Ltd.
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

#ifndef MPEG4_READ_CACHE_H
#define MPEG4_READ_CACHE_H

#include <cstdint>
#include <memory>
#include <mutex>
#include "buffer/avbuffer.h"
#include "plugin/demuxer_plugin.h"
#include "plugin/plugin_buffer.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace MPEG4 {

// Read-ahead cache mirroring FFmpeg's AVIOContext (DEFAULT_READ_SIZE = 4096 in the
// FFmpeg demuxer path): one fixed-size window is filled from the DataSource and then
// served to many small reads; reads larger than the window bypass it (avio_read()'s
// "size > buffer_size" direct branch); seeks and resets invalidate the window.
// The DataSource status of the fill is propagated unchanged, so callers observe the
// same OK / ERROR_AGAIN / END_OF_STREAM behaviour as the previous per-sample reads.
class Mpeg4ReadCache {
public:
    static constexpr uint32_t cacheSize = 4096;

    Mpeg4ReadCache() = default;
    ~Mpeg4ReadCache() = default;

    void SetDataSource(std::shared_ptr<DataSource> dataSource);
    // Source used when SetDataSource() was not called (tests assign plugin.dataSource_).
    void SetFallbackDataSource(std::shared_ptr<DataSource> dataSource);
    void Invalidate();

    // Reads 'size' bytes into 'out' at absolute file offset 'pos'.
    // Returns Status::OK only when realRead == size; otherwise returns the status of the
    // last fill (ERROR_AGAIN for a short read) with realRead < size.
    Status Read(uint64_t pos, uint8_t* out, size_t size, size_t& realRead);

private:
    Status ReadDirect(uint64_t pos, uint8_t* out, size_t size, size_t& realRead);
    Status ReadCachedLocked(uint64_t pos, uint8_t* out, size_t size, size_t& realRead);
    Status CopyFromBufferLocked(uint64_t pos, uint8_t* out, size_t size, size_t& copied);
    Status FillBufferLocked(uint64_t pos, size_t& filled);

    std::shared_ptr<DataSource> dataSource_ {nullptr};
    std::shared_ptr<DataSource> fallbackDataSource_ {nullptr};
    std::unique_ptr<uint8_t[]> buffer_ {nullptr};
    uint64_t bufStart_ {0};
    size_t bufValidSize_ {0};
    bool valid_ {false};
    uint64_t fileSize_ {0};
    bool hasFileSize_ {false};
    bool sizeResolved_ {false};
    std::mutex mtx_;
};

} // namespace MPEG4
} // namespace Plugins
} // namespace Media
} // namespace OHOS

#endif // MPEG4_READ_CACHE_H
