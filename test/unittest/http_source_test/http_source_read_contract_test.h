/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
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

#ifndef HTTP_SOURCE_READ_CONTRACT_TEST_H
#define HTTP_SOURCE_READ_CONTRACT_TEST_H

#include <string_view>
#include "gtest/gtest.h"
#include "http_server_demo.h"
#include "http_source_plugin.h"

namespace OHOS::Media::Plugins::HttpPlugin {
class HlsSourceCallback;
class SourceCallback;
}

namespace OHOS::Media::Plugins::HttpPlugin::ReadContract {
enum class Transport { CURL, LOADER };

struct ReadChunk {
    Status status;
    int32_t streamId;
    std::string bytes;
};

class ContractLoader;

class ReadContractTest : public testing::TestWithParam<Transport> {
public:
    static void SetUpTestSuite();
    static void TearDownTestSuite();
    static std::string TransportName(const testing::TestParamInfo<Transport>& info);

protected:
    void SetUp() override;
    void TearDown() override;
    void Register(const std::string& path, std::string bytes);
    void Register(const std::string& path, MediaAVCodec::HttpServerDemo::Response response);
    static std::string LoadFixture(const std::string& path);
    std::string Url(const std::string& path) const;
    Status Open(const std::string& path, const std::string& mimeType = {}, bool selectInitialStreams = false);
    Status Open(const std::shared_ptr<MediaSource>& source);
    int32_t SelectedVideoId() const;

    ReadChunk ReadOnce(int32_t streamId, uint64_t offset, size_t size);
    ReadChunk ReadAvailable(int32_t streamId, uint64_t offset, size_t size);
    void ExpectBytes(int32_t streamId, uint64_t offset, std::string_view expected);
    void ExpectEndOfStream(int32_t streamId, uint64_t offset);
    size_t RequestCount(const std::string& path) const;
    size_t RequestRangeCount(const std::string& path, int64_t start, int64_t length) const;
    std::vector<int64_t> RequestOffsets(const std::string& path) const;
    std::vector<std::string> HttpRequests(const std::string& path) const;

    std::shared_ptr<HttpSourcePlugin> plugin_;

private:
    static std::unique_ptr<MediaAVCodec::HttpServerDemo> server_;
    std::string prefix_;
    std::shared_ptr<SourceCallback> callback_;
    std::shared_ptr<HlsSourceCallback> selection_;
    std::shared_ptr<ContractLoader> loader_;
    std::vector<std::shared_ptr<MediaAVCodec::HttpResponseControl>> responseControls_;
};
} // namespace OHOS::Media::Plugins::HttpPlugin::ReadContract

#endif
