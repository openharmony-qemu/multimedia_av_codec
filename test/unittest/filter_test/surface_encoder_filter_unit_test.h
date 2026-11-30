/*
 * Copyright (C) 2026 Huawei Device Co., Ltd.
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
#ifndef HISTREAMER_SURFACE_ENCODER_FILTER_UNIT_TEST_H
#define HISTREAMER_SURFACE_ENCODER_FILTER_UNIT_TEST_H

#include <cstring>
#include "gtest/gtest.h"
#include "surface_encoder_filter.h"
#include "surface_encoder_adapter.h"
#include "muxer_filter.h"
#include "meta/meta.h"
#include "buffer/avbuffer.h"
#include "common/status.h"
#include "filter/filter.h"

namespace OHOS {
namespace Media {
namespace Pipeline {
class SurfaceEncoderFilterUnitTest : public testing::Test {
public:
    static void SetUpTestCase(void);
    static void TearDownTestCase(void);
    void SetUp(void);
    void TearDown(void);

protected:
    std::shared_ptr<SurfaceEncoderFilter> surfaceEncoderFilter_{ nullptr };
};

class SEFEventReceiver : public EventReceiver {
public:
    ~SEFEventReceiver() = default;
    void OnEvent(const Event &event) override
    {
        (void)event;
    }
};

class SEFRecordingEventReceiver : public EventReceiver {
public:
    ~SEFRecordingEventReceiver() = default;
    int32_t eventCount_ = 0;
    EventType lastEventType_ = static_cast<EventType>(-1);
    void OnEvent(const Event &event) override
    {
        eventCount_++;
        lastEventType_ = event.type;
    }
};

class SEFFilterCallback : public FilterCallback {
public:
    SEFFilterCallback() = default;
    Status OnCallback(const std::shared_ptr<Filter> &filter, FilterCallBackCommand cmd, StreamType outType) override
    {
        (void)filter;
        (void)cmd;
        (void)outType;
        return Status::OK;
    }
};

class SEFFilterLinkCallback : public FilterLinkCallback {
public:
    ~SEFFilterLinkCallback() = default;
    void OnLinkedResult(const sptr<AVBufferQueueProducer> &queue, std::shared_ptr<Meta> &meta) override
    {
        (void)queue;
        (void)meta;
    }
    void OnUnlinkedResult(std::shared_ptr<Meta> &meta) override
    {
        (void)meta;
    }
    void OnUpdatedResult(std::shared_ptr<Meta> &meta) override
    {
        (void)meta;
    }
};

class SEFTestFilter : public Filter {
public:
    SEFTestFilter() : Filter("SEFTestFilter", FilterType::FILTERTYPE_MUXER) {}
    ~SEFTestFilter() = default;
    Status OnLinked(StreamType inType, const std::shared_ptr<Meta> &meta,
        const std::shared_ptr<FilterLinkCallback> &callback) override
    {
        (void)inType;
        (void)meta;
        capturedCallback_ = callback;
        return Status::OK;
    }
    std::shared_ptr<FilterLinkCallback> capturedCallback_;
};
}  // namespace Pipeline
}  // namespace Media
}  // namespace OHOS
#endif  // HISTREAMER_SURFACE_ENCODER_FILTER_UNIT_TEST_H
