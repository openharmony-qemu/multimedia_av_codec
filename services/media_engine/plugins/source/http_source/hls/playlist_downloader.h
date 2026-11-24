/*
 * Copyright (c) 2024-2024 Huawei Device Co., Ltd.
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

#ifndef HISTREAMER_PLAYLIST_DOWNLOADER_H
#define HISTREAMER_PLAYLIST_DOWNLOADER_H

#include <vector>
#include <map>
#include <mutex>
#include <utility>
#include "avcodec_common.h"
#include "avcodec_sysevent.h"
#include "download/downloader.h"
#include "plugin/plugin_base.h"
#include "plugin/source_plugin.h"
#include "download/download_metrics_info.h"
#include "utils/aes_decryptor.h"
#include <shared_mutex>

namespace OHOS {
namespace Media {
namespace Plugins {
namespace HttpPlugin {
struct PlayInfo {
    std::string url_;
    uint64_t duration_ {0};  // nanoseconds
    int64_t startTimePos_ {0};
    int64_t offset_ {0};
    int64_t length_ {0};
    std::string rangeUrl_;
    uint32_t streamId_ {0};
    uint64_t sumDuration_ {0};
    uint64_t keyIndex_ {0};
    int64_t sequence_ {0};
};
struct KeyInfo {
    uint8_t iv_[16] {0};
    uint8_t key_[16] {0};
    size_t keyLen_ {0};
    uint64_t index_ {0};
    bool hasExplicitIv_ {false};
    std::string uri_;
};
struct PlayListChangeCallback {
    virtual ~PlayListChangeCallback() = default;
    virtual void OnMasterReady(bool needAudioManager, bool needSubtitlesManager) = 0;
    virtual void OnPlayListChanged(const std::vector<PlayInfo>& playList) = 0;
    virtual void OnDrmInfoChanged(const std::multimap<std::string, std::vector<uint8_t>>& drmInfos) = 0;
    virtual void OnTimedMetaDataChanged(const std::shared_ptr<MediaAVCodec::AVTimedMetaData> &metadata) = 0;
};
enum class HlsSegmentType : int {
    SEG_VIDEO = 0,
    SEG_AUDIO = 1,
    SEG_SUBTITLE = 2,
};
class AesDecryptorManager : public std::enable_shared_from_this<AesDecryptorManager> {
public:
    AesDecryptorManager();
    ~AesDecryptorManager();
    std::shared_ptr<AesDecryptor> GetAesDecryptorByKeyIndex(uint64_t keyIndex);
    void CreateAesDecryptorByKeyInfos(const std::unordered_map<uint64_t, KeyInfo>& keyInfos);
    void CreateOneAesDecryptor(const KeyInfo& keyInfo);
    bool HasExplicitIv(uint64_t keyIndex);

private:
    std::unordered_map<uint64_t, std::shared_ptr<AesDecryptor>> aesDecryptorsMap_;
    std::unordered_map<uint64_t, bool> hasExplicitIvMap_;
    std::shared_mutex aesDecryptorsMapMutex_;
};
class PlayListDownloader : public std::enable_shared_from_this<PlayListDownloader> {
public:
    explicit PlayListDownloader(
        const std::map<std::string, std::string>& httpHeader = std::map<std::string, std::string>(),
        std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader = nullptr);
    explicit PlayListDownloader(std::shared_ptr<Downloader> downloader,
        const std::map<std::string, std::string>& httpHeader = std::map<std::string, std::string>()) noexcept;
    virtual ~PlayListDownloader() = default;

    virtual void Open(const std::string& url, const std::map<std::string, std::string>& httpHeader) = 0;
    virtual void Clone(std::shared_ptr<PlayListDownloader> other) = 0;
    virtual void UpdateManifest() = 0;
    virtual void ParseManifest(const std::string& location, bool isPreParse = false) = 0;
    virtual void SetPlayListCallback(std::weak_ptr<PlayListChangeCallback> callback) = 0;
    virtual int64_t GetDuration() = 0;
    virtual std::pair<int64_t, bool> GetStartInfo() = 0;
    virtual Seekable GetSeekable() = 0;
    virtual std::vector<SeekRange> GetSeekableRanges()
    {
        return {};
    }
    virtual void SelectBitRate(uint32_t bitRate) = 0;
    virtual std::vector<uint32_t> GetBitRates() = 0;
    virtual uint64_t GetCurrentBitRate() = 0;
    virtual int GetVideoHeight() = 0;
    virtual int GetVideoWidth() = 0;
    virtual bool IsBitrateSame(uint32_t bitRate) = 0;
    virtual bool IsMediaSame(uint32_t streamId, HlsSegmentType mediaType) = 0;
    virtual uint32_t GetCurBitrate() = 0;
    virtual bool IsLive() = 0;
    virtual void SetMimeType(const std::string& mimeType) = 0;
    virtual void PreParseManifest(const std::string& location) = 0;
    virtual bool IsParseAndNotifyFinished() = 0;
    virtual bool IsParseFinished() = 0;
    // 等待 IsParseAndNotifyFinished() 成立或超时/中断，替代 PrepareToSeek 的 sleep 轮询。
    // 默认实现：调用方自行处理回退（保持原 sleep 轮询语义）。
    // 返回 true 表示条件成立，false 表示超时或被中断。
    virtual bool WaitForParseAndNotifyFinished(int64_t timeoutMs)
    {
        (void)timeoutMs;
        return IsParseAndNotifyFinished();
    }
    virtual bool IsFragmentInCurrentPlayList(const std::string& url, const std::string& rangeUrl,
        int64_t offset, int64_t length)
    {
        return false;
    }
    virtual void SetInitResolution(uint32_t width, uint32_t height) = 0;
    virtual void GetStreamInfo(std::vector<StreamInfo>& streams, bool isUpdate = false) = 0;
    virtual bool ReadFmp4Header(uint8_t* buffer, uint32_t wantLen, uint32_t& readLen, uint32_t streamId) = 0;
    virtual bool IsHlsFmp4() = 0;
    virtual bool IsPureByteRange() = 0;
    virtual void ReOpen(void) = 0;
    virtual std::shared_ptr<StreamInfo> GetStreamInfoById(int32_t streamId) = 0;
    virtual int32_t GetDefaultMediaStreamId(HlsSegmentType mediaType) = 0;
    virtual void SelectMedia(int32_t streamId, HlsSegmentType mediaType) = 0;
    virtual void SetDefaultMedia(HlsSegmentType mediaType) = 0;
    virtual void UpdateMedia(HlsSegmentType mediaType) = 0;
    virtual uint32_t GetCurStreamId() = 0;
    virtual void SetSourceStatisticsDfx(std::shared_ptr<OHOS::MediaAVCodec::SourceStatisticsReportInfo> rpInfoPtr,
        bool fmp4 = false) = 0;
    virtual bool IsLiveEnd() = 0;
    void SetInterruptState(bool isInterruptNeeded);
    void Resume();
    void Pause(bool isAsync = false);
    void Close();
    void Stop();
    void Start();
    void Cancel();
    void SetStatusCallback(StatusCallbackFunc cb);
    bool GetPlayListDownloadStatus();
    void Init();
    void UpdateDownloadFinished(const std::string& url, const std::string& location);
    std::map<std::string, std::string> GetHttpHeader();
    void SetCallback(const std::shared_ptr<Callback>& cb);
    // 经基类指针（HlsSegmentManager::playlistDownloader_）多态调用，须为 virtual
    virtual void SetAppUid(int32_t appUid);
    virtual size_t GetSegmentOffset(uint32_t tsIndex)
    {
        return 0;
    }

    virtual bool GetHLSDiscontinuity()
    {
        return false;
    }
    void StopBufferring(bool isAppBackground);

    virtual size_t GetLiveUpdateGap()
    {
        return 0;
    }
    virtual void InterruptM3U8Parse(bool isInterruptNeeded) {}

    virtual void UpdateStreamInfo() = 0;
    virtual HlsSegmentType GetSegType(uint32_t streamId) = 0;
    void SetDownloadCallback(const std::shared_ptr<DownloadMetricsInfo> &callback);
    // Inject the sniffer's Downloader (live RCP session) so the playlist request reuses the
    // probe connection. Passing nullptr falls back to the self-built downloader saved at inject.
    void SetDownloader(std::shared_ptr<Downloader> downloader);
    std::shared_ptr<MediaSourceLoaderCombinations> GetSourceLoader();
    void SetSourceLoader(std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader);
    virtual void SetDefaultStreamId(int32_t &videoStreamId, int32_t &audioStreamId, int32_t &subTitleStreamId) {}
    virtual std::shared_ptr<AesDecryptor> GetAesDecryptor(uint64_t keyIndex) = 0;
    virtual bool HasExplicitIv(uint64_t keyIndex) = 0;
    virtual bool WaitForKeyReady(uint64_t keyIndex, uint32_t timeoutMs) {return true; }

protected:
    uint32_t SaveData(uint8_t* data, uint32_t len, bool notBlock);
    static void OnDownloadStatus(DownloadStatus status, std::shared_ptr<Downloader>&,
                          std::shared_ptr<DownloadRequest>& request);
    static StatusCallbackFunc CreateRealStatusCallback(std::weak_ptr<PlayListDownloader> weakDownloader);
    static DownloadDoneCbFunc CreateDownloadDoneCallback(std::weak_ptr<PlayListDownloader> weakDownloader);
    void DoOpen(const std::string& url);
    void DoOpenNative(const std::string& url);
    void SaveHttpHeader(const std::map<std::string, std::string>& httpHeader);
    bool ParseUriInfo(const std::string& uri);
    bool SeekTo(uint64_t offset);

protected:
    std::shared_ptr<Downloader> downloader_;
    std::shared_ptr<Downloader> selfDownloader_; // saved during SetDownloader for fallback
    std::shared_ptr<DownloadRequest> downloadRequest_;
    std::shared_ptr<Task> updateTask_;
    DataSaveFunc dataSave_;
    StatusCallbackFunc statusCallback_;
    std::string playList_;
    std::mutex playListMutex_;   // 保护 playList_ 读写（下载回调线程 / 用户控制线程）
    bool startedDownloadStatus_ {false};
    std::map<std::string, std::string> httpHeader_ {};
    int32_t fd_ {-1};
    int64_t offset_ {0};
    uint64_t size_ {0};
    Seekable seekable_ {Seekable::SEEKABLE};
    uint64_t position_ {0};
    int64_t retryStartTime_ {0};
    std::weak_ptr<Callback> eventCallback_;
    std::atomic<bool> isInterruptNeeded_{false};
    std::atomic<bool> isAppBackground_ {false};
    std::shared_ptr<DownloadMetricsInfo> downloadCallback_ {nullptr};
    std::shared_ptr<MediaSourceLoaderCombinations> sourceLoader_ {nullptr};
};
}
}
}
}
#endif
