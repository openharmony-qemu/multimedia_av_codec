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

#include "mpeg4_sample_pool.h"
#include <algorithm>
#include <new>

namespace OHOS {
namespace Media {
namespace Plugins {
namespace MPEG4 {

Mpeg4SampleBufferPool& Mpeg4SampleBufferPool::Instance()
{
    static Mpeg4SampleBufferPool instance;
    return instance;
}

uint8_t* Mpeg4SampleBufferPool::Acquire(size_t size, size_t& capacity)
{
    std::lock_guard<std::mutex> lock(mtx_);
    // Find the smallest cached buffer that still fits 'size' (best fit).
    int best = -1;
    for (size_t i = 0; i < pool_.size(); ++i) {
        if (pool_[i].capacity >= size &&
            (best < 0 || pool_[i].capacity < pool_[best].capacity)) {
            best = static_cast<int>(i);
        }
    }
    if (best >= 0) {
        Entry e = pool_[best];
        pool_.erase(pool_.begin() + best);
        capacity = e.capacity;
        return e.ptr;
    }
    // nothrow: a failed allocation returns nullptr to the caller's ERROR_NO_MEMORY path instead of
    // aborting the process, because the plugin is built with -fno-exceptions.
    uint8_t* ptr = new (std::nothrow) uint8_t[size];
    if (ptr == nullptr) {
        return nullptr;
    }
    capacity = size;
    return ptr;
}

void Mpeg4SampleBufferPool::Recycle(uint8_t* ptr, size_t capacity) noexcept
{
    if (ptr == nullptr) {
        return;
    }
    if (capacity > maxKeepCapacity) {
        delete[] ptr; // don't hoard very large frames
        return;
    }
    auto& self = Instance();
    std::lock_guard<std::mutex> lock(self.mtx_);
    if (self.pool_.size() >= maxPoolSize) {
        delete[] ptr;
        return;
    }
    self.pool_.push_back({ptr, capacity});
}

void Mpeg4SampleBufferPool::Clear()
{
    std::lock_guard<std::mutex> lock(mtx_);
    for (auto& e : pool_) {
        delete[] e.ptr;
    }
    pool_.clear();
}

} // namespace MPEG4
} // namespace Plugins
} // namespace Media
} // namespace OHOS
