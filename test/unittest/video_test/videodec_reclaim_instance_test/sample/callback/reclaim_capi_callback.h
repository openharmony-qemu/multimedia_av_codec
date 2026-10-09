/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef RECLAIM_CAPI_CALLBACK_H
#define RECLAIM_CAPI_CALLBACK_H

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include "native_avcodec_base.h"

// 解码实例回收测试 sample 层 · C API 回调封装（文件协议工具见 videodec_reclaim_sample.h）
namespace ReclaimTest {
// 回收回调上下文（经 userData 传入，全场景共用一套字段）
struct CapiCbCtx {
    std::mutex mtx;
    std::condition_variable cv;
    bool fired = false;
    std::atomic<int> cbCount{0};
    std::atomic<int32_t> entryConfigure{-1};
    std::atomic<int32_t> destroyRet{-1};
    std::atomic<bool> udOk{false};
    std::atomic<int64_t> entryNs{0};
    std::string threadName;
    void *expectUserData = nullptr;
    OH_AVCodec *codec = nullptr;
};

// 空实现常规回调（仅满足 Configure/Prepare/Start 前置）
void CapiOnError(OH_AVCodec *codec, int32_t errorCode, void *userData);
void CapiOnStreamChanged(OH_AVCodec *codec, OH_AVFormat *format, void *userData);
void CapiOnNeedInputBuffer(OH_AVCodec *codec, uint32_t index, OH_AVBuffer *buffer, void *userData);
void CapiOnNewOutputBuffer(OH_AVCodec *codec, uint32_t index, OH_AVBuffer *buffer, void *userData);
int32_t RegisterNoopCallback(OH_AVCodec *codec);

// 回收回调：入口检查 userData（TC-002）与派发线程名（TC-056），随后在回调内调
// Configure——置位先于派发对客户端可见（TC-020 的 C API 等价观测点；回调内调接口
// 属违约，此处仅客户端侧检查，验证不崩）
void CapiReclaimCallback(OH_AVCodec *codec, void *userData);
// 回调内直接 Destroy：头文件明示允许（"calling OH_VideoDecoder_Destroy within the
// callback is allowed"）——TC-015 违约容错的白名单分支
void CapiDestroyInCallback(OH_AVCodec *codec, void *userData);
// 排序保证场景：仅记录回调入口时刻（TC-013/014）
void CapiOrderingCallback(OH_AVCodec *codec, void *userData);

// 默认 Configure 格式（1920x1080 NV12），尺寸常量见 ReclaimTest::TEST_WIDTH/TEST_HEIGHT
OH_AVFormat *MakeCapiFormat();
} // namespace ReclaimTest
#endif // RECLAIM_CAPI_CALLBACK_H
