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

#include "http_source_read_contract_test.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <iterator>

#include "hls_source_callback.h"
#include "http_probe_test_utils.h"
#include "test_http_port.h"

namespace OHOS::Media::Plugins::HttpPlugin::ReadContract {
using MediaAVCodec::HttpServerDemo;
namespace {
constexpr size_t IO_CHUNK_SIZE = 4096;
constexpr char BASE_URL[] = "http://127.0.0.1:" AVCODEC_TEST_HTTP_PORT_STR;
constexpr char MEDIA_ROOT[] = "/data/test/media/";
constexpr char RANGE_PREFIX[] = "bytes=";

class LoaderMemory : public AVSharedMemory {
public:
    explicit LoaderMemory(std::string_view bytes) : bytes_(bytes) {}
    uint8_t* GetBase() const override { return reinterpret_cast<uint8_t*>(bytes_.data()); }
    int32_t GetSize() const override { return static_cast<int32_t>(bytes_.size()); }
    uint32_t GetFlags() const override { return FLAGS_READ_WRITE; }

private:
    mutable std::string bytes_;
};
} // namespace

class ContractLoader : public IMediaSourceLoader {
public:
    explicit ContractLoader(std::string prefix) : prefix_(std::move(prefix)) {}
    ~ContractLoader() override { Shutdown(); }

    void Register(const std::string& path, HttpServerDemo::Response response)
    {
        std::lock_guard lock(mutex_);
        resources_.insert_or_assign(path, std::make_shared<const HttpServerDemo::Response>(std::move(response)));
    }

    int32_t Init(std::shared_ptr<IMediaSourceLoadingRequest>& request) override
    {
        std::lock_guard lock(mutex_);
        request_ = request;
        return 0;
    }

    int64_t Open(const std::string& url, const std::map<std::string, std::string>&) override
    {
        if (url.compare(0, prefix_.size(), prefix_) != 0) {
            return 0;
        }
        auto path = url.substr(prefix_.size());
        std::lock_guard lock(mutex_);
        if (stopping_ || resources_.count(path) == 0) {
            return 0;
        }
        const int64_t id = ++lastId_;
        sessions_.emplace(id, std::make_shared<Session>(std::move(path)));
        return id;
    }

    int32_t Read(int64_t id, int64_t offset, int64_t length) override
    {
        std::lock_guard lock(mutex_);
        const auto item = sessions_.find(id);
        if (stopping_ || request_ == nullptr || item == sessions_.end()) {
            return -1;
        }
        const auto& session = item->second;
        auto& history = ranges_[session->path];
        const bool firstRead = history.empty();
        history.emplace_back(offset, length);
        jobs_.emplace_back(Serve, request_, session, resources_.at(session->path),
            ReadRequest {id, offset, length, firstRead});
        return 0;
    }

    int32_t Close(int64_t id) override
    {
        std::lock_guard lock(mutex_);
        const auto item = sessions_.find(id);
        if (item != sessions_.end()) {
            item->second->closed.store(true);
            sessions_.erase(item);
        }
        return 0;
    }

    std::vector<std::pair<int64_t, int64_t>> Ranges(const std::string& path)
    {
        std::lock_guard lock(mutex_);
        const auto item = ranges_.find(path);
        return item == ranges_.end() ? std::vector<std::pair<int64_t, int64_t>>{} : item->second;
    }

    void Shutdown()
    {
        std::vector<std::thread> jobs;
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
            for (const auto& item : sessions_) {
                item.second->closed.store(true);
            }
            sessions_.clear();
            jobs.swap(jobs_);
        }
        for (auto& job : jobs) {
            job.join();
        }
    }

private:
    struct Session {
        explicit Session(std::string resourcePath) : path(std::move(resourcePath)) {}
        const std::string path;
        std::atomic<bool> closed {false};
    };

    struct ReadRequest {
        int64_t id;
        int64_t offset;
        int64_t length;
        bool firstRead;
    };

    static void Serve(const std::shared_ptr<IMediaSourceLoadingRequest>& callback,
        const std::shared_ptr<Session>& session, const std::shared_ptr<const HttpServerDemo::Response>& response,
        const ReadRequest& read)
    {
        const auto& content = read.firstRead || response->subsequentContent.empty() ?
            response->content : response->subsequentContent;
        if (session->closed.load()) {
            return;
        }
        if (read.offset < 0 || static_cast<uint64_t>(read.offset) > content.size() || read.length < -1) {
            callback->FinishLoading(read.id, LoadingRequestError::LOADING_ERROR_NOT_READY);
            return;
        }
        const size_t begin = static_cast<size_t>(read.offset);
        const size_t available = content.size() - begin;
        const size_t count = read.length < 0 ? available : std::min<uint64_t>(available, read.length);
        auto headers = response->headers;
        headers["Content-Length"] = std::to_string(count);
        if (!response->ignoreRange) {
            headers["Accept-Ranges"] = "bytes";
            if (read.length >= 0 && count != 0) {
                headers["Content-Range"] = "bytes " + std::to_string(begin) + "-" +
                    std::to_string(begin + count - 1) + "/" + std::to_string(content.size());
            }
        }
        callback->RespondHeader(read.id, headers, "");
        const auto bytes = std::string_view(content).substr(begin, count);
        for (size_t offset = 0; offset < bytes.size() && !session->closed.load(); offset += IO_CHUNK_SIZE) {
            auto memory = std::make_shared<LoaderMemory>(bytes.substr(offset, IO_CHUNK_SIZE));
            if (callback->RespondData(read.id, static_cast<int64_t>(begin + offset), memory) <= 0) {
                return;
            }
        }
        // AppClient completes as soon as a finite request has received its requested count.
        if (!session->closed.load() && (read.length < 0 || count < static_cast<uint64_t>(read.length) || count == 0)) {
            callback->FinishLoading(read.id, LoadingRequestError::LOADING_ERROR_SUCCESS);
        }
    }

    const std::string prefix_;
    std::mutex mutex_;
    bool stopping_ {false};
    int64_t lastId_ {0};
    std::shared_ptr<IMediaSourceLoadingRequest> request_;
    std::map<std::string, std::shared_ptr<const HttpServerDemo::Response>> resources_;
    std::map<int64_t, std::shared_ptr<Session>> sessions_;
    std::map<std::string, std::vector<std::pair<int64_t, int64_t>>> ranges_;
    std::vector<std::thread> jobs_;
};

std::unique_ptr<HttpServerDemo> ReadContractTest::server_;

void ReadContractTest::SetUpTestSuite()
{
    server_ = std::make_unique<HttpServerDemo>();
    server_->StartServer();
}

void ReadContractTest::TearDownTestSuite()
{
    server_->StopServer();
    server_.reset();
}

std::string ReadContractTest::TransportName(const testing::TestParamInfo<Transport>& info)
{
    return info.param == Transport::CURL ? "Curl" : "Loader";
}

void ReadContractTest::SetUp()
{
    const auto* info = testing::UnitTest::GetInstance()->current_test_info();
    prefix_ = std::string("/read-contract/") + info->name() + "/";
    plugin_ = std::make_shared<HttpSourcePlugin>("read-contract");
    callback_ = std::make_shared<SourceCallback>();
    ASSERT_EQ(plugin_->SetCallback(callback_), Status::OK);
    if (GetParam() == Transport::LOADER) {
        loader_ = std::make_shared<ContractLoader>(std::string(BASE_URL) + prefix_);
    }
}

void ReadContractTest::TearDown()
{
    for (const auto& control : responseControls_) {
        control->Release();
    }
    plugin_->SetInterruptState(true);
    if (selection_ != nullptr) {
        selection_->Stop();
    }
    if (loader_ != nullptr) {
        loader_->Shutdown();
    }
    EXPECT_EQ(plugin_->Deinit(), Status::OK);
    HttpServerDemo::ClearContent();
}

void ReadContractTest::Register(const std::string& path, std::string bytes)
{
    HttpServerDemo::Response response;
    response.content = std::move(bytes);
    Register(path, std::move(response));
}

void ReadContractTest::Register(const std::string& path, HttpServerDemo::Response response)
{
    if (response.control != nullptr) {
        responseControls_.push_back(response.control);
    }
    HttpServerDemo::RegisterResponse(prefix_ + path, response);
    if (loader_ != nullptr) {
        loader_->Register(path, std::move(response));
    }
}

std::string ReadContractTest::LoadFixture(const std::string& path)
{
    std::ifstream file(std::string(MEDIA_ROOT) + path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::string ReadContractTest::Url(const std::string& path) const
{
    return BASE_URL + prefix_ + path;
}

Status ReadContractTest::Open(const std::string& path, const std::string& mimeType, bool selectInitialStreams)
{
    if (selectInitialStreams) {
        selection_ = std::make_shared<HlsSourceCallback>(plugin_);
        const auto status = plugin_->SetCallback(selection_);
        if (status != Status::OK) {
            return status;
        }
    }
    auto source = std::make_shared<MediaSource>(Url(path));
    source->mimeType_ = mimeType;
    const auto status = Open(source);
    if (status == Status::OK && selection_ != nullptr && !selection_->WaitSelected()) {
        ADD_FAILURE() << "Source did not complete its initial stream-selection handshake: " << path;
        return Status::ERROR_UNKNOWN;
    }
    return status;
}

Status ReadContractTest::Open(const std::shared_ptr<MediaSource>& source)
{
    if (loader_ != nullptr) {
        source->sourceLoader_ = loader_;
    }
    const auto status = plugin_->SetSource(source);
    if (status == Status::OK) {
        plugin_->SetReadBlockingFlag(false);
    }
    return status;
}

int32_t ReadContractTest::SelectedVideoId() const
{
    return selection_ == nullptr ? -1 : selection_->VideoId();
}

ReadChunk ReadContractTest::ReadOnce(int32_t streamId, uint64_t offset, size_t size)
{
    std::shared_ptr<Buffer> buffer;
    const auto status = plugin_->Read(streamId, buffer, offset, size);
    if (buffer == nullptr || buffer->GetMemory() == nullptr) {
        return {status, streamId, {}};
    }
    const auto memory = buffer->GetMemory();
    const auto count = memory->GetSize();
    if (count > size) {
        ADD_FAILURE() << "Read returned " << count << " bytes for a request of " << size;
        return {Status::ERROR_UNKNOWN, buffer->streamID, {}};
    }
    if (count == 0) {
        return {status, buffer->streamID, {}};
    }
    return {status, buffer->streamID, std::string(reinterpret_cast<const char*>(memory->GetReadOnlyData()), count)};
}

ReadChunk ReadContractTest::ReadAvailable(int32_t streamId, uint64_t offset, size_t size)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(SnifferTest::WAIT_MS);
    ReadChunk chunk {Status::ERROR_AGAIN, streamId, {}};
    do {
        chunk = ReadOnce(streamId, offset, size);
        if ((chunk.status != Status::OK && chunk.status != Status::ERROR_AGAIN) ||
            chunk.streamId != streamId || !chunk.bytes.empty()) {
            return chunk;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(SnifferTest::POLL_MS));
    } while (std::chrono::steady_clock::now() < deadline);
    return chunk;
}

void ReadContractTest::ExpectBytes(int32_t streamId, uint64_t offset, std::string_view expected)
{
    size_t verified = 0;
    while (verified < expected.size()) {
        SCOPED_TRACE(offset + verified);
        const auto requestSize = std::min(IO_CHUNK_SIZE, expected.size() - verified);
        const auto result = ReadAvailable(streamId, offset + verified, requestSize);
        ASSERT_EQ(result.status, Status::OK);
        ASSERT_EQ(result.streamId, streamId);
        ASSERT_FALSE(result.bytes.empty());
        ASSERT_TRUE(result.bytes == expected.substr(verified, result.bytes.size()));
        verified += result.bytes.size();
    }
}

void ReadContractTest::ExpectEndOfStream(int32_t streamId, uint64_t offset)
{
    const auto result = ReadAvailable(streamId, offset, IO_CHUNK_SIZE);
    EXPECT_EQ(result.status, Status::END_OF_STREAM);
    EXPECT_EQ(result.streamId, streamId);
    EXPECT_TRUE(result.bytes.empty());
}

std::vector<std::string> ReadContractTest::HttpRequests(const std::string& path) const
{
    return HttpServerDemo::GetRequests(prefix_ + path);
}

size_t ReadContractTest::RequestCount(const std::string& path) const
{
    return loader_ == nullptr ? HttpRequests(path).size() : loader_->Ranges(path).size();
}

size_t ReadContractTest::RequestRangeCount(const std::string& path, int64_t start, int64_t length) const
{
    if (loader_ != nullptr) {
        const auto ranges = loader_->Ranges(path);
        return std::count(ranges.begin(), ranges.end(), std::make_pair(start, length));
    }
    const auto ranges = SnifferTest::RequestRanges(HttpRequests(path));
    const auto expected = RANGE_PREFIX + std::to_string(start) + "-" + std::to_string(start + (length - 1));
    return std::count(ranges.begin(), ranges.end(), expected);
}

std::vector<int64_t> ReadContractTest::RequestOffsets(const std::string& path) const
{
    std::vector<int64_t> offsets;
    if (loader_ != nullptr) {
        for (const auto& range : loader_->Ranges(path)) {
            offsets.push_back(range.first);
        }
        return offsets;
    }
    for (const auto& range : SnifferTest::RequestRanges(HttpRequests(path))) {
        int64_t start = 0;
        if (!range.empty()) {
            const auto conversion = std::from_chars(range.data() + sizeof(RANGE_PREFIX) - 1,
                range.data() + range.size(), start);
            EXPECT_EQ(conversion.ec, std::errc{}) << range;
        }
        offsets.push_back(start);
    }
    return offsets;
}
} // namespace OHOS::Media::Plugins::HttpPlugin::ReadContract
