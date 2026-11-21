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

#include "thread_utils.h"

#include <pthread.h>

namespace OHOS {
namespace MediaAVCodec {
namespace ThreadUtils {
namespace Detail {
int StartDetachedTaskImpl(void *(*entry)(void *), void (*deleter)(void *), void *task)
{
    pthread_attr_t attr;
    int ret = pthread_attr_init(&attr);
    if (ret != 0) {
        deleter(task);
        return ret;
    }
    (void)pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);

    pthread_t tid = 0;
    ret = pthread_create(&tid, &attr, entry, task);
    (void)pthread_attr_destroy(&attr);
    if (ret != 0) {
        deleter(task);
        return ret;
    }
    return 0;
}
} // namespace Detail
} // namespace ThreadUtils
} // namespace MediaAVCodec
} // namespace OHOS
