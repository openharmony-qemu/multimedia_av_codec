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

#define HST_LOG_TAG "Mpeg4ReadCache"

#include "mpeg4_read_cache.h"
#include <algorithm>
#include <cstdint>
#include "common/log.h"
#include "securec.h"

namespace {
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = { LOG_CORE, LOG_DOMAIN_DEMUXER, "Mpeg4ReadCache" };
} // namespace

namespace OHOS {
namespace Media {
namespace Plugins {
namespace MPEG4 {

void Mpeg4ReadCache::SetDataSource(std::shared_ptr<DataSource> dataSource)
{
    std::lock_guard<std::mutex> lock(mtx_);
    dataSource_ = dataSource;
    valid_ = false;
    bufStart_ = 0;
    bufValidSize_ = 0;
    hasFileSize_ = false;
    fileSize_ = 0;
    sizeResolved_ = false;
}

void Mpeg4ReadCache::SetFallbackDataSource(std::shared_ptr<DataSource> dataSource)
{
    std::lock_guard<std::mutex> lock(mtx_);
    if (fallbackDataSource_ != dataSource) {
        fallbackDataSource_ = dataSource;
        hasFileSize_ = false;
        fileSize_ = 0;
        sizeResolved_ = false;
    }
}

void Mpeg4ReadCache::Invalidate()
{
    std::lock_guard<std::mutex> lock(mtx_);
    valid_ = false;
    bufStart_ = 0;
    bufValidSize_ = 0;
}

Status Mpeg4ReadCache::FillBufferLocked(uint64_t pos, size_t& filled)
{
    filled = 0;
    std::shared_ptr<DataSource> src = dataSource_ != nullptr ? dataSource_ : fallbackDataSource_;
    FALSE_RETURN_V_MSG_E(src != nullptr, Status::ERROR_NULL_POINTER, "DataSource is nullptr");
    FALSE_RETURN_V_MSG_E(pos <= static_cast<uint64_t>(INT64_MAX), Status::ERROR_INVALID_PARAMETER,
        "Read position overflow");

    if (!sizeResolved_) {
        uint64_t sourceSize = 0;
        if (src->GetSize(sourceSize) == Status::OK && sourceSize > 0) {
            fileSize_ = sourceSize;
            hasFileSize_ = true;
        }
        sizeResolved_ = true;
    }
    size_t requestSize = cacheSize;
    if (hasFileSize_) {
        // Never request past EOF: a source may report END_OF_STREAM for an over-long request
        // instead of a short read, which would change the status seen by the demuxer.
        if (pos >= fileSize_) {
            valid_ = false;
            bufValidSize_ = 0;
            return Status::END_OF_STREAM;
        }
        requestSize = static_cast<size_t>(std::min<uint64_t>(cacheSize, fileSize_ - pos));
    }
    FALSE_RETURN_V_MSG_E(requestSize > 0, Status::ERROR_INVALID_PARAMETER, "Invalid request size");

    if (buffer_ == nullptr) {
        buffer_ = std::make_unique<uint8_t[]>(cacheSize);
        FALSE_RETURN_V_MSG_E(buffer_ != nullptr, Status::ERROR_NO_MEMORY, "Cache allocation failed");
    }
    // A fresh Buffer per fill is required: WrapMemory() does not reset the previous
    // written size, so a reused Buffer would report stale data when ReadAt returns
    // nothing (0 bytes), turning END_OF_STREAM / ERROR_AGAIN into a false success.
    auto fillBuffer = std::make_shared<Buffer>();
    FALSE_RETURN_V_MSG_E(fillBuffer != nullptr, Status::ERROR_NO_MEMORY, "Buffer allocation failed");
    auto bufferMemory = fillBuffer->WrapMemory(buffer_.get(), requestSize, 0);
    FALSE_RETURN_V_MSG_E(bufferMemory != nullptr, Status::ERROR_NO_MEMORY, "WrapMemory failed");

    Status ret = src->ReadAt(static_cast<int64_t>(pos), fillBuffer, requestSize);
    auto memory = fillBuffer->GetMemory();
    FALSE_RETURN_V_MSG_E(memory != nullptr, Status::ERROR_UNKNOWN, "Memory is nullptr");

    size_t readSize = std::min(memory->GetSize(), requestSize);
    MEDIA_LOG_D("FillBuffer pos:" PUBLIC_LOG_U64 " request:" PUBLIC_LOG_ZU " got:" PUBLIC_LOG_ZU,
        pos, requestSize, readSize);
    if (readSize > 0) {
        bufStart_ = pos;
        bufValidSize_ = readSize;
        valid_ = true;
        filled = readSize;
    } else {
        valid_ = false;
        bufValidSize_ = 0;
    }
    return ret;
}

Status Mpeg4ReadCache::ReadDirect(uint64_t pos, uint8_t* out, size_t size, size_t& realRead)
{
    std::shared_ptr<DataSource> src;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        src = dataSource_ != nullptr ? dataSource_ : fallbackDataSource_;
    }
    FALSE_RETURN_V_MSG_E(src != nullptr, Status::ERROR_NULL_POINTER, "DataSource is nullptr");
    FALSE_RETURN_V_MSG_E(pos <= static_cast<uint64_t>(INT64_MAX), Status::ERROR_INVALID_PARAMETER,
        "Read position overflow");
    auto buffer = std::make_shared<Buffer>();
    FALSE_RETURN_V_MSG_E(buffer != nullptr, Status::ERROR_NO_MEMORY, "Buffer allocation failed");
    auto bufferMemory = buffer->WrapMemory(out, size, 0);
    FALSE_RETURN_V_MSG_E(bufferMemory != nullptr, Status::ERROR_NO_MEMORY, "WrapMemory failed");
    Status ret = src->ReadAt(static_cast<int64_t>(pos), buffer, size);
    auto memory = buffer->GetMemory();
    FALSE_RETURN_V_MSG_E(memory != nullptr, Status::ERROR_UNKNOWN, "Memory is nullptr");
    realRead = std::min(memory->GetSize(), size);
    return ret;
}

Status Mpeg4ReadCache::CopyFromBufferLocked(uint64_t pos, uint8_t* out, size_t size, size_t& copied)
{
    copied = 0;
    if (!valid_ || pos < bufStart_) {
        return Status::OK;
    }
    // Subtraction keeps the range check free of add-overflow on bufStart_ + bufValidSize_.
    uint64_t offsetInBuffer = pos - bufStart_;
    if (offsetInBuffer >= static_cast<uint64_t>(bufValidSize_)) {
        return Status::OK;
    }
    size_t cacheOffset = static_cast<size_t>(offsetInBuffer);
    size_t avail = bufValidSize_ - cacheOffset;
    size_t chunk = std::min(avail, size);
    FALSE_RETURN_V_NOLOG(chunk > 0, Status::OK);
    FALSE_RETURN_V_MSG_E(memcpy_s(out, size, buffer_.get() + cacheOffset, chunk) == EOK,
        Status::ERROR_UNKNOWN, "Copy cached data failed");
    copied = chunk;
    return Status::OK;
}

Status Mpeg4ReadCache::ReadCachedLocked(uint64_t pos, uint8_t* out, size_t size, size_t& realRead)
{
    size_t totalRead = 0;
    Status lastRet = Status::OK;
    while (totalRead < size) {
        FALSE_RETURN_V_MSG_E(totalRead <= UINT64_MAX - pos, Status::ERROR_INVALID_PARAMETER,
            "Read offset overflow");
        uint64_t curPos = pos + totalRead;
        size_t chunk = 0;
        Status copyRet = CopyFromBufferLocked(curPos, out + totalRead, size - totalRead, chunk);
        FALSE_RETURN_V_NOLOG(copyRet == Status::OK, copyRet);
        if (chunk > 0) {
            totalRead += chunk;
            continue;
        }
        size_t filled = 0;
        lastRet = FillBufferLocked(curPos, filled);
        if (filled == 0) {
            realRead = totalRead;
            if (totalRead == 0) {
                return lastRet;
            }
            return (lastRet == Status::OK) ? Status::ERROR_AGAIN : lastRet;
        }
    }
    realRead = totalRead;
    return Status::OK;
}

Status Mpeg4ReadCache::Read(uint64_t pos, uint8_t* out, size_t size, size_t& realRead)
{
    realRead = 0;
    FALSE_RETURN_V_MSG_E(out != nullptr, Status::ERROR_INVALID_PARAMETER, "Output is nullptr");
    FALSE_RETURN_V_MSG_E(size > 0, Status::ERROR_INVALID_PARAMETER, "Invalid size");
    // Large frames bypass the cache (avio_read()'s "size > buffer_size" direct branch).
    if (size > cacheSize) {
        return ReadDirect(pos, out, size, realRead);
    }
    std::lock_guard<std::mutex> lock(mtx_);
    return ReadCachedLocked(pos, out, size, realRead);
}

} // namespace MPEG4
} // namespace Plugins
} // namespace Media
} // namespace OHOS
