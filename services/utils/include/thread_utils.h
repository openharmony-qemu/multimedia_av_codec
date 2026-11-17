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

#ifndef AV_CODEC_THREAD_UTILS_H
#define AV_CODEC_THREAD_UTILS_H

#include <cerrno>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

namespace OHOS {
namespace MediaAVCodec {
namespace ThreadUtils {
namespace Detail {
template <typename Task>
void *DetachedTaskEntry(void *arg)
{
    std::unique_ptr<Task> task(static_cast<Task *>(arg));
    (*task)();
    return nullptr;
}

template <typename Task>
void DetachedTaskDeleter(void *arg)
{
    delete static_cast<Task *>(arg);
}

// Implemented in services/utils/thread_utils.cpp. Takes over the task ownership: deletes it
// via deleter on failure and passes it to the detached thread on success.
int StartDetachedTaskImpl(void *(*entry)(void *), void (*deleter)(void *), void *task);
} // namespace Detail

/**
 * @brief Runs task once on a detached thread.
 * @param task Callable object executed on the detached thread.
 * @return 0 on success; ENOMEM if the task fails to be allocated; pthread error code otherwise.
 */
template <typename Task>
int StartDetachedTask(Task &&task)
{
    using TaskType = typename std::decay<Task>::type;
    auto *rawTask = new (std::nothrow) TaskType(std::forward<Task>(task));
    if (rawTask == nullptr) {
        return ENOMEM;
    }
    return Detail::StartDetachedTaskImpl(Detail::DetachedTaskEntry<TaskType>,
        Detail::DetachedTaskDeleter<TaskType>, rawTask);
}
} // namespace ThreadUtils
} // namespace MediaAVCodec
} // namespace OHOS
#endif // AV_CODEC_THREAD_UTILS_H
