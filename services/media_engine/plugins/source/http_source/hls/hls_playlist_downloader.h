/*
 * Copyright (c) 2024-2026 Huawei Device Co., Ltd.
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

#ifndef HISTREAMER_HLS_PLAYLIST_DOWNLOADER_H
#define HISTREAMER_HLS_PLAYLIST_DOWNLOADER_H

#include <set>
#include <utility>
#include "avcodec_common.h"
#include "playlist_downloader.h"
#include "m3u8.h"
#include "utils/aes_decryptor.h"
#include "hls_key_downloader.h"
#include <shared_mutex>
#include <atomic>
#include <condition_variable>

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {
class HlsPlayListDownloader : public PlayListDownloader {
public:
    using PlayListDownloader::PlayListDownloader;
    ~HlsPlayListDownloader() override;

    void Open(const std::string& url, const std::map<std::string, std::string>& httpHeader) override;
    void Clone(std::shared_ptr<PlayListDownloader> other) override;
    void UpdateManifest() override;
    void ParseManifest(const std::string& location, bool isPreParse = false) override;
    void SetPlayListCallback(std::weak_ptr<PlayListChangeCallback> callback) override;
    int64_t GetDuration() override;
    std::pair<int64_t, bool> GetStartInfo() override;
    Seekable GetSeekable() override;
    std::vector<SeekRange> GetSeekableRanges() override;
    void SelectBitRate(uint32_t bitRate) override;
    std::vector<uint32_t> GetBitRates() override;
    uint64_t GetCurrentBitRate() override;
    int GetVideoHeight() override;
    int GetVideoWidth() override;
    bool IsBitrateSame(uint32_t bitRate) override;
    bool IsMediaSame(uint32_t streamId, HlsSegmentType mediaType) override;
    uint32_t GetCurBitrate() override;
    bool IsLive() override;
    void NotifyListChange();
    void SetMimeType(const std::string& mimeType) override;
    void PreParseManifest(const std::string& location) override;
    bool IsParseAndNotifyFinished() override;
    // 用条件变量等待 IsParseAndNotifyFinished() 成立或超时/中断，替代 PrepareToSeek 的 sleep 轮询。
    // 返回 true 表示条件成立，false 表示超时或被中断。
    bool WaitForParseAndNotifyFinished(int64_t timeoutMs) override;
    bool IsParseFinished() override;
    bool IsFragmentInCurrentPlayList(const std::string& url, const std::string& rangeUrl,
        int64_t offset, int64_t length) override;
    std::string GetUrl();
    std::shared_ptr<M3U8MasterPlaylist> GetMaster();
    std::shared_ptr<M3U8VariantStream> GetCurrentVariant();
    std::shared_ptr<M3U8VariantStream> GetNewVariant();
    size_t GetSegmentOffset(uint32_t tsIndex) override;
    bool GetHLSDiscontinuity() override;
    void SetInitResolution(uint32_t width, uint32_t height) override;
    size_t GetLiveUpdateGap() override;
    void InterruptM3U8Parse(bool isInterruptNeeded) override;
    void GetStreamInfo(std::vector<StreamInfo>& streams, bool isUpdate = false) override;
    bool ReadFmp4Header(uint8_t* buffer, uint32_t wantLen, uint32_t& readLen, uint32_t streamId) override;
    bool IsHlsFmp4() override;
    bool IsPureByteRange() override;
    void ReOpen(void) override;
    std::shared_ptr<StreamInfo> GetStreamInfoById(int32_t streamId) override;
    int32_t GetDefaultMediaStreamId(HlsSegmentType mediaType) override;
    void SelectMedia(int32_t streamId, HlsSegmentType mediaType) override;
    void SetDefaultMedia(HlsSegmentType mediaType) override;
    void UpdateMedia(HlsSegmentType mediaType) override;
    void UpdateStreamInfo() override;
    HlsSegmentType GetSegType(uint32_t streamId) override;
    uint32_t GetCurStreamId() override;
    void SetDefaultStreamId(int32_t &videoStreamId, int32_t &audioStreamId, int32_t &subTitleStreamId) override;
    void SetSourceStatisticsDfx(std::shared_ptr<OHOS::MediaAVCodec::SourceStatisticsReportInfo> rpInfoPtr,
        bool isFmp4 = false) override;
    bool IsLiveEnd() override;
    std::shared_ptr<AesDecryptor> GetAesDecryptor(uint64_t keyIndex) override;
    bool HasExplicitIv(uint64_t keyIndex) override;
    bool WaitForKeyReady(uint64_t keyIndex, uint32_t timeoutMs) override;
private:
    bool IsLiveTimeShiftSeekable();
    void UpdateMasterInfo(bool isPreParse);
    void UpdateMasterAndNotifyList(bool isPreParse);
    bool UpdatePlaylists(bool isSimple);
    bool ReadMediaHeader(const std::list<std::shared_ptr<M3U8Media>>& mediaList, uint8_t* buffer, uint32_t wantLen,
        uint32_t& readLen, uint32_t streamId);
    bool ReadStreamHeader(const std::list<std::shared_ptr<M3U8VariantStream>>& streamList, uint8_t* buffer,
        uint32_t wantLen, uint32_t& readLen, uint32_t streamId);
    void GetMediaStreams(StreamType streamType, std::vector<StreamInfo>& streams);
    void UpdateSeekRanges(const std::vector<M3U8Segment>& files);
    void CheckAllFragmentsSeekable(const std::vector<M3U8Segment>& files);
    void UpdateLiveBaseOffset(const std::vector<M3U8Segment>& files);
    void CopyFragmentInfo(PlayInfo& playInfo, const M3U8Segment& file, uint64_t sessionKeyIndex);
    void CollectAllKeyInfos(std::unordered_map<uint64_t, KeyInfo>& keyInfos,
        std::vector<M3U8Segment>& files, uint64_t& sessionKeyIndex);
    void StartPendingKeyDownload(const std::unordered_map<uint64_t, KeyInfo>& keyInfos,
        const std::string& baseUri);
    uint64_t KeyChange(std::vector<M3U8Segment>& files);
    void OnMasterReady(bool needAudioManager, bool needSubtitlesManager);
    bool ContainsNonDigit(const std::string& str);
    void UpdateManifestAndNotifyListChange(bool isPreParse);
    void NotifyDateRanges(const std::list<std::shared_ptr<DateRange>>& dateRanges,
        const std::shared_ptr<PlayListChangeCallback>& callback);
    void StartLiveUpdateIfNeeded(const std::shared_ptr<M3U8MasterPlaylist>& master);
    bool TruncatePlayListToFirstTsTags(std::string& backUpPlayList);

    // master_变量保护
    void SetThreadSafeMaster(std::shared_ptr<M3U8MasterPlaylist> master);
    std::shared_ptr<M3U8MasterPlaylist> GetThreadSafeMaster();

    // currentVariant_变量保护
    void SetThreadSafeCurrentVariant(std::shared_ptr<M3U8VariantStream> currentVariant);
    std::shared_ptr<M3U8VariantStream> GetThreadSafeCurrentVariant();

private:
    std::string url_ {};
    std::string urlOrigin_ {};
    std::weak_ptr<PlayListChangeCallback> callbackWeak_;
    std::shared_ptr<M3U8MasterPlaylist> master_;
    std::shared_ptr<M3U8VariantStream> currentVariant_;
    std::shared_ptr<M3U8VariantStream> newVariant_;
    std::string mimeType_;
    std::atomic<bool> isParseFinished_ {false};
    std::atomic<bool> isNotifyPlayListFinished_ {false};
    // 用于 GetSeekable 等待 isParseFinished_/isInterruptNeeded_，替代 sleep 轮询
    mutable std::mutex seekableMutex_;
    std::condition_variable seekableCv_;
    // 用于 PrepareToSeek 等待 IsParseAndNotifyFinished() 成立，替代 50ms sleep 轮询
    mutable std::mutex parseNotifyMutex_;
    std::condition_variable parseNotifyCv_;
    std::atomic<bool> isLiveUpdateTaskStarted_ {false};
    std::atomic<bool> needAudioManager_ {false};
    std::atomic<bool> needSubtitlesManager_ {false};
    uint32_t initResolution_ {0};
    std::mutex mediaMutex_;
    std::shared_ptr<M3U8Media> currentAudio_;
    std::shared_ptr<M3U8Media> currentSubtitles_;
    std::mutex streamIdMutex_;
    std::shared_mutex masterMutex_;    // 用于保护master_变量
    std::shared_mutex currentVariantMutex_;    // 用于保护currentVariant_变量
    // 串行化并发 NotifyListChange 调用（PlayListDownload 线程与 StateMachine 线程可能同时进入）。
    // 非递归：已确认上层 OnEvent 不会同步回调 SetDefaultStreamId，无同栈递归。
    // 锁序：notifyMutex_ -> parseNotifyMutex_ / mediaMutex_（单向，无反向）。
    mutable std::mutex notifyMutex_;
    std::set<uint32_t> videoStreamIds_ = std::set<uint32_t>();
    std::set<uint32_t> audioStreamIds_ = std::set<uint32_t>();
    std::set<uint32_t> subtitlesStreamIds_ = std::set<uint32_t>();
    std::shared_ptr<OHOS::MediaAVCodec::SourceStatisticsReportInfo> reportInfo_ {nullptr};
    std::atomic<bool> isFmp4_ {false};
    bool isPreParse_ {false};
    std::atomic<int32_t> audioStreamId_ {-1};
    std::atomic<int32_t> subtitleStreamId_ {-1};
    std::atomic<bool> isClone_ {false};
    bool isLiveEnd_ {false};
    std::atomic<bool> isPreParseFinished_ {false};
    std::shared_ptr<AesDecryptorManager> aesDecryptorManager_;
    std::shared_ptr<KeyDownloader> keyDownloader_;
    mutable std::mutex seekRangeMutex_;
    std::vector<SeekRange> seekRanges_ {};
    int64_t liveBaseOffset_ {0};
    int64_t lastFirstSeq_ {-1};
    std::vector<int64_t> lastSegDurations_ {};
    mutable std::mutex lastSegDurationsMutex_;
    std::list<int64_t> copiedFileSequences_;
    bool isFragmentsUriSet_ {false};
    bool allFragmentsSeekable_ {false};
};
}
}
}
}
#endif