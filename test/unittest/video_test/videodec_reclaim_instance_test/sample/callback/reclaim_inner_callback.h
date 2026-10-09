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

#ifndef RECLAIM_INNER_CALLBACK_H
#define RECLAIM_INNER_CALLBACK_H

#include <memory>
#include "avcodec_common.h"

// 解码实例回收测试 sample 层 · inner API 回调封装与默认格式
namespace OHOS {
namespace MediaAVCodec {
// 全空实现 MediaCodecCallback：仅满足 Configure/Prepare/Start 前置，不处理数据
class TestVideoDecCallback : public MediaCodecCallback {
public:
    ~TestVideoDecCallback() override = default;
    void OnError(AVCodecErrorType errorType, int32_t errorCode) override;
    void OnOutputFormatChanged(const Format &format) override;
    void OnInputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer) override;
    void OnOutputBufferAvailable(uint32_t index, std::shared_ptr<AVBuffer> buffer) override;
};

// 默认 Configure 格式（1920x1080 NV12），尺寸常量见 ReclaimTest::TEST_WIDTH/TEST_HEIGHT
Format MakeDefaultFormat();
} // namespace MediaAVCodec
} // namespace OHOS
#endif // RECLAIM_INNER_CALLBACK_H
