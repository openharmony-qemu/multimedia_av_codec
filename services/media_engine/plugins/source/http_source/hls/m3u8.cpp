/*
 * Copyright (c) 2024-2025 Huawei Device Co., Ltd.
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
#define HST_LOG_TAG "M3U8"

#include <algorithm>
#include <utility>
#include <sstream>
#include <iomanip>
#include <unordered_set>
#include <unordered_map>
#include <cstdint>
#include <ctime>
#include <limits>
#include "m3u8.h"
#include "base64_utils.h"
#include "utils/time_utils.h"
#include "safe_arithmetic.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {
namespace {
constexpr uint32_t MAX_LOOP = 16;
constexpr uint32_t DRM_UUID_OFFSET = 12;
constexpr uint32_t DRM_PSSH_TITLE_LEN = 16;
constexpr uint32_t WAIT_KEY_SLEEP_TIME = 10;
constexpr uint32_t MAX_DOWNLOAD_TIME = 500;
constexpr uint64_t BAND_WIDTH_LIMIT = 3 * 1024 * 1024;
constexpr uint32_t DEFAULT_HEADER_SIZE = 1 * 1024 * 1024;
constexpr uint32_t DEFAULT_MAX_SIZE = 100 * 1024 * 1024;
constexpr uint32_t MAX_PSSH_BASE64_LEN = 2730;
constexpr size_t MAX_FRAGMENT_COUNT = 1000000;  // max segments in a single m3u8 playlist
constexpr double SECOND_TO_NANOSECOND = static_cast<double>(S_2_NS);
constexpr uint64_t HALF_SECOND_NS = S_2_NS / 2;  // rounding offset for EXTINF second precision
constexpr uint64_t MAX_UINT64_NUM = std::numeric_limits<uint64_t>::max();
// Upper bound for EXT-X-START TIME-OFFSET (seconds). Prevents double→int64 overflow
// when converting to nanoseconds: INT64_MAX / S_2_NS ≈ 9.22e9 seconds.
constexpr double MAX_TIME_OFFSET_SEC = static_cast<double>(std::numeric_limits<int64_t>::max()) /
    static_cast<double>(S_2_NS);
constexpr uint32_t MAX_EXTRACT_NUMBER_DIGITS = 19; // 19 digits always fits in uint64_t
constexpr uint64_t DECIMAL_BASE = 10;
const char DRM_PSSH_TITLE[] = "data:text/plain;";
constexpr char EXT_X_DEFINE_TAG[] = "#EXT-X-DEFINE";
static const std::unordered_map<std::string, M3U8MediaType> kTypeMap = {
    {"AUDIO", M3U8MediaType::M3U8_MEDIA_TYPE_AUDIO},
    {"VIDEO", M3U8MediaType::M3U8_MEDIA_TYPE_VIDEO},
    {"SUBTITLES", M3U8MediaType::M3U8_MEDIA_TYPE_SUBTITLES},
    {"CLOSED-CAPTIONS", M3U8MediaType::M3U8_MEDIA_TYPE_CLOSED_CAPTIONS}
};
static const std::unordered_set<std::string> VIDEO_CODECS = {
    "mp4v", "avc1", "hev1", "svc1", "mvc1", "mvc2", "sevc", "s263", "hvc1"
};

using TagUpdater = void (M3U8::*)(std::shared_ptr<Tag>&, M3U8Info&);
struct TagUpdaterEntry { HlsTag tag; TagUpdater updater; };

static const TagUpdaterEntry TAG_UPDATER_TABLE[] = {
    {HlsTag::EXTXPLAYLISTTYPE,          &M3U8::UpdatePlaylistType},
    {HlsTag::EXTXTARGETDURATION,        &M3U8::UpdateTargetDuration},
    {HlsTag::EXTXMEDIASEQUENCE,         &M3U8::UpdateMediaSequence},
    {HlsTag::EXTXDISCONTINUITYSEQUENCE, &M3U8::UpdateDiscontSequence},
    {HlsTag::EXTINF,                    &M3U8::UpdateExtInf},
    {HlsTag::URI,                       &M3U8::UpdateUri},
    {HlsTag::EXTXBYTERANGE,             &M3U8::UpdateByteRange},
    {HlsTag::EXTXDISCONTINUITY,         &M3U8::UpdateDiscontinuity},
    {HlsTag::EXTXKEY,                   &M3U8::UpdateKey},
    {HlsTag::EXTXMAP,                   &M3U8::UpdateMap},
    {HlsTag::EXTXSKIP,                  &M3U8::UpdateSkip},
    {HlsTag::EXTXSTART,                 &M3U8::UpdateStart},
    {HlsTag::EXTXPROGRAMDATETIME,       &M3U8::UpdateProgramDateTime},
    {HlsTag::EXTXDATERANGE,             &M3U8::UpdateDateRange},
};

bool StrHasPrefix(const std::string &str, const std::string &prefix)
{
    return str.find(prefix) == 0;
}

}

std::string UriJoin(std::string& baseUrl, const std::string& uri)
{
    if ((uri.find("http://") != std::string::npos) || (uri.find("https://") != std::string::npos)) {
        return uri;
    } else if (uri.find("//") == 0) { // start with "//"
        return baseUrl.substr(0, baseUrl.find('/')) + uri;
    } else if (uri.find('/') == 0) {
        auto pos = baseUrl.find('/', strlen("https://"));
        return baseUrl.substr(0, pos) + uri;
    } else {
        std::string::size_type pos = baseUrl.find('?');
        std::string uriMain = (pos != std::string::npos) ? baseUrl.substr(0, pos) : baseUrl;
        pos = uriMain.rfind('/');
        if (pos == std::string::npos) {
            return uri;
        }
        return uriMain.substr(0, pos + 1) + uri;
    }
}

M3U8::M3U8(const std::string &uri, const std::string &name,
    const std::unordered_map<std::string, std::string> tagMasterMap,
    StatusCallbackFunc statusCallback,
    std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader)
    : uri_(std::move(uri)), name_(std::move(name))
{
    sourceLoader_ = sourceLoader;
    tagMasterMap_ = tagMasterMap;
    monitorStatusCallback_ = statusCallback;
    InitTagUpdatersMap();
}

M3U8::~M3U8()
{
    if (downloader_) {
        downloader_ = nullptr;
    }
    if (downloaderHeader_) {
        downloaderHeader_ = nullptr;
    }
    delete[] fmp4Header_;
    fmp4Header_ = nullptr;
    {
        std::unique_lock<std::shared_mutex> lock(keyMutex_);
        for (auto& [index, keyInfo] : keyInfos_) {
            (void)memset_s(keyInfo.key_, sizeof(keyInfo.key_), 0, sizeof(keyInfo.key_));
        }
        keyInfos_.clear();
    }
    NZERO_LOG(memset_s(key_, sizeof(key_), 0, sizeof(key_)));
    NZERO_LOG(memset_s(iv_, sizeof(iv_), 0, sizeof(iv_)));
}

void M3U8::SetDownloadCallback(const std::shared_ptr<DownloadMetricsInfo> &callback)
{
    downloadCallback_ = callback;
}

bool M3U8::Update(const std::string& playList, bool isNeedCleanFiles, uint64_t totalKeyIndex)
{
    if (playList_ == playList) {
        MEDIA_LOG_I("playlist does not change ");
        return true;
    }
    if (!StrHasPrefix(playList, "#EXTM3U")) {
        MEDIA_LOG_I("playlist doesn't start with #EXTM3U");
        return false;
    }
    if (playList.find("\n#EXT-X-STREAM-INF:") != std::string::npos) {
        MEDIA_LOG_I("Not a media playlist, but a master playlist!");
        return false;
    }
    if (isNeedCleanFiles) {
        files_.clear();
        segmentOffsets_.clear();
    }
    MEDIA_LOG_I("media playlist");
    std::pair<std::list<std::shared_ptr<Tag>>, std::unordered_map<std::string, std::string>> ret;
    if (playList.find(EXT_X_DEFINE_TAG) != std::string::npos) {
        std::unordered_map<std::string, std::string> tagMasterMap;
        std::unordered_map<std::string, std::string> tagUriMap;
        if (playList.find("IMPORT") != std::string::npos && !tagMasterMap_.empty()) {
            tagMasterMap = tagMasterMap_;
        }
        if (!uri_.empty() && uri_.find("?") != std::string::npos) {
            tagUriMap = ParseUriQuery(uri_);
        }
        ret = ParseEntries(playList, tagMasterMap, tagUriMap);
    } else {
        ret = ParseEntries(playList);
    }
    std::list<std::shared_ptr<Tag>> tags = ret.first;
    totalKeyIndex_ = totalKeyIndex;
    UpdateFromTags(tags);
    MEDIA_LOG_I("UpdateFromTags done, isInterruptNeed " PUBLIC_LOG_D32, isInterruptNeeded_.load());
    tags.clear();
    playList_ = playList;
    return true;
}

void M3U8::InitTagUpdatersMap()
{
    for (const auto& entry : TAG_UPDATER_TABLE) {
        auto updater = entry.updater;
        tagUpdatersMap_[entry.tag] = [this, updater](std::shared_ptr<Tag>& tag, M3U8Info& info) {
            (this->*updater)(tag, info);
        };
    }
}

void M3U8::UpdatePlaylistType(std::shared_ptr<Tag>& tag, M3U8Info& info)
{
    FALSE_RETURN(tag != nullptr);
    FALSE_RETURN(IsSingleValueSection(tag->GetType()));
    auto svTag = std::static_pointer_cast<SingleValueTag>(tag);
    bLive_ = svTag->GetValue().QuotedString() != "VOD";
    if (sourceLoader_ != nullptr && sourceLoader_->GetenableOfflineCache()) {
        sourceLoader_->Close(-1);
    }
}

void M3U8::UpdateTargetDuration(std::shared_ptr<Tag>& tag, M3U8Info& info)
{
    FALSE_RETURN(tag != nullptr);
    std::ignore = info;
    FALSE_RETURN(IsSingleValueSection(tag->GetType()));
    auto svTag = std::static_pointer_cast<SingleValueTag>(tag);
    uint64_t dur;
    if (SafeMul<uint64_t>(svTag->GetValue().Decimal(), S_2_NS, dur)) {
        targetDuration_ = dur;
    } else {
        MEDIA_LOG_W("EXT-X-TARGETDURATION overflow, keep 0");
    }
}

void M3U8::UpdateMediaSequence(std::shared_ptr<Tag>& tag, M3U8Info& info)
{
    FALSE_RETURN(tag != nullptr);
    std::ignore = info;
    FALSE_RETURN(IsSingleValueSection(tag->GetType()));
    auto svTag = std::static_pointer_cast<SingleValueTag>(tag);
    sequence_ = svTag->GetValue().Decimal();
    initSequence_ = sequence_;
}

void M3U8::UpdateDiscontSequence(std::shared_ptr<Tag>& tag, M3U8Info& info)
{
    FALSE_RETURN(tag != nullptr);
    FALSE_RETURN(IsSingleValueSection(tag->GetType()));
    auto svTag = std::static_pointer_cast<SingleValueTag>(tag);
    discontSequence_ = static_cast<int64_t>(svTag->GetValue().Decimal());
    info.discontinuity = true;
}

void M3U8::UpdateExtInf(std::shared_ptr<Tag>& tag, M3U8Info& info)
{
    FALSE_RETURN(tag != nullptr);
    GetExtInf(tag, info.duration);
}

void M3U8::UpdateUri(std::shared_ptr<Tag>& tag, M3U8Info& info)
{
    FALSE_RETURN(tag != nullptr);
    FALSE_RETURN(IsSingleValueSection(tag->GetType()));
    auto svTag = std::static_pointer_cast<SingleValueTag>(tag);
    info.uri = UriJoin(uri_, svTag->GetValue().QuotedString());
}

void M3U8::UpdateByteRange(std::shared_ptr<Tag>& tag, M3U8Info& info)
{
    FALSE_RETURN(tag != nullptr);
    std::ignore = info;
    FALSE_RETURN(IsSingleValueSection(tag->GetType()));
    auto svTag = std::static_pointer_cast<SingleValueTag>(tag);
    std::string value = svTag->GetValue().QuotedString();
    std::shared_ptr<Attribute> attr = std::make_shared<Attribute>("BYTERANGE", value);
    auto byteRange = attr->GetByteRange();
    if (byteRange.second > DEFAULT_MAX_SIZE) {
        MEDIA_LOG_W("ByteRange length too large: %{public}zu, reject", byteRange.second);
        return;
    }
    if (byteRange.first > static_cast<size_t>(std::numeric_limits<int64_t>::max()) - byteRange.second) {
        MEDIA_LOG_W("ByteRange offset + length overflow, reject");
        return;
    }
    offset_ = static_cast<int64_t>(byteRange.first);
    length_ = static_cast<int64_t>(byteRange.second);
    if (!isHeaderReady_.load()) {
        isPureByteRange_.store(true);
    }
}

void M3U8::UpdateDiscontinuity(std::shared_ptr<Tag>& tag, M3U8Info& info)
{
    std::ignore = tag;
    discontSequence_++;
    info.discontinuity = true;
}

void M3U8::UpdateKey(std::shared_ptr<Tag>& tag, M3U8Info& info)
{
    std::ignore = info;
    PrepareDecrptionKeys(tag);
}

void M3U8::UpdateMap(std::shared_ptr<Tag>& tag, M3U8Info& info)
{
    FALSE_RETURN(tag != nullptr);
    std::ignore = info;
    FALSE_RETURN(IsAttributesSection(tag->GetType()));
    auto attrTag = std::static_pointer_cast<AttributesTag>(tag);
    ParseMap(attrTag);
}

void M3U8::UpdateSkip(std::shared_ptr<Tag>& tag, M3U8Info& info)
{
    FALSE_RETURN(tag != nullptr);
    std::ignore = info;
    FALSE_RETURN(IsAttributesSection(tag->GetType()));
    auto item = std::static_pointer_cast<AttributesTag>(tag);
    auto skipSegmentsNum = item->GetAttributeByName("SKIPPED-SEGMENTS");
    if (skipSegmentsNum) {
        skipSegmentsNum_ = skipSegmentsNum->Decimal();
    }
}

void M3U8::UpdateStart(std::shared_ptr<Tag>& tag, M3U8Info& info)
{
    FALSE_RETURN(tag != nullptr);
    std::ignore = info;
    FALSE_RETURN(IsAttributesSection(tag->GetType()));
    auto item = std::static_pointer_cast<AttributesTag>(tag);
    auto precise = item->GetAttributeByName("PRECISE");
    if (precise) {
        precise_ = (precise->QuotedString() == "YES") ? true : false;
    }
    auto timeOffset = item->GetAttributeByName("TIME-OFFSET");
    if (timeOffset) {
        double offsetSec = timeOffset->FloatingPoint();
        if (std::isfinite(offsetSec) && std::abs(offsetSec) <= MAX_TIME_OFFSET_SEC) {
            timeOffset_ = static_cast<int64_t>(offsetSec * SECOND_TO_NANOSECOND);
        }
    }
    isStart_ = true;
}

void M3U8::UpdateProgramDateTime(std::shared_ptr<Tag>& tag, M3U8Info& info)
{
    FALSE_RETURN(tag != nullptr);
    std::ignore = info;
    FALSE_RETURN(IsSingleValueSection(tag->GetType()));
    auto svTag = std::static_pointer_cast<SingleValueTag>(tag);
    currentProgramDateTime_ = svTag->GetValue().QuotedString();
    MEDIA_LOG_I("currentProgramDateTime_: " PUBLIC_LOG_S, currentProgramDateTime_.c_str());
}

void M3U8::UpdateDateRange(std::shared_ptr<Tag>& tag, M3U8Info& info)
{
    FALSE_RETURN(tag != nullptr);
    std::ignore = info;
    FALSE_RETURN(IsAttributesSection(tag->GetType()));
    auto attrTag = std::static_pointer_cast<AttributesTag>(tag);
    ParseDateRange(attrTag);
}

void M3U8::PrepareDecrptionKeys(std::shared_ptr<Tag>& tag)
{
    FALSE_RETURN(tag != nullptr);
    FALSE_RETURN(IsAttributesSection(tag->GetType()));
    if (sourceLoader_ != nullptr && sourceLoader_->GetenableOfflineCache()) {
        sourceLoader_->Close(-1);
    }
    isDecryptAble_ = true;
    auto oldKeyUri = keyUri_;
    auto oldMethod = method_;
    uint8_t oldIv[sizeof(iv_)];
    NZERO_LOG(memcpy_s(oldIv, sizeof(oldIv), iv_, sizeof(iv_)));
    bool oldHasExplicitIv = hasExplicitIv_.load();
    ParseKey(std::static_pointer_cast<AttributesTag>(tag));
    auto keyUri = std::static_pointer_cast<AttributesTag>(tag)->GetAttributeByName("URI");
    FALSE_RETURN(keyUri != nullptr);
    if (oldKeyUri != nullptr && keyUri_ != nullptr && *oldKeyUri == *keyUri_ &&
        oldMethod != nullptr && method_ != nullptr && *oldMethod == *method_ &&
        oldHasExplicitIv == hasExplicitIv_.load() && memcmp(oldIv, iv_, sizeof(iv_)) == 0) {
        MEDIA_LOG_I("Same decryption key, skip redundant download");
        return;
    }
    isDecryptKeyReady_.store(false);
    if ((keyUri_->length() > DRM_PSSH_TITLE_LEN) && (keyUri_->substr(0, DRM_PSSH_TITLE_LEN) == DRM_PSSH_TITLE)) {
        ProcessDrmInfos();
    } else {
        KeyInfo keyInfo;
        std::copy(std::begin(iv_), std::end(iv_), std::begin(keyInfo.iv_));
        keyInfo.hasExplicitIv_ = hasExplicitIv_.load();
        keyInfo.uri_ = *keyUri_;
        {
            std::unique_lock<std::shared_mutex> lock(keyMutex_);
            if (keyIndex_ < MAX_UINT64_NUM) {
                keyIndex_++;
            } else {
                MEDIA_LOG_W("keyIndex_ overflow, skip increment");
            }
            if (totalKeyIndex_ > MAX_UINT64_NUM - keyIndex_) {
                MEDIA_LOG_W("keyInfo.index_ overflow, clamped to MAX_UINT64_NUM");
                keyInfo.index_ = MAX_UINT64_NUM;
            } else {
                keyInfo.index_ = keyIndex_ + totalKeyIndex_;
            }
            keyInfos_[keyInfo.index_] = keyInfo;
        }
    }
}

void M3U8::ParseMap(const std::shared_ptr<AttributesTag>& tag)
{
    FALSE_RETURN(tag != nullptr);
    std::string uri;
    auto uriAttribute = tag->GetAttributeByName("URI");
    if (uriAttribute) {
        if (uriAttribute->QuotedString().empty()) {
            return;
        }
        uri = UriJoin(uri_, uriAttribute->QuotedString());
    }
    auto byteRangeAttribute = tag->GetAttributeByName("BYTERANGE");
    size_t offset = 0;
    size_t length = 0;
    if (byteRangeAttribute) {
        offset = byteRangeAttribute->GetByteRange().first;
        length = byteRangeAttribute->GetByteRange().second;
    }
    if (isHeaderReady_.load()) {
        return;
    }
    if (length > 0 && length < DEFAULT_MAX_SIZE) {
        FALSE_RETURN_MSG(offset <= std::numeric_limits<size_t>::max() - length,
            "ParseMap: offset + length overflow, offset " PUBLIC_LOG_ZU ", length " PUBLIC_LOG_ZU, offset, length);
        AutoLock lock(headerMutex_);
        if (fmp4Header_ != nullptr) {
            delete[] fmp4Header_;
            fmp4Header_ = nullptr;
        }
        downloadHeaderLen_ = 0;
        fmp4Header_ = new uint8_t[length + 1]; // 1
        fmp4HeaderLen = length + 1;
    }
    fmp4HeaderUri_ = uri;
    DownloadMap(uri, offset, length);
    AutoLock lock(sleepMutex_);
    sleepCond_.WaitFor(lock, WAIT_KEY_SLEEP_TIME * MAX_DOWNLOAD_TIME, [this]() {
        return isInterruptNeeded_.load() || isHeaderReady_.load();
    });
    MEDIA_LOG_I("x-map download %{public}u, is ready: %{public}d", downloadHeaderLen_, isHeaderReady_.load());
}

int64_t M3U8::CalculateDateTimeOffset(const std::string& programDateTime, const std::string& startDate)
{
    auto parseDateTime = [](const std::string& datetimeStr) -> double {
        if (datetimeStr.empty()) {
            return 0.0;
        }

        std::tm timeinfo = {};
        std::istringstream ss(datetimeStr);
        ss >> std::get_time(&timeinfo, "%Y-%m-%dT%H:%M:%S");
        if (ss.fail()) {
            return 0.0;
        }
        #if defined(_WIN32) || defined(_MSC_VER)
            time_t timestamp = _mkgmtime(&timeinfo);
        #else
            time_t timestamp = timegm(&timeinfo);
        #endif
        return static_cast<double>(timestamp);
    };
    double programTime = parseDateTime(programDateTime);
    double startTime = parseDateTime(startDate);
    MEDIA_LOG_I("programTime: " PUBLIC_LOG_D32 " startTime: " PUBLIC_LOG_D32,
        static_cast<int32_t>(programTime), static_cast<int32_t>(startTime));
    // Convert seconds delta to nanoseconds (int64_t).
    double deltaSec = startTime - programTime;
    if (!std::isfinite(deltaSec) || std::abs(deltaSec) > MAX_TIME_OFFSET_SEC) {
        return 0;
    }
    return static_cast<int64_t>(deltaSec * SECOND_TO_NANOSECOND);
}

void M3U8::ParseDateRange(const std::shared_ptr<AttributesTag>& tag)
{
    FALSE_RETURN(tag != nullptr);
    if (currentProgramDateTime_.empty()) {
        return;
    }
    auto dateRange = std::make_shared<DateRange>();
    auto idAttr = tag->GetAttributeByName("ID");
    if (idAttr) {
        dateRange->id = idAttr->QuotedString();
    }
    
    auto classAttr = tag->GetAttributeByName("CLASS");
    if (classAttr) {
        dateRange->classify = classAttr->QuotedString();
    }
    
    auto startDateAttr = tag->GetAttributeByName("START-DATE");
    if (startDateAttr && !currentProgramDateTime_.empty()) {
        std::string startDateStr = startDateAttr->QuotedString();
        dateRange->start = CalculateDateTimeOffset(currentProgramDateTime_, startDateStr);
    }
    
    auto durationAttr = tag->GetAttributeByName("DURATION");
    if (durationAttr) {
        double durSec = durationAttr->FloatingPoint();
        // Single-attribute parse: on overflow/non-finite, keep dateRange->duration=0 (silent downgrade, no abort).
        if (std::isfinite(durSec) && durSec >= 0) {
            int64_t dur = 0;
            if (SafeDoubleToInt64(durSec * SECOND_TO_NANOSECOND, dur)) {
                dateRange->duration = dur;
            }
        }
    }
    
    auto assetListAttr = tag->GetAttributeByName("X-ASSET-LIST");
    if (assetListAttr) {
        dateRange->assetList = assetListAttr->QuotedString();
    }
 
    for (const auto& attr : tag->GetAllAttributes()) {
        if (attr) {
            dateRange->contents[attr->GetName()] = attr->QuotedString();
        }
    }
    dateRanges_.emplace_back(dateRange);
    MEDIA_LOG_I("Parsed DateRange: ID=%{public}s, CLASS=%{public}s, assetList=%{public}s",
        dateRange->id.c_str(), dateRange->classify.c_str(), dateRange->assetList.c_str());
}

void M3U8::InitDownloadHeader()
{
    if (sourceLoader_ != nullptr) {
        downloaderHeader_ = std::make_shared<Downloader>("HlsSourceMap", sourceLoader_);
    } else {
        downloaderHeader_ = std::make_shared<Downloader>("HlsSourceMap");
    }
}

void M3U8::DownloadMap(const std::string& uri, size_t offset, size_t length)
{
    if (uri.empty()) {
        return;
    }
    InitializeDownloadHeader(uri, offset, length);
    StartDownload();
}

void M3U8::InitializeDownloadHeader(const std::string& uri, size_t offset, size_t length)
{
    FALSE_RETURN(!uri.empty());
    InitDownloadHeader();
    if (downloaderHeader_ != nullptr && downloadCallback_ != nullptr) {
        downloaderHeader_->SetDownloadCallback(downloadCallback_);
    }
    downloaderHeader_->Init();
    auto weakDownloader = weak_from_this();
    dataSaveHeader_ = [weakDownloader](uint8_t *&&data, uint32_t &&len, bool &&notBlock) -> uint32_t {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_V_MSG(shareDownloader != nullptr, 0u, "dataSaveHeader, M3U8 map downloader already destructed.");
        return shareDownloader->SaveMapData(std::forward<decltype(data)>(data), std::forward<decltype(len)>(len),
            notBlock);
    };
    statusCallback_ = [weakDownloader](DownloadStatus &&status, std::shared_ptr<Downloader> d,
        std::shared_ptr<DownloadRequest> &request) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "statusCb, M3U8 map downloader already destructed.");
        shareDownloader->OnDownloadStatus(std::forward<decltype(status)>(status), shareDownloader->downloaderHeader_,
            std::forward<decltype(request)>(request));
    };
    auto downloadDoneCallback = [weakDownloader] (const std::string &url, const std::string& location) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "downloadDoneCb, M3U8 map downloader already destructed.");
        shareDownloader->UpdateDownloadFinished(url, location);
    };
    auto realStatusCallback = [weakDownloader](DownloadStatus &&status, std::shared_ptr<Downloader> &downloader,
        std::shared_ptr<DownloadRequest> &request) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "realStatusCb, M3U8 map downloader already destructed.");
        shareDownloader->monitorStatusCallback_(status, shareDownloader->downloaderHeader_,
            std::forward<decltype(request)>(request));
        shareDownloader->statusCallback_(status, shareDownloader->downloaderHeader_,
            std::forward<decltype(request)>(request));
    };
    RequestInfo requestInfo;
    requestInfo.url = uri;
    requestInfo.httpHeader = httpHeader_;
    downloadHeaderRequest_ = std::make_shared<DownloadRequest>(dataSaveHeader_, realStatusCallback,
                                                        requestInfo, length > 0 ? false : true);
    downloadHeaderRequest_->SetDownloadDoneCb(downloadDoneCallback);
    if (length > 0) {
        FALSE_RETURN_MSG(offset <= std::numeric_limits<size_t>::max() - length,
            "offset + length overflow, offset " PUBLIC_LOG_ZU ", length " PUBLIC_LOG_ZU, offset, length);
        downloadHeaderRequest_->SetRangePos(offset, offset + length - 1);
    }
    downloadHeaderRequest_->SetIsAuthRequest(true);
    downloadHeaderRequest_->SetRequestType(RequestType::HLS_MAP);
}

void M3U8::StartDownload()
{
    downloaderHeader_->Download(downloadHeaderRequest_, -1);
    downloaderHeader_->Start();
}

void M3U8::UpdateDownloadFinished(const std::string& url, const std::string& location)
{
    {
        AutoLock lock(sleepMutex_);
        isHeaderReady_.store(true);
    }
    sleepCond_.NotifyOne();
}

uint32_t M3U8::SaveMapData(uint8_t* data, uint32_t len, bool notBlock)
{
    FALSE_RETURN_V(data != nullptr, 0);
    AutoLock lock(headerMutex_);
    if (fmp4Header_ == nullptr && downloadHeaderRequest_) {
        int64_t rawLen = downloadHeaderRequest_->GetFileContentLengthNoWait();
        uint32_t headerLen;
        if (rawLen <= 0 || static_cast<uint64_t>(rawLen) > DEFAULT_MAX_SIZE) {
            headerLen = (rawLen <= 0) ? DEFAULT_HEADER_SIZE : DEFAULT_MAX_SIZE;
        } else {
            headerLen = static_cast<uint32_t>(rawLen);
        }
        fmp4Header_ = new(std::nothrow) uint8_t[headerLen];
        FALSE_RETURN_V_MSG(fmp4Header_ != nullptr, 0u, "SaveMapData error, no memory.");
        fmp4HeaderLen = headerLen;
    }
    FALSE_RETURN_V_MSG(fmp4Header_ != nullptr && fmp4HeaderLen > 0, 0u, "SaveMapData fmp4Header_ not ready");
    if (downloadHeaderLen_ >= fmp4HeaderLen) {
        MEDIA_LOG_W("SaveMapData: downloadHeaderLen_ " PUBLIC_LOG_U32 " >= fmp4HeaderLen " PUBLIC_LOG_U32,
            downloadHeaderLen_, fmp4HeaderLen);
        return 0;
    }
    uint32_t remain = fmp4HeaderLen - downloadHeaderLen_;
    uint32_t copyLen = std::min(len, remain);
    if (copyLen == 0) {
        return 0;
    }
    NZERO_RETURN_V(memcpy_s(fmp4Header_ + downloadHeaderLen_, remain, data, copyLen), 0);
    downloadHeaderLen_ += copyLen;
    return copyLen;
}

uint64_t M3U8::ExtractNumber(const std::string& uri)
{
    if (uri.empty()) {
        return MAX_UINT64_NUM;
    }
    uint64_t dotPos = 0;
    uint64_t queryPos = (uri.find('?') == std::string::npos) ? 0 : static_cast<uint64_t>(uri.find('?'));
    if (queryPos == 0) {
        auto dotFindResult = uri.find_last_of('.');
        if (dotFindResult == std::string::npos) {
            return MAX_UINT64_NUM;
        }
        dotPos = static_cast<uint64_t>(dotFindResult);
    } else {
        auto dotFindResult = uri.rfind('.', queryPos - 1);
        if (dotFindResult == std::string::npos) {
            return MAX_UINT64_NUM;
        }
        dotPos = static_cast<uint64_t>(dotFindResult);
    }
    uint64_t start = dotPos;
    while (start > 0 && isdigit(static_cast<unsigned char>(uri[start - 1]))) {
        start--;
    }
    if (start == dotPos) {
        return MAX_UINT64_NUM;
    }
    uint64_t num = 0;
    uint32_t digitCount = 0;
    for (uint64_t i = start; i < dotPos; ++i) {
        if (digitCount >= MAX_EXTRACT_NUMBER_DIGITS) {
            return MAX_UINT64_NUM;
        }
        num = num * DECIMAL_BASE + static_cast<uint64_t>(uri[i] - '0');
        digitCount++;
    }
    return num;
}

uint64_t M3U8::CalcExistingDuration()
{
    uint64_t duration = 0;
    for (const auto &frag : files_) {
        if (frag.duration_ <= 0) {
            continue;
        }
        uint64_t newDur = 0;
        if (!SafeAdd(duration, frag.duration_, newDur)) {
            MEDIA_LOG_W("CalcExistingDuration overflow, stop accumulating");
            break;
        }
        duration = newDur;
    }
    return duration;
}

void M3U8::UpdateFromTags(std::list<std::shared_ptr<Tag>>& tags)
{
    M3U8Info info;
    bLive_ = !info.bVod;
    minFragDuration_.store(0);
    uint64_t duration = CalcExistingDuration();
    for (auto& tag : tags) {
        if (isInterruptNeeded_.load()) {
            break;
        }
        if (files_.size() >= MAX_FRAGMENT_COUNT) {
            MEDIA_LOG_W("files_ count " PUBLIC_LOG_ZU " exceeds max " PUBLIC_LOG_ZU
                ", stop parsing tags", files_.size(), MAX_FRAGMENT_COUNT);
            break;
        }
        HlsTag hlsTag = tag->GetType();
        if (hlsTag == HlsTag::EXTXENDLIST) {
            info.bVod = true;
            bLive_ = !info.bVod;
            MEDIA_LOG_I("UpdateFromTags not live with EXTXENDLIST.");
        }
        if (hlsTag == HlsTag::EXTXDISCONTINUITY) {
            uint64_t segmentTimeOffset = duration;
            hasDiscontinuity_ = true;
            MEDIA_LOG_I("segmentTimeOffset here is: " PUBLIC_LOG_U64, segmentTimeOffset);
            continue;
        }
        auto iter = tagUpdatersMap_.find(hlsTag);
        if (iter != tagUpdatersMap_.end() && iter->second) {
            auto updater = iter->second;
            updater(tag, info);
        }
        if (!info.uri.empty()) {
            if (ShouldSkipSegment(info.uri, skipSegmentsNum_, initSequence_)) {
                info.uri = "", info.duration = 0, info.discontinuity = false;
                continue;
            }
            ProcessInfo(info, duration);
        }
    }
}

void M3U8::ProcessInfo(M3U8Info& info, uint64_t& duration)
{
    if (files_.size() >= MAX_FRAGMENT_COUNT) {
        MEDIA_LOG_W("fragment count " PUBLIC_LOG_ZU " exceeds max " PUBLIC_LOG_ZU
            ", stop parsing", files_.size(), MAX_FRAGMENT_COUNT);
        info.uri = "";
        info.duration = 0;
        info.discontinuity = false;
        return;
    }
    if (!isFirstFragmentReady_ && !isDecryptAble_) {
        firstFragment_ = info;
        isFirstFragmentReady_ = true;
    }
    M3U8Segment segment(info.uri, info.duration, sequence_, info.discontinuity);
    if (sequence_ < std::numeric_limits<uint64_t>::max()) {
        sequence_++;
    } else {
        MEDIA_LOG_W("sequence_ overflow, skip increment");
    }
    AddFile(std::move(segment), duration);
    uint64_t fragmentDuration = (info.duration > 0) ? info.duration : 0;
    uint64_t newDur = 0;
    if (SafeAdd(duration, fragmentDuration, newDur)) {
        duration = newDur;
    } else {
        MEDIA_LOG_W("duration overflow, skip accumulation");
    }
    info.uri = "";
    info.duration = 0;
    info.discontinuity = false;
}

bool M3U8::ShouldSkipSegment(const std::string& uri, uint64_t skippedSegments, uint64_t initSequence)
{
    if (skippedSegments == 0) {
        return false;
    }
    uint64_t uriSequence = ExtractNumber(uri);
    return (uriSequence >= initSequence && uriSequence - initSequence < skippedSegments);
}

void M3U8::AddFile(M3U8Segment fragment, uint64_t duration)
{
    if (minFragDuration_.load() <= 0 || minFragDuration_.load() > duration) {
        minFragDuration_.store(duration);
    }
    segmentOffsets_.emplace_back(duration);
    fragment.offset_ = offset_;
    fragment.length_ = length_;
    if (isDecryptAble_ && method_ != nullptr && *method_ == "NONE") {
        fragment.keyIndex_ = std::numeric_limits<uint64_t>::max();
    } else {
        if (totalKeyIndex_ > MAX_UINT64_NUM - keyIndex_) {
            MEDIA_LOG_W("fragment.keyIndex_ overflow, clamped to MAX_UINT64_NUM");
            fragment.keyIndex_ = MAX_UINT64_NUM;
        } else {
            fragment.keyIndex_ = totalKeyIndex_ + keyIndex_;
        }
    }
    files_.emplace_back(std::move(fragment));
}

uint64_t M3U8::GetLiveUpdateGap() const
{
    if (minFragDuration_.load() <= 0) {
        return 0;
    }
    return (minFragDuration_.load() - 1) / 2; // 2
}

void M3U8::GetExtInf(const std::shared_ptr<Tag>& tag, uint64_t& duration) const
{
    FALSE_RETURN(tag != nullptr && IsValuesListSection(tag->GetType()));
    auto item = std::static_pointer_cast<ValuesListTag>(tag);
    ParseExtInfDuration(item, duration);
}

void M3U8::ParseExtInfDuration(const std::shared_ptr<ValuesListTag>& item, uint64_t& duration) const
{
    auto durationAttr = item->GetAttributeByName("DURATION");
    if (durationAttr == nullptr) {
        return;
    }
    double durSec = durationAttr->FloatingPoint();
    // Single-attribute parse: on overflow/non-finite, set duration=0 (silent downgrade, no abort).
    if (durSec <= 0 || !std::isfinite(durSec)) {
        duration = 0;
        return;
    }
    uint64_t dur = 0;
    if (!SafeDoubleToUint64(durSec * SECOND_TO_NANOSECOND, dur)) {
        return;
    }
    // RFC 8216: EXTINF duration, rounded to the nearest integer second, SHOULD be <= EXT-X-TARGETDURATION.
    // Tolerate violations: keep the parsed duration and only warn, since a 0-duration segment would
    // corrupt the timeline.
    uint64_t durRounded = dur;
    uint64_t roundedWithHalf = 0;
    if (SafeAdd(dur, HALF_SECOND_NS, roundedWithHalf)) {
        durRounded = roundedWithHalf / S_2_NS * S_2_NS;
    }
    if (targetDuration_ != 0 && durRounded > targetDuration_) {
        MEDIA_LOG_W("EXTINF duration " PUBLIC_LOG_U64 " exceeds targetDuration " PUBLIC_LOG_U64
            ", keep duration", dur, targetDuration_);
    }
    duration = dur;
}

uint64_t M3U8::GetDuration() const
{
    uint64_t duration = 0;
    for (const auto& file : files_) {
        uint64_t newDur = 0;
        if (!SafeAdd(duration, file.duration_, newDur)) {
            MEDIA_LOG_W("GetDuration overflow, stop accumulating");
            break;
        }
        duration = newDur;
    }

    MEDIA_LOG_I("duration = " PUBLIC_LOG_U64 ", files num " PUBLIC_LOG_ZU, duration, files_.size());
    return duration;
}

bool M3U8::IsLive() const
{
    return bLive_;
}

void M3U8::ParseKey(const std::shared_ptr<AttributesTag> &tag)
{
    FALSE_RETURN(tag != nullptr);
    auto methodAttribute = tag->GetAttributeByName("METHOD");
    if (methodAttribute) {
        method_ = std::make_shared<std::string>(methodAttribute->QuotedString());
    }
    auto uriAttribute = tag->GetAttributeByName("URI");
    if (uriAttribute) {
        keyUri_ = std::make_shared<std::string>(uriAttribute->QuotedString());
    }
    auto ivAttribute = tag->GetAttributeByName("IV");
    hasExplicitIv_.store(false);
    FALSE_RETURN(memset_s(iv_, sizeof(iv_), 0, sizeof(iv_)) == 0);
    if (ivAttribute) {
        hasExplicitIv_.store(true);
        std::vector<uint8_t> iv_buff = ivAttribute->HexSequence();
        uint32_t size = iv_buff.size() > MAX_LOOP ? MAX_LOOP : iv_buff.size();
        for (uint32_t i = 0; i < size; i++) {
            iv_[i] = iv_buff[i];
        }
    }
}

void M3U8::DownloadKey(bool isKey)
{
    if (keyUri_ == nullptr) {
        return;
    }

    InitKeyDownloader();
    auto weakDownloader = weak_from_this();
    keyDataSave_ = [weakDownloader](uint8_t *&&data, uint32_t &&len, bool &&notBlock, uint64_t &&keyIndex) -> uint32_t {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_V_MSG(shareDownloader != nullptr, 0u, "dataSave, M3U8 key downloader already destructed.");
        return shareDownloader->SaveData(std::forward<decltype(data)>(data), std::forward<decltype(len)>(len),
            notBlock, keyIndex);
    };
    // this is default callback
    statusCallback_ = [weakDownloader](DownloadStatus &&status, std::shared_ptr<Downloader> d,
        std::shared_ptr<DownloadRequest> &request) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "statusCb, M3U8 key downloader already destructed.");
        shareDownloader->OnDownloadStatus(std::forward<decltype(status)>(status), shareDownloader->downloader_,
            std::forward<decltype(request)>(request));
    };
    auto realStatusCallback = [weakDownloader](DownloadStatus &&status, std::shared_ptr<Downloader> &downloader,
        std::shared_ptr<DownloadRequest> &request) {
        auto shareDownloader = weakDownloader.lock();
        FALSE_RETURN_MSG(shareDownloader != nullptr, "realStatusCb, M3U8 key downloader already destructed.");
        shareDownloader->monitorStatusCallback_(status, shareDownloader->downloader_,
            std::forward<decltype(request)>(request));
        shareDownloader->statusCallback_(status, shareDownloader->downloader_,
            std::forward<decltype(request)>(request));
    };
    std::string realKeyUrl = UriJoin(uri_, *keyUri_);
    RequestInfo requestInfo;
    requestInfo.url = realKeyUrl;
    requestInfo.httpHeader = httpHeader_;
    uint64_t index = isKey ? (keyIndex_ + totalKeyIndex_) : sessionKeyIndex_;
    downloadRequest_ = std::make_shared<DownloadRequest>(index, keyDataSave_, realStatusCallback, requestInfo, true);
    downloadRequest_->SetIsAuthRequest(true);
    downloadRequest_->SetRequestType(RequestType::HLS_KEY);
    downloader_->Download(downloadRequest_, -1);
    downloader_->Start();
}

void M3U8::InitKeyDownloader()
{
    if (sourceLoader_ != nullptr) {
        downloader_ = std::make_shared<Downloader>("hlsSourceKey", sourceLoader_);
    } else {
        downloader_ = std::make_shared<Downloader>("hlsSourceKey");
    }

    if (downloader_ != nullptr && downloadCallback_ != nullptr) {
        downloader_->SetDownloadCallback(downloadCallback_);
    }
    downloader_->Init();
}

uint32_t M3U8::SaveData(uint8_t *data, uint32_t len, bool notBlock, uint64_t keyIndex)
{
    FALSE_RETURN_V(data != nullptr, 0);
    // 16 is a magic number
    if (len <= MAX_LOOP && len != 0) {
        if (!isSessionKey_) {
            {
                std::unique_lock<std::shared_mutex> lock(keyMutex_);
                NZERO_RETURN_V(memcpy_s(key_, MAX_LOOP, data, len), 0);
                keyLen_ = len;
                FALSE_RETURN_V_MSG(keyInfos_.find(keyIndex) != keyInfos_.end(), len, "keyIndex out of bounds");
                NZERO_RETURN_V(memcpy_s(keyInfos_[keyIndex].key_, MAX_LOOP, data, len), 0);
                keyInfos_[keyIndex].keyLen_ = keyLen_;
            }
        } else {
            NZERO_RETURN_V(memcpy_s(key_, MAX_LOOP, data, len), 0);
            keyLen_ = len;
        }
        isDecryptKeyReady_.store(true);
        MEDIA_LOG_I("DownloadKey hlsSourceKey end, index:" PUBLIC_LOG_U64, keyIndex);
        return len;
    }
    return 0;
}

void M3U8::OnDownloadStatus(DownloadStatus status, std::shared_ptr<Downloader> &,
    std::shared_ptr<DownloadRequest> &request)
{
    FALSE_RETURN(request != nullptr);
    // This should not be called normally
    if (request->GetClientError() != 0 || request->GetServerError() != 0) {
        MEDIA_LOG_E("OnDownloadStatus " PUBLIC_LOG_D32, status);
    }
}

/**
 * @brief Parse the data in the URI and obtain pssh data and uuid from it.
 * @param drmInfo Map data of uuid and pssh.
 * @return bool true: success false: invalid parameter
 */
bool M3U8::SetDrmInfo(std::multimap<std::string, std::vector<uint8_t>>& drmInfo)
{
    std::string::size_type n;
    std::string psshString;
    uint32_t psshSize = 2048; // 2048: pssh len
    std::vector<uint8_t> pssh(psshSize, 0); // pre-allocate to psshSize bytes
    if (keyUri_ == nullptr) {
        return false;
    }
    n = keyUri_->find("base64,");
    if (n != std::string::npos) {
        psshString = keyUri_->substr(n + 7); // 7: len of "base64,"
    }
    if (psshString.length() == 0) {
        return false;
    }
    if (psshString.length() > MAX_PSSH_BASE64_LEN) {
        MEDIA_LOG_W("PSSH string too long: %{public}zu, reject", psshString.length());
        return false;
    }
    bool ret = Base64Utils::Base64Decode(reinterpret_cast<const uint8_t *>(psshString.c_str()),
        static_cast<uint32_t>(psshString.length()), pssh.data(), &psshSize);
    if (ret) {
        uint32_t uuidSize = 16; // 16: uuid len
        if (psshSize <= pssh.size() && psshSize >= DRM_UUID_OFFSET + uuidSize) {
            uint8_t uuid[16]; // 16: uuid len
            NZERO_RETURN_V(memcpy_s(uuid, sizeof(uuid), pssh.data() + DRM_UUID_OFFSET, uuidSize), false);
            std::stringstream ssConverter;
            std::string uuidString;
            for (uint32_t i = 0; i < uuidSize; i++) {
                ssConverter << std::hex << std::setfill('0') << std::setw(2) << static_cast<int32_t>(uuid[i]); // 2:w
                uuidString = ssConverter.str();
            }
            drmInfo.insert({ uuidString, std::vector<uint8_t>(pssh.data(), pssh.data() + psshSize) });
            return true;
        }
    }
    return false;
}

/**
 * @brief Store uuid and pssh data.
 * @param drmInfo Map data of uuid and pssh.
 */
void M3U8::StoreDrmInfos(const std::multimap<std::string, std::vector<uint8_t>>& drmInfo)
{
    MEDIA_LOG_I("StoreDrmInfos");
    for (auto &newItem : drmInfo) {
        auto pos = localDrmInfos_.equal_range(newItem.first);
        if (pos.first == pos.second && pos.first == localDrmInfos_.end()) {
            MEDIA_LOG_D("this uuid not exists and update");
            localDrmInfos_.insert(newItem);
            continue;
        }
        MEDIA_LOG_D("this uuid exists many times");
        bool isSame = false;
        for (auto it = pos.first; it != pos.second; ++it) {
            if (newItem.second == it->second) {
                MEDIA_LOG_D("this uuid exists and same pssh");
                isSame = true;
                break;
            }
        }
        if (!isSame) {
            MEDIA_LOG_D("this uuid exists but pssh not same");
            localDrmInfos_.insert(newItem);
        }
    }
    return;
}

/**
 * @brief Process uuid and pssh data.
 */
void M3U8::ProcessDrmInfos(void)
{
    isDecryptAble_ = false;
    std::multimap<std::string, std::vector<uint8_t>> drmInfo;
    bool ret = SetDrmInfo(drmInfo);
    if (ret) {
        StoreDrmInfos(drmInfo);
    }
}

void M3U8::GetKeyInfos(std::unordered_map<uint64_t, KeyInfo>& keyInfos)
{
    std::shared_lock<std::shared_mutex> lock(keyMutex_);
    keyInfos = keyInfos_;
}

M3U8VariantStream::M3U8VariantStream(const std::string &name, const std::string &uri, std::shared_ptr<M3U8> m3u8)
    : name_(std::move(name)), uri_(std::move(uri)), m3u8_(std::move(m3u8))
{
}

M3U8MasterPlaylist::M3U8MasterPlaylist(const std::string& playList, const std::string& uri, uint32_t initResolution,
    const std::map<std::string, std::string>& httpHeader, StatusCallbackFunc statusCallback)
{
    playList_ = playList;
    uri_ = uri;
    httpHeader_ = httpHeader;
    initResolution_ = initResolution;
    monitorStatusCallback_ = statusCallback;
}

M3U8MasterPlaylist::~M3U8MasterPlaylist()
{
    NZERO_LOG(memset_s(key_, sizeof(key_), 0, sizeof(key_)));
    NZERO_LOG(memset_s(iv_, sizeof(iv_), 0, sizeof(iv_)));
}

void M3U8MasterPlaylist::SetSourceloader(std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader)
{
    sourceLoader_ = sourceLoader;
}
void M3U8MasterPlaylist::SetDownloadCallback(const std::shared_ptr<DownloadMetricsInfo> &callback)
{
    downloadCallback_ = callback;
}

void M3U8MasterPlaylist::StartParsing()
{
    if (!StrHasPrefix(playList_, "#EXTM3U")) {
        MEDIA_LOG_I("playlist doesn't start with #EXTM3U ");
        isParseSuccess_ = false;
    }
    if (playList_.find("\n#EXTINF:") != std::string::npos) {
        UpdateMediaPlaylist();
    } else {
        UpdateMasterPlaylist();
    }
}

void M3U8MasterPlaylist::UpdateMediaPlaylist()
{
    MEDIA_LOG_I("This is a simple media playlist, not a master playlist");
    auto m3u8 = std::make_shared<M3U8>(uri_, "", tagMasterMap_, monitorStatusCallback_, sourceLoader_);
    FALSE_RETURN_NOLOG(m3u8 != nullptr);
    if (downloadCallback_ != nullptr) {
        m3u8->SetDownloadCallback(downloadCallback_);
    }
    auto stream = std::make_shared<M3U8VariantStream>(uri_, uri_, m3u8);
    FALSE_RETURN_NOLOG(stream != nullptr);
    stream->streamId_ = ++defaultStreamId_;
    stream->isSimple_ = true;
    variants_.emplace_back(stream);
    defaultVariant_ = stream;
    if (isDecryptAble_) {
        m3u8->isDecryptAble_ = isDecryptAble_;
        std::copy(std::begin(key_), std::end(key_), std::begin(m3u8->key_));
        m3u8->isDecryptKeyReady_.store(isDecryptKeyReady_.load());
        std::copy(std::begin(iv_), std::end(iv_), std::begin(m3u8->iv_));
        m3u8->keyLen_ = keyLen_;
        m3u8->hasExplicitIv_.store(hasExplicitIv_.load());
    }
    m3u8->httpHeader_ = httpHeader_;
    isParseSuccess_ = m3u8->Update(playList_, false, totalKeyIndex_);
    totalKeyIndex_ += m3u8->keyIndex_;
    m3u8->keyIndex_ = 0;
    hasDiscontinuity_ = m3u8->hasDiscontinuity_;
    segmentOffsets_ = m3u8->segmentOffsets_;
    duration_ = m3u8->GetDuration();
    bLive_ = m3u8->IsLive();
    isFmp4_ = m3u8->isHeaderReady_.load();
    isPureByteRange_.store(m3u8->isPureByteRange_.load());
    isSimple_ = true;
    MEDIA_LOG_I("UpdateMediaPlaylist called, duration_ = " PUBLIC_LOG_U64, duration_);
}

void M3U8MasterPlaylist::DownloadSessionKey(std::shared_ptr<Tag>& tag)
{
    FALSE_RETURN(sessionKeyIndex_ == 0);
    FALSE_RETURN(tag != nullptr && IsAttributesSection(tag->GetType()));
    auto m3u8 = std::make_shared<M3U8>(uri_, "", tagMasterMap_, monitorStatusCallback_, sourceLoader_);
    FALSE_RETURN_NOLOG(m3u8 != nullptr);
    if (downloadCallback_ != nullptr) {
        m3u8->SetDownloadCallback(downloadCallback_);
    }
    m3u8->isDecryptAble_ = true;
    m3u8->isDecryptKeyReady_.store(false);
    m3u8->ParseKey(std::static_pointer_cast<AttributesTag>(tag));
    sessionKeyIndex_++;
    m3u8->isSessionKey_ = true;
    m3u8->sessionKeyIndex_ = sessionKeyIndex_;
    m3u8->DownloadKey(false);
    uint32_t downloadTime = 0;
    while (!m3u8->isDecryptKeyReady_.load() && downloadTime < MAX_DOWNLOAD_TIME && !isInterruptNeeded_) {
        Task::SleepInTask(WAIT_KEY_SLEEP_TIME);
        downloadTime++;
    }
    std::copy(std::begin(m3u8->key_), std::end(m3u8->key_), std::begin(key_));
    isDecryptKeyReady_.store(m3u8->isDecryptKeyReady_.load());
    std::copy(std::begin(m3u8->iv_), std::end(m3u8->iv_), std::begin(iv_));
    keyLen_ = m3u8->keyLen_;
    hasExplicitIv_.store(m3u8->hasExplicitIv_.load());
}

void M3U8MasterPlaylist::UpdateMasterPlaylist()
{
    MEDIA_LOG_I("master playlist");
    std::pair<std::list<std::shared_ptr<Tag>>, std::unordered_map<std::string, std::string>> ret;
    if (playList_.find(EXT_X_DEFINE_TAG) != std::string::npos) {
        std::unordered_map<std::string, std::string> tagMasterMap;
        std::unordered_map<std::string, std::string> tagUriMap;
        if (!uri_.empty() && uri_.find("?") != std::string::npos) {
            tagUriMap = ParseUriQuery(uri_);
        }
        ret = ParseEntries(playList_, tagMasterMap, tagUriMap);
    } else {
        ret = ParseEntries(playList_);
    }
    std::list<std::shared_ptr<Tag>> tags = ret.first;
    if (!ret.second.empty()) {
        tagMasterMap_ = ret.second;
    }
    ProcessAllTags(tags);
    BindVideoMedia("audio");
    BindVideoMedia("subtitles");
    if (defaultVariant_ == nullptr && !variants_.empty()) {
        if (firstVideoStream_ != nullptr) {
            defaultVariant_ = firstVideoStream_;
        } else {
            defaultVariant_ = variants_.back();
        }
    }
    tags.clear();
    ChooseStreamByResolution();
}

void M3U8MasterPlaylist::ProcessAllTags(std::list<std::shared_ptr<Tag>>& tags)
{
    std::for_each(tags.begin(), tags.end(), [this] (std::shared_ptr<Tag>& tag) {
        FALSE_RETURN(tag != nullptr);
        switch (tag->GetType()) {
            case HlsTag::EXTXSESSIONKEY:
                DownloadSessionKey(tag);
                break;
            case HlsTag::EXTXIFRAMESTREAMINF:
                break;
            case HlsTag::EXTXSTREAMINF: {
                CreateVariantStream(tag);
                break;
            }
            case HlsTag::EXTXMEDIA: {
                ParseMediaStreamInfo(tag);
                break;
            }
            case HlsTag::EXTXSTART: {
                ParseStart(tag);
                break;
            }
            default:
                break;
        }
    });
}

void M3U8MasterPlaylist::CreateVariantStream(const std::shared_ptr<Tag>& tag)
{
    FALSE_RETURN(tag != nullptr);
    FALSE_RETURN(IsAttributesSection(tag->GetType()));
    auto item = std::static_pointer_cast<AttributesTag>(tag);
    auto uriAttribute = item->GetAttributeByName("URI");
    if (uriAttribute) {
        auto name = uriAttribute->QuotedString();
        auto uri = UriJoin(uri_, name);
        auto m3u8 = std::make_shared<M3U8>(uri, name, tagMasterMap_, monitorStatusCallback_, sourceLoader_);
        if (m3u8 != nullptr && downloadCallback_ != nullptr) {
            m3u8->SetDownloadCallback(downloadCallback_);
        }
        auto stream = std::make_shared<M3U8VariantStream>(name, uri, m3u8);
        FALSE_RETURN_MSG(stream != nullptr, "UpdateMasterPlaylist memory not enough");
        stream->sessionKeyIndex_ = sessionKeyIndex_;
        stream->streamId_ = ++defaultStreamId_;
        if (tag->GetType() == HlsTag::EXTXIFRAMESTREAMINF) {
            stream->iframe_ = true;
        }
        ParseAttributes(item, stream);
        variants_.emplace_back(stream);
        auto codecs = item->GetAttributeByName("CODECS");
        if (codecs && IsVideoStream(codecs->QuotedString())) {
            stream->isVideo_ = true;
            if (firstVideoStream_ == nullptr) {
                firstVideoStream_ = stream;
            }
            if (stream->bandWidth_ <= BAND_WIDTH_LIMIT) {
                defaultVariant_ = stream; // play last stream
            }
        }
    }
}

void M3U8MasterPlaylist::ParseAttributes(const std::shared_ptr<AttributesTag>& item,
    std::shared_ptr<M3U8VariantStream>& stream)
{
    auto bandWidthAttribute = item->GetAttributeByName("BANDWIDTH");
    if (bandWidthAttribute) {
        stream->bandWidth_ = bandWidthAttribute->Decimal();
    }
    auto resolutionAttribute = item->GetAttributeByName("RESOLUTION");
    if (resolutionAttribute) {
        stream->width_ = resolutionAttribute->GetResolution().first;
        stream->height_ = resolutionAttribute->GetResolution().second;
    }
    auto codecsAttribute = item->GetAttributeByName("CODECS");
    if (codecsAttribute) {
        stream->codecs_ = codecsAttribute->QuotedString();
    }
    auto frameRate = item->GetAttributeByName("FRAME-RATE");
    if (frameRate) {
        stream->frameRate_ = frameRate->Decimal();
    }
    auto subtitlesAttribute = item->GetAttributeByName("SUBTITLES");
    if (subtitlesAttribute) {
        stream->subtitles_ = subtitlesAttribute->QuotedString();
    }
    auto audioAttribute = item->GetAttributeByName("AUDIO");
    if (audioAttribute) {
        stream->audio_ = audioAttribute->QuotedString();
    }
}

void M3U8MasterPlaylist::ParseMediaStreamInfo(std::shared_ptr<Tag> &tag)
{
    FALSE_RETURN(tag != nullptr);
    FALSE_RETURN(IsAttributesSection(tag->GetType()));
    auto item = std::static_pointer_cast<AttributesTag>(tag);
    auto uriAttribute = item->GetAttributeByName("URI");
    FALSE_RETURN(uriAttribute != nullptr);
    auto media = BuildMediaFromUriAttribute(item, uriAttribute);
    FALSE_RETURN_MSG(media != nullptr, "UpdateMasterPlaylist memory not enough");
    ParseMediaStreamAttributes(item, media);
    AppendMediaByType(media);
}

std::shared_ptr<M3U8Media> M3U8MasterPlaylist::BuildMediaFromUriAttribute(
    const std::shared_ptr<AttributesTag>& item, const std::shared_ptr<Attribute>& uriAttribute)
{
    auto curUriValue = uriAttribute->QuotedString();
    auto uri = UriJoin(uri_, curUriValue);
    auto m3u8 = std::make_shared<M3U8>(uri, curUriValue, tagMasterMap_, monitorStatusCallback_, sourceLoader_);
    if (m3u8 != nullptr && downloadCallback_ != nullptr) {
        m3u8->SetDownloadCallback(downloadCallback_);
    }
    auto media = std::make_shared<M3U8Media>(curUriValue, uri, m3u8);
    if (media == nullptr) {
        return nullptr;
    }
    media->sessionKeyIndex_ = sessionKeyIndex_;
    media->streamId_ = ++defaultStreamId_;
    auto typeAttr = item->GetAttributeByName("TYPE");
    if (typeAttr) {
        std::string type = typeAttr->QuotedString();
        auto it = kTypeMap.find(type);
        media->type_ = (it != kTypeMap.end()) ? it->second : M3U8MediaType::M3U8_N_MEDIA_TYPES;
    }
    return media;
}

void M3U8MasterPlaylist::ParseMediaStreamAttributes(const std::shared_ptr<AttributesTag>& item,
    const std::shared_ptr<M3U8Media>& media)
{
    auto setStringAttr = [&item](const std::string& name, std::string& target) {
        if (auto attr = item->GetAttributeByName(name.c_str())) {
            target = attr->QuotedString();
        }
    };

    auto setBoolAttr = [&item](const std::string& name, bool& target) {
        if (auto attr = item->GetAttributeByName(name.c_str())) {
            target = (attr->QuotedString() == "YES");
        }
    };

    setStringAttr("GROUP-ID", media->groupID_);
    setStringAttr("NAME", media->name_);
    setStringAttr("CHANNELS", media->channels_);
    setStringAttr("LANGUAGE", media->lang_);
    setStringAttr("INSTREAM-ID", media->instreamId_);
    setStringAttr("CHARACTERISTICS", media->characteristics_);

    setBoolAttr("DEFAULT", media->isDefault_);
    setBoolAttr("AUTOSELECT", media->autoSelect_);
    setBoolAttr("FORCED", media->forced_);
}

void M3U8MasterPlaylist::AppendMediaByType(const std::shared_ptr<M3U8Media>& media)
{
    if (media->type_ == M3U8MediaType::M3U8_MEDIA_TYPE_AUDIO) {
        audioList_.emplace_back(media);
    }
    if (media->type_ == M3U8MediaType::M3U8_MEDIA_TYPE_SUBTITLES) {
        subtitlesList_.emplace_back(media);
    }
}

void M3U8MasterPlaylist::ParseStart(std::shared_ptr<Tag> &tag)
{
    FALSE_RETURN(tag != nullptr);
    FALSE_RETURN(IsAttributesSection(tag->GetType()));
    auto item = std::static_pointer_cast<AttributesTag>(tag);
    auto timeOffset = item->GetAttributeByName("TIME-OFFSET");
    if (timeOffset) {
        double offsetSec = timeOffset->FloatingPoint();
        if (std::isfinite(offsetSec) && std::abs(offsetSec) <= MAX_TIME_OFFSET_SEC) {
            timeOffset_ = static_cast<int64_t>(offsetSec * SECOND_TO_NANOSECOND);
        }
    }
    auto precise = item->GetAttributeByName("PRECISE");
    if (precise) {
        precise_ = (precise->QuotedString() == "YES") ? true : false;
    }
    isStart_ = true;
}

void M3U8MasterPlaylist::BindVideoMedia(std::string mediaType)
{
    std::list<std::shared_ptr<M3U8Media>> mediaList;
    if (mediaType == "audio" && !audioList_.empty()) {
        mediaList = audioList_;
    } else if (!subtitlesList_.empty()) {
        mediaList = subtitlesList_;
    } else {
        MEDIA_LOG_I("BindVideoMedia, no.");
        return;
    }
    for (auto &videoStream : variants_) {
        if (videoStream == nullptr) {
            continue;
        }
        auto& videoStreamId = (mediaType == "audio") ? videoStream->audio_ : videoStream->subtitles_;
        auto& videoStreamMedia = (mediaType == "audio") ? videoStream->audioMedia_ : videoStream->subtitlesMedia_;
        if (videoStreamId.empty()) {
            videoStreamMedia.insert(videoStreamMedia.end(), mediaList.begin(), mediaList.end());
            GetDefaultMedieStream(videoStream, mediaType);
            continue;
        }
        for (const auto &mediaStream : mediaList) {
            if (mediaStream == nullptr) {
                continue;
            }
            if (videoStreamId != mediaStream->groupID_) {
                MEDIA_LOG_I("not compare: video %{public}s, %{public}s %s", videoStreamId.c_str(),
                    mediaType.c_str(), mediaStream->groupID_.c_str());
                continue;
            }
            mediaStream->originCodec_ = videoStream->codecs_;
            videoStreamMedia.push_back(mediaStream);
        }
        if (videoStreamMedia.empty()) {
            videoStreamMedia.push_back(mediaList.back());
        }
        GetDefaultMedieStream(videoStream, mediaType);
    }
}

void M3U8MasterPlaylist::GetDefaultMedieStream(std::shared_ptr<M3U8VariantStream>& videoStream, std::string mediaType)
{
    FALSE_RETURN(videoStream != nullptr);
    const auto &allMedia = mediaType == "audio" ? videoStream->audioMedia_ : videoStream->subtitlesMedia_;
    if (allMedia.empty()) {
        return;
    }
    auto &mediaStream = mediaType == "audio" ? videoStream->defaultAudio_ : videoStream->defaultSubtitles_;
    auto forcedItor = std::find_if(allMedia.rbegin(), allMedia.rend(),
        [] (const std::shared_ptr<M3U8Media>& mediaStream) {
            FALSE_RETURN_V(mediaStream != nullptr, false);
            return mediaStream->forced_;
        });
    if (forcedItor != allMedia.rend()) {
        mediaStream = *forcedItor;
        MEDIA_LOG_I("GetDefaultMediaStream type: %{public}s, streamId:" PUBLIC_LOG_U32, mediaType.c_str(),
            mediaStream->streamId_);
        return;
    }
    auto defaultItor = std::find_if(allMedia.rbegin(), allMedia.rend(),
        [] (const std::shared_ptr<M3U8Media>& mediaStream) {
            FALSE_RETURN_V(mediaStream != nullptr, false);
            return mediaStream->isDefault_ && mediaStream->characteristics_.empty();
        });
    if (defaultItor != allMedia.rend()) {
        mediaStream = *defaultItor;
        MEDIA_LOG_I("GetDefaultMediaStream type: %{public}s, streamId:" PUBLIC_LOG_U32, mediaType.c_str(),
            mediaStream->streamId_);
        return;
    }
    auto autoSelectItor = std::find_if(allMedia.rbegin(), allMedia.rend(),
        [] (const std::shared_ptr<M3U8Media>& mediaStream) {
            FALSE_RETURN_V(mediaStream != nullptr, false);
            return mediaStream->autoSelect_;
        });
    if (autoSelectItor != allMedia.rend()) {
        mediaStream = *autoSelectItor;
        MEDIA_LOG_I("GetDefaultMediaStream type: %{public}s, streamId:" PUBLIC_LOG_U32, mediaType.c_str(),
            mediaStream->streamId_);
        return;
    }
    mediaStream = allMedia.back();
    MEDIA_LOG_I("GetDefaultMediaStream type: %{public}s, streamId:" PUBLIC_LOG_U32, mediaType.c_str(),
            mediaStream->streamId_);
}

bool M3U8MasterPlaylist::IsVideoStream(const std::string& codecs)
{
    if (codecs.empty()) {
        return false;
    }
    std::string lowerCodecs = codecs;
    std::transform(lowerCodecs.begin(), lowerCodecs.end(), lowerCodecs.begin(), ::tolower);

    std::vector<std::string> parts;
    std::istringstream iss(lowerCodecs);
    std::string token;

    while (std::getline(iss, token, ',')) {
        auto start = token.find_first_not_of(" \t\r\n");
        auto end = token.find_last_not_of(" \t\r\n");
        if (start == std::string::npos) {
            continue;
        }
        token = token.substr(start, end - start + 1);

        std::istringstream subIss(token);
        std::string subToken;
        while (std::getline(subIss, subToken, '.')) {
            auto subStart = subToken.find_first_not_of(" \t\r\n");
            auto subEnd = subToken.find_last_not_of(" \t\r\n");
            if (subStart == std::string::npos) {
                continue;
            }
            std::string targetCodecs = subToken.substr(subStart, subEnd - subStart + 1);
            if (VIDEO_CODECS.find(targetCodecs) != VIDEO_CODECS.end()) {
                return true;
            }
        }
    }
    return false;
}

std::string M3U8MasterPlaylist::GetCodec(StreamType type, const std::string& codecs)
{
    if (codecs.empty()) {
        return "";
    }
    std::string lowerCodecs = codecs;
    std::transform(lowerCodecs.begin(), lowerCodecs.end(), lowerCodecs.begin(), ::tolower);

    std::vector<std::string> parts;
    std::istringstream iss(lowerCodecs);
    std::string token;
    while (std::getline(iss, token, ',')) {
        auto start = token.find_first_not_of(" \t\r\n");
        auto end = token.find_last_not_of(" \t\r\n");
        if (start == std::string::npos) {
            continue;
        }
        token = token.substr(start, end - start + 1);

        std::istringstream subIss(token);
        std::string subToken;
        bool isVideoCodec = false;
        while (std::getline(subIss, subToken, '.')) {
            auto subStart = subToken.find_first_not_of(" \t\r\n");
            auto subEnd = subToken.find_last_not_of(" \t\r\n");
            if (subStart == std::string::npos) {
                continue;
            }
            std::string targetCodecs = subToken.substr(subStart, subEnd - subStart + 1);
            if (VIDEO_CODECS.find(targetCodecs) != VIDEO_CODECS.end()) {
                isVideoCodec = true;
            }

            if ((type == StreamType::VIDEO && isVideoCodec) || (type == StreamType::AUDIO && !isVideoCodec)) {
                return token;
            }
        }
    }
    return "";
}

std::string M3U8MasterPlaylist::GetMimeType(const std::string& codecs)
{
    if (codecs.empty()) {
        return "";
    }
    std::string lowerCodecs = codecs;
    std::transform(lowerCodecs.begin(), lowerCodecs.end(), lowerCodecs.begin(), ::tolower);

    std::vector<std::string> parts;
    std::istringstream iss(lowerCodecs);
    std::string token;

    while (std::getline(iss, token, ',')) {
        auto start = token.find_first_not_of(" \t\r\n");
        auto end = token.find_last_not_of(" \t\r\n");
        if (start == std::string::npos) {
            continue;
        }
        token = token.substr(start, end - start + 1);

        std::istringstream subIss(token);
        std::string subToken;
        while (std::getline(subIss, subToken, '.')) {
            auto subStart = subToken.find_first_not_of(" \t\r\n");
            auto subEnd = subToken.find_last_not_of(" \t\r\n");
            if (subStart == std::string::npos) {
                continue;
            }
            std::string targetCodecs = subToken.substr(subStart, subEnd - subStart + 1);
            if (VIDEO_CODECS.find(targetCodecs) != VIDEO_CODECS.end()) {
                MEDIA_LOG_I("GetMimeType : %{public}s", targetCodecs.c_str());
                std::string mimeType = "video/" + targetCodecs;
                return mimeType;
            }
        }
    }
    return "";
}

void M3U8MasterPlaylist::ChooseStreamByResolution()
{
    FALSE_RETURN_MSG(defaultVariant_ != nullptr, "defaultVariant is nullptr.");
    if (initResolution_ == 0) {
        return;
    }
    for (const auto &variant : variants_) {
        if (variant == nullptr) {
            continue;
        }
        if (IsNearToInitResolution(defaultVariant_, variant)) {
            defaultVariant_ = variant;
        }
    }
    MEDIA_LOG_I("resolution, width:" PUBLIC_LOG_U32 ", height:" PUBLIC_LOG_U32,
                defaultVariant_->width_, defaultVariant_->height_);
}

void M3U8MasterPlaylist::ChooseStreamByStream(int32_t streamId)
{
    FALSE_RETURN_MSG(streamId != -1, "streamId is -1.");
    MEDIA_LOG_I("ChooseStreamByStream, streamId:" PUBLIC_LOG_D32, streamId);
    for (const auto &variant : variants_) {
        if (variant == nullptr) {
            continue;
        }
        if (static_cast<uint32_t>(streamId) == variant->streamId_) {
            MEDIA_LOG_I("ChooseStreamToPlay type:" PUBLIC_LOG_U32 " type: 1 mimeType:  frameRate: " PUBLIC_LOG_U64
                " bitRate: " PUBLIC_LOG_U64 " hight: " PUBLIC_LOG_D32 " width:" PUBLIC_LOG_D32, variant->streamId_,
                variant->frameRate_, variant->bandWidth_, variant->height_, variant->width_);
            defaultVariant_ = variant;
            break;
        }
    }
}

bool M3U8MasterPlaylist::IsNearToInitResolution(const std::shared_ptr<M3U8VariantStream> &choosedStream,
    const std::shared_ptr<M3U8VariantStream> &currentStream)
{
    if (choosedStream == nullptr || currentStream == nullptr || initResolution_ == 0) {
        return false;
    }

    uint32_t choosedDelta = GetResolutionDelta(choosedStream->width_, choosedStream->height_);
    uint32_t currentDelta = GetResolutionDelta(currentStream->width_, currentStream->height_);
    return (currentDelta < choosedDelta)
           || (currentDelta == choosedDelta && currentStream->bandWidth_ < choosedStream->bandWidth_);
}

uint32_t M3U8MasterPlaylist::GetResolutionDelta(uint32_t width, uint32_t height)
{
    uint32_t resolution = 0;
    if (!SafeMul(width, height, resolution)) {
        MEDIA_LOG_W("GetResolutionDelta SafeMul overflow, w " PUBLIC_LOG_U32 " h " PUBLIC_LOG_U32, width, height);
        resolution = std::numeric_limits<uint32_t>::max();
    }
    if (resolution > initResolution_) {
        return resolution - initResolution_;
    } else {
        return initResolution_ - resolution;
    }
}

void M3U8MasterPlaylist::SetInterruptState(bool isInterruptNeeded)
{
    isInterruptNeeded_ = isInterruptNeeded;
    if (defaultVariant_ && defaultVariant_->m3u8_) {
        defaultVariant_->m3u8_->isInterruptNeeded_ = isInterruptNeeded;
        defaultVariant_->m3u8_->sleepCond_.NotifyOne();
    }
    MEDIA_LOG_I("M3U8MasterPlaylist SetInterruptState %{public}d.", isInterruptNeeded);
}

M3U8Media::M3U8Media(const std::string &name, const std::string &uri, std::shared_ptr<M3U8> m3u8)
    : name_(std::move(name)), uri_(std::move(uri)), m3u8_(std::move(m3u8))
{
}

}
}
}
}