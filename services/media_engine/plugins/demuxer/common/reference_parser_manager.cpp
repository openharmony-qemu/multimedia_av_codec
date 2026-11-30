/*
 * Copyright (C) 2024-2026 Huawei Device Co., Ltd.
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

#define HST_LOG_TAG "ReferenceParserManager"

#include <dlfcn.h>
#include "common/log.h"
#include "reference_parser_manager.h"

namespace {
const std::string REFERENCE_LIB_PATH = "libav_codec_reference_parser.z.so";
constexpr OHOS::HiviewDFX::HiLogLabel LABEL = {LOG_CORE, LOG_DOMAIN_DEMUXER, "HiStreamer"};
}

namespace OHOS {
namespace Media {
namespace Plugins {
void *ReferenceParserManager::handler_ = nullptr;
ReferenceParserManager::CreateFunc ReferenceParserManager::createFunc_ = nullptr;
ReferenceParserManager::DestroyFunc ReferenceParserManager::destroyFunc_ = nullptr;
std::mutex ReferenceParserManager::mtx_;

ReferenceParserManager::~ReferenceParserManager()
{
    if (referenceParser_ != nullptr && destroyFunc_ != nullptr) {
        destroyFunc_(referenceParser_);
        referenceParser_ = nullptr;
    }
}

bool ReferenceParserManager::Init()
{
    std::lock_guard<std::mutex> lock(mtx_);
    if (handler_ != nullptr && createFunc_ != nullptr && destroyFunc_ != nullptr) {
        return true;
    }
    if (handler_ != nullptr) {
        ::dlclose(handler_);
        handler_ = nullptr;
    }
    createFunc_ = nullptr;
    destroyFunc_ = nullptr;
    void *handler = LoadPluginFile(REFERENCE_LIB_PATH);
    FALSE_RETURN_V_MSG_D(handler != nullptr, false,
        "Init failed: component=REFERENCE_PARSER_MANAGER, ret=" PUBLIC_LOG_D32 ", reason=LIBRARY_MISSING",
        static_cast<int32_t>(Status::ERROR_UNKNOWN));
    const bool symbolReady = CheckSymbol(handler);
    if (!symbolReady) {
        ::dlclose(handler);
    }
    FALSE_RETURN_V_MSG_D(symbolReady, false,
        "Init failed: component=REFERENCE_PARSER_MANAGER, ret=" PUBLIC_LOG_D32 ", reason=SYMBOL_MISSING",
        static_cast<int32_t>(Status::ERROR_UNKNOWN));
    handler_ = handler;
    return true;
}

std::shared_ptr<ReferenceParserManager> ReferenceParserManager::Create(CodecType codecType,
                                                                       std::vector<uint32_t> &IFramePos)
{
    std::shared_ptr<ReferenceParserManager> loader = std::make_shared<ReferenceParserManager>();
    if (loader == nullptr || !loader->Init()) {
        return nullptr;
    }
    loader->referenceParser_ = loader->createFunc_(codecType, IFramePos);
    FALSE_RETURN_V_MSG_D(loader->referenceParser_ != nullptr, nullptr,
        "Init failed: component=REFERENCE_PARSER_MANAGER, ret=" PUBLIC_LOG_D32 ", reason=CREATE_FAILED",
        static_cast<int32_t>(Status::ERROR_UNKNOWN));
    return loader;
}

Status ReferenceParserManager::ParserNalUnits(uint8_t *nalData, int32_t nalDataSize, uint32_t frameId, int64_t dts)
{
    FALSE_RETURN_V_MSG_D(referenceParser_ != nullptr, Status::ERROR_NULL_POINTER, "Reference parser is nullptr");
    return referenceParser_->ParserNalUnits(nalData, nalDataSize, frameId, dts);
}

Status ReferenceParserManager::ParserExtraData(uint8_t *extraData, int32_t extraDataSize)
{
    FALSE_RETURN_V_MSG_D(referenceParser_ != nullptr, Status::ERROR_NULL_POINTER, "Reference parser is nullptr");
    return referenceParser_->ParserExtraData(extraData, extraDataSize);
}

Status ReferenceParserManager::ParserSdtpData(uint8_t *sdtpData, int32_t sdtpDataSize)
{
    FALSE_RETURN_V_MSG_D(referenceParser_ != nullptr, Status::ERROR_NULL_POINTER, "Reference parser is nullptr");
    return referenceParser_->ParserSdtpData(sdtpData, sdtpDataSize);
}

Status ReferenceParserManager::GetFrameLayerInfo(uint32_t frameId, FrameLayerInfo &frameLayerInfo)
{
    FALSE_RETURN_V_MSG_D(referenceParser_ != nullptr, Status::ERROR_NULL_POINTER, "Reference parser is nullptr");
    return referenceParser_->GetFrameLayerInfo(frameId, frameLayerInfo);
}

Status ReferenceParserManager::GetFrameLayerInfo(int64_t dts, FrameLayerInfo &frameLayerInfo)
{
    FALSE_RETURN_V_MSG_D(referenceParser_ != nullptr, Status::ERROR_NULL_POINTER, "Reference parser is nullptr");
    return referenceParser_->GetFrameLayerInfo(dts, frameLayerInfo);
}

Status ReferenceParserManager::GetGopLayerInfo(uint32_t gopId, GopLayerInfo &gopLayerInfo)
{
    FALSE_RETURN_V_MSG_D(referenceParser_ != nullptr, Status::ERROR_NULL_POINTER, "Reference parser is nullptr");
    return referenceParser_->GetGopLayerInfo(gopId, gopLayerInfo);
}

void *ReferenceParserManager::LoadPluginFile(const std::string &path)
{
    FALSE_RETURN_V_MSG_D(path.length() > 0, nullptr, "Plugin path is invalid");
    auto ptr = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (ptr == nullptr) {
        MEDIA_LOG_D("Dlopen failed: reason=UNAVAILABLE");
    }
    return ptr;
}

bool ReferenceParserManager::CheckSymbol(void *handler)
{
    if (handler) {
        std::string createFuncName = "CreateRefParser";
        std::string destroyFuncName = "DestroyRefParser";
        CreateFunc createFunc = nullptr;
        DestroyFunc destroyFunc = nullptr;
        createFunc = (CreateFunc)(::dlsym(handler, createFuncName.c_str()));
        destroyFunc = (DestroyFunc)(::dlsym(handler, destroyFuncName.c_str()));
        if (createFunc && destroyFunc) {
            MEDIA_LOG_D("CreateFuncName %{public}s", createFuncName.c_str());
            MEDIA_LOG_D("DestroyFuncName %{public}s", destroyFuncName.c_str());
            createFunc_ = createFunc;
            destroyFunc_ = destroyFunc;
            return true;
        }
    }
    return false;
}
} // namespace Plugins
} // namespace Media
} // namespace OHOS
