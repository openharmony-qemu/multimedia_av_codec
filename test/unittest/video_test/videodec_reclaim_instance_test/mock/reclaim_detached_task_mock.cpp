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

#include "reclaim_detached_task_mock.h"

#include <pthread.h>

#include <atomic>

#include "thread_utils.h"

namespace OHOS {
namespace MediaAVCodec {
namespace {
std::atomic<int32_t> g_createErrCode{0};
std::atomic<int32_t> g_detachedTaskStartCount{0};
std::atomic<int32_t> g_detachedTaskDroppedCount{0};
} // namespace

namespace ReclaimTestMock {
void SetDetachedTaskCreateErrCode(int32_t errCode)
{
    g_createErrCode.store(errCode);
}

void ResetDetachedTaskMock()
{
    g_createErrCode.store(0);
    g_detachedTaskStartCount.store(0);
    g_detachedTaskDroppedCount.store(0);
}

int32_t GetDetachedTaskStartCount()
{
    return g_detachedTaskStartCount.load();
}

int32_t GetDetachedTaskDroppedCount()
{
    return g_detachedTaskDroppedCount.load();
}
} // namespace ReclaimTestMock

namespace ThreadUtils {
namespace Detail {
int StartDetachedTaskImpl(void *(*entry)(void *), void (*deleter)(void *), void *task)
{
    g_detachedTaskStartCount.fetch_add(1);
    int32_t errCode = g_createErrCode.load();
    if (errCode != 0) {
        g_detachedTaskDroppedCount.fetch_add(1);
        deleter(task);
        return errCode;
    }

    pthread_attr_t attr;
    int ret = pthread_attr_init(&attr);
    if (ret != 0) {
        g_detachedTaskDroppedCount.fetch_add(1);
        deleter(task);
        return ret;
    }
    (void)pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);

    pthread_t tid = 0;
    ret = pthread_create(&tid, &attr, entry, task);
    (void)pthread_attr_destroy(&attr);
    if (ret != 0) {
        g_detachedTaskDroppedCount.fetch_add(1);
        deleter(task);
        return ret;
    }
    return 0;
}
} // namespace Detail
} // namespace ThreadUtils
} // namespace MediaAVCodec
} // namespace OHOS
