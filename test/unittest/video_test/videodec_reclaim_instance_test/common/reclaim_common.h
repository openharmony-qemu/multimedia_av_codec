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
#ifndef VIDEODEC_RECLAIM_COMMON_H
#define VIDEODEC_RECLAIM_COMMON_H

#include <cstdint>
#include <string>
#include "avcodec_errors.h"

namespace OHOS {
namespace MediaAVCodec {

constexpr int32_t TRIGGER_MAX_INSTANCES = 64;
constexpr int32_t RECLAIM_WAIT_MS = 3000;
// 与服务端ReclaimConfig同口径的上水线比例(reclaim_config.h hwDecoderHighWatermark)
constexpr double HW_DECODER_HIGH_WATERMARK_RATIO = 0.9;
// TC-023边界静置窗口(毫秒):"严格大于才触发",整机数==上水线时不允许发生回收
constexpr int32_t BOUNDARY_NO_RECLAIM_GRACE_MS = 500;

// ===== 跨进程回收场景测试基础设施(capi/inner共用) =====
// 回收候选集排除触发进程自身(caller.pid==triggerPid)，victim须在其他进程：
// 独立进程(经VICTIM_HELPER_MODE环境变量走自定义main入口)持有已订阅实例，主进程灌水位触发真实回收，
// helper按场景执行回收后行为校验，经result文件以固定顺序字段行回传，主进程解析为
// 类型化结果后用业务错误码(AV_ERR_*)断言。
// 通信文件/环境变量/helper filter按套别经编译宏隔离(BUILD.gn定义套别宏)；
// helper的回调签名与victim创建链路为套别专属，保留在各测试文件中。
#ifdef VIDEODEC_CAPI_UNIT_TEST
constexpr const char *VICTIM_READY = "/data/test/media/reclaim_victim_ready";
constexpr const char *VICTIM_RESULT = "/data/test/media/reclaim_victim_result";
constexpr const char *VICTIM_CONTROL = "/data/test/media/reclaim_victim_control";
constexpr const char *ENV_CODEC_NAME = "VICTIM_CODEC_NAME";
constexpr const char *ENV_SCENARIO = "VICTIM_SCENARIO";
#else
constexpr const char *VICTIM_READY = "/data/test/media/reclaim_victim_ready_inner";
constexpr const char *VICTIM_RESULT = "/data/test/media/reclaim_victim_result_inner";
constexpr const char *VICTIM_CONTROL = "/data/test/media/reclaim_victim_control_inner";
constexpr const char *ENV_CODEC_NAME = "VICTIM_CODEC_NAME_INNER";
constexpr const char *ENV_SCENARIO = "VICTIM_SCENARIO_INNER";
#endif
constexpr int32_t VICTIM_SETUP_TIMEOUT_MS = 10000;
constexpr int32_t VICTIM_DONE_TIMEOUT_MS = 15000;  // 覆盖helper最坏路径(发现回收1s+等control 10s+静置0.5s+API校验)
constexpr const char *SCENARIO_BASIC = "basic";
constexpr const char *SCENARIO_SLOWCB = "slowcb";
constexpr const char *SCENARIO_DESTROYCB = "destroycb";
constexpr const char *SCENARIO_TWOFLOOD = "twoflood";
constexpr const char *ENV_HELPER_MODE = "VICTIM_HELPER_MODE";
constexpr const char *HELPER_FAIL_MARKER = "register_failed";
constexpr const char *RESULT_LINE_MARKER = "RESULT";
// 与客户端impl层OnReclaim的pthread_setname_np线程名一致
const std::string DISPATCH_THREAD_NAME = "AvcodecReclaim";
constexpr int32_t SCENARIO_FIELD_INVALID = -1;  // 场景未执行字段的哨兵值
constexpr uint64_t VICTIM_MAGIC = 0x12345678;   // capi TC-002: userData透传魔数
constexpr int32_t CONTEXT_MARKER = 0x5A;        // inner TC-019: 回调闭包上下文标记

// 场景执行错误码(测试侧编排错误，负值与业务OH_AVErrCode正值区间区分)
enum ScenarioErrCode {
    SCENARIO_OK = 0,
    SCENARIO_ERR_READLINK = -1,
    SCENARIO_ERR_START_HELPER = -2,
    SCENARIO_ERR_REGISTER = -3,     // helper注册失败，bizCode携带业务错误码
    SCENARIO_ERR_SETUP_TIMEOUT = -4,
    SCENARIO_ERR_NOT_TRIGGERED = -5,
    SCENARIO_ERR_NO_DONE = -6,
    SCENARIO_ERR_PREMATURE_RECLAIM = -7,  // 整机数==上水线时发生回收(违反"严格大于才触发")
    SCENARIO_ERR_FILL = -8,               // 无法构造边界(填充/边界创建失败),调用方应GTEST_SKIP
};

// helper回传的场景校验结果（类型化，断言使用业务错误码/常量，message仅用于失败诊断输出）。
// 字段为capi/inner两套并集：capi使用userData/getdescNull~getoutNull/destroyInCallback，
// inner使用contextMarker/reclaimedInCallback/releaseInCallback；未执行字段保持哨兵值-1
struct ScenarioResult {
    int32_t err = SCENARIO_OK;
    int32_t bizCode = AV_ERR_OK;
    std::string message;
    int32_t reclaimed = 0;
    uint64_t userData = 0;
    int32_t cbCount = 0;
    std::string threadName;
    int32_t contextMarker = SCENARIO_FIELD_INVALID;        // inner TC-019: 闭包上下文
    int32_t reclaimedInCallback = SCENARIO_FIELD_INVALID;  // inner TC-020: 回调内IsReclaimed
    int32_t register2 = SCENARIO_FIELD_INVALID;
    int32_t configure = SCENARIO_FIELD_INVALID;
    int32_t prepare = SCENARIO_FIELD_INVALID;
    int32_t start = SCENARIO_FIELD_INVALID;
    int32_t stop = SCENARIO_FIELD_INVALID;
    int32_t flush = SCENARIO_FIELD_INVALID;
    int32_t reset = SCENARIO_FIELD_INVALID;
    int32_t setparam = SCENARIO_FIELD_INVALID;
    int32_t push = SCENARIO_FIELD_INVALID;
    int32_t render = SCENARIO_FIELD_INVALID;
    int32_t free = SCENARIO_FIELD_INVALID;
    int32_t getdescNull = SCENARIO_FIELD_INVALID;  // capi TC-011: GetOutputDescription为null
    int32_t getinNull = SCENARIO_FIELD_INVALID;    // capi TC-011: GetInputBuffer为null
    int32_t getoutNull = SCENARIO_FIELD_INVALID;   // capi TC-011: GetOutputBuffer为null
    int32_t release1 = SCENARIO_FIELD_INVALID;
    int32_t startedBeforeApi = SCENARIO_FIELD_INVALID;
    int32_t finishedBeforeApi = SCENARIO_FIELD_INVALID;
    int32_t hb = SCENARIO_FIELD_INVALID;
    int32_t destroyInCallback = SCENARIO_FIELD_INVALID;   // capi TC-015: 回调内Destroy返回码
    int32_t releaseInCallback = SCENARIO_FIELD_INVALID;   // inner TC-015/021: 回调内Release返回码
};

// 向result文件追加内容(helper回调线程与主线程经文件序保证写入顺序)
__attribute__((format(printf, 1, 2))) void AppendResult(const char *fmt, ...);
// helper将场景校验结果按固定顺序写入result行(尾部DONE为完成标记)
void WriteScenarioResult(const ScenarioResult &scenarioResult);
// 解析helper结果行：26个字段全部匹配(含尾部DONE字面量)才视为完成
bool ParseScenarioResult(const std::string &raw, ScenarioResult &scenarioResult);
bool WaitFile(const char *path, int32_t timeoutMs);
std::string ReadFile(const char *path);
// 拉起helper(独立进程,避免继承本进程IPC会话)、灌水位触发回收、等待并解析场景校验结果。
// err==SCENARIO_OK表示回收发生且helper完成校验；失败时err为ScenarioErrCode、
// bizCode携带业务错误码(如注册失败)、message仅用于诊断输出。
ScenarioResult RunReclaimScenario(const std::string &codecName, const std::string &scenario,
    bool secondFlood = false);

// TC-023边界场景:拉起helper(basic场景,已订阅victim,整机数=1)后,主进程填充至整机数=high-1,
// 再创建1个使整机数+1恰好==上水线,静置窗口内不允许回收(否则err=SCENARIO_ERR_PREMATURE_RECLAIM);
// 对照组再创建1个越过水线,断言回收触发,证明边界构造精确(服务端单元级口径见server套件TC-061)。
// err=SCENARIO_ERR_FILL表示设备无法构造边界(如该codec上限低于hwCap),调用方应GTEST_SKIP
ScenarioResult RunReclaimBoundaryScenario(const std::string &codecName, uint32_t highWatermark);

} // namespace MediaAVCodec
} // namespace OHOS
#endif // VIDEODEC_RECLAIM_COMMON_H
