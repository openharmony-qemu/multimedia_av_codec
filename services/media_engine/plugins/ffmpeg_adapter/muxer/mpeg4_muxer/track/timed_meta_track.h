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

#ifndef MPEG4_MUXER_TIMED_META_TRACK_H
#define MPEG4_MUXER_TIMED_META_TRACK_H

#include "basic_track.h"
#include "box_parser.h"

namespace OHOS {
namespace Media {
namespace Plugins {
namespace Mpeg4 {
constexpr const char* IOS_TIMED_META_TRACK_HDLR_NAME = "Core Media Metadata";

class TimedMetaTrack : public BasicTrack {
public:
    TimedMetaTrack(std::string mimeType, std::shared_ptr<BasicBox> moov,
        std::vector<std::shared_ptr<BasicTrack>> &tracks, bool &useTimedMeta);
    ~TimedMetaTrack() override;
    Status Init(const std::shared_ptr<Meta> &trackDesc) override;
    Status WriteSample(std::shared_ptr<AVIOStream> io, const std::shared_ptr<AVBuffer> &sample) override;
    Status WriteTailer() override;
    Any GetPointer() override {return Any(this);}
    std::shared_ptr<Meta> &GetTrackDesc() {return trackDesc_;}
    bool IsIOSSitTrack() const { return isIOSSitTrack_; }
    uint32_t GetComponentType() const { return predefined_; }
    uint32_t GetManufacturer() const { return manufacturer_; }

private:
    void DisposeDuration();
    void DisposeEdtsBox(int64_t delay, int64_t duration)
    void DisposeIOSSitTrackEdtsBox();
    void SetIsAuxiliary();
    bool GetSrcTrackDurationUs(int64_t &durationUs, int64_t &startTimeUs);
    int32_t frameSize_ = 0;
    std::shared_ptr<Meta> trackDesc_;
    std::vector<std::shared_ptr<BasicTrack>> &tracks_;
    bool &useTimedMeta_;
    bool isIOSSitTrack_ = false;
    uint32_t predefined_ = 0;
    uint32_t manufacturer_ = 0;
    int64_t iosLivePhotoCoverTime_ = 0;
};
} // Mpeg4
} // Plugins
} // Media
} // OHOS
#endif