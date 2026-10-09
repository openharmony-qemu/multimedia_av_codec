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

// 解码实例回收 · inner API 测试套
// 用例清单见 解码实例回收测试用例.md；跨进程场景复用 memrecycle 测试的
// fork + execl 自 helper 模式：victim 实例由子进程持有（候选过滤排除触发方 pid），
// 父进程创建硬解实例推高水位触发编排，子进程观测回调与回收后契约并回写结果文件。
#include "videodec_reclaim_sample.h"
#include <gtest/gtest.h>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <iostream>
#include <mutex>
#include <thread>
#include "av_common.h"
#include "avcodec_errors.h"
#include "avcodec_video_decoder.h"
#include "native_averrors.h"
#include "reclaim_inner_callback.h"

using namespace testing::ext;
using namespace OHOS;
using namespace OHOS::Media;
using namespace OHOS::MediaAVCodec;
using namespace ReclaimTest;

namespace {
constexpr int32_t REBUILD_ROUNDS = 3;
constexpr int32_t HELPER_WAIT_RECLAIM_MS = 8000;     // helper 等回调窗口
constexpr int32_t HELPER_WAIT_REBUILD_MS = 15000;    // 重建单轮等回调窗口
constexpr int32_t SOFT_CREATE_COUNT = 24;

class VDecReclaimInnerTest : public testing::Test {
public:
    static void SetUpTestCase();
    static void TearDownTestCase() {}
    void TearDown() override;

protected:
    static CodecBriefInfo hwInfo_;
    // TearDown 兜底清理：断言失败早退时不留实例污染后续用例的整机水位
    std::vector<std::shared_ptr<AVCodecVideoDecoder>> holders_;
};

CodecBriefInfo VDecReclaimInnerTest::hwInfo_;

void VDecReclaimInnerTest::SetUpTestCase()
{
    EnsureTmpDir();
    hwInfo_ = QueryAvcDecoderInfo(AVCodecCategory::AVCODEC_HARDWARE);
    std::cout << "HwAvcDecoder name=" << hwInfo_.name << " maxInst=" << hwInfo_.maxInstances << std::endl;
    if (hwInfo_.name.empty()) {
        GTEST_SKIP() << "No hardware avc decoder on board, skip";
    }
}

void VDecReclaimInnerTest::TearDown()
{
    for (auto &dec : holders_) {
        if (dec != nullptr) {
            (void)dec->Release();
        }
    }
    holders_.clear();
}

int32_t CreateLimit()
{
    if (VDecReclaimInnerTest::hwInfo_.maxInstances > 0) {
        return std::min(VDecReclaimInnerTest::hwInfo_.maxInstances + 4, 64); // 64 为硬上限保护
    }
    return 16;
}

// ---------------------------------------------------------------------------
// helper 子进程场景
// ---------------------------------------------------------------------------

// 场景：创建 1 个实例（subscribe=true 时订阅回收回调），等待 OnReclaim；
// 被回收则做回收后接口契约全量检查；超时未回收则做"实例仍可用"检查并回写
// reclaimed=0（供"未订阅不被回收 / 软解 create 不触发编排"用例做反向断言）。
int HelperPostReclaimInner(bool subscribe)
{
    const std::string tag = subscribe ? "inner-post-reclaim" : "inner-nosub";
    EnsureTmpDir();
    CodecBriefInfo hwInfo = QueryAvcDecoderInfo(AVCodecCategory::AVCODEC_HARDWARE);
    if (hwInfo.name.empty()) {
        WriteResult(tag, {"helper=failNoHw"});
        return 0;
    }
    auto dec = VideoDecoderFactory::CreateByName(hwInfo.name);
    if (dec == nullptr) {
        WriteResult(tag, {"helper=failCreate"});
        return 0;
    }
    (void)dec->SetCallback(std::make_shared<TestVideoDecCallback>());

    std::mutex mtx;
    std::condition_variable cv;
    bool fired = false;
    std::atomic<int> cbCount{0};
    std::atomic<int32_t> entryConfigure{-1};
    std::string threadName;
    Format fmt = MakeDefaultFormat();
    if (subscribe) {
        // TC-020：回调入口即见 AVCS_ERR_RECLAIM——置位先于派发对组件可见；
        // 回调内调接口属违约，此处仅客户端侧检查（不崩，断点一/断点二保回包）
        int32_t regRet = dec->SetReclaimCallback([dec, fmt, &cbCount, &entryConfigure, &threadName, &mtx, &cv,
                                                 &fired] {
            cbCount.fetch_add(1);
            threadName = ThreadNameOfCurrent();
            entryConfigure.store(dec->Configure(fmt));
            {
                std::lock_guard<std::mutex> lock(mtx);
                fired = true;
            }
            cv.notify_all();
        });
        if (regRet != AVCS_ERR_OK) {
            WriteResult(tag, {"helper=failRegister"});
            (void)dec->Release();
            return 0;
        }
    }
    (void)WriteFile(TagPath(tag, ".ready"), "ready=1");

    bool reclaimed = false;
    {
        std::unique_lock<std::mutex> lock(mtx);
        reclaimed = cv.wait_for(lock, std::chrono::milliseconds(HELPER_WAIT_RECLAIM_MS), [&fired] {
            return fired;
        });
    }
    std::vector<std::string> lines;
    if (reclaimed) {
        Format outFmt;
        lines.push_back("reclaimed=1");
        lines.push_back("cbCount=" + std::to_string(cbCount.load()));          // TC-057 恰一次
        lines.push_back("threadName=" + threadName);                           // TC-056 派发线程名
        lines.push_back("entryConfigure=" + std::to_string(entryConfigure.load())); // TC-020
        lines.push_back("sConfigure=" + std::to_string(dec->Configure(fmt)));  // TC-010
        lines.push_back("sPrepare=" + std::to_string(dec->Prepare()));
        lines.push_back("sStart=" + std::to_string(dec->Start()));
        lines.push_back("sStop=" + std::to_string(dec->Stop()));
        lines.push_back("sFlush=" + std::to_string(dec->Flush()));
        lines.push_back("sReset=" + std::to_string(dec->Reset()));
        lines.push_back("sSetParameter=" + std::to_string(dec->SetParameter(fmt)));
        lines.push_back("sGetOutputFormat=" + std::to_string(dec->GetOutputFormat(outFmt)));
        lines.push_back("sQueueInput=" + std::to_string(dec->QueueInputBuffer(0)));
        lines.push_back("sReleaseOutput=" + std::to_string(dec->ReleaseOutputBuffer(0, false)));
        lines.push_back("sSetCallback=" + std::to_string(dec->SetCallback(std::make_shared<TestVideoDecCallback>())));
        lines.push_back("sSetReclaimAgain=" + std::to_string(dec->SetReclaimCallback([] {}))); // TC-007
        lines.push_back("pGetInputBufferNull=" + std::to_string(dec->GetInputBuffer(0) == nullptr));  // TC-011
        lines.push_back("pGetOutputBufferNull=" + std::to_string(dec->GetOutputBuffer(0) == nullptr));
        lines.push_back("sRelease=" + std::to_string(dec->Release())); // inner 白名单：Release 正常
    } else {
        lines.push_back("reclaimed=0");
        lines.push_back("usable=" + std::to_string(dec->Configure(fmt) == AVCS_ERR_OK ? 1 : 0));
        lines.push_back("sRelease=" + std::to_string(dec->Release()));
    }
    WriteResult(tag, lines);
    return 0;
}

// 场景：hammer 线程持续调 SetParameter，记录首个 AVCS_ERR_RECLAIM 时刻；
// 回调记录入口时刻。语义口径为"已投递"非"已执行"（L2）：错误码时刻可早于回调体
// 执行时刻，两者差值仅做窗口有界性检查与打印，不判正负。
int HelperOrderingInner()
{
    const std::string tag = "inner-ordering";
    EnsureTmpDir();
    CodecBriefInfo hwInfo = QueryAvcDecoderInfo(AVCodecCategory::AVCODEC_HARDWARE);
    if (hwInfo.name.empty()) {
        WriteResult(tag, {"helper=failNoHw"});
        return 0;
    }
    auto dec = VideoDecoderFactory::CreateByName(hwInfo.name);
    if (dec == nullptr) {
        WriteResult(tag, {"helper=failCreate"});
        return 0;
    }
    (void)dec->SetCallback(std::make_shared<TestVideoDecCallback>());

    std::mutex mtx;
    std::condition_variable cv;
    std::atomic<bool> fired{false};
    std::atomic<int> cbCount{0};
    std::atomic<int64_t> entryNs{0};
    std::atomic<int64_t> firstErrNs{0};
    int32_t regRet = dec->SetReclaimCallback([&cbCount, &entryNs, &fired, &cv] {
        cbCount.fetch_add(1);
        entryNs.store(NowNs());
        fired.store(true);
        cv.notify_all();
    });
    if (regRet != AVCS_ERR_OK) {
        WriteResult(tag, {"helper=failRegister"});
        (void)dec->Release();
        return 0;
    }
    (void)WriteFile(TagPath(tag, ".ready"), "ready=1");

    std::thread hammer([&dec, &firstErrNs, &fired] {
        Format param;
        param.PutIntValue(MediaDescriptionKey::MD_KEY_WIDTH, TEST_WIDTH);
        const int64_t deadline = NowNs() + static_cast<int64_t>(HELPER_WAIT_RECLAIM_MS + 4000) * 1000000LL;
        while (NowNs() < deadline) {
            int32_t ret = dec->SetParameter(param); // 回收前 INVALID_STATE，回收后 AVCS_ERR_RECLAIM
            if (ret == AVCS_ERR_RECLAIM && firstErrNs.load() == 0) {
                firstErrNs.store(NowNs());
            }
            if (fired.load() && firstErrNs.load() != 0) {
                break;
            }
            usleep(1000); // 1ms
        }
    });
    {
        std::unique_lock<std::mutex> lock(mtx);
        (void)cv.wait_for(lock, std::chrono::milliseconds(HELPER_WAIT_RECLAIM_MS + 4000),
                          [&fired] { return fired.load(); });
    }
    hammer.join();

    std::vector<std::string> lines;
    lines.push_back("reclaimed=" + std::to_string(fired.load() ? 1 : 0));
    lines.push_back("cbCount=" + std::to_string(cbCount.load()));
    lines.push_back("entryNs=" + std::to_string(entryNs.load()));
    lines.push_back("firstErrNs=" + std::to_string(firstErrNs.load()));
    if (fired.load()) {
        lines.push_back("sRelease=" + std::to_string(dec->Release()));
    } else {
        lines.push_back("usable=" + std::to_string(dec->Configure(MakeDefaultFormat()) == AVCS_ERR_OK ? 1 : 0));
        lines.push_back("sRelease=" + std::to_string(dec->Release()));
    }
    WriteResult(tag, lines);
    return 0;
}

// 场景：被回收→销毁旧实例→重建并重新订阅，循环 REBUILD_ROUNDS 轮（TC-063 重建循环）
int HelperRebuildInner()
{
    const std::string tag = "inner-rebuild";
    EnsureTmpDir();
    CodecBriefInfo hwInfo = QueryAvcDecoderInfo(AVCodecCategory::AVCODEC_HARDWARE);
    if (hwInfo.name.empty()) {
        WriteResult(tag, {"helper=failNoHw"});
        return 0;
    }
    int32_t rounds = 0;
    std::string lastFail = "none";
    for (int32_t round = 0; round < REBUILD_ROUNDS; round++) {
        auto dec = VideoDecoderFactory::CreateByName(hwInfo.name);
        if (dec == nullptr) {
            lastFail = "failCreate";
            break;
        }
        (void)dec->SetCallback(std::make_shared<TestVideoDecCallback>());
        std::mutex mtx;
        std::condition_variable cv;
        bool roundFired = false;
        int32_t regRet = dec->SetReclaimCallback([&mtx, &cv, &roundFired] {
            {
                std::lock_guard<std::mutex> lock(mtx);
                roundFired = true;
            }
            cv.notify_all();
        });
        if (regRet != AVCS_ERR_OK) {
            lastFail = "failRegister";
            (void)dec->Release();
            break;
        }
        if (round == 0) {
            (void)WriteFile(TagPath(tag, ".ready"), "ready=1"); // 首轮实例就位后才允许触发
        }
        bool reclaimed = false;
        {
            std::unique_lock<std::mutex> lock(mtx);
            reclaimed = cv.wait_for(lock, std::chrono::milliseconds(HELPER_WAIT_REBUILD_MS),
                                    [&roundFired] { return roundFired; });
        }
        if (!reclaimed) {
            lastFail = "timeout";
            (void)dec->Release();
            break;
        }
        // 回收后快速核验：接口拒绝 + Release 白名单
        std::string roundOk = std::to_string(dec->Start() == AVCS_ERR_RECLAIM ? 1 : 0);
        std::string roundRelease = std::to_string(dec->Release());
        if (roundOk != "1" || roundRelease != std::to_string(AVCS_ERR_OK)) {
            lastFail = "roundCheckFailed roundOk=" + roundOk + " roundRelease=" + roundRelease;
            break;
        }
        rounds++;
        usleep(200 * 1000); // 200ms 后重建
    }
    WriteResult(tag, {"rounds=" + std::to_string(rounds), "lastFail=" + lastFail});
    return 0;
}

// ---------------------------------------------------------------------------
// 父进程用例
// ---------------------------------------------------------------------------

/**
 * @tc.name: VDecReclaimInner_SetReclaimCallback_Normal_001
 * @tc.desc: TC-003/TC-001 Prepare 前注册回收回调成功（inner 入口）
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimInnerTest, SetReclaimCallback_Normal_001, TestSize.Level1)
{
    auto dec = VideoDecoderFactory::CreateByName(hwInfo_.name);
    ASSERT_NE(nullptr, dec);
    holders_.push_back(dec);
    std::atomic<int> cbCount{0};
    EXPECT_EQ(AVCS_ERR_OK, dec->SetReclaimCallback([&cbCount] { cbCount.fetch_add(1); }));
    EXPECT_EQ(0, cbCount.load());
    EXPECT_EQ(AVCS_ERR_OK, dec->Release());
}

/**
 * @tc.name: VDecReclaimInner_SetReclaimCallback_NullCallback_001
 * @tc.desc: TC-018 inner 空回调注册拒绝（AVCS_ERR_INVALID_VAL）
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimInnerTest, SetReclaimCallback_NullCallback_001, TestSize.Level1)
{
    auto dec = VideoDecoderFactory::CreateByName(hwInfo_.name);
    ASSERT_NE(nullptr, dec);
    holders_.push_back(dec);
    EXPECT_EQ(AVCS_ERR_INVALID_VAL, dec->SetReclaimCallback(nullptr));
    EXPECT_EQ(AVCS_ERR_OK, dec->Release());
}

/**
 * @tc.name: VDecReclaimInner_SetReclaimCallback_Duplicate_001
 * @tc.desc: TC-009 inner 重复注册被拒（仅允许一次，AVCS_ERR_INVALID_OPERATION）
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimInnerTest, SetReclaimCallback_Duplicate_001, TestSize.Level1)
{
    auto dec = VideoDecoderFactory::CreateByName(hwInfo_.name);
    ASSERT_NE(nullptr, dec);
    holders_.push_back(dec);
    EXPECT_EQ(AVCS_ERR_OK, dec->SetReclaimCallback([] {}));
    EXPECT_EQ(AVCS_ERR_INVALID_OPERATION, dec->SetReclaimCallback([] {}));
    EXPECT_EQ(AVCS_ERR_OK, dec->Release());
}

/**
 * @tc.name: VDecReclaimInner_SetReclaimCallback_AfterPrepare_001
 * @tc.desc: TC-008 Prepare 之后注册。契约仅建议"Prepare 之前"（服务端不做状态校验），
 *           断言当前实现行为：注册成功
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimInnerTest, SetReclaimCallback_AfterPrepare_001, TestSize.Level1)
{
    auto dec = VideoDecoderFactory::CreateByName(hwInfo_.name);
    ASSERT_NE(nullptr, dec);
    holders_.push_back(dec);
    ASSERT_EQ(AVCS_ERR_OK, dec->SetCallback(std::make_shared<TestVideoDecCallback>()));
    ASSERT_EQ(AVCS_ERR_OK, dec->Configure(MakeDefaultFormat()));
    ASSERT_EQ(AVCS_ERR_OK, dec->Prepare());
    EXPECT_EQ(AVCS_ERR_OK, dec->SetReclaimCallback([] {}));
    EXPECT_EQ(AVCS_ERR_OK, dec->Release());
}

/**
 * @tc.name: VDecReclaimInner_ErrCode_Mapping_001
 * @tc.desc: TC-122 AVCS_ERR_RECLAIM 服务码定义与 AVCSErrorToOHAVErrCode 映射
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimInnerTest, ErrCode_Mapping_001, TestSize.Level1)
{
    EXPECT_NE(static_cast<int32_t>(AVCS_ERR_OK), static_cast<int32_t>(AVCS_ERR_RECLAIM));
    EXPECT_EQ(static_cast<int32_t>(AV_ERR_RECLAIM),
              static_cast<int32_t>(AVCSErrorToOHAVErrCode(AVCS_ERR_RECLAIM)));
}

/**
 * @tc.name: VDecReclaimInner_NoReclaim_NoCallback_001
 * @tc.desc: TC-058 未过水位的订阅实例正常生命周期内不投递回调
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimInnerTest, NoReclaim_NoCallback_001, TestSize.Level1)
{
    auto dec = VideoDecoderFactory::CreateByName(hwInfo_.name);
    ASSERT_NE(nullptr, dec);
    holders_.push_back(dec);
    std::atomic<int> cbCount{0};
    ASSERT_EQ(AVCS_ERR_OK, dec->SetReclaimCallback([&cbCount] { cbCount.fetch_add(1); }));
    ASSERT_EQ(AVCS_ERR_OK, dec->SetCallback(std::make_shared<TestVideoDecCallback>()));
    ASSERT_EQ(AVCS_ERR_OK, dec->Configure(MakeDefaultFormat()));
    sleep(1);
    EXPECT_EQ(0, cbCount.load());
    EXPECT_EQ(AVCS_ERR_OK, dec->Release());
}

/**
 * @tc.name: VDecReclaimInner_CreateLatency_Watermark_001
 * @tc.desc: TC-066 水位线下/达到水线的 create 时延打印（预期仅打印）；
 *           顺带验证：编排无可回收候选时 create 照常返回不挂起
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimInnerTest, CreateLatency_Watermark_001, TestSize.Level1)
{
    const int32_t limit = CreateLimit();
    for (int32_t i = 0; i < limit; i++) {
        int64_t begin = NowNs();
        std::shared_ptr<AVCodecVideoDecoder> dec = VideoDecoderFactory::CreateByName(hwInfo_.name);
        int64_t costUs = (NowNs() - begin) / 1000;
        std::cout << "[TC-066] inner create #" << i << " ret=" << (dec != nullptr ? "OK" : "FAIL")
                  << " latency=" << costUs << "us" << std::endl;
        if (dec == nullptr) {
            break; // 硬件实例耗尽：编排后重试仍失败，创建正常返回错误
        }
        holders_.push_back(dec);
    }
    EXPECT_FALSE(holders_.empty());
}

/**
 * @tc.name: VDecReclaimInner_StartLatency_001
 * @tc.desc: TC-067 start 时延打印（低负载 & 实例数逼近上限；DMA 真实耗尽不可注入，仅打印）
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimInnerTest, StartLatency_001, TestSize.Level1)
{
    auto dec = VideoDecoderFactory::CreateByName(hwInfo_.name);
    ASSERT_NE(nullptr, dec);
    holders_.push_back(dec);
    ASSERT_EQ(AVCS_ERR_OK, dec->SetCallback(std::make_shared<TestVideoDecCallback>()));
    ASSERT_EQ(AVCS_ERR_OK, dec->Configure(MakeDefaultFormat()));
    int64_t begin = NowNs();
    int32_t ret = dec->Start();
    std::cout << "[TC-067] inner start(low load) ret=" << ret << " latency=" << (NowNs() - begin) / 1000
              << "us" << std::endl;
    EXPECT_TRUE(ret == AVCS_ERR_OK || ret == AVCS_ERR_NO_MEMORY || ret == AVCS_ERR_INSUFFICIENT_HARDWARE_RESOURCES);
    if (ret == AVCS_ERR_OK) {
        (void)dec->Stop();
    }
    EXPECT_EQ(AVCS_ERR_OK, dec->Release());
    holders_.clear();

    // 高水位压力下再来一笔 create+start 的时延
    const int32_t limit = CreateLimit();
    for (int32_t i = 0; i < limit; i++) {
        auto fill = VideoDecoderFactory::CreateByName(hwInfo_.name);
        if (fill == nullptr) {
            break;
        }
        holders_.push_back(fill);
    }
    auto dec2 = VideoDecoderFactory::CreateByName(hwInfo_.name);
    if (dec2 != nullptr) {
        holders_.push_back(dec2);
        (void)dec2->SetCallback(std::make_shared<TestVideoDecCallback>());
        (void)dec2->Configure(MakeDefaultFormat());
        begin = NowNs();
        int32_t ret2 = dec2->Start();
        std::cout << "[TC-067] inner start(under pressure) ret=" << ret2 << " latency=" << (NowNs() - begin) / 1000
                  << "us" << std::endl;
        if (ret2 == AVCS_ERR_OK) {
            (void)dec2->Stop();
        }
    }
}

/**
 * @tc.name: VDecReclaimInner_Reclaimed_PostBehavior_001
 * @tc.desc: 订阅实例跨进程被真实回收（TC-022/026），回调恰一次（TC-057）、
 *           派发线程名（TC-056）、置位先于派发（TC-020）、回收后接口契约
 *           （TC-010/011/012-inner/TC-007-inner）、触发进程自身实例不被回收（TC-044，父侧）
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimInnerTest, Reclaimed_PostBehavior_001, TestSize.Level1)
{
    if (hwInfo_.maxInstances == 1) {
        GTEST_SKIP() << "single hw instance board, cannot build watermark pressure";
    }
    const std::string tag = "inner-post-reclaim";
    RemoveFile(TagPath(tag, ".ready"));
    RemoveFile(TagPath(tag, ".result"));
    pid_t pid = SpawnSelf("--inner-post-reclaim");
    ASSERT_GT(pid, 0);
    ASSERT_TRUE(WaitFile(TagPath(tag, ".ready"), WAIT_READY_MS));

    // 父进程自身订阅实例：TC-044 自己触发的编排不得回收自己
    auto ownSub = VideoDecoderFactory::CreateByName(hwInfo_.name);
    ASSERT_NE(nullptr, ownSub);
    holders_.push_back(ownSub);
    std::atomic<int> ownCbCount{0};
    ASSERT_EQ(AVCS_ERR_OK, ownSub->SetReclaimCallback([&ownCbCount] { ownCbCount.fetch_add(1); }));

    const int32_t limit = CreateLimit();
    for (int32_t i = 0; i < limit && !ExistsFile(TagPath(tag, ".result")); i++) {
        auto fill = VideoDecoderFactory::CreateByName(hwInfo_.name);
        if (fill == nullptr) {
            break;
        }
        holders_.push_back(fill);
    }
    ASSERT_TRUE(WaitFile(TagPath(tag, ".result"), WAIT_RESULT_MS)) << "reclaim not triggered";
    auto kv = ParseKv(TagPath(tag, ".result"));
    StopHelper(pid);

    EXPECT_EQ(1, KvGetInt(kv, "reclaimed", -1));
    EXPECT_EQ(1, KvGetInt(kv, "cbCount", -1));
    EXPECT_EQ(std::string("AvcodecReclaim"), KvGet(kv, "threadName", ""));
    EXPECT_EQ(static_cast<int64_t>(AVCS_ERR_RECLAIM), KvGetInt(kv, "entryConfigure", 0));
    for (const char *key : {"sConfigure", "sPrepare", "sStart", "sStop", "sFlush", "sReset", "sSetParameter",
                            "sGetOutputFormat", "sQueueInput", "sReleaseOutput", "sSetCallback",
                            "sSetReclaimAgain"}) {
        EXPECT_EQ(static_cast<int64_t>(AVCS_ERR_RECLAIM), KvGetInt(kv, key, 0)) << "key=" << key;
    }
    EXPECT_EQ(1, KvGetInt(kv, "pGetInputBufferNull", 0));
    EXPECT_EQ(1, KvGetInt(kv, "pGetOutputBufferNull", 0));
    EXPECT_EQ(static_cast<int64_t>(AVCS_ERR_OK), KvGetInt(kv, "sRelease", -1));
    EXPECT_EQ(0, ownCbCount.load()); // TC-044
}

/**
 * @tc.name: VDecReclaimInner_Reclaimed_Ordering_001
 * @tc.desc: TC-013/TC-014 排序保证：hammer 线程观测到的 AVCS_ERR_RECLAIM 与回调投递的
 *           时序关系（口径"已投递"，错误码可先行回调体执行，仅断言窗口有界与恰一次）
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimInnerTest, Reclaimed_Ordering_001, TestSize.Level1)
{
    if (hwInfo_.maxInstances == 1) {
        GTEST_SKIP() << "single hw instance board, cannot build watermark pressure";
    }
    const std::string tag = "inner-ordering";
    RemoveFile(TagPath(tag, ".ready"));
    RemoveFile(TagPath(tag, ".result"));
    pid_t pid = SpawnSelf("--inner-ordering");
    ASSERT_GT(pid, 0);
    ASSERT_TRUE(WaitFile(TagPath(tag, ".ready"), WAIT_READY_MS));

    const int32_t limit = CreateLimit();
    for (int32_t i = 0; i < limit && !ExistsFile(TagPath(tag, ".result")); i++) {
        auto fill = VideoDecoderFactory::CreateByName(hwInfo_.name);
        if (fill == nullptr) {
            break;
        }
        holders_.push_back(fill);
    }
    ASSERT_TRUE(WaitFile(TagPath(tag, ".result"), WAIT_RESULT_MS + 4000)) << "reclaim not triggered";
    auto kv = ParseKv(TagPath(tag, ".result"));
    StopHelper(pid);

    EXPECT_EQ(1, KvGetInt(kv, "reclaimed", -1));
    EXPECT_EQ(1, KvGetInt(kv, "cbCount", -1));
    int64_t firstErrNs = KvGetInt(kv, "firstErrNs", 0);
    int64_t entryNs = KvGetInt(kv, "entryNs", 0);
    EXPECT_NE(0, firstErrNs); // hammer 确曾观测到 RECLAIM
    EXPECT_NE(0, entryNs);
    int64_t delta = firstErrNs - entryNs;
    std::cout << "[TC-013] inner firstErr-entry delta=" << delta / 1000 << "us"
              << " (负值=错误码先于回调体执行，L2 已投递口径允许)" << std::endl;
    EXPECT_LT(delta, 5LL * 1000000000LL);        // 错误码不得早于投递前 5s（异常提前）
    EXPECT_GT(delta, -5LL * 1000000000LL);       // 回调体执行不得滞后错误码 5s 以上（派发线程饿死）
}

/**
 * @tc.name: VDecReclaimInner_Unsubscribed_NotReclaimed_001
 * @tc.desc: TC-045/TC-058 未订阅实例不被实例级回收（水位超过后回调为 0、实例仍可用）
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimInnerTest, Unsubscribed_NotReclaimed_001, TestSize.Level1)
{
    if (hwInfo_.maxInstances == 1) {
        GTEST_SKIP() << "single hw instance board, cannot build watermark pressure";
    }
    const std::string tag = "inner-nosub";
    RemoveFile(TagPath(tag, ".ready"));
    RemoveFile(TagPath(tag, ".result"));
    pid_t pid = SpawnSelf("--inner-nosub");
    ASSERT_GT(pid, 0);
    ASSERT_TRUE(WaitFile(TagPath(tag, ".ready"), WAIT_READY_MS));

    const int32_t limit = CreateLimit();
    for (int32_t i = 0; i < limit && !ExistsFile(TagPath(tag, ".result")); i++) {
        auto fill = VideoDecoderFactory::CreateByName(hwInfo_.name);
        if (fill == nullptr) {
            break;
        }
        holders_.push_back(fill);
    }
    ASSERT_TRUE(WaitFile(TagPath(tag, ".result"), WAIT_RESULT_MS + 4000));
    auto kv = ParseKv(TagPath(tag, ".result"));
    StopHelper(pid);

    EXPECT_EQ(0, KvGetInt(kv, "reclaimed", -1)); // 未被回收
    EXPECT_EQ(1, KvGetInt(kv, "usable", 0));     // 实例仍可用
}

/**
 * @tc.name: VDecReclaimInner_SoftCreate_NoTrigger_001
 * @tc.desc: TC-024 软解 create 不触发水位编排（订阅实例在软解创建期间不被回收）
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimInnerTest, SoftCreate_NoTrigger_001, TestSize.Level1)
{
    if (hwInfo_.maxInstances == 1) {
        GTEST_SKIP() << "single hw instance board, cannot build watermark pressure";
    }
    CodecBriefInfo swInfo = QueryAvcDecoderInfo(AVCodecCategory::AVCODEC_SOFTWARE);
    if (swInfo.name.empty()) {
        GTEST_SKIP() << "no software avc decoder, skip";
    }
    const std::string tag = "inner-post-reclaim";
    RemoveFile(TagPath(tag, ".ready"));
    RemoveFile(TagPath(tag, ".result"));
    pid_t pid = SpawnSelf("--inner-post-reclaim");
    ASSERT_GT(pid, 0);
    ASSERT_TRUE(WaitFile(TagPath(tag, ".ready"), WAIT_READY_MS));

    for (int32_t i = 0; i < SOFT_CREATE_COUNT; i++) {
        auto swDec = VideoDecoderFactory::CreateByName(swInfo.name);
        if (swDec == nullptr) {
            break;
        }
        holders_.push_back(swDec);
    }
    ASSERT_TRUE(WaitFile(TagPath(tag, ".result"), WAIT_RESULT_MS + 4000));
    auto kv = ParseKv(TagPath(tag, ".result"));
    StopHelper(pid);

    EXPECT_EQ(0, KvGetInt(kv, "reclaimed", -1)); // 软解 create 不触发编排
    EXPECT_EQ(1, KvGetInt(kv, "usable", 0));
}

/**
 * @tc.name: VDecReclaimInner_RebuildLoop_001
 * @tc.desc: TC-063 压力下"被回收→重建→再被回收"循环 3 轮，无死锁无崩溃
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimInnerTest, RebuildLoop_001, TestSize.Level1)
{
    if (hwInfo_.maxInstances == 1) {
        GTEST_SKIP() << "single hw instance board, cannot build watermark pressure";
    }
    const std::string tag = "inner-rebuild";
    RemoveFile(TagPath(tag, ".ready"));
    RemoveFile(TagPath(tag, ".result"));
    pid_t pid = SpawnSelf("--inner-rebuild");
    ASSERT_GT(pid, 0);
    ASSERT_TRUE(WaitFile(TagPath(tag, ".ready"), WAIT_READY_MS));

    const int32_t limit = CreateLimit();
    for (int32_t i = 0; i < limit && !ExistsFile(TagPath(tag, ".result")); i++) {
        auto fill = VideoDecoderFactory::CreateByName(hwInfo_.name);
        if (fill == nullptr) {
            break;
        }
        holders_.push_back(fill);
    }
    ASSERT_TRUE(WaitFile(TagPath(tag, ".result"), WAIT_RESULT_LONG_MS)) << "rebuild loop not finished";
    auto kv = ParseKv(TagPath(tag, ".result"));
    StopHelper(pid);

    EXPECT_EQ(REBUILD_ROUNDS, static_cast<int32_t>(KvGetInt(kv, "rounds", -1)));
    EXPECT_EQ(std::string("none"), KvGet(kv, "lastFail", ""));
}
} // namespace

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--inner-post-reclaim") == 0) {
            return HelperPostReclaimInner(true);
        }
        if (strcmp(argv[i], "--inner-nosub") == 0) {
            return HelperPostReclaimInner(false);
        }
        if (strcmp(argv[i], "--inner-ordering") == 0) {
            return HelperOrderingInner();
        }
        if (strcmp(argv[i], "--inner-rebuild") == 0) {
            return HelperRebuildInner();
        }
    }
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
