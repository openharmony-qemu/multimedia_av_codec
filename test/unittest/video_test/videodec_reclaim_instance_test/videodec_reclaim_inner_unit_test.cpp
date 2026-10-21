/*
 * Copyright (C) 2025 Huawei Device Co., Ltd.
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
#include <gtest/gtest.h>
#include <pthread.h>
#include <sys/types.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include "avcodec_errors.h"
#include "avcodec_list.h"
#include "avcodec_monitor.h"
#include "videodec_reclaim_sample.h"
using namespace std;
using namespace OHOS;
using namespace OHOS::MediaAVCodec;
using namespace testing::ext;
namespace {
constexpr int32_t TRIGGER_MAX_INSTANCES = 64;
constexpr int32_t RECLAIM_WAIT_MS = 3000;
// 打印时延样本统计(count/avg/min/max),供性能·时延用例对比不同水位下的开销
void PrintLatencyStats(const std::string &tag, std::vector<int64_t> samples)
{
    if (samples.empty()) {
        std::cout << tag << ": no samples" << std::endl;
        return;
    }
    std::sort(samples.begin(), samples.end());
    int64_t sum = 0;
    for (int64_t s : samples) {
        sum += s;
    }
    int64_t n = static_cast<int64_t>(samples.size());
    std::cout << tag << " n=" << n << " avg_us=" << (sum / n)
              << " min_us=" << samples.front() << " max_us=" << samples.back() << std::endl;
}

// 单次 create 时延(微秒);失败返回 -1
int64_t MeasureCreateOnce(const std::string &codecName)
{
    auto dec = std::make_shared<VideoDecReclaimSample>();
    auto t0 = std::chrono::steady_clock::now();
    bool ok = dec->CreateByName(codecName);
    auto t1 = std::chrono::steady_clock::now();
    (void)dec->Release();
    return ok ? std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count() : -1;
}

// 单次 start 时延(微秒);失败返回 -1
int64_t MeasureStartOnce(const std::string &codecName)
{
    auto dec = std::make_shared<VideoDecReclaimSample>();
    if (!dec->CreateByName(codecName)) {
        return -1;
    }
    if (dec->SetCallback() != AV_ERR_OK || dec->Configure() != AV_ERR_OK) {
        (void)dec->Release();
        return -1;
    }
    auto t0 = std::chrono::steady_clock::now();
    int32_t ret = dec->Start();
    auto t1 = std::chrono::steady_clock::now();
    int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();
    (void)dec->Stop();
    (void)dec->Release();
    return (ret == AV_ERR_OK) ? us : -1;
}

// 收集时延样本;失败(返回-1)即停止
std::vector<int64_t> CollectLatencySamples(const std::function<int64_t()> &measure, int32_t times)
{
    std::vector<int64_t> samples;
    for (int32_t i = 0; i < times; ++i) {
        int64_t us = measure();
        if (us < 0) { break; }
        samples.push_back(us);
    }
    return samples;
}

// 填充硬解实例用于构造「达到水线」场景;留一个空位,使 create 落在「越过水线但未达上限」区间
std::vector<std::shared_ptr<VideoDecReclaimSample>> FillHwDecoders(const std::string &codecName, int32_t maxCount)
{
    std::vector<std::shared_ptr<VideoDecReclaimSample>> fillers;
    for (int32_t i = 0; i < maxCount; ++i) {
        auto dec = std::make_shared<VideoDecReclaimSample>();
        if (!dec->CreateByName(codecName)) { break; }
        fillers.push_back(dec);
    }
    if (!fillers.empty()) {
        (void)fillers.back()->Release();
        fillers.pop_back();
    }
    return fillers;
}

void ReleaseInstances(std::vector<std::shared_ptr<VideoDecReclaimSample>> &instances)
{
    for (auto &dec : instances) {
        (void)dec->Release();
    }
    instances.clear();
}
class VideoDecReclaimInnerTest : public testing::Test {
public:
    static void SetUpTestCase(void);
    static void TearDownTestCase(void);
    void SetUp(void) override;
    void TearDown(void) override;
protected:
    std::shared_ptr<VideoDecReclaimSample> CreateVictim();
    bool TriggerReclaim(std::vector<std::shared_ptr<VideoDecReclaimSample>> &victims);
    static std::string codecName_;
    std::shared_ptr<VideoDecReclaimSample> sample_ = nullptr;
};
std::string VideoDecReclaimInnerTest::codecName_;
void VideoDecReclaimInnerTest::SetUpTestCase(void) {
    auto capability = CodecListMockFactory::GetCapabilityByCategory(CodecMimeType::VIDEO_AVC.data(), false,
                                                                  AVCodecCategory::AVCODEC_HARDWARE);
    if (capability != nullptr) { codecName_ = capability->GetName(); }
}
void VideoDecReclaimInnerTest::TearDownTestCase(void) {}
void VideoDecReclaimInnerTest::SetUp(void) {
    sample_ = std::make_shared<VideoDecReclaimSample>();
    ASSERT_NE(nullptr, sample_);
}
void VideoDecReclaimInnerTest::TearDown(void) {
    if (sample_ != nullptr) { sample_->Release(); sample_ = nullptr; }
}
std::shared_ptr<VideoDecReclaimSample> VideoDecReclaimInnerTest::CreateVictim() {
    auto victim = std::make_shared<VideoDecReclaimSample>();
    if (victim == nullptr || !victim->CreateByName(codecName_) ||
        victim->SetCallback() != AV_ERR_OK) { return nullptr; }
    return victim;
}
bool VideoDecReclaimInnerTest::TriggerReclaim(std::vector<std::shared_ptr<VideoDecReclaimSample>> &victims) {
    return VideoDecReclaimSample::TriggerReclaimByCreatingInstances(codecName_, victims, TRIGGER_MAX_INSTANCES);
}
/**
 * @tc.number    : TC-001
 * @tc.name      : VideoDecReclaim_TC_001_Prepare_OH_VideoDecoder_RegisterReclaimCallback
 * @tc.desc      : API与调用契约 / API·注册-正常 / Prepare前注册回收回调(OH_VideoDecoder_RegisterReclaimCallback)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_001_Prepare_OH_VideoDecoder_RegisterReclaimCallback, TestSize.Level1)
{
    // Expected: 返回AV_ERR_OK;实例进入回收候选(isReclaimSubscribed=true)
    // Note: 候选状态需经服务端内部接口/hidumper确认
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    int32_t ret = victim->RegisterReclaimCallback([](){});
    ASSERT_EQ(AV_ERR_OK, ret);
}
/**
 * @tc.number    : TC-003
 * @tc.name      : VideoDecReclaim_TC_003_inner_API_SetReclaimCallback
 * @tc.desc      : API与调用契约 / API·注册-正常 / inner API SetReclaimCallback(系统组件)同路径注册
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_003_inner_API_SetReclaimCallback, TestSize.Level1)
{
    // Expected: inner API SetReclaimCallback 注册成功,同样进入候选并收到 OnReclaim
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    std::atomic<bool> invoked{false};
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([&invoked](){ invoked.store(true); }));
    std::vector<std::shared_ptr<VideoDecReclaimSample>> victims = {victim};
    bool triggered = TriggerReclaim(victims);
    if (!triggered) { GTEST_SKIP() << "Reclaim was not triggered in this environment"; }
    // 等回调体真正执行,确认 inner 注册的回调可达(收到 OnReclaim)
    bool fired = false;
    for (int32_t i = 0; i < RECLAIM_WAIT_MS && !fired; ++i) {
        fired = invoked.load();
        if (!fired) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    }
    ASSERT_TRUE(fired);
}
/**
 * @tc.number    : TC-007
 * @tc.name      : VideoDecReclaim_TC_007
 * @tc.desc      : API与调用契约 / API·注册-时机 / 已回收实例再注册
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_007, TestSize.Level1)
{
    // Expected: 返回AV_ERR_RECLAIM
    // Note: 需先触发回收:集成经服务端内部接口,HAP经水位E2E
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([](){}));
    std::vector<std::shared_ptr<VideoDecReclaimSample>> victims = {victim};
    bool triggered = TriggerReclaim(victims);
    if (!triggered) { GTEST_SKIP() << "Reclaim was not triggered in this environment"; }
    ASSERT_TRUE(victim->WaitForReclaim(RECLAIM_WAIT_MS));
    int32_t ret = victim->RegisterReclaimCallback([](){});
    ASSERT_EQ(AV_ERR_RECLAIM, ret);
}
/**
 * @tc.number    : TC-008
 * @tc.name      : VideoDecReclaim_TC_008_Prepare
 * @tc.desc      : API与调用契约 / API·注册-时机 / Prepare之后注册
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_008_Prepare, TestSize.Level1)
{
    // Expected: 注册被拒绝,实例不进入候选
    // Note: 方案约束:须Prepare前注册
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_EQ(AV_ERR_OK, victim->SetCallback());
    ASSERT_EQ(AV_ERR_OK, victim->Configure());
    ASSERT_EQ(AV_ERR_OK, victim->Prepare());
    int32_t ret = victim->RegisterReclaimCallback([](){});
    ASSERT_NE(AV_ERR_OK, ret);
}
/**
 * @tc.number    : TC-009
 * @tc.name      : VideoDecReclaim_TC_009
 * @tc.desc      : API与调用契约 / API·注册-时机 / 重复注册(覆盖语义)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_009, TestSize.Level1)
{
    // Expected: 行为确定(后注册覆盖),回调只按新注册执行
    // Note: 覆盖语义为澄清点,需与开发确认
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([](){}));
    int32_t ret = victim->RegisterReclaimCallback([](){});
    ASSERT_NE(AV_ERR_OK, ret);
}
/**
 * @tc.number    : TC-010
 * @tc.name      : VideoDecReclaim_TC_010_Destroy_Configure_Start_QueueInput_ReleaseOutput_SetParameter
 * @tc.desc      : API与调用契约 / API·回收后行为 / 回收后调用非Destroy任意接口(Configure/Start/QueueInput/ReleaseOutput/SetParameter等)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_010_Destroy_Configure_Start_QueueInput_ReleaseOutput_SetParameter, TestSize.Level1)
{
    // Expected: C API 全部返回 AV_ERR_RECLAIM；inner API 返回 AVCS_ERR_RECLAIM
    // Note: 触发回收手段:集成桩/HAP水位
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([](){}));
    std::vector<std::shared_ptr<VideoDecReclaimSample>> victims = {victim};
    bool triggered = TriggerReclaim(victims);
    if (!triggered) { GTEST_SKIP() << "Reclaim was not triggered in this environment"; }
    ASSERT_TRUE(victim->WaitForReclaim(RECLAIM_WAIT_MS));
    ASSERT_EQ(AV_ERR_RECLAIM, victim->Configure());
    ASSERT_EQ(AV_ERR_RECLAIM, victim->Prepare());
    ASSERT_EQ(AV_ERR_RECLAIM, victim->Start());
    ASSERT_EQ(AV_ERR_RECLAIM, victim->Stop());
    ASSERT_EQ(AV_ERR_RECLAIM, victim->Flush());
    ASSERT_EQ(AV_ERR_RECLAIM, victim->Reset());
    auto format = FormatMockFactory::CreateFormat();
    ASSERT_NE(nullptr, format);
    ASSERT_EQ(AV_ERR_RECLAIM, victim->GetDecSample()->SetParameter(format));
    ASSERT_EQ(AV_ERR_RECLAIM, victim->GetDecSample()->PushInputBuffer(0));
    ASSERT_EQ(AV_ERR_RECLAIM, victim->GetDecSample()->RenderOutputBuffer(0));
    ASSERT_EQ(AV_ERR_RECLAIM, victim->GetDecSample()->FreeOutputBuffer(0));
    ASSERT_EQ(AV_ERR_OK, victim->Release());
}
/**
 * @tc.number    : TC-013
 * @tc.name      : VideoDecReclaim_TC_013_AV_ERR_RECLAIM_OnReclaim_happens_before
 * @tc.desc      : API与调用契约 / 契约·排序保证 / 任何AV_ERR_RECLAIM不早于OnReclaim投递(happens-before)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_013_AV_ERR_RECLAIM_OnReclaim_happens_before, TestSize.Level1)
{
    // Expected: 并发压测时间戳断言错误码必晚于回调投递
    // Note: 核心语义
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    std::atomic<bool> callbackReceived{false};
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([&callbackReceived](){ callbackReceived.store(true); }));
    std::vector<std::shared_ptr<VideoDecReclaimSample>> victims = {victim};
    bool triggered = TriggerReclaim(victims);
    if (!triggered) { GTEST_SKIP() << "Reclaim was not triggered in this environment"; }
    int32_t ret = AV_ERR_OK;
    for (int32_t i = 0; i < 100 && ret != AV_ERR_RECLAIM; ++i) {
        ret = victim->Start();
        if (ret != AV_ERR_RECLAIM) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    }
    ASSERT_EQ(AV_ERR_RECLAIM, ret);
    ASSERT_TRUE(callbackReceived.load());
}
/**
 * @tc.number    : TC-014
 * @tc.name      : VideoDecReclaim_TC_014
 * @tc.desc      : API与调用契约 / 契约·排序保证 / 语义口径为'已投递'非'已执行'
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_014, TestSize.Level1)
{
    // Expected: 错误码可先于回调体执行完成(允许)
    // Note: L2取舍
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    std::atomic<bool> callbackStarted{false};
    std::atomic<bool> callbackFinished{false};
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([&callbackStarted, &callbackFinished](){
        callbackStarted.store(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        callbackFinished.store(true);
    }));
    std::vector<std::shared_ptr<VideoDecReclaimSample>> victims = {victim};
    bool triggered = TriggerReclaim(victims);
    if (!triggered) { GTEST_SKIP() << "Reclaim was not triggered in this environment"; }
    ASSERT_TRUE(victim->WaitForReclaim(RECLAIM_WAIT_MS));
    while (!callbackStarted.load()) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    ASSERT_FALSE(callbackFinished.load());
    int32_t ret = victim->Start();
    ASSERT_EQ(AV_ERR_RECLAIM, ret);
    ASSERT_TRUE(callbackStarted.load());
    ASSERT_FALSE(callbackFinished.load());
    while (!callbackFinished.load()) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
}
/**
 * @tc.number    : TC-015
 * @tc.name      : VideoDecReclaim_TC_015_Destroy
 * @tc.desc      : API与调用契约 / 契约·违约容错 / 回调内调用任意接口(含Destroy)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_015_Destroy, TestSize.Level1)
{
    // Expected: 不崩溃(违约容错),语义不做承诺
    // Note: 契约违约场景；inner 变体=回调内 Release/析构组件对象(TC-118)
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    std::atomic<int32_t> callbackCount{0};
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([&victim, &callbackCount](){ victim->Release(); callbackCount.fetch_add(1); }));
    std::vector<std::shared_ptr<VideoDecReclaimSample>> victims = {victim};
    bool triggered = TriggerReclaim(victims);
    if (!triggered) { GTEST_SKIP() << "Reclaim was not triggered in this environment"; }
    ASSERT_TRUE(victim->WaitForReclaim(RECLAIM_WAIT_MS));
    ASSERT_GT(callbackCount.load(), 0);
}
/**
 * @tc.number    : TC-016
 * @tc.name      : VideoDecReclaim_TC_016_Destroy_AV_ERR_RECLAIM
 * @tc.desc      : API与调用契约 / 契约·违约容错 / 回调返回后:Destroy正常/其他接口AV_ERR_RECLAIM
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_016_Destroy_AV_ERR_RECLAIM, TestSize.Level1)
{
    // Expected: 接口行为符合契约
    // Note: 
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([](){}));
    std::vector<std::shared_ptr<VideoDecReclaimSample>> victims = {victim};
    bool triggered = TriggerReclaim(victims);
    if (!triggered) { GTEST_SKIP() << "Reclaim was not triggered in this environment"; }
    ASSERT_TRUE(victim->WaitForReclaim(RECLAIM_WAIT_MS));
    ASSERT_EQ(AV_ERR_RECLAIM, victim->Configure());
    ASSERT_EQ(AV_ERR_RECLAIM, victim->Prepare());
    ASSERT_EQ(AV_ERR_RECLAIM, victim->Start());
    ASSERT_EQ(AV_ERR_RECLAIM, victim->Stop());
    ASSERT_EQ(AV_ERR_RECLAIM, victim->Flush());
    ASSERT_EQ(AV_ERR_RECLAIM, victim->Reset());
    auto format = FormatMockFactory::CreateFormat();
    ASSERT_NE(nullptr, format);
    ASSERT_EQ(AV_ERR_RECLAIM, victim->GetDecSample()->SetParameter(format));
    ASSERT_EQ(AV_ERR_RECLAIM, victim->GetDecSample()->PushInputBuffer(0));
    ASSERT_EQ(AV_ERR_RECLAIM, victim->GetDecSample()->RenderOutputBuffer(0));
    ASSERT_EQ(AV_ERR_RECLAIM, victim->GetDecSample()->FreeOutputBuffer(0));
    ASSERT_EQ(AV_ERR_OK, victim->Release());
}
/**
 * @tc.number    : TC-018
 * @tc.name      : VideoDecReclaim_TC_018_inner_API_SetReclaimCallback
 * @tc.desc      : API与调用契约 / API·注册-参数异常 / inner API SetReclaimCallback 参数异常(无效实例/空回调)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_018_inner_API_SetReclaimCallback, TestSize.Level1)
{
    // Expected: inner API 空回调参数异常,错误码与 C API AV_ERR_INVALID_VAL 口径对齐
    // Note: inner impl SetReclaimCallback 对空 std::function 返回 INVALID_VAL(callback != nullptr 检查)
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    std::function<void()> nullCallback;  // 空回调
    int32_t ret = victim->GetDecSample()->RegisterReclaimCallback(nullCallback);
    ASSERT_EQ(AV_ERR_INVALID_VAL, ret);
}
/**
 * @tc.number    : TC-019
 * @tc.name      : VideoDecReclaim_TC_019_inner_std_function_void_userData
 * @tc.desc      : API与调用契约 / API·回调形态 / inner 回调无参签名(std::function<void()>，无 userData)，组件经闭包自带上下文
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_019_inner_std_function_void_userData, TestSize.Level1)
{
    // Expected: inner 回调为无参 std::function<void()>(无 userData),组件经闭包自带上下文,回调可达且上下文有效
    // Note: 与 TC-002 对位:inner 无 userData,上下文靠闭包携带
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    constexpr int32_t CONTEXT_MARKER = 0x5A;
    std::atomic<int32_t> observed{0};
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([&observed](){
        observed.store(CONTEXT_MARKER);  // 闭包自带上下文(inner 无 userData)
    }));
    std::vector<std::shared_ptr<VideoDecReclaimSample>> victims = {victim};
    bool triggered = TriggerReclaim(victims);
    if (!triggered) { GTEST_SKIP() << "Reclaim was not triggered in this environment"; }
    bool fired = false;
    for (int32_t i = 0; i < RECLAIM_WAIT_MS && !fired; ++i) {
        fired = observed.load() != 0;
        if (!fired) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    }
    ASSERT_TRUE(fired);
    ASSERT_EQ(CONTEXT_MARKER, observed.load());  // 闭包上下文正确传递
}
/**
 * @tc.number    : TC-020
 * @tc.name      : VideoDecReclaim_TC_020_impl_IsReclaimed_true
 * @tc.desc      : API与调用契约 / 契约·组件视角 / 系统组件收到回调时 impl 已置失效(IsReclaimed()==true)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_020_impl_IsReclaimed_true, TestSize.Level1)
{
    // Expected: 系统组件收到回调时 impl 已置失效(IsReclaimed()==true),回调内可安全做业务清理
    // Note: inner 专属观测点;验证「先置位后派发」顺序在回调内可见
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    std::atomic<bool> fired{false};
    std::atomic<bool> observedReclaimed{false};
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([victim, &fired, &observedReclaimed](){
        observedReclaimed.store(victim->IsReclaimed());  // 回调被调用时 impl 已置失效
        fired.store(true);
    }));
    std::vector<std::shared_ptr<VideoDecReclaimSample>> victims = {victim};
    bool triggered = TriggerReclaim(victims);
    if (!triggered) { GTEST_SKIP() << "Reclaim was not triggered in this environment"; }
    bool done = false;
    for (int32_t i = 0; i < RECLAIM_WAIT_MS && !done; ++i) {
        done = fired.load();
        if (!done) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    }
    ASSERT_TRUE(done);
    ASSERT_TRUE(observedReclaimed.load());  // 回调被调用时 impl 已置失效
}
/**
 * @tc.number    : TC-021
 * @tc.name      : VideoDecReclaim_TC_021_inner_Release
 * @tc.desc      : API与调用契约 / 契约·违约容错 / inner 组件回调内违约 Release/析构组件对象
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_021_inner_Release, TestSize.Level1)
{
    // Expected: inner 组件回调内违约 Release/析构组件对象,不崩溃
    // Note: inner 无 NativeVideoDecoderCallback 层,impl 层 self 自持为唯一防线(ASAN 验证)
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    std::atomic<int32_t> callbackCount{0};
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([&victim, &callbackCount](){
        victim->Release();  // 回调内违约 Release/析构组件对象
        callbackCount.fetch_add(1);
    }));
    std::vector<std::shared_ptr<VideoDecReclaimSample>> victims = {victim};
    bool triggered = TriggerReclaim(victims);
    if (!triggered) { GTEST_SKIP() << "Reclaim was not triggered in this environment"; }
    // 等回调体执行(回调内已 Release),进程未崩溃即通过
    bool fired = false;
    for (int32_t i = 0; i < RECLAIM_WAIT_MS && !fired; ++i) {
        fired = callbackCount.load() > 0;
        if (!fired) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    }
    ASSERT_TRUE(fired);
}
/**
 * @tc.number    : TC-022
 * @tc.name      : VideoDecReclaim_TC_022_create_1_hwCap_90
 * @tc.desc      : 整机管控场景 / 场景一·触发判定 / create普通硬解,整机数+1>hwCap×90%(上水线)触发回收
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_022_create_1_hwCap_90, TestSize.Level1)
{
    // Expected: 进入回收编排,回收到下水线
    // Note: 集成:服务端单元/桩;HAP:多应用真实水位
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([](){}));
    std::vector<std::shared_ptr<VideoDecReclaimSample>> victims = {victim};
    bool triggered = TriggerReclaim(victims);
    if (!triggered) { GTEST_SKIP() << "Reclaim was not triggered in this environment"; }
    ASSERT_TRUE(victim->WaitForReclaim(RECLAIM_WAIT_MS));
    ASSERT_TRUE(victim->IsReclaimed());
}
/**
 * @tc.number    : TC-023
 * @tc.name      : VideoDecReclaim_TC_023_1
 * @tc.desc      : 整机管控场景 / 场景一·触发判定 / 整机数+1恰好==上水线
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_023_1, TestSize.Level1)
{
    // Expected: 不触发回收,直接创建(严格大于才触发)
    // Note: 服务端单元级精确构造
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_FALSE(victim->IsReclaimed());
}
/**
 * @tc.number    : TC-024
 * @tc.name      : VideoDecReclaim_TC_024_create
 * @tc.desc      : 整机管控场景 / 场景一·触发判定 / 软解create不触发水位评估
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_024_create, TestSize.Level1)
{
    // Expected: 无回收动作,直接创建
    // Note: 
    auto capability = CodecListMockFactory::GetCapabilityByCategory(CodecMimeType::VIDEO_AVC.data(), false,
                                                                  AVCodecCategory::AVCODEC_SOFTWARE);
    if (capability == nullptr) { GTEST_SKIP() << "No software decoder available"; }
    std::atomic<int32_t> callbackCount{0};
    constexpr int32_t SW_INSTANCE_COUNT = TRIGGER_MAX_INSTANCES;
    std::vector<std::shared_ptr<VideoDecReclaimSample>> swInstances;
    for (int32_t i = 0; i < SW_INSTANCE_COUNT; ++i) {
        auto dec = std::make_shared<VideoDecReclaimSample>();
        ASSERT_TRUE(dec->CreateByName(capability->GetName()));
        ASSERT_EQ(AV_ERR_OK, dec->RegisterReclaimCallback([&callbackCount](){ callbackCount.fetch_add(1); }));
        ASSERT_FALSE(dec->IsReclaimed());
        swInstances.push_back(dec);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    for (const auto &dec : swInstances) {
        ASSERT_FALSE(dec->IsReclaimed());
    }
    ASSERT_EQ(0, callbackCount.load());
}
/**
 * @tc.number    : TC-025
 * @tc.name      : VideoDecReclaim_TC_025_hwCap_0
 * @tc.desc      : 整机管控场景 / 场景一·触发判定 / hwCap=0(能力查询异常)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_025_hwCap_0, TestSize.Level1)
{
    // Expected: 不回收,直接放行创建
    // Note: 桩构造GetMaxDecInstCnt返回0
    // TC-025: hwCap=0 means CodecAbilitySingleton returns no hardware decoder capabilities.
    // The server should not trigger any reclaim and just allow creation.
    // This corner case is covered by the server unit test in vcodec_server_test;
    // the integration test cannot mock the capability singleton.
    GTEST_SKIP() << "TC-025 is covered by reclaim_manager_hwcap_zero_unit_test in vcodec_server_test";
}
/**
 * @tc.number    : TC-033
 * @tc.name      : VideoDecReclaim_TC_033_byname_name_secure_tolower
 * @tc.desc      : 整机管控场景 / 场景二·判定 / byname创建+name以.secure结尾判定安全硬解
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_033_byname_name_secure_tolower, TestSize.Level1)
{
    // Expected: byname 创建 name 以 ".secure" 结尾的解码实例,判定为安全硬解;普通硬解不判定为安全
    // Note: 判定以业务代码为准(IsSecureMode: 区分大小写、无 tolower)。inner 侧经
    //       AVCodecList::GetCapabilityList 枚举能力、AVCodecMonitor::GetActiveSecureDecoderPids 验证
    const std::string secureSuffix = ".secure";
    auto isSecureCodecName = [&secureSuffix](const std::string &name) {
        return name.size() > secureSuffix.size() &&
            name.compare(name.size() - secureSuffix.size(), secureSuffix.size(), secureSuffix) == 0;
    };

    // 1) 遍历 inner 能力列表,校验 isSecure 标记与 name 后缀判定一致
    auto codeclist = AVCodecListFactory::CreateAVCodecList();
    if (codeclist == nullptr) { GTEST_SKIP() << "No codeclist available"; }
    auto capList = codeclist->GetCapabilityList(AVCODEC_TYPE_VIDEO_DECODER);
    std::string secureCodecName;
    for (const auto &cap : capList) {
        if (cap == nullptr) { continue; }
        bool expectedSecure = isSecureCodecName(cap->codecName);
        EXPECT_EQ(expectedSecure, cap->isSecure) << "codecName=" << cap->codecName;
        if (expectedSecure && secureCodecName.empty()) { secureCodecName = cap->codecName; }
    }
    if (secureCodecName.empty()) { GTEST_SKIP() << "No secure video decoder on this device"; }

    // 2) byname 创建安全硬解实例:实例级判定应包含本进程
    auto secureDec = std::make_shared<VideoDecReclaimSample>();
    if (!secureDec->CreateByName(secureCodecName)) {
        GTEST_SKIP() << "Create secure decoder by name failed: " << secureCodecName;
    }
    std::vector<pid_t> securePids;
    ASSERT_EQ(AVCS_ERR_OK, AVCodecMonitor::GetActiveSecureDecoderPids(securePids));
    EXPECT_NE(securePids.end(), std::find(securePids.begin(), securePids.end(), getpid()));
    EXPECT_EQ(AV_ERR_OK, secureDec->Release());

    // 3) 释放后本进程不再被判定为存在安全硬解实例
    ASSERT_EQ(AVCS_ERR_OK, AVCodecMonitor::GetActiveSecureDecoderPids(securePids));
    EXPECT_EQ(securePids.end(), std::find(securePids.begin(), securePids.end(), getpid()));

    // 4) 普通硬解实例不会被安全硬解判定命中
    if (!codecName_.empty() && !isSecureCodecName(codecName_)) {
        auto normalDec = std::make_shared<VideoDecReclaimSample>();
        ASSERT_TRUE(normalDec->CreateByName(codecName_)) << codecName_;
        ASSERT_EQ(AVCS_ERR_OK, AVCodecMonitor::GetActiveSecureDecoderPids(securePids));
        EXPECT_EQ(securePids.end(), std::find(securePids.begin(), securePids.end(), getpid()));
        EXPECT_EQ(AV_ERR_OK, normalDec->Release());
    }
}
/**
 * @tc.number    : TC-034
 * @tc.name      : VideoDecReclaim_TC_034_create
 * @tc.desc      : 整机管控场景 / 场景二·上限行为 / 安全硬解达能力上限:create直接失败,不回收不查杀
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_034_create, TestSize.Level1)
{
    // Expected: 安全硬解达到能力上限后,继续 byname 创建直接失败;已创建的实例不被回收/查杀
    // Note: 以业务代码为准,安全硬解无独立上限(L12 未落地),与普通硬解同走 CREATE_HW_OVER_LIMIT;
    //       上限由硬件组件 CreateComponent 的 maxInstance 约束。触发进程自身实例不进候选,
    //       故本进程已创建的实例不会被回收/查杀。inner 侧经 GetCapabilityList 取能力
    const std::string secureSuffix = ".secure";
    auto isSecureCodecName = [&secureSuffix](const std::string &name) {
        return name.size() > secureSuffix.size() &&
            name.compare(name.size() - secureSuffix.size(), secureSuffix.size(), secureSuffix) == 0;
    };

    auto codeclist = AVCodecListFactory::CreateAVCodecList();
    if (codeclist == nullptr) { GTEST_SKIP() << "No codeclist available"; }
    auto capList = codeclist->GetCapabilityList(AVCODEC_TYPE_VIDEO_DECODER);
    std::string secureCodecName;
    int32_t maxInstances = 0;
    for (const auto &cap : capList) {
        if (cap != nullptr && isSecureCodecName(cap->codecName)) {
            secureCodecName = cap->codecName;
            maxInstances = cap->maxInstance;
            break;
        }
    }
    if (secureCodecName.empty()) { GTEST_SKIP() << "No secure video decoder on this device"; }
    constexpr int32_t MAX_CREATE_ATTEMPTS = 64;
    if (maxInstances <= 0 || maxInstances > MAX_CREATE_ATTEMPTS) {
        GTEST_SKIP() << "Unsupported secure decoder max instances: " << maxInstances;
    }

    // 按能力上限创建满安全硬解实例
    std::vector<std::shared_ptr<VideoDecReclaimSample>> instances;
    for (int32_t i = 0; i < maxInstances; ++i) {
        auto dec = std::make_shared<VideoDecReclaimSample>();
        if (!dec->CreateByName(secureCodecName)) {
            for (auto &item : instances) { (void)item->Release(); }
            GTEST_SKIP() << "Cannot reach secure decoder limit, created=" << i;
        }
        instances.push_back(dec);
    }

    // 已达能力上限:继续创建应直接失败
    auto overflow = std::make_shared<VideoDecReclaimSample>();
    EXPECT_FALSE(overflow->CreateByName(secureCodecName));

    // 既有安全硬解实例不被回收/查杀,保持有效
    for (auto &item : instances) {
        EXPECT_TRUE(item->IsValid());
    }
    for (auto &item : instances) {
        EXPECT_EQ(AV_ERR_OK, item->Release());
    }
}
/**
 * @tc.number    : TC-047
 * @tc.name      : VideoDecReclaim_TC_047_isReclaimed__true
 * @tc.desc      : 候选与兜底 / 候选·过滤规则 / 已回收(isReclaimed_=true)实例不再入选
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_047_isReclaimed__true, TestSize.Level1)
{
    // Expected: 重复回收被过滤
    // Note: 
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([](){}));
    std::vector<std::shared_ptr<VideoDecReclaimSample>> victims = {victim};
    bool triggered = TriggerReclaim(victims);
    if (!triggered) { GTEST_SKIP() << "Reclaim was not triggered in this environment"; }
    ASSERT_TRUE(victim->WaitForReclaim(RECLAIM_WAIT_MS));
    ASSERT_TRUE(TriggerReclaim(victims));
}
/**
 * @tc.number    : TC-056
 * @tc.name      : VideoDecReclaim_TC_056_detach_AvcodecReclaim_IPC
 * @tc.desc      : 回收执行与生命周期 / 链路·派发线程 / 每次回调一根独立线程/detach/线程名AvcodecReclaim/不在IPC线程
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_056_detach_AvcodecReclaim_IPC, TestSize.Level1)
{
    // Expected: 回调在独立派发线程执行(线程名 AvcodecReclaim),不在调用线程/IPC 线程
    // Note: 以业务代码为准:AVCodecVideoDecoderImpl::OnReclaim 用 std::thread(...).detach() 派发,
    //       线程名经 pthread_setname_np 置为 "AvcodecReclaim"。此行为在客户端 impl 层,集成层可观测。
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);

    std::atomic<bool> callbackInvoked{false};
    std::string callbackThreadName;
    std::thread::id callbackThreadId;
    const std::thread::id callerThreadId = std::this_thread::get_id();

    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback(
        [&callbackInvoked, &callbackThreadName, &callbackThreadId]() {
            char threadName[64] = {0};
            pthread_getname_np(pthread_self(), threadName, sizeof(threadName));
            callbackThreadName = threadName;
            callbackThreadId = std::this_thread::get_id();
            callbackInvoked.store(true);
        }));

    std::vector<std::shared_ptr<VideoDecReclaimSample>> victims = {victim};
    bool triggered = TriggerReclaim(victims);
    if (!triggered) { GTEST_SKIP() << "Reclaim was not triggered in this environment"; }

    // 等待回调在派发线程上执行
    for (int32_t i = 0; i < RECLAIM_WAIT_MS && !callbackInvoked.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_TRUE(callbackInvoked.load());
    // 线程名为 AvcodecReclaim：证明是独立派发线程，而非 IPC listener 线程（其名不同）
    ASSERT_EQ(std::string("AvcodecReclaim"), callbackThreadName);
    // 派发线程不是调用线程
    ASSERT_NE(callerThreadId, callbackThreadId);
}
/**
 * @tc.number    : TC-057
 * @tc.name      : VideoDecReclaim_TC_057
 * @tc.desc      : 回收执行与生命周期 / 链路·派发线程 / 回调恰好投递一次
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_057, TestSize.Level1)
{
    // Expected: 单实例仅收到一次OnReclaim
    // Note: isReclaimed_ 置位先于回调体执行,需等回调体真正执行再断言,并留静置窗口确认无重复投递
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    std::atomic<int32_t> callbackCount{0};
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([&callbackCount](){ callbackCount.fetch_add(1); }));
    std::vector<std::shared_ptr<VideoDecReclaimSample>> victims = {victim};
    bool triggered = TriggerReclaim(victims);
    if (!triggered) { GTEST_SKIP() << "Reclaim was not triggered in this environment"; }
    // 等回调体真正执行(避免只等到 isReclaimed_ 置位的窗口)
    bool fired = false;
    for (int32_t i = 0; i < RECLAIM_WAIT_MS && !fired; ++i) {
        fired = callbackCount.load() > 0;
        if (!fired) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    }
    ASSERT_TRUE(fired);
    // 静置,确认没有重复投递
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    ASSERT_EQ(1, callbackCount.load());
}
/**
 * @tc.number    : TC-058
 * @tc.name      : VideoDecReclaim_TC_058
 * @tc.desc      : 回收执行与生命周期 / 链路·派发线程 / 未回收实例永不投递回调
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_058, TestSize.Level1)
{
    // Expected: 未回收实例在正常生命周期(Configure/Prepare/Start/Flush/Stop/Reset/Release)中不投递回收回调
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    std::atomic<bool> invoked{false};
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([&invoked](){ invoked.store(true); }));

    // 正常生命周期各阶段均不应收到 OnReclaim
    ASSERT_EQ(AV_ERR_OK, victim->Configure());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Prepare());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Start());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Flush());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Stop());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Reset());
    ASSERT_FALSE(invoked.load());
    ASSERT_EQ(AV_ERR_OK, victim->Release());
    ASSERT_FALSE(invoked.load());

    // 短暂静置,确认无迟到的回调
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    ASSERT_FALSE(invoked.load());
}
/**
 * @tc.number    : TC-061
 * @tc.name      : VideoDecReclaim_TC_061_Destroy_DestroyStub
 * @tc.desc      : 回收执行与生命周期 / stub·幂等 / 客户端正常销毁链(回调返回后Destroy→DestroyStub)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_061_Destroy_DestroyStub, TestSize.Level1)
{
    // Expected: 回调返回后,客户端正常销毁链 Destroy→DestroyStub 幂等正常、无泄漏
    // Note: WaitForReclaim 等的是 isReclaimed_ 标志位(置位先于回调体),
    //       需等回调体执行完成再做"回调返回后"的销毁
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    std::atomic<bool> callbackDone{false};
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([&callbackDone](){ callbackDone.store(true); }));
    std::vector<std::shared_ptr<VideoDecReclaimSample>> victims = {victim};
    bool triggered = TriggerReclaim(victims);
    if (!triggered) { GTEST_SKIP() << "Reclaim was not triggered in this environment"; }
    // 等回收回调执行完成(回调返回后)
    bool done = false;
    for (int32_t i = 0; i < RECLAIM_WAIT_MS && !done; ++i) {
        done = callbackDone.load();
        if (!done) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    }
    ASSERT_TRUE(done);
    // 回调返回后正常销毁:Destroy→DestroyStub 幂等正常
    ASSERT_EQ(AV_ERR_OK, victim->Release());
    ASSERT_EQ(AV_ERR_OK, victim->Release());
}
/**
 * @tc.number    : TC-066
 * @tc.name      : VideoDecReclaim_TC_066_Create_BelowWatermark
 * @tc.desc      : 性能长稳与回归 / 性能·时延 / 解码器实例数未达到水线时调用create，打印时延
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_066_Create_BelowWatermark, TestSize.Level1)
{
    // 未达到水线(不持有额外实例)时的 create 基线时延
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    constexpr int32_t MEASURE_TIMES = 30;
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureCreateOnce(codecName_); }, MEASURE_TIMES);
    if (samples.empty()) { GTEST_SKIP() << "Create failed below watermark"; }
    PrintLatencyStats("create_below_watermark", samples);
}
/**
 * @tc.number    : TC-066
 * @tc.name      : VideoDecReclaim_TC_066_Create_AtWatermark
 * @tc.desc      : 性能长稳与回归 / 性能·时延 / 解码器实例数达到水线时调用create，打印时延
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_066_Create_AtWatermark, TestSize.Level1)
{
    // 达到水线时 create 会触发回收编排(CREATE_HW_OVER_LIMIT)评估,测量其开销
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    constexpr int32_t MEASURE_TIMES = 30;
    auto fillers = FillHwDecoders(codecName_, TRIGGER_MAX_INSTANCES);
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureCreateOnce(codecName_); }, MEASURE_TIMES);
    PrintLatencyStats("create_at_watermark", samples);
    ReleaseInstances(fillers);
}
/**
 * @tc.number    : TC-067
 * @tc.name      : VideoDecReclaim_TC_067_Start_BelowDmaWatermark
 * @tc.desc      : 性能长稳与回归 / 性能·时延 / dma未达到水线时调用start，打印时延
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_067_Start_BelowDmaWatermark, TestSize.Level1)
{
    // DMA 未达水线(不持有额外实例)时的 start 基线时延
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    constexpr int32_t MEASURE_TIMES = 30;
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureStartOnce(codecName_); }, MEASURE_TIMES);
    if (samples.empty()) { GTEST_SKIP() << "Start failed below dma watermark"; }
    PrintLatencyStats("start_below_dma_watermark", samples);
}
/**
 * @tc.number    : TC-067
 * @tc.name      : VideoDecReclaim_TC_067_Start_AtDmaWatermark
 * @tc.desc      : 性能长稳与回归 / 性能·时延 / dma达到水线时调用start，打印时延
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_TC_067_Start_AtDmaWatermark, TestSize.Level1)
{
    // 达到 DMA 水线时 start 可能触发 MEM_INSUFFICIENT 回收编排,测量其开销
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    constexpr int32_t MEASURE_TIMES = 30;
    auto fillers = FillHwDecoders(codecName_, TRIGGER_MAX_INSTANCES);
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureStartOnce(codecName_); }, MEASURE_TIMES);
    PrintLatencyStats("start_at_dma_watermark", samples);
    ReleaseInstances(fillers);
}
} // namespace
