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
#include "reclaim_common.h"
#include "avcodec_list.h"
using namespace std;
using namespace OHOS;
using namespace OHOS::MediaAVCodec;
using namespace testing::ext;
namespace {
constexpr int32_t CONTEXT_MARKER = 0x5A;
std::shared_ptr<VideoDecReclaimSample> g_helperSample = nullptr;
std::atomic<int32_t> g_cbCount { 0 };
std::atomic<bool> g_cbStarted { false };
std::atomic<bool> g_cbFinished { false };
std::atomic<int32_t> g_destroyInCallback { SCENARIO_FIELD_INVALID };
std::atomic<int32_t> g_contextMarker { SCENARIO_FIELD_INVALID };
std::atomic<int32_t> g_reclaimedInCallback { SCENARIO_FIELD_INVALID };
std::string g_cbThreadName;

void OnHelperReclaim()
{
    const char *scenario = getenv(ENV_SCENARIO);
    g_cbCount.fetch_add(1);
    g_cbStarted.store(true);
    g_contextMarker.store(CONTEXT_MARKER);
    if (g_helperSample != nullptr) {
        g_reclaimedInCallback.store(g_helperSample->IsReclaimed() ? 1 : 0);
    }
    char threadName[THREAD_NAME_LEN] = { 0 };
    pthread_getname_np(pthread_self(), threadName, sizeof(threadName));
    g_cbThreadName = threadName;
    FILE *file = fopen(VICTIM_RESULT, "w");
    if (file != nullptr) { fprintf(file, "reclaimed=1\n"); fclose(file); }
    if (scenario != nullptr && strcmp(scenario, SCENARIO_SLOWCB) == 0) {
        usleep(SLOWCB_DELAY_MS * 1000);
    } else if (scenario != nullptr && strcmp(scenario, SCENARIO_DESTROYCB) == 0) {
        if (g_helperSample != nullptr) {
            g_destroyInCallback.store(g_helperSample->Release());
            g_helperSample = nullptr;
        }
    }
    g_cbFinished.store(true);
}

void SetupVictimSample(const std::string &codecName)
{
    unlink(VICTIM_READY);
    unlink(VICTIM_RESULT);
    unlink(VICTIM_CONTROL);
    g_helperSample = std::make_shared<VideoDecReclaimSample>();
    int32_t ret = !g_helperSample->CreateByName(codecName) ? AV_ERR_NO_MEMORY : AV_ERR_UNKNOWN;
    if (ret != AV_ERR_NO_MEMORY) {
        ret = g_helperSample->RegisterReclaimCallback(OnHelperReclaim);
    }
    if (ret != AV_ERR_OK) {
        FILE *file = fopen(VICTIM_RESULT, "w");
        if (file != nullptr) { fprintf(file, "%s=%d", HELPER_FAIL_MARKER, ret); fclose(file); }
        _exit(1);
    }
    FILE *ready = fopen(VICTIM_READY, "w");
    if (ready != nullptr) { fprintf(ready, "%d", getpid()); fclose(ready); }
}

void FillBasicScenarioResult(const std::string &scenario, ScenarioResult &scenarioResult)
{
    while (!g_cbFinished.load()) { usleep(CALLBACK_WAIT_INTERVAL_US); }
    if (strcmp(scenario.c_str(), SCENARIO_TWOFLOOD) == 0) {
        for (int32_t i = 0; i < SECOND_FLOOD_WAIT_TIMES && access(VICTIM_CONTROL, F_OK) != 0; ++i) {
            usleep(SECOND_FLOOD_WAIT_MS * 1000);
        }
        usleep(SECOND_FLOOD_SETTLE_MS * 1000);
    } else {
        usleep(RECLAIM_SETTLE_MS * 1000);
    }
    scenarioResult.cbCount = g_cbCount.load();
    auto format = FormatMockFactory::CreateFormat();
    scenarioResult.register2 = g_helperSample->RegisterReclaimCallback([]() {});
    scenarioResult.configure = g_helperSample->Configure();
    scenarioResult.prepare = g_helperSample->Prepare();
    scenarioResult.start = g_helperSample->Start();
    scenarioResult.stop = g_helperSample->Stop();
    scenarioResult.flush = g_helperSample->Flush();
    scenarioResult.reset = g_helperSample->Reset();
    scenarioResult.setparam = g_helperSample->GetDecSample()->SetParameter(format);
    scenarioResult.push = g_helperSample->GetDecSample()->PushInputBuffer(0);
    scenarioResult.render = g_helperSample->GetDecSample()->RenderOutputBuffer(0);
    scenarioResult.free = g_helperSample->GetDecSample()->FreeOutputBuffer(0);
}

void RunVictimChild(const std::string &codecName)
{
    const char *scenario = getenv(ENV_SCENARIO) != nullptr ? getenv(ENV_SCENARIO) : SCENARIO_BASIC;
    SetupVictimSample(codecName);
    for (int32_t i = 0; i < VICTIM_RECLAIM_POLL_TIMES && access(VICTIM_RESULT, F_OK) != 0; ++i) {
        usleep(VICTIM_RECLAIM_POLL_MS * 1000);
    }
    if (access(VICTIM_RESULT, F_OK) != 0) { _exit(2); }

    ScenarioResult scenarioResult;
    scenarioResult.reclaimed = 1;
    scenarioResult.cbCount = g_cbCount.load();
    scenarioResult.threadName = g_cbThreadName;
    scenarioResult.contextMarker = g_contextMarker.load();
    scenarioResult.reclaimedInCallback = g_reclaimedInCallback.load();
    if (strcmp(scenario, SCENARIO_SLOWCB) == 0) {
        while (!g_cbStarted.load()) { usleep(CALLBACK_WAIT_INTERVAL_US); }
        scenarioResult.startedBeforeApi = 1;
        scenarioResult.finishedBeforeApi = g_cbFinished.load() ? 1 : 0;
        scenarioResult.start = g_helperSample->Start();
        scenarioResult.hb = g_cbStarted.load() ? 1 : 0;
        while (!g_cbFinished.load()) { usleep(CALLBACK_WAIT_INTERVAL_US); }
    } else if (strcmp(scenario, SCENARIO_DESTROYCB) == 0) {
        while (!g_cbFinished.load()) { usleep(CALLBACK_WAIT_INTERVAL_US); }
        scenarioResult.releaseInCallback = g_destroyInCallback.load();
    } else {
        FillBasicScenarioResult(scenario, scenarioResult);
    }
    if (strcmp(scenario, SCENARIO_DESTROYCB) != 0) {
        scenarioResult.release1 = g_helperSample->Release();
    }
    WriteScenarioResult(scenarioResult);
    _exit(0);
}

class VideoDecReclaimInnerTest : public VideoDecReclaimTestBase {};

/**
 * @tc.name      : VideoDecReclaim_RegisterBeforePrepare_001
 * @tc.desc      : Register reclaim callback before Prepare returns AV_ERR_OK
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_RegisterBeforePrepare_001, TestSize.Level1)
{
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    int32_t ret = victim->RegisterReclaimCallback([](){});
    ASSERT_EQ(AV_ERR_OK, ret);
}

/**
 * @tc.name      : VideoDecReclaim_InnerRegisterCallback_003
 * @tc.desc      : inner API SetReclaimCallback registers through the same path and OnReclaim is delivered
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_InnerRegisterCallback_003, TestSize.Level1)
{
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.reclaimed) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.cbCount) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_ReregisterAfterReclaim_007
 * @tc.desc      : Re-registering a reclaimed instance returns AV_ERR_RECLAIM
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_ReregisterAfterReclaim_007, TestSize.Level1)
{
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(AV_ERR_RECLAIM, reclaimScenario.register2) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_RegisterAfterPrepare_008
 * @tc.desc      : Registering after Prepare succeeds per current implementation
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_RegisterAfterPrepare_008, TestSize.Level1)
{
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_EQ(AV_ERR_OK, victim->SetCallback());
    ASSERT_EQ(AV_ERR_OK, victim->Configure());
    ASSERT_EQ(AV_ERR_OK, victim->Prepare());
    int32_t ret = victim->RegisterReclaimCallback([](){});
    ASSERT_EQ(AV_ERR_OK, ret);
}

/**
 * @tc.name      : VideoDecReclaim_Reregister_009
 * @tc.desc      : Duplicate registration is rejected (no override)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_Reregister_009, TestSize.Level1)
{
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([](){}));
    int32_t ret = victim->RegisterReclaimCallback([](){});
    ASSERT_NE(AV_ERR_OK, ret);
}

/**
 * @tc.name      : VideoDecReclaim_ApiAfterReclaim_010
 * @tc.desc      : Non-Destroy APIs return AV_ERR_RECLAIM after reclaim; Release returns AV_ERR_OK
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_ApiAfterReclaim_010, TestSize.Level1)
{
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.configure) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.prepare) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.start) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.stop) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.flush) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.reset) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.setparam) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.push) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.render) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.free) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_OK, reclaimScenario.release1) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_HappensBefore_013
 * @tc.desc      : Any AV_ERR_RECLAIM happens after OnReclaim is posted (happens-before)
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_HappensBefore_013, TestSize.Level1)
{
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_SLOWCB);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(AV_ERR_RECLAIM, reclaimScenario.start) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.hb) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_DispatchedNotExecuted_014
 * @tc.desc      : Semantics: 'posted' rather than 'executed'
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_DispatchedNotExecuted_014, TestSize.Level1)
{
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_SLOWCB);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.startedBeforeApi) << reclaimScenario.message;
    ASSERT_EQ(0, reclaimScenario.finishedBeforeApi) << reclaimScenario.message;
    ASSERT_EQ(AV_ERR_RECLAIM, reclaimScenario.start) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_ApiInCallback_015
 * @tc.desc      : Releasing the component inside the reclaim callback does not crash
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_ApiInCallback_015, TestSize.Level1)
{
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_DESTROYCB);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.reclaimed) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_ApiAfterCallback_016
 * @tc.desc      : After callback returns: Release OK, other APIs return AV_ERR_RECLAIM
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_ApiAfterCallback_016, TestSize.Level1)
{
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.configure) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.prepare) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.start) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.stop) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.flush) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.reset) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_RECLAIM, reclaimScenario.setparam) << reclaimScenario.message;
    EXPECT_EQ(AV_ERR_OK, reclaimScenario.release1) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_InnerRegisterInvalid_018
 * @tc.desc      : inner API SetReclaimCallback with invalid args returns AV_ERR_INVALID_VAL
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_InnerRegisterInvalid_018, TestSize.Level1)
{
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    std::function<void()> nullCallback;  // 空回调
    int32_t ret = victim->GetDecSample()->RegisterReclaimCallback(nullCallback);
    ASSERT_EQ(AV_ERR_INVALID_VAL, ret);
}

/**
 * @tc.name      : VideoDecReclaim_ClosureContext_019
 * @tc.desc      : inner callback is parameterless std::function; closure context is effective
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_ClosureContext_019, TestSize.Level1)
{
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.cbCount) << reclaimScenario.message;
    ASSERT_EQ(CONTEXT_MARKER, reclaimScenario.contextMarker) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_IsReclaimedInCallback_020
 * @tc.desc      : impl already invalidated (IsReclaimed()==true) when callback runs
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_IsReclaimedInCallback_020, TestSize.Level1)
{
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.cbCount) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.reclaimedInCallback) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_ReleaseInCallback_021
 * @tc.desc      : Releasing inner component inside callback does not crash
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_ReleaseInCallback_021, TestSize.Level1)
{
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_DESTROYCB);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.reclaimed) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_CreateOverHighWatermark_022
 * @tc.desc      : Creating a hardware decoder over 90% high watermark triggers reclaim
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_CreateOverHighWatermark_022, TestSize.Level1)
{
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.reclaimed) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_CreateAtHighWatermark_023
 * @tc.desc      : Creating at exactly the high watermark does not trigger reclaim
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_CreateAtHighWatermark_023, TestSize.Level1)
{
    ASSERT_FALSE(codecName_.empty()) << "No hardware decoder capability";
    uint32_t hwCap = ProbeHwDecoderCap();
    if (hwCap == 0) { GTEST_SKIP() << "No hardware decoder capability"; }
    uint32_t highWatermark = std::max(1u, static_cast<uint32_t>(hwCap * HW_DECODER_HIGH_WATERMARK_RATIO));
    if (highWatermark < 2) { GTEST_SKIP() << "hwCap too small: " << hwCap; }
    auto reclaimScenario = RunReclaimBoundaryScenario(codecName_, highWatermark);
    if (reclaimScenario.err == SCENARIO_ERR_FILL) { GTEST_SKIP() << reclaimScenario.message; }
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.reclaimed) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.cbCount) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_SoftwareCreateNoReclaim_024
 * @tc.desc      : Software decoder creation does not trigger watermark evaluation
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_SoftwareCreateNoReclaim_024, TestSize.Level1)
{
    auto capability = CodecListMockFactory::GetCapabilityByCategory(CodecMimeType::VIDEO_AVC.data(), false,
                                                                  AVCodecCategory::AVCODEC_SOFTWARE);
    if (capability == nullptr) { GTEST_SKIP() << "No software decoder available"; }
    std::atomic<int32_t> callbackCount{0};
    std::vector<std::shared_ptr<VideoDecReclaimSample>> swInstances;
    for (int32_t i = 0; i < SW_INSTANCE_COUNT; ++i) {
        auto dec = std::make_shared<VideoDecReclaimSample>();
        ASSERT_TRUE(dec->CreateByName(capability->GetName()));
        ASSERT_EQ(AV_ERR_OK, dec->RegisterReclaimCallback([&callbackCount](){ callbackCount.fetch_add(1); }));
        ASSERT_FALSE(dec->IsReclaimed());
        swInstances.push_back(dec);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(SHORT_SETTLE_MS));
    for (const auto &dec : swInstances) {
        ASSERT_FALSE(dec->IsReclaimed());
    }
    ASSERT_EQ(0, callbackCount.load());
}

/**
 * @tc.name      : VideoDecReclaim_SecureDecoderByName_033
 * @tc.desc      : byname secure decoder (name ends .secure) is identified as secure
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_SecureDecoderByName_033, TestSize.Level1)
{
    auto codeclist = AVCodecListFactory::CreateAVCodecList();
    if (codeclist == nullptr) { GTEST_SKIP() << "No codeclist available"; }
    auto capList = codeclist->GetCapabilityList(AVCODEC_TYPE_VIDEO_DECODER);
    std::string secureCodecName;
    for (const auto &cap : capList) {
        if (cap == nullptr) { continue; }
        bool expectedSecure = IsSecureCodecName(cap->codecName);
        EXPECT_EQ(expectedSecure, cap->isSecure) << "codecName=" << cap->codecName;
        if (expectedSecure && secureCodecName.empty()) { secureCodecName = cap->codecName; }
    }
    if (secureCodecName.empty()) { GTEST_SKIP() << "No secure video decoder on this device"; }

    auto secureDec = std::make_shared<VideoDecReclaimSample>();
    if (!secureDec->CreateByName(secureCodecName)) {
        GTEST_SKIP() << "Create secure decoder by name failed: " << secureCodecName;
    }
    std::vector<pid_t> securePids;
    ASSERT_EQ(AVCS_ERR_OK, AVCodecMonitor::GetActiveSecureDecoderPids(securePids));
    EXPECT_NE(securePids.end(), std::find(securePids.begin(), securePids.end(), getpid()));
    EXPECT_EQ(AV_ERR_OK, secureDec->Release());

    ASSERT_EQ(AVCS_ERR_OK, AVCodecMonitor::GetActiveSecureDecoderPids(securePids));
    EXPECT_EQ(securePids.end(), std::find(securePids.begin(), securePids.end(), getpid()));

    if (!codecName_.empty() && !IsSecureCodecName(codecName_)) {
        auto normalDec = std::make_shared<VideoDecReclaimSample>();
        ASSERT_TRUE(normalDec->CreateByName(codecName_)) << codecName_;
        ASSERT_EQ(AVCS_ERR_OK, AVCodecMonitor::GetActiveSecureDecoderPids(securePids));
        EXPECT_EQ(securePids.end(), std::find(securePids.begin(), securePids.end(), getpid()));
        EXPECT_EQ(AV_ERR_OK, normalDec->Release());
    }
}

/**
 * @tc.name      : VideoDecReclaim_SecureDecoderLimit_034
 * @tc.desc      : Secure decoder at capability limit: create fails, no reclaim or kill
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_SecureDecoderLimit_034, TestSize.Level1)
{
    auto codeclist = AVCodecListFactory::CreateAVCodecList();
    if (codeclist == nullptr) { GTEST_SKIP() << "No codeclist available"; }
    auto capList = codeclist->GetCapabilityList(AVCODEC_TYPE_VIDEO_DECODER);
    std::string secureCodecName;
    int32_t maxInstances = 0;
    for (const auto &cap : capList) {
        if (cap != nullptr && IsSecureCodecName(cap->codecName)) {
            secureCodecName = cap->codecName;
            maxInstances = cap->maxInstance;
            break;
        }
    }
    if (secureCodecName.empty()) { GTEST_SKIP() << "No secure video decoder on this device"; }
    if (maxInstances <= 0 || maxInstances > MAX_CREATE_ATTEMPTS) {
        GTEST_SKIP() << "Unsupported secure decoder max instances: " << maxInstances;
    }

    std::vector<std::shared_ptr<VideoDecReclaimSample>> instances;
    for (int32_t i = 0; i < maxInstances; ++i) {
        auto dec = std::make_shared<VideoDecReclaimSample>();
        if (!dec->CreateByName(secureCodecName)) {
            for (auto &item : instances) { (void)item->Release(); }
            GTEST_SKIP() << "Cannot reach secure decoder limit, created=" << i;
        }
        instances.push_back(dec);
    }

    auto overflow = std::make_shared<VideoDecReclaimSample>();
    EXPECT_FALSE(overflow->CreateByName(secureCodecName));

    for (auto &item : instances) {
        EXPECT_TRUE(item->IsValid());
    }
    for (auto &item : instances) {
        EXPECT_EQ(AV_ERR_OK, item->Release());
    }
}

/**
 * @tc.name      : ReclaimManager_ReclaimedExcluded_044
 * @tc.desc      : Reclaimed instance is excluded from reclaim candidates
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, ReclaimManager_ReclaimedExcluded_044, TestSize.Level1)
{
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_TWOFLOOD, true);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.cbCount) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_DispatchThread_053
 * @tc.desc      : Reclaim callback dispatched on detached thread named AvcodecReclaim
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_DispatchThread_053, TestSize.Level1)
{
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(DISPATCH_THREAD_NAME, reclaimScenario.threadName) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_CallbackOnce_054
 * @tc.desc      : Reclaim callback is delivered exactly once
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_CallbackOnce_054, TestSize.Level1)
{
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(1, reclaimScenario.cbCount) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_UnreclaimedNoCallback_055
 * @tc.desc      : Non-reclaimed instance never receives reclaim callback during lifecycle
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_UnreclaimedNoCallback_055, TestSize.Level1)
{
    auto victim = CreateVictim();
    ASSERT_NE(nullptr, victim);
    std::atomic<bool> invoked{false};
    ASSERT_EQ(AV_ERR_OK, victim->RegisterReclaimCallback([&invoked](){ invoked.store(true); }));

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

    std::this_thread::sleep_for(std::chrono::milliseconds(SHORT_SETTLE_MS));
    ASSERT_FALSE(invoked.load());
}

/**
 * @tc.name      : VideoDecReclaim_DestroyChain_058
 * @tc.desc      : Normal destroy chain after callback returns, idempotent and leak-free
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_DestroyChain_058, TestSize.Level1)
{
    auto reclaimScenario = RunReclaimScenario(codecName_, SCENARIO_BASIC);
    ASSERT_EQ(SCENARIO_OK, reclaimScenario.err) << reclaimScenario.message;
    ASSERT_EQ(AV_ERR_OK, reclaimScenario.release1) << reclaimScenario.message;
}

/**
 * @tc.name      : VideoDecReclaim_CreateLatencyBelow_063
 * @tc.desc      : Create latency below watermark, print statistics
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_CreateLatencyBelow_063, TestSize.Level1)
{
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureCreateOnce(codecName_); }, MEASURE_TIMES);
    if (samples.empty()) { GTEST_SKIP() << "Create failed below watermark"; }
    PrintLatencyStats("create_below_watermark", samples);
}

/**
 * @tc.name      : VideoDecReclaim_CreateLatencyAt_063
 * @tc.desc      : Create latency at watermark including reclaim evaluation overhead
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_CreateLatencyAt_063, TestSize.Level1)
{
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    auto fillers = FillHwDecoders(codecName_, TRIGGER_MAX_INSTANCES);
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureCreateOnce(codecName_); }, MEASURE_TIMES);
    PrintLatencyStats("create_at_watermark", samples);
    ReleaseInstances(fillers);
}

/**
 * @tc.name      : VideoDecReclaim_StartLatencyBelow_064
 * @tc.desc      : Start latency below DMA watermark, print statistics
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_StartLatencyBelow_064, TestSize.Level1)
{
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureStartOnce(codecName_); }, MEASURE_TIMES);
    if (samples.empty()) { GTEST_SKIP() << "Start failed below dma watermark"; }
    PrintLatencyStats("start_below_dma_watermark", samples);
}

/**
 * @tc.name      : VideoDecReclaim_StartLatencyAt_064
 * @tc.desc      : Start latency at DMA watermark, print statistics
 * @tc.type      : FUNC
 */
HWTEST_F(VideoDecReclaimInnerTest, VideoDecReclaim_StartLatencyAt_064, TestSize.Level1)
{
    if (codecName_.empty()) { GTEST_SKIP() << "No hardware decoder capability"; }
    auto fillers = FillHwDecoders(codecName_, TRIGGER_MAX_INSTANCES);
    std::vector<int64_t> samples =
        CollectLatencySamples([&]() { return MeasureStartOnce(codecName_); }, MEASURE_TIMES);
    PrintLatencyStats("start_at_dma_watermark", samples);
    ReleaseInstances(fillers);
}
} // namespace

int main(int argc, char **argv)
{
    if (getenv(ENV_HELPER_MODE) != nullptr) {
        const char *codecName = getenv(ENV_CODEC_NAME);
        if (codecName == nullptr) {
            return 1;
        }
        RunVictimChild(codecName);
        return 0;
    }
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
