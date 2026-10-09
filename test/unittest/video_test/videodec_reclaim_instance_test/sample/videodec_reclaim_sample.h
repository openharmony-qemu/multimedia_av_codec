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

#ifndef VIDEODEC_RECLAIM_SAMPLE_H
#define VIDEODEC_RECLAIM_SAMPLE_H

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include "avcodec_info.h"
#include "avcodec_list.h"

// 解码实例回收测试 sample 层 · 通用工具（inner / capi 两个测试套共用）：
// - fork + execl 自身拉起 helper 子进程：victim 实例必须由"其他 pid"持有才会被
//   候选选中（SelectReclaimCandidate 过滤 triggerPid），单进程测不出真实回收；
//   复用 videodec_hdecoder_memrecycle_unit_test 的既定模式
// - 文件协议：helper 写 <tag>.ready / <tag>.result（key=value 行），父进程轮询断言
// - 能力查询：硬/软解 AVC 解码器名与 maxInstance（水位标定）
namespace ReclaimTest {
constexpr char TMP_DIR[] = "/data/test/reclaim_tmp";
constexpr int WAIT_READY_MS = 5000;
constexpr int WAIT_RESULT_MS = 10000;
constexpr int WAIT_RESULT_LONG_MS = 45000;
constexpr int32_t TEST_WIDTH = 1920;
constexpr int32_t TEST_HEIGHT = 1080;

int64_t NowNs();
bool EnsureTmpDir();
std::string TagPath(const std::string &tag, const char *suffix);
bool WriteFile(const std::string &path, const std::string &content);
bool RemoveFile(const std::string &path);
bool ExistsFile(const std::string &path);
std::string ReadFile(const std::string &path);
bool WaitFile(const std::string &path, int timeoutMs);
// key=value 每行一条；# 开头为注释
std::map<std::string, std::string> ParseKv(const std::string &path);
std::string KvGet(const std::map<std::string, std::string> &kv, const std::string &key,
                  const std::string &def);
int64_t KvGetInt(const std::map<std::string, std::string> &kv, const std::string &key, int64_t def);
void WriteResult(const std::string &tag, const std::vector<std::string> &lines);
// fork + execl 重跑自身二进制并携带 helper 参数；TEST_SUIT_NAME 由各测试目标 define
pid_t SpawnSelf(const char *helperArg);
void StopHelper(pid_t pid);
std::string ThreadNameOfCurrent();

struct CodecBriefInfo {
    std::string name;
    int32_t maxInstances = 0;
};
// 硬/软解 AVC 解码器能力查询（inner AVCodecList；两个套共用做水位标定与按名创建）
CodecBriefInfo QueryAvcDecoderInfo(OHOS::MediaAVCodec::AVCodecCategory category);
} // namespace ReclaimTest
#endif // VIDEODEC_RECLAIM_SAMPLE_H
