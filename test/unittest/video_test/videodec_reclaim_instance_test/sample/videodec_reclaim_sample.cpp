/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "videodec_reclaim_sample.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <errno.h>
#include <fstream>
#include <sstream>

namespace ReclaimTest {
int64_t NowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool EnsureTmpDir()
{
    return mkdir(TMP_DIR, 0755) == 0 || errno == EEXIST;
}

std::string TagPath(const std::string &tag, const char *suffix)
{
    std::string path = TMP_DIR;
    path += "/";
    path += tag;
    path += suffix;
    return path;
}

bool WriteFile(const std::string &path, const std::string &content)
{
    std::ofstream ofs(path, std::ios::trunc);
    if (!ofs.is_open()) {
        return false;
    }
    ofs << content;
    return ofs.good();
}

bool RemoveFile(const std::string &path)
{
    return unlink(path.c_str()) == 0 || errno == ENOENT;
}

bool ExistsFile(const std::string &path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

std::string ReadFile(const std::string &path)
{
    std::ifstream ifs(path);
    std::stringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

bool WaitFile(const std::string &path, int timeoutMs)
{
    const int64_t deadline = NowNs() + static_cast<int64_t>(timeoutMs) * 1000000LL;
    while (NowNs() < deadline) {
        if (ExistsFile(path)) {
            return true;
        }
        usleep(50 * 1000); // 50ms
    }
    return ExistsFile(path);
}

std::map<std::string, std::string> ParseKv(const std::string &path)
{
    std::map<std::string, std::string> kv;
    std::ifstream ifs(path);
    std::string line;
    while (std::getline(ifs, line)) {
        if (line.empty() || line[0] == '#') {
            continue;
        }
        auto pos = line.find('=');
        if (pos == std::string::npos) {
            continue;
        }
        kv[line.substr(0, pos)] = line.substr(pos + 1);
    }
    return kv;
}

std::string KvGet(const std::map<std::string, std::string> &kv, const std::string &key,
                  const std::string &def)
{
    auto it = kv.find(key);
    return it == kv.end() ? def : it->second;
}

int64_t KvGetInt(const std::map<std::string, std::string> &kv, const std::string &key, int64_t def)
{
    auto it = kv.find(key);
    if (it == kv.end()) {
        return def;
    }
    try {
        return std::stoll(it->second);
    } catch (const std::exception &) {
        return def;
    }
}

void WriteResult(const std::string &tag, const std::vector<std::string> &lines)
{
    std::string content;
    for (const auto &line : lines) {
        content += line;
        content += "\n";
    }
    (void)WriteFile(TagPath(tag, ".result"), content);
}

pid_t SpawnSelf(const char *helperArg)
{
    pid_t pid = fork();
    if (pid == 0) {
        std::string path = "/data/test/";
        path += TEST_SUIT_NAME;
        execl(path.c_str(), TEST_SUIT_NAME, helperArg, nullptr);
        _exit(1); // execl 失败
    }
    return pid;
}

void StopHelper(pid_t pid)
{
    if (pid > 0) {
        kill(pid, SIGTERM);
        int status = 0;
        waitpid(pid, &status, 0);
    }
}

std::string ThreadNameOfCurrent()
{
    char path[64];
    if (snprintf(path, sizeof(path), "/proc/self/task/%d/comm", gettid()) < 0) {
        return "";
    }
    std::ifstream ifs(path);
    std::string name;
    std::getline(ifs, name);
    while (!name.empty() && (name.back() == '\n' || name.back() == '\r')) {
        name.pop_back();
    }
    return name;
}

CodecBriefInfo QueryAvcDecoderInfo(OHOS::MediaAVCodec::AVCodecCategory category)
{
    using namespace OHOS::MediaAVCodec;
    CodecBriefInfo brief;
    auto codecList = AVCodecListFactory::CreateAVCodecList();
    if (codecList == nullptr) {
        return brief;
    }
    CapabilityData *cap = codecList->GetCapability(std::string(CodecMimeType::VIDEO_AVC), false, category);
    if (cap == nullptr) {
        return brief;
    }
    AVCodecInfo info(cap);
    brief.name = info.GetName();
    brief.maxInstances = info.GetMaxSupportedInstances();
    return brief;
}
} // namespace ReclaimTest
