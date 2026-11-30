/*
 * Copyright (C) 2025-2026 Huawei Device Co., Ltd.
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
#include "avc_parser_impl.h"
#include "multi_stream_parser_manager.h"
#include <dlfcn.h>
#include "common/log.h"

namespace {
const std::string HEVC_LIB_PATH = "libav_codec_hevc_parser.z.so";
const std::string VVC_LIB_PATH = "libav_codec_vvc_parser.z.so";
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = { LOG_CORE, LOG_DOMAIN_DEMUXER, "MultiStreamParserManager" };
}

namespace OHOS {
namespace Media {
namespace Plugins {
std::mutex MultiStreamParserManager::mtx_;
std::map<VideoStreamType, void *> MultiStreamParserManager::handlerMap_ {};
std::map<VideoStreamType, CreateFunc> MultiStreamParserManager::createFuncMap_ {};
std::map<VideoStreamType, DestroyFunc> MultiStreamParserManager::destroyFuncMap_ {};

StreamParser *CreateH264StreamParser()
{
    auto avcParser = std::make_unique<AvcParserImpl>();
    return avcParser.release();
}

void DestroyH264StreamParser(StreamParser* avcParser)
{
    delete avcParser;
    avcParser = nullptr;
}

MultiStreamParserManager::~MultiStreamParserManager()
{
    std::vector<std::pair<StreamParser*, DestroyFunc>> parsersToDestroy;
    {
        // Create() inserts into the process wide destroyFuncMap_ under mtx_, so the destructor copies
        // what it needs under the same lock and runs the destroy callbacks after releasing it.
        std::lock_guard<std::mutex> lock(mtx_);
        for (auto &streamInfo : streamMap_) {
            StreamParser* streamParser = (streamInfo.second).parser;
            auto destroyIt = destroyFuncMap_.find((streamInfo.second).type);
            if (streamParser != nullptr && destroyIt != destroyFuncMap_.end()) {
                parsersToDestroy.emplace_back(streamParser, destroyIt->second);
                (streamInfo.second).parser = nullptr;
            }
        }
    }
    for (auto &parser : parsersToDestroy) {
        parser.second(parser.first);
    }
}

Status MultiStreamParserManager::Create(uint32_t trackId, VideoStreamType videoStreamType)
{
    std::lock_guard<std::mutex> lock(mtx_);
    MEDIA_LOG_D("Create parser: type=" PUBLIC_LOG_D32, videoStreamType);
    const bool initRet = Init(videoStreamType);
    FALSE_RETURN_V_MSG_E(initRet, Status::ERROR_UNKNOWN,
        "Create parser failed: component=STREAM_PARSER_MANAGER, stage=INIT, trackId=" PUBLIC_LOG_U32
        ", streamType=" PUBLIC_LOG_D32 ", ret=" PUBLIC_LOG_D32 ", reason=INIT_FAILED", trackId,
        static_cast<int32_t>(videoStreamType), static_cast<int32_t>(Status::ERROR_UNKNOWN));
    auto createIt = createFuncMap_.find(videoStreamType);
    auto destroyIt = destroyFuncMap_.find(videoStreamType);
    FALSE_RETURN_V_MSG_E(createIt != createFuncMap_.end() && destroyIt != destroyFuncMap_.end(),
        Status::ERROR_UNKNOWN, "Create parser failed: component=STREAM_PARSER_MANAGER, stage=HANDLER_LOOKUP"
        ", trackId=" PUBLIC_LOG_U32 ", streamType=" PUBLIC_LOG_D32 ", ret=" PUBLIC_LOG_D32
        ", reason=HANDLER_MISSING", trackId, static_cast<int32_t>(videoStreamType),
        static_cast<int32_t>(Status::ERROR_UNKNOWN));
    std::unique_ptr<StreamParser, DestroyFunc> streamParser(createIt->second(), destroyIt->second);
    FALSE_RETURN_V_MSG_E(streamParser != nullptr, Status::ERROR_UNKNOWN,
        "Create parser failed: component=STREAM_PARSER_MANAGER, stage=INSTANCE_CREATE, trackId="
        PUBLIC_LOG_U32 ", streamType=" PUBLIC_LOG_D32 ", ret=" PUBLIC_LOG_D32 ", reason=INSTANCE_NULL",
        trackId, static_cast<int32_t>(videoStreamType), static_cast<int32_t>(Status::ERROR_UNKNOWN));
    auto streamIt = streamMap_.find(trackId);
    if (streamIt != streamMap_.end() && streamIt->second.parser != nullptr) {
        auto oldDestroyIt = destroyFuncMap_.find(streamIt->second.type);
        FALSE_RETURN_V_MSG_E(oldDestroyIt != destroyFuncMap_.end() && oldDestroyIt->second != nullptr,
            Status::ERROR_UNKNOWN, "Create parser failed: component=STREAM_PARSER_MANAGER, stage=REPLACE"
            ", trackId=" PUBLIC_LOG_U32 ", streamType=" PUBLIC_LOG_D32 ", oldStreamType=" PUBLIC_LOG_D32
            ", ret=" PUBLIC_LOG_D32 ", reason=DESTROY_HANDLER_MISSING", trackId,
            static_cast<int32_t>(videoStreamType), static_cast<int32_t>(streamIt->second.type),
            static_cast<int32_t>(Status::ERROR_UNKNOWN));
        oldDestroyIt->second(streamIt->second.parser);
        streamIt->second.parser = nullptr;
    }
    auto &streamInfo = streamMap_[trackId];
    streamInfo.type = videoStreamType;
    streamInfo.parser = streamParser.release();
    streamInfo.inited = false;
    return Status::OK;
}

bool MultiStreamParserManager::Init(VideoStreamType videoStreamType)
{
    if (handlerMap_.count(videoStreamType) > 0 && createFuncMap_.count(videoStreamType) > 0 &&
        destroyFuncMap_.count(videoStreamType)> 0) {
        return true;
    }

    std::string streamParserPath;
    if (videoStreamType == VideoStreamType::AVC) {
        createFuncMap_[videoStreamType] = &CreateH264StreamParser;
        destroyFuncMap_[videoStreamType] = &DestroyH264StreamParser;
        return true;
    }
    if (videoStreamType == VideoStreamType::HEVC) {
        streamParserPath = HEVC_LIB_PATH;
    } else if (videoStreamType == VideoStreamType::VVC) {
        streamParserPath = VVC_LIB_PATH;
    } else {
        MEDIA_LOG_D("Unsupported stream parser type=" PUBLIC_LOG_D32, static_cast<int32_t>(videoStreamType));
        return false;
    }
    if (videoStreamType != VideoStreamType::AVC) {
        if (handlerMap_.count(videoStreamType) == 0) {
            handlerMap_[videoStreamType] = LoadLib(streamParserPath);
        }
        void *handler = handlerMap_[videoStreamType];
        if (!CheckSymbol(handler, videoStreamType)) {
            MEDIA_LOG_D("Load stream parser failed: type=" PUBLIC_LOG_D32, static_cast<int32_t>(videoStreamType));
            if (handler != nullptr) {
                dlclose(handler);
            }
            handlerMap_.erase(videoStreamType);
            return false;
        }
    }
    return true;
}

void *MultiStreamParserManager::LoadLib(const std::string &path)
{
    auto ptr = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (ptr == nullptr) {
        MEDIA_LOG_D("Dlopen failed: reason=UNAVAILABLE");
    }
    return ptr;
}

bool MultiStreamParserManager::CheckSymbol(void *handler, VideoStreamType videoStreamType)
{
    if (handler) {
        std::string createFuncName = "CreateStreamParser";
        std::string destroyFuncName = "DestroyStreamParser";
        CreateFunc createFunc = nullptr;
        DestroyFunc destroyFunc = nullptr;
        createFunc = reinterpret_cast<CreateFunc>(::dlsym(handler, createFuncName.c_str()));
        destroyFunc = reinterpret_cast<DestroyFunc>(::dlsym(handler, destroyFuncName.c_str()));
        if (createFunc && destroyFunc) {
            MEDIA_LOG_D("CreateFuncName %{public}s", createFuncName.c_str());
            MEDIA_LOG_D("DestroyFuncName %{public}s", destroyFuncName.c_str());
            createFuncMap_[videoStreamType] = createFunc;
            destroyFuncMap_[videoStreamType] = destroyFunc;
            return true;
        }
    }
    return false;
}

bool MultiStreamParserManager::ParserIsCreated(uint32_t trackId)
{
    return streamMap_.count(trackId) > 0 && streamMap_[trackId].parser != nullptr;
}

bool MultiStreamParserManager::ParserIsInited(uint32_t trackId)
{
    return ParserIsCreated(trackId) && streamMap_[trackId].inited;
}

bool MultiStreamParserManager::AllParserInited()
{
    for (auto item : streamMap_) {
        if (!ParserIsInited(item.first)) {
            return false;
        }
    }
    return true;
}

bool MultiStreamParserManager::IsHdrVivid(uint32_t trackId)
{
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), false, "Stream parser is invalid");
    return streamMap_[trackId].parser->IsHdrVivid();
}

bool MultiStreamParserManager::IsHdr10Plus(uint32_t trackId)
{
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), false, "Stream parser is invalid");
    return streamMap_[trackId].parser->IsHdr10Plus();
}

bool MultiStreamParserManager::IsSyncFrame(uint32_t trackId, const uint8_t *sample, int32_t size)
{
    FALSE_RETURN_V_MSG_D(sample != nullptr && size >= 0 && size < INT32_MAX, false,
        "Invalid sync frame sample: trackId=" PUBLIC_LOG_U32 ", sizeBytes=" PUBLIC_LOG_D32
        ", reason=SAMPLE_INVALID", trackId, size);
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), false, "Stream parser is invalid");
    return streamMap_[trackId].parser->IsSyncFrame(sample, size);
}

bool MultiStreamParserManager::GetColorRange(uint32_t trackId)
{
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), false, "Stream parser is invalid");
    return streamMap_[trackId].parser->GetColorRange();
}

uint8_t MultiStreamParserManager::GetColorPrimaries(uint32_t trackId)
{
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), 0, "Stream parser is invalid");
    return streamMap_[trackId].parser->GetColorPrimaries();
}

uint8_t MultiStreamParserManager::GetColorTransfer(uint32_t trackId)
{
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), 0, "Stream parser is invalid");
    return streamMap_[trackId].parser->GetColorTransfer();
}

uint8_t MultiStreamParserManager::GetColorMatrixCoeff(uint32_t trackId)
{
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), 0, "Stream parser is invalid");
    return streamMap_[trackId].parser->GetColorMatrixCoeff();
}

uint8_t MultiStreamParserManager::GetProfileIdc(uint32_t trackId)
{
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), 0, "Stream parser is invalid");
    return streamMap_[trackId].parser->GetProfileIdc();
}

uint8_t MultiStreamParserManager::GetLevelIdc(uint32_t trackId)
{
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), 0, "Stream parser is invalid");
    return streamMap_[trackId].parser->GetLevelIdc();
}

uint32_t MultiStreamParserManager::GetChromaLocation(uint32_t trackId)
{
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), 0, "Stream parser is invalid");
    return streamMap_[trackId].parser->GetChromaLocation();
}

uint32_t MultiStreamParserManager::GetPicWidInLumaSamples(uint32_t trackId)
{
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), 0, "Stream parser is invalid");
    return streamMap_[trackId].parser->GetPicWidInLumaSamples();
}

double MultiStreamParserManager::GetSar(uint32_t trackId)
{
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), 0, "Stream parser is invalid");
    return streamMap_[trackId].parser->GetSar();
}

uint32_t MultiStreamParserManager::GetPicHetInLumaSamples(uint32_t trackId)
{
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), 0, "Stream parser is invalid");
    return streamMap_[trackId].parser->GetPicHetInLumaSamples();
}

uint32_t MultiStreamParserManager::GetSpsCropLeftOffset(uint32_t trackId)
{
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), 0, "Stream parser is invalid");
    return streamMap_[trackId].parser->GetSpsCropLeftOffset();
}

uint32_t MultiStreamParserManager::GetSpsCropTopOffset(uint32_t trackId)
{
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), 0, "Stream parser is invalid");
    return streamMap_[trackId].parser->GetSpsCropTopOffset();
}

void MultiStreamParserManager::ResetXPSSendStatus(uint32_t trackId)
{
    FALSE_RETURN_MSG_D(ParserIsInited(trackId), "Stream parser is invalid");
    streamMap_[trackId].parser->ResetXPSSendStatus();
}

bool MultiStreamParserManager::ConvertExtraDataToAnnexb(uint32_t trackId, uint8_t *extraData, int32_t extraDataSize)
{
    FALSE_RETURN_V_MSG_D(extraDataSize >= 0 && extraDataSize < INT32_MAX, false, "Invalid extra data");
    FALSE_RETURN_V_MSG_D(ParserIsCreated(trackId), false, "Stream parser is invalid");
    bool ret = streamMap_[trackId].parser->ConvertExtraDataToAnnexb(extraData, extraDataSize);
    if (ret) {
        streamMap_[trackId].inited = true;
    }
    return ret;
}

bool MultiStreamParserManager::ConvertPacketToAnnexb(
    uint32_t trackId, uint8_t **hvccPacket, int32_t &hvccPacketSize, const PacketConvertInfo &packetInfo)
{
    FALSE_RETURN_V_MSG_D(hvccPacket != nullptr, false, "Packet is invalid: reason=NULL_POINTER");
    FALSE_RETURN_V_MSG_D(hvccPacketSize > 0, false,
        "Packet is invalid: reason=EMPTY_PACKET, trackId=" PUBLIC_LOG_U32 ", sizeBytes=" PUBLIC_LOG_D32,
        trackId, hvccPacketSize);
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), false, "Stream parser is invalid");
    return streamMap_[trackId].parser->ConvertPacketToAnnexb(hvccPacket, hvccPacketSize, packetInfo.sideData,
        packetInfo.sideDataSize, packetInfo.isExtradata);
}

bool MultiStreamParserManager::ConvertPacketToAnnexb(
    uint32_t trackId, const PacketConvertToBufferInfo &convertInfo)
{
    FALSE_RETURN_V_MSG_D(convertInfo.srcData != nullptr, false,
        "Packet is invalid: reason=NULL_POINTER, trackId=" PUBLIC_LOG_U32, trackId);
    FALSE_RETURN_V_MSG_D(convertInfo.srcDataSize > 0, false,
        "Packet is invalid: reason=EMPTY_PACKET, trackId=" PUBLIC_LOG_U32 ", sizeBytes=" PUBLIC_LOG_D32,
        trackId, convertInfo.srcDataSize);
    FALSE_RETURN_V_MSG_D(ParserIsInited(trackId), false, "Stream parser is invalid");
    return streamMap_[trackId].parser->ConvertPacketToAnnexb(convertInfo);
}

void MultiStreamParserManager::ParseAnnexbExtraData(uint32_t trackId, const uint8_t *sample, int32_t size)
{
    FALSE_RETURN_MSG_D(sample != nullptr && size > 0, "Invalid extra data");
    FALSE_RETURN_MSG_D(ParserIsInited(trackId), "Stream parser is invalid");
    streamMap_[trackId].parser->ParseAnnexbExtraData(sample, size);
}

void MultiStreamParserManager::ParseMetadataInfo(uint32_t trackIndex, HevcParseFormat& parse)
{
    parse.isHdrVivid = IsHdrVivid(trackIndex);
    parse.isHdr10Plus = IsHdr10Plus(trackIndex);
    parse.colorRange = GetColorRange(trackIndex);
    parse.colorPrimaries = GetColorPrimaries(trackIndex);
    parse.colorTransfer = GetColorTransfer(trackIndex);
    parse.colorMatrixCoeff = GetColorMatrixCoeff(trackIndex);
    parse.profile = GetProfileIdc(trackIndex);
    parse.level = GetLevelIdc(trackIndex);
    parse.chromaLocation = GetChromaLocation(trackIndex);
    parse.picWidInLumaSamples = GetPicWidInLumaSamples(trackIndex);
    parse.picHetInLumaSamples = GetPicHetInLumaSamples(trackIndex);
}
} // namespace Plugins
} // namespace Media
} // namespace OHOS
