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

#include "timed_meta_track.h"
#include <algorithm>
#include "avcodec_common.h"
#include "avcodec_mime_type.h"
#include "mpeg4_utils.h"

#ifndef _WIN32
namespace {
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = { LOG_CORE, LOG_DOMAIN_MUXER, "TimedMetaTrack" };
}
#endif // !_WIN32

using namespace OHOS::MediaAVCodec;
namespace OHOS {
namespace Media {
namespace Plugins {
namespace Mpeg4 {
constexpr int32_t BOX_TYPE_LEN = 4;
constexpr int32_t INDEX_ZERO = 0;
constexpr int32_t INDEX_ONE = 1;
constexpr int32_t INDEX_TWO = 2;

std::shared_ptr<TimedMetaTrack> TimedMetaTrackFactory::CreateTimedMetaTrack(std::string mimeType,
    std::shared_ptr<BasicBox> moov, std::vector<std::shared_ptr<BasicTrack>> &tracks, bool &useTimedMeta,
    bool isSitTrack)
{
    if (isSitTrack) {
        MEDIA_LOG_I("sit track");
        return std::make_shared<MovSitTrack>(std::move(mimeType), moov, tracks, useTimedMeta);
    }
    MEDIA_LOG_I("standard timed meta track");
    return std::make_shared<TimedMetaTrack>(std::move(mimeType), moov, tracks, useTimedMeta);
}

TimedMetaTrack::TimedMetaTrack(std::string mimeType, std::shared_ptr<BasicBox> moov,
    std::vector<std::shared_ptr<BasicTrack>> &tracks, bool &useTimedMeta)
    : BasicTrack(std::move(mimeType), moov), tracks_(tracks), useTimedMeta_(useTimedMeta)
{
    hdlrType_ = 'meta';
    hdlrName_ = "timed_metadata";
    trackDesc_ = std::make_shared<Meta>();
    srcTrackIds_ = std::make_shared<std::vector<uint32_t>>();
    isAuxiliary_ = true;
    trefTag_ = 'cdsc';
}

TimedMetaTrack::~TimedMetaTrack()
{
}

Status TimedMetaTrack::Init(const std::shared_ptr<Meta> &trackDesc)
{
    FALSE_RETURN_V_MSG_E(moov_ != nullptr,  Status::ERROR_INVALID_PARAMETER, "moov box is empty");
    (*trackDesc_) = (*trackDesc);

    int32_t trackIndex = -1;
    bool ret = trackDesc->GetData(Tag::TIMED_METADATA_SRC_TRACK, trackIndex);
    FALSE_RETURN_V_MSG_E(ret && trackIndex >=0 && static_cast<uint32_t>(trackIndex) < tracks_.size(),
        Status::ERROR_MISMATCHED_TYPE, "source track index not set or invalid! "
        "trackIndex:%{public}d, count:%{public}zu", trackIndex, tracks_.size());
    int32_t sourceTrackId = tracks_[trackIndex]->GetTrackId();
    FALSE_RETURN_V_MSG_E(sourceTrackId > 0, Status::ERROR_MISMATCHED_TYPE, "source track id invalid! "
        "src track id:%{public}d, mime:%{public}s", sourceTrackId, tracks_[trackIndex]->GetMimeType().c_str());
    srcTrackIds_->push_back(static_cast<uint32_t>(sourceTrackId));
    MEDIA_LOG_I("src track is track[%{public}d], src track id is:%{public}d", trackIndex, sourceTrackId);
    timeScale_ = tracks_[trackIndex]->GetTimeScale();  // use source track's time scale
    auto mimeTypeOfSrcTrack = tracks_[trackIndex]->GetMimeType();
    MEDIA_LOG_I("src track mime type:%{public}s", mimeTypeOfSrcTrack.c_str());
    constexpr std::string_view AUDIO_PREFIX = "audio";
    if (mimeTypeOfSrcTrack.compare(0, AUDIO_PREFIX.length(), AUDIO_PREFIX) == 0) {
        hdlrName_ = "timed_audio_metadata";
    }

    double tmpframeRate = 0;
    if (trackDesc->GetData(Tag::VIDEO_FRAME_RATE, tmpframeRate)) {  // video frame rate
        int32_t frameRate = static_cast<int32_t>(tmpframeRate);
        FALSE_RETURN_V_MSG_E(frameRate > 0, Status::ERROR_MISMATCHED_TYPE,
            "get video frame rate failed! video frame rate:%{public}lf", tmpframeRate);
        frameSize_ = ConvertTime(1, static_cast<int32_t>(frameRate), timeScale_);
        MEDIA_LOG_I("timed meta track, frame size:%{public}d, frame rate:%{public}lf", frameSize_, tmpframeRate);
    }
    mediaType_ = MediaType::TIMEDMETA;
    return Status::NO_ERROR;
}

void TimedMetaTrack::SetIsAuxiliary()
{
    if (useTimedMeta_) {
        return;
    }
    isAuxiliary_ = false;
    MEDIA_LOG_W("track[%{public}d] use timed meta track not set! src track id use self", trackId_);
    auto tref = BasicBox::GetBoxPtr<TrefBox>(moov_, trackPath_ + ".tref");
    FALSE_RETURN_MSG(tref != nullptr, "tref box is empty");
    tref->srcTrackIds_.clear();
    tref->srcTrackIds_.push_back(static_cast<uint32_t>(trackId_));
}

Status TimedMetaTrack::WriteSample(std::shared_ptr<AVIOStream> io, const std::shared_ptr<AVBuffer> &sample)
{
    FALSE_RETURN_V_MSG_E(sample != nullptr && sample->memory_ != nullptr,
        Status::ERROR_NULL_POINTER, "sample is null");
    auto mpeg4Pts = ConvertTimeToMpeg4(sample->pts_, timeScale_);
    FALSE_RETURN_V_MSG_E(mpeg4Pts > preDts_, Status::ERROR_INVALID_PARAMETER,
        "[%{public}d] pts: " PUBLIC_LOG_D64 " error, <= " PUBLIC_LOG_D64, trackId_, sample->pts_, lastTimestampUs_);
    FALSE_RETURN_V_MSG_E(io != nullptr, Status::ERROR_INVALID_OPERATION, "io is null");
    FALSE_RETURN_V_MSG_E(stsz_ != nullptr, Status::ERROR_INVALID_OPERATION, "stsz box is empty");
    int64_t pos = io->GetPos();
    io->Write(sample->memory_->GetAddr(), sample->memory_->GetSize());
    if (stsz_->sampleCount_ == 0) {
        SetIsAuxiliary();
        startTimestampUs_ = sample->pts_;
        MEDIA_LOG_I("timedMeta track:" PUBLIC_LOG_D32 ", start timestamp:" PUBLIC_LOG_D64, trackId_, startTimestampUs_);
    } else { // 先写上1帧的时间，最后少一帧stts数据，写tailer前添加
        lastDuration_ = std::max(static_cast<int64_t>(frameSize_), mpeg4Pts - preDts_);
        DisposeStts(lastDuration_, sample->pts_);
    }
    DisposeStco(pos);
    DisposeStsz(sample->memory_->GetSize());
    lastTimestampUs_ = sample->pts_;
    preDts_ = mpeg4Pts;
    pos_ = io->GetPos();
    return Status::NO_ERROR;
}

Status TimedMetaTrack::WriteTailer()
{
    FALSE_RETURN_V_MSG_E(stsz_ != nullptr, Status::ERROR_INVALID_OPERATION, "stsz box is empty");
    auto trackBox = moov_->GetChild(std::string("trak") + std::to_string(trackId_));
    if (trackBox != nullptr && stsz_->sampleCount_ == 0) {
        trackBox->NeedWrite(false);
        MEDIA_LOG_I("[%{public}d] sample is null, set not write trak box", trackId_);
    }
    if (stsz_->sampleCount_ > 0) {
        lastDuration_ = std::max(static_cast<int64_t>(frameSize_), lastDuration_);
        DisposeStts(lastDuration_, lastTimestampUs_);
        DisposeDuration();
        if (isSameSize_) {
            stsz_->sampleSize_ = stsz_->samples_.size() > 0 ? stsz_->samples_[0] : 0;
            stsz_->samples_.clear();
        }
    }
    return Status::NO_ERROR;
}

bool TimedMetaTrack::GetSrcTrackDurationUs(int64_t &durationUs, int64_t &startTimeUs)
{
    int32_t trackIndex = -1;
    bool ret = trackDesc_->GetData(Tag::TIMED_METADATA_SRC_TRACK, trackIndex);
    FALSE_RETURN_V_MSG_W(ret && trackIndex >=0 && static_cast<uint32_t>(trackIndex) < tracks_.size(), false,
        "source track index not set or invalid! trackIndex:%{public}d, count:%{public}zu", trackIndex, tracks_.size());
    durationUs = tracks_[trackIndex]->GetDurationUs();
    startTimeUs = tracks_[trackIndex]->GetStartTimeUs();
    MEDIA_LOG_I("use track[%{public}d]'s duration:" PUBLIC_LOG_D64 " us, start time:" PUBLIC_LOG_D64 " us",
        trackIndex, durationUs, startTimeUs);
    return true;
}

void TimedMetaTrack::DisposeDuration()
{
    int64_t srcTrackDurationUs = 0;
    int64_t srcStartTimeUs = 0;
    durationUs_ = lastTimestampUs_ - startTimestampUs_ + ConvertTimeFromMpeg4(lastDuration_, timeScale_);
    auto durationUs = durationUs_;
    auto startTimestampUs = startTimestampUs_;
    if (GetSrcTrackDurationUs(srcTrackDurationUs, srcStartTimeUs) && srcTrackDurationUs > 0) {
        durationUs = srcTrackDurationUs;
        startTimestampUs = srcStartTimeUs;
    }
    auto mvhdBox = BasicBox::GetBoxPtr<MvhdBox>(moov_, "mvhd");
    FALSE_RETURN_MSG(mvhdBox != nullptr, "mvhd box is empty");

    auto mdhdBox = BasicBox::GetBoxPtr<MdhdBox>(moov_, trackPath_ + ".mdia.mdhd");
    FALSE_RETURN_MSG(mdhdBox != nullptr, "mdhd box is empty");
    mdhdBox->duration_ = static_cast<uint64_t>(ConvertTimeToMpeg4(durationUs, timeScale_));

    auto tkhdBox = BasicBox::GetBoxPtr<TkhdBox>(moov_, trackPath_ + ".tkhd");
    FALSE_RETURN_MSG(tkhdBox != nullptr, "tkhd box is empty");
    tkhdBox->duration_ = static_cast<uint64_t>(
        ConvertTimeToMpeg4(durationUs + startTimestampUs, mvhdBox->timeScale_, RoundingType::UP));

    // set elst box
    int64_t delay = ConvertTimeToMpeg4(startTimestampUs_, mvhdBox->timeScale_, RoundingType::DOWN);
    int64_t duration = ConvertTimeToMpeg4(durationUs_, mvhdBox->timeScale_, RoundingType::UP);
    auto elstBox = BasicBox::GetBoxPtr<ElstBox>(moov_, trackPath_ + ".edts.elst");
    FALSE_RETURN_MSG(elstBox != nullptr, "elst box is empty");
    elstBox->SetVersion(duration < INT32_MAX && delay < INT32_MAX ? 0 : 1);
    elstBox->entryCount_ = 1;
    ElstBox::Data data;
    data.segmentDuration_ = static_cast<uint64_t>(duration);
    data.mediaTime_ = 0;
    if (delay > 0) {
        elstBox->entryCount_ += 1;
        ElstBox::Data data0;
        data0.segmentDuration_ = static_cast<uint64_t>(delay);
        data0.mediaTime_ = static_cast<uint64_t>(-1);
        elstBox->data_.emplace_back(data0);
    } else {
        data.segmentDuration_ = static_cast<uint64_t>(duration + delay);
        int64_t mediaTime = ConvertTimeToMpeg4(startTimestampUs_, timeScale_, RoundingType::DOWN);
        data.mediaTime_ = -std::min(static_cast<int64_t>(0), mediaTime);
    }
    elstBox->data_.emplace_back(data);
}

std::shared_ptr<HdlrBox> TimedMetaTrack::CreateHdlrBox()
{
    std::shared_ptr<HdlrBox> hdlrBox = std::make_shared<HdlrBox>(0, "hdlr");
    FALSE_RETURN_V_MSG_E(hdlrBox != nullptr, nullptr, "hdlrBox is nullptr!");
    hdlrBox->predefined_ = 0;
    hdlrBox->handlerType_ = hdlrType_;
    hdlrBox->name_ = hdlrName_;
    return hdlrBox;
}

std::shared_ptr<AnyBox> TimedMetaTrack::CreateTimedMetaTrackKeysBox(const std::shared_ptr<Meta>& trackDesc)
{
    std::string value = "";
    if (trackDesc->GetData(Tag::TIMED_METADATA_KEY, value) &&
        value.compare(0, 30, timedMetaTrackMebxMetaKeyName_) == 0) {  // string length 30
        // There can be at most one member in the keybox
        uint32_t keyBoxSize = static_cast<uint32_t>(value.length() + 12);
        std::shared_ptr<AnyBox> timedMetaKeyBox = std::make_shared<AnyBox>(0, BoxParser::Uint32ToString(1));
        timedMetaKeyBox->SetFunc([value, keyBoxSize] (std::shared_ptr<AVIOStream> io) {
                io->Write(keyBoxSize);  /* size */
                io->Write("keyd", BOX_TYPE_LEN);
                io->Write("mdta", BOX_TYPE_LEN);
                io->Write(value.c_str(), static_cast<uint32_t>(value.length()));
            }, [keyBoxSize] () {
                return keyBoxSize;
            });
        MEDIA_LOG_I("timed_metadata value:[%{public}s]", value.c_str());
        return timedMetaKeyBox;
    }
    return nullptr;
}

Status MovSitTrack::Init(const std::shared_ptr<Meta> &trackDesc)
{
    Status ret = TimedMetaTrack::Init(trackDesc);
    FALSE_RETURN_V_MSG_E(ret == Status::NO_ERROR, ret, "timed meta base track init failed");

    predefined_ = FourCC2U32("mhlr");
    manufacturer_ = FourCC2U32("appl");
    hdlrName_ = "Core Media Metadata";
    trackDesc->Get<Tag::MEDIA_SIT_TRACK_COVER_TIME>(movSitTrackCoverTime_);
    MEDIA_LOG_I("movSitTrackCoverTime_ is %{public}d", movSitTrackCoverTime_);
    return Status::NO_ERROR;
}

void MovSitTrack::DisposeDuration()
{
    auto mdhdBox = BasicBox::GetBoxPtr<MdhdBox>(moov_, trackPath_ + ".mdia.mdhd");
    FALSE_RETURN_MSG(mdhdBox != nullptr, "mdhd box is empty");
    mdhdBox->duration_ = 1;

    auto tkhdBox = BasicBox::GetBoxPtr<TkhdBox>(moov_, trackPath_ + ".tkhd");
    FALSE_RETURN_MSG(tkhdBox != nullptr, "tkhd box is empty");
    tkhdBox->SetVersion(0);
    tkhdBox->SetFlags(0x0000000F);
    tkhdBox->duration_ = ConvertTimeToMpeg4(movSitTrackCoverTime_, timeScale_, RoundingType::DOWN) + 1;

    // set elst box
    auto elstBox = BasicBox::GetBoxPtr<ElstBox>(moov_, trackPath_ + ".edts.elst");
    FALSE_RETURN_MSG(elstBox != nullptr, "elst box is empty");
    elstBox->SetVersion(0);
    elstBox->SetFlags(0);
    elstBox->entryCount_ = 2;
    ElstBox::Data data;
    data.segmentDuration_ = ConvertTimeToMpeg4(movSitTrackCoverTime_, timeScale_, RoundingType::DOWN);
    data.mediaTime_ = -1;
    elstBox->data_.emplace_back(data);

    data.segmentDuration_ = 1;
    data.mediaTime_ = 0;
    elstBox->data_.emplace_back(data);
}

/**
 * hdlr in moov-sit_track-mdia--hdlr, after moov-sit_track-mdia-mdhd
 */
std::shared_ptr<HdlrBox> MovSitTrack::CreateHdlrBox()
{
    std::shared_ptr<MovHdlrBox> movHdlrBox = std::make_shared<MovHdlrBox>(0, "hdlr");
    FALSE_RETURN_V_MSG_E(movHdlrBox != nullptr, nullptr, "movHdlrBox is nullptr!");
    movHdlrBox->SetVersion(0);
    movHdlrBox->SetFlags(0);
    movHdlrBox->predefined_ = predefined_;
    movHdlrBox->handlerType_ = hdlrType_;
    movHdlrBox->manufacturer_ = manufacturer_;
    movHdlrBox->reserved_[INDEX_ZERO] = 1;
    movHdlrBox->reserved_[INDEX_ONE] = 0;
    movHdlrBox->reserved_[INDEX_TWO] = 0;
    movHdlrBox->nameSize_ = hdlrName_.size();
    movHdlrBox->name_ = hdlrName_;
    return movHdlrBox;
}

/**
 * hdlr in moov-sit_track-mdia-minf-hdlr, after moov-sit_track-mdia-minf-gmhd
 */
std::shared_ptr<HdlrBox> MovSitTrack::CreateMdiaMinfHdlrBox()
{
    std::shared_ptr<MovHdlrBox> movHdlrBox = std::make_shared<MovHdlrBox>(0, "hdlr");
    FALSE_RETURN_V_MSG_E(movHdlrBox != nullptr, nullptr, "movHdlrBox is nullptr!");
    movHdlrBox->SetVersion(0);
    movHdlrBox->SetFlags(0);
    movHdlrBox->predefined_ = FourCC2U32("dhlr");
    movHdlrBox->handlerType_ = FourCC2U32("alis");
    movHdlrBox->manufacturer_ = FourCC2U32("appl");
    movHdlrBox->reserved_[INDEX_ZERO] = 0;
    movHdlrBox->reserved_[INDEX_ONE] = 0;
    movHdlrBox->reserved_[INDEX_TWO] = 0;
    movHdlrBox->nameSize_ = 20;
    movHdlrBox->name_ = "Core Media Data Handler";
    return movHdlrBox;
}

std::shared_ptr<AnyBox> MovSitTrack::CreateTimedMetaTrackKeysBox(const std::shared_ptr<Meta>& trackDesc)
{
    std::string value = "";
    if (trackDesc->GetData(Tag::TIMED_METADATA_KEY, value) && value == timedMetaTrackMebxMetaKeyName_) {
        // There can be at most one member in the keybox
        uint32_t keyBoxSize = static_cast<uint32_t>(value.length() + 12);
        uint32_t padding = 0x00000010;
        uint32_t zeros = 0x00000000;
        uint32_t dtypValue = 0x00000041;
        std::shared_ptr<AnyBox> timedMetaKeyBox = std::make_shared<AnyBox>(0, BoxParser::Uint32ToString(1));
        timedMetaKeyBox->SetFunc([value, keyBoxSize, padding, zeros, dtypValue] (std::shared_ptr<AVIOStream> io) {
                io->Write(keyBoxSize);  // key_size
                io->Write("keyd", BOX_TYPE_LEN);
                io->Write("mdta", BOX_TYPE_LEN);
                io->Write(value.c_str(), static_cast<uint32_t>(value.length()));
                io->Write(padding);
                io->Write("dtyp", BOX_TYPE_LEN);
                io->Write(zeros);
                io->Write(dtypValue);
            }, [keyBoxSize] () {
                return keyBoxSize + 16;
            });
        MEDIA_LOG_I("timed_metadata value:[%{public}s]", value.c_str());
        return timedMetaKeyBox;
    }
    return nullptr;
}

void MovSitTrack::SetTimedMetaTrackMebxMetaKeyName(const std::string& timedMetakeyName)
{
    timedMetaTrackMebxMetaKeyName_ = timedMetakeyName;
}
} // Mpeg4
} // Plugins
} // Media
} // OHOS