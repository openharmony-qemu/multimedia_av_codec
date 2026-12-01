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
#ifndef HISTREAMER_METADATA_FILTER_UNIT_TEST_H
#define HISTREAMER_METADATA_FILTER_UNIT_TEST_H

#include <cstring>
#include "gtest/gtest.h"
#include "metadata_filter.h"
#include "meta/meta.h"
#include "buffer/avbuffer.h"
#include "common/status.h"
#include "filter/filter.h"

namespace OHOS {
namespace Media {
namespace Pipeline {
class MetaDataFilterUnitTest : public testing::Test {
public:
    static void SetUpTestCase(void);
    static void TearDownTestCase(void);
    void SetUp(void);
    void TearDown(void);

protected:
    std::shared_ptr<MetaDataFilter> metaDataFilter_{ nullptr };
};

class MDFEventReceiver : public EventReceiver {
public:
    ~MDFEventReceiver() = default;
    void OnEvent(const Event &event) override
    {
        (void)event;
    }
};

class MDFFilterCallback : public FilterCallback {
public:
    MDFFilterCallback() = default;
    Status OnCallback(const std::shared_ptr<Filter> &filter, FilterCallBackCommand cmd, StreamType outType) override
    {
        (void)filter;
        (void)cmd;
        (void)outType;
        return Status::OK;
    }
};

class MDFFilterLinkCallback : public FilterLinkCallback {
public:
    ~MDFFilterLinkCallback() = default;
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

class MDFTestFilter : public Filter {
public:
    MDFTestFilter() : Filter("MDFTestFilter", FilterType::FILTERTYPE_MUXER) {}
    ~MDFTestFilter() = default;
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
#endif  // HISTREAMER_METADATA_FILTER_UNIT_TEST_H
