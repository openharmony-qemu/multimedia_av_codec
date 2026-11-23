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

#ifndef MPEG4_SAMPLE_POOL_H
#define MPEG4_SAMPLE_POOL_H

#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace OHOS {
namespace Media {
namespace Plugins {
namespace MPEG4 {

// Recycles the raw frame buffer carried by a Sample's unique_ptr<uint8_t[]> data.
// When a Sample is destroyed, its buffer is handed back to the pool instead of
// being freed; the next Acquire() reuses a buffer whose capacity is large
// enough, avoiding a fresh heap allocation per frame.
class Mpeg4SampleBufferPool {
public:
    static Mpeg4SampleBufferPool& Instance();

    // Takes a buffer of at least 'size' bytes. Returns a raw pointer that the
    // caller wraps in the Sample's unique_ptr with RecycleOnDelete deleter.
    uint8_t* Acquire(size_t size, size_t& capacity);

    // Deleter compatible with std::unique_ptr<uint8_t[], ...>: returns the
    // buffer to the pool (bounded) instead of deleting it.
    static void Recycle(uint8_t* ptr, size_t capacity) noexcept;

    void Clear();

private:
    Mpeg4SampleBufferPool() = default;
    struct Entry {
        uint8_t* ptr;
        size_t capacity;
    };
    static constexpr size_t maxPoolSize = 32;      // bounded to avoid unbounded growth
    static constexpr size_t maxKeepCapacity = 1 << 20; // 1 MiB: don't hoard huge frames

    std::mutex mtx_;
    std::vector<Entry> pool_;
};

} // namespace MPEG4
} // namespace Plugins
} // namespace Media
} // namespace OHOS

#endif // MPEG4_SAMPLE_POOL_H
