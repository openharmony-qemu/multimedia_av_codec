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

#include <pthread.h>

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
} // namespace Detail

template <typename Task>
inline int StartDetachedTask(Task &&task)
{
    using TaskType = typename std::decay<Task>::type;
    auto *rawTask = new (std::nothrow) TaskType(std::forward<Task>(task));
    if (rawTask == nullptr) {
        return ENOMEM;
    }

    pthread_attr_t attr;
    int ret = pthread_attr_init(&attr);
    if (ret != 0) {
        delete rawTask;
        return ret;
    }
    (void)pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);

    pthread_t tid = 0;
    ret = pthread_create(&tid, &attr, Detail::DetachedTaskEntry<TaskType>, rawTask);
    (void)pthread_attr_destroy(&attr);
    if (ret != 0) {
        delete rawTask;
        return ret;
    }
    return 0;
}
} // namespace ThreadUtils
} // namespace MediaAVCodec
} // namespace OHOS
#endif // AV_CODEC_THREAD_UTILS_H
