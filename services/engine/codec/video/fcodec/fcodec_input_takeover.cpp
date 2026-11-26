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
// Split out of fcodec.cpp to keep that file under the 2000-line limit.
// Holds the hard-to-software-switch input buffer takeover path: reusing the
// externally-supplied input buffer pool and translating business index <-> internal slot.

#include "fcodec.h"
#include <map>
#include <memory>
#include "avcodec_log.h"
#include "avcodec_trace.h"
#include "utils.h"
#include "media_description.h"

namespace OHOS {
namespace MediaAVCodec {
namespace Codec {
namespace {
// Keep in sync with the anonymous-namespace constants in fcodec.cpp.
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = {LOG_CORE, LOG_DOMAIN_FRAMEWORK, "FCodec"};
constexpr uint32_t INDEX_INPUT = 0;
constexpr int32_t DEFAULT_MIN_BUFFER_CNT = 2;
constexpr int32_t DEFAULT_MAX_BUFFER_CNT = 10;
} // namespace

int32_t FCodec::SetInputBuffers(const std::map<uint32_t, std::shared_ptr<AVBuffer>> &buffers)
{
    AVCODEC_SYNC_TRACE;
    CHECK_AND_RETURN_RET_LOG((state_ == State::CONFIGURED), AVCS_ERR_INVALID_STATE,
        "SetInputBuffers failed: only allowed between Configure and Start, state: %{public}d",
        static_cast<int32_t>(state_.load()));
    CHECK_AND_RETURN_RET_LOG(buffers.size() > 0, AVCS_ERR_INVALID_VAL, "SetInputBuffers failed: buffers is empty!");
    uint32_t externalIdxCount = 0;
    for (auto &[index, buffer] : buffers) {
        CHECK_AND_RETURN_RET_LOG(buffer != nullptr && buffer->memory_ != nullptr && buffer->memory_->GetAddr() !=
            nullptr, AVCS_ERR_INVALID_VAL, "SetInputBuffers failed: index %{public}u buffer is null!", index);
        CHECK_AND_RETURN_RET_LOG(buffer->memory_->GetOffset() == 0, AVCS_ERR_INVALID_VAL,
            "SetInputBuffers failed: index %{public}u buffer offset is not 0!", index);
        externalIdxCount++;
    }

    CHECK_AND_RETURN_RET_LOG(externalIdxCount >= DEFAULT_MIN_BUFFER_CNT && externalIdxCount <= DEFAULT_MAX_BUFFER_CNT,
        AVCS_ERR_INVALID_VAL, "SetInputBuffers failed: the valid buffer's num %{public}u!", externalIdxCount);
    format_.PutIntValue(MediaDescriptionKey::MD_KEY_MAX_INPUT_BUFFER_COUNT, externalIdxCount);
    if (hasPendingTakeover_) {
        AVCODEC_LOGW("SetInputBuffers called again, override previous buffers.");
    }

    externalInputBuffers_ = buffers;
    hasPendingTakeover_ = true;
    AVCODEC_LOGI("%{public}s SetInputBuffers success, takeover %{public}zu external input buffers",
                 decName_.c_str(), buffers.size());
    return AVCS_ERR_OK;
}

uint32_t FCodec::GetExternalInputIndex(uint32_t slot) const
{
    if (slotToIndex_.empty()) {
        return slot;
    }
    return slotToIndex_[slot];
}

bool FCodec::GetInternalInputSlot(uint32_t index, uint32_t &slot) const
{
    if (slotToIndex_.empty()) {
        slot = index;
        return true;
    }
    for (uint32_t i = 0; i < slotToIndex_.size(); ++i) {
        if (slotToIndex_[i] == index) {
            slot = i;
            return true;
        }
    }
    return false;
}

int32_t FCodec::TakeoverInputBuffer()
{
    buffers_[INDEX_INPUT].clear();
    slotToIndex_.clear();
    uint32_t slot = 0;
    for (auto &[index, avBuffer] : externalInputBuffers_) {
        std::shared_ptr<FBuffer> buf = std::make_shared<FBuffer>();
        buf->avBuffer_ = avBuffer;
        buf->owner_ = Owner::OWNED_BY_USER;
        buffers_[INDEX_INPUT].emplace_back(buf);
        slotToIndex_.emplace_back(index);
        AVCODEC_LOGI("Takeover ext input buffer success: index=%{public}u, slot=%{public}u, addr=%{public}p, size="
            "%{public}d", index, slot, avBuffer->memory_->GetAddr(), avBuffer->memory_->GetCapacity());
        slot++;
    }
    externalInputBuffers_.clear();
    return AVCS_ERR_OK;
}

int32_t FCodec::AllocateInputBuffer(int32_t inBufferSize)
{
    if (hasPendingTakeover_) {
        return TakeoverInputBuffer();
    }
    int32_t valBufferCnt = 0;
    for (uint32_t i = 0u; i < inputBufferCnt_; i++) {
        std::shared_ptr<FBuffer> buf = std::make_shared<FBuffer>();
        std::shared_ptr<AVAllocator> allocator =
            AVAllocatorFactory::CreateSharedAllocator(MemoryFlag::MEMORY_READ_WRITE);
        CHECK_AND_CONTINUE_LOG(allocator != nullptr, "input buffer %{public}u allocator is nullptr", i);
        buf->avBuffer_ = AVBuffer::CreateAVBuffer(allocator, inBufferSize);
        CHECK_AND_CONTINUE_LOG(buf->avBuffer_ != nullptr && buf->avBuffer_->memory_ != nullptr,
                               "Allocate input buffer failed, index=%{public}u", i);
        AVCODEC_LOGI("Allocate input buffer success: index=%{public}u, size=%{public}d",
                     i, buf->avBuffer_->memory_->GetCapacity());
        buffers_[INDEX_INPUT].emplace_back(buf);
        valBufferCnt++;
    }
    CHECK_AND_RETURN_RET_LOGD(valBufferCnt < DEFAULT_MIN_BUFFER_CNT, AVCS_ERR_OK, "Allocate input buffers successful");
    AVCODEC_LOGE("Allocate input buffer failed: only %{public}d buffer is allocated, no memory", valBufferCnt);
    buffers_[INDEX_INPUT].clear();
    return AVCS_ERR_NO_MEMORY;
}
} // namespace Codec
} // namespace MediaAVCodec
} // namespace OHOS
