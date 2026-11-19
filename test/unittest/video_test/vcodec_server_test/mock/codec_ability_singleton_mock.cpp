/*
 * Copyright (C) 2023 Huawei Device Co., Ltd.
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

#include <atomic>
#include "avcodec_errors.h"
#include "avcodec_log.h"
#include "codeclist_builder.h"
#ifndef CLIENT_SUPPORT_CODEC
#include "hcodec_loader.h"
#endif
#include "codec_ability_singleton.h"

namespace {
std::vector<OHOS::MediaAVCodec::CapabilityData> g_testCapabilityArray;
bool g_useTestCapabilityArray = false;
std::mutex g_testCapabilityMutex;
std::atomic<int32_t> g_testVideoCodecType{-1};
} // namespace

namespace OHOS {
namespace MediaAVCodec {
void CodecAbilitySingleton::SetTestCapabilityArray(const std::vector<CapabilityData> &array)
{
    std::lock_guard<std::mutex> lock(g_testCapabilityMutex);
    g_testCapabilityArray = array;
    g_useTestCapabilityArray = true;
}

void CodecAbilitySingleton::ClearTestCapabilityArray()
{
    std::lock_guard<std::mutex> lock(g_testCapabilityMutex);
    g_testCapabilityArray.clear();
    g_useTestCapabilityArray = false;
}

void CodecAbilitySingleton::SetTestVideoCodecType(int32_t videoCodecType)
{
    g_testVideoCodecType.store(videoCodecType);
}

void CodecAbilitySingleton::ClearTestVideoCodecType()
{
    g_testVideoCodecType.store(-1);
}

CodecAbilitySingleton &CodecAbilitySingleton::GetInstance()
{
    static std::shared_ptr<CodecAbilitySingleton> instance = nullptr;
    instance = std::make_shared<CodecAbilitySingleton>();
    return *instance;
}

void CodecAbilitySingleton::RegisterCapabilityArray(std::vector<CapabilityData> &capaArray, CodecType codecType)
{
    CodecAbilitySingletonImpl::RegisterCapabilityArray(capaArray, codecType);
}

std::vector<CapabilityData> CodecAbilitySingleton::GetCapabilityArray()
{
    std::lock_guard<std::mutex> lock(g_testCapabilityMutex);
    if (g_useTestCapabilityArray) {
        return g_testCapabilityArray;
    }
    return CodecAbilitySingletonImpl::GetCapabilityArray();
}

std::optional<CapabilityData> CodecAbilitySingleton::GetCapabilityByName(const std::string &name)
{
    return CodecAbilitySingletonImpl::GetCapabilityByName(name);
}

std::string CodecAbilitySingleton::GetMimeByCodecName(const std::string &name)
{
    return std::string();
}

std::unordered_map<std::string, CodecType> CodecAbilitySingleton::GetNameCodecTypeMap()
{
    return CodecAbilitySingletonImpl::GetNameCodecTypeMap();
}

std::unordered_map<std::string, std::vector<size_t>> CodecAbilitySingleton::GetMimeCapIdxMap()
{
    return CodecAbilitySingletonImpl::GetMimeCapIdxMap();
}

int32_t CodecAbilitySingleton::GetVideoCodecTypeByCodecName(const std::string &codecName)
{
    (void)codecName;
    int32_t testVideoCodecType = g_testVideoCodecType.load();
    if (testVideoCodecType >= 0) {
        return testVideoCodecType;
    }
    return 0;
}

int32_t CodecAbilitySingleton::Dump(int32_t fd, const std::vector<std::u16string> &args)
{
    return 0;
}
} // namespace MediaAVCodec
} // namespace OHOS
