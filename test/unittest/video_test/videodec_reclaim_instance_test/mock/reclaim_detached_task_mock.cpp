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
std::atomic<int32_t> gCreateErrCode{0};
std::atomic<int32_t> gDetachedTaskStartCount{0};
std::atomic<int32_t> gDetachedTaskDroppedCount{0};
} // namespace

namespace ReclaimTestMock {
void SetDetachedTaskCreateErrCode(int32_t errCode)
{
    gCreateErrCode.store(errCode);
}

void ResetDetachedTaskMock()
{
    gCreateErrCode.store(0);
    gDetachedTaskStartCount.store(0);
    gDetachedTaskDroppedCount.store(0);
}

int32_t GetDetachedTaskStartCount()
{
    return gDetachedTaskStartCount.load();
}

int32_t GetDetachedTaskDroppedCount()
{
    return gDetachedTaskDroppedCount.load();
}
} // namespace ReclaimTestMock

namespace ThreadUtils {
namespace Detail {
int StartDetachedTaskImpl(void *(*entry)(void *), void (*deleter)(void *), void *task)
{
    gDetachedTaskStartCount.fetch_add(1);
    int32_t errCode = gCreateErrCode.load();
    if (errCode != 0) {
        gDetachedTaskDroppedCount.fetch_add(1);
        deleter(task);
        return errCode;
    }

    pthread_attr_t attr;
    int ret = pthread_attr_init(&attr);
    if (ret != 0) {
        gDetachedTaskDroppedCount.fetch_add(1);
        deleter(task);
        return ret;
    }
    (void)pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);

    pthread_t tid = 0;
    ret = pthread_create(&tid, &attr, entry, task);
    (void)pthread_attr_destroy(&attr);
    if (ret != 0) {
        gDetachedTaskDroppedCount.fetch_add(1);
        deleter(task);
        return ret;
    }
    return 0;
}
} // namespace Detail
} // namespace ThreadUtils
} // namespace MediaAVCodec
} // namespace OHOS
