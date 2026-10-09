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

// 解码实例回收 · C API 测试套
// 用例清单见 解码实例回收测试用例.md；跨进程场景与 inner 套同构：
// fork + execl 自 helper（victim 由子进程持有），父进程推高水位触发编排。
#include "videodec_reclaim_sample.h"
#include <gtest/gtest.h>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <iostream>
#include <mutex>
#include <thread>
#include "avcodec_errors.h"
#include "native_avcodec_base.h"
#include "native_avcodec_videoencoder.h"
#include "native_avcodec_videodecoder.h"
#include "native_averrors.h"
#include "native_avformat.h"
#include "reclaim_capi_callback.h"

using namespace testing::ext;
using namespace OHOS;
using namespace OHOS::Media;
using namespace OHOS::MediaAVCodec;
using namespace ReclaimTest;

namespace {
constexpr int32_t HELPER_WAIT_RECLAIM_MS = 8000;

class VDecReclaimCapiTest : public testing::Test {
public:
    static void SetUpTestCase();
    static void TearDownTestCase() {}
    void TearDown() override;

protected:
    static CodecBriefInfo hwInfo_;
    std::vector<OH_AVCodec *> holders_; // TearDown 兜底 Destroy，防失败早退污染水位
};

CodecBriefInfo VDecReclaimCapiTest::hwInfo_;

void VDecReclaimCapiTest::SetUpTestCase()
{
    EnsureTmpDir();
    hwInfo_ = QueryAvcDecoderInfo(AVCodecCategory::AVCODEC_HARDWARE);
    std::cout << "HwAvcDecoder name=" << hwInfo_.name << " maxInst=" << hwInfo_.maxInstances << std::endl;
    if (hwInfo_.name.empty()) {
        GTEST_SKIP() << "No hardware avc decoder on board, skip";
    }
}

void VDecReclaimCapiTest::TearDown()
{
    for (auto *codec : holders_) {
        if (codec != nullptr) {
            (void)OH_VideoDecoder_Destroy(codec);
        }
    }
    holders_.clear();
}

int32_t CreateLimit()
{
    if (VDecReclaimCapiTest::hwInfo_.maxInstances > 0) {
        return std::min(VDecReclaimCapiTest::hwInfo_.maxInstances + 4, 64);
    }
    return 16;
}

// ---------------------------------------------------------------------------
// helper 子进程场景
// ---------------------------------------------------------------------------

int HelperPostReclaimCapi(bool subscribe)
{
    const std::string tag = subscribe ? "capi-post-reclaim" : "capi-nosub";
    EnsureTmpDir();
    CodecBriefInfo hwInfo = QueryAvcDecoderInfo(AVCodecCategory::AVCODEC_HARDWARE);
    if (hwInfo.name.empty()) {
        WriteResult(tag, {"helper=failNoHw"});
        return 0;
    }
    OH_AVCodec *codec = OH_VideoDecoder_CreateByName(hwInfo.name.c_str());
    if (codec == nullptr) {
        WriteResult(tag, {"helper=failCreate"});
        return 0;
    }
    (void)RegisterNoopCallback(codec);

    CapiCbCtx ctx;
    ctx.codec = codec;
    ctx.expectUserData = &ctx;
    if (subscribe) {
        int32_t regRet = OH_VideoDecoder_RegisterReclaimCallback(codec, CapiReclaimCallback, &ctx);
        if (regRet != AV_ERR_OK) {
            WriteResult(tag, {"helper=failRegister"});
            (void)OH_VideoDecoder_Destroy(codec);
            return 0;
        }
    }
    (void)WriteFile(TagPath(tag, ".ready"), "ready=1");

    bool reclaimed = false;
    {
        std::unique_lock<std::mutex> lock(ctx.mtx);
        reclaimed = ctx.cv.wait_for(lock, std::chrono::milliseconds(HELPER_WAIT_RECLAIM_MS),
                                    [&ctx] { return ctx.fired; });
    }
    std::vector<std::string> lines;
    if (reclaimed) {
        OH_AVFormat *format = MakeCapiFormat();
        OH_AVCodecBufferAttr attr{};
        lines.push_back("reclaimed=1");
        lines.push_back("cbCount=" + std::to_string(ctx.cbCount.load()));      // TC-057
        lines.push_back("threadName=" + ctx.threadName);                       // TC-056
        lines.push_back("udOk=" + std::to_string(ctx.udOk.load() ? 1 : 0));    // TC-002
        lines.push_back("entryConfigure=" + std::to_string(ctx.entryConfigure.load())); // TC-020
        lines.push_back("sConfigure=" + std::to_string(OH_VideoDecoder_Configure(codec, format)));
        lines.push_back("sPrepare=" + std::to_string(OH_VideoDecoder_Prepare(codec)));
        lines.push_back("sStart=" + std::to_string(OH_VideoDecoder_Start(codec)));
        lines.push_back("sStop=" + std::to_string(OH_VideoDecoder_Stop(codec)));
        lines.push_back("sFlush=" + std::to_string(OH_VideoDecoder_Flush(codec)));
        lines.push_back("sReset=" + std::to_string(OH_VideoDecoder_Reset(codec)));
        lines.push_back("sSetParameter=" + std::to_string(OH_VideoDecoder_SetParameter(codec, format)));
        lines.push_back("sPushInputData=" + std::to_string(OH_VideoDecoder_PushInputData(codec, 0, attr)));
        lines.push_back("sFreeOutputData=" + std::to_string(OH_VideoDecoder_FreeOutputData(codec, 0)));
        lines.push_back("sGetOutputDescriptionNull=" +
            std::to_string(OH_VideoDecoder_GetOutputDescription(codec) == nullptr ? 1 : 0)); // TC-011
        lines.push_back("pGetInputBufferNull=" +
            std::to_string(OH_VideoDecoder_GetInputBuffer(codec, 0) == nullptr ? 1 : 0));
        lines.push_back("pGetOutputBufferNull=" +
            std::to_string(OH_VideoDecoder_GetOutputBuffer(codec, 0) == nullptr ? 1 : 0));
        lines.push_back("sRegisterAgain=" +
            std::to_string(OH_VideoDecoder_RegisterReclaimCallback(codec, CapiReclaimCallback, &ctx))); // TC-007
        OH_AVFormat_Destroy(format);
        lines.push_back("sDestroy=" + std::to_string(OH_VideoDecoder_Destroy(codec))); // C API 白名单
    } else {
        OH_AVFormat *format = MakeCapiFormat();
        lines.push_back("reclaimed=0");
        lines.push_back("usable=" + std::to_string(OH_VideoDecoder_Configure(codec, format) == AV_ERR_OK ? 1 : 0));
        OH_AVFormat_Destroy(format);
        lines.push_back("sDestroy=" + std::to_string(OH_VideoDecoder_Destroy(codec)));
    }
    WriteResult(tag, lines);
    return 0;
}

int HelperDestroyInCallbackCapi()
{
    const std::string tag = "capi-destroy-in-cb";
    EnsureTmpDir();
    CodecBriefInfo hwInfo = QueryAvcDecoderInfo(AVCodecCategory::AVCODEC_HARDWARE);
    if (hwInfo.name.empty()) {
        WriteResult(tag, {"helper=failNoHw"});
        return 0;
    }
    OH_AVCodec *codec = OH_VideoDecoder_CreateByName(hwInfo.name.c_str());
    if (codec == nullptr) {
        WriteResult(tag, {"helper=failCreate"});
        return 0;
    }
    (void)RegisterNoopCallback(codec);

    CapiCbCtx ctx;
    ctx.codec = codec;
    ctx.expectUserData = &ctx;
    int32_t regRet = OH_VideoDecoder_RegisterReclaimCallback(codec, CapiDestroyInCallback, &ctx);
    if (regRet != AV_ERR_OK) {
        WriteResult(tag, {"helper=failRegister"});
        (void)OH_VideoDecoder_Destroy(codec);
        return 0;
    }
    (void)WriteFile(TagPath(tag, ".ready"), "ready=1");

    bool reclaimed = false;
    {
        std::unique_lock<std::mutex> lock(ctx.mtx);
        reclaimed = ctx.cv.wait_for(lock, std::chrono::milliseconds(HELPER_WAIT_RECLAIM_MS),
                                    [&ctx] { return ctx.fired; });
    }
    // Destroy 已在回调内完成：此处不得再触碰 codec，仅回写观测结果
    WriteResult(tag, {"reclaimed=" + std::to_string(reclaimed ? 1 : 0),
                      "cbCount=" + std::to_string(ctx.cbCount.load()),
                      "udOk=" + std::to_string(ctx.udOk.load() ? 1 : 0),
                      "threadName=" + ctx.threadName,
                      "destroyRet=" + std::to_string(ctx.destroyRet.load()),
                      "noCrash=1"});
    return 0;
}

int HelperOrderingCapi()
{
    const std::string tag = "capi-ordering";
    EnsureTmpDir();
    CodecBriefInfo hwInfo = QueryAvcDecoderInfo(AVCodecCategory::AVCODEC_HARDWARE);
    if (hwInfo.name.empty()) {
        WriteResult(tag, {"helper=failNoHw"});
        return 0;
    }
    OH_AVCodec *codec = OH_VideoDecoder_CreateByName(hwInfo.name.c_str());
    if (codec == nullptr) {
        WriteResult(tag, {"helper=failCreate"});
        return 0;
    }
    (void)RegisterNoopCallback(codec);

    CapiCbCtx ctx;
    ctx.codec = codec;
    ctx.expectUserData = &ctx;
    int32_t regRet = OH_VideoDecoder_RegisterReclaimCallback(codec, CapiOrderingCallback, &ctx);
    if (regRet != AV_ERR_OK) {
        WriteResult(tag, {"helper=failRegister"});
        (void)OH_VideoDecoder_Destroy(codec);
        return 0;
    }
    (void)WriteFile(TagPath(tag, ".ready"), "ready=1");

    std::atomic<int64_t> firstErrNs{0};
    std::thread hammer([&codec, &firstErrNs, &ctx] {
        OH_AVFormat *param = MakeCapiFormat();
        const int64_t deadline = NowNs() + static_cast<int64_t>(HELPER_WAIT_RECLAIM_MS + 4000) * 1000000LL;
        while (param != nullptr && NowNs() < deadline) {
            int32_t ret = OH_VideoDecoder_SetParameter(codec, param); // 回收前状态错，回收后 AV_ERR_RECLAIM
            if (ret == AV_ERR_RECLAIM && firstErrNs.load() == 0) {
                firstErrNs.store(NowNs());
            }
            // ctx.fired 无锁读有数据竞争，用原子计数 cbCount 作为"回调已到"信号
            if (ctx.cbCount.load() > 0 && firstErrNs.load() != 0) {
                break;
            }
            usleep(1000); // 1ms
        }
        if (param != nullptr) {
            OH_AVFormat_Destroy(param);
        }
    });
    {
        std::unique_lock<std::mutex> lock(ctx.mtx);
        (void)ctx.cv.wait_for(lock, std::chrono::milliseconds(HELPER_WAIT_RECLAIM_MS + 4000),
                              [&ctx] { return ctx.fired; });
    }
    hammer.join();

    WriteResult(tag, {"reclaimed=" + std::to_string(ctx.fired ? 1 : 0),
                      "cbCount=" + std::to_string(ctx.cbCount.load()),
                      "entryNs=" + std::to_string(ctx.entryNs.load()),
                      "firstErrNs=" + std::to_string(firstErrNs.load()),
                      "sDestroy=" + std::to_string(OH_VideoDecoder_Destroy(codec))});
    return 0;
}

// ---------------------------------------------------------------------------
// 父进程用例
// ---------------------------------------------------------------------------

/**
 * @tc.name: VDecReclaimCapi_RegisterReclaimCallback_Normal_001
 * @tc.desc: TC-001 Prepare 前注册回收回调成功（C API 入口）
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimCapiTest, RegisterReclaimCallback_Normal_001, TestSize.Level1)
{
    OH_AVCodec *codec = OH_VideoDecoder_CreateByName(hwInfo_.name.c_str());
    ASSERT_NE(nullptr, codec);
    holders_.push_back(codec);
    CapiCbCtx ctx;
    EXPECT_EQ(AV_ERR_OK, OH_VideoDecoder_RegisterReclaimCallback(codec, CapiReclaimCallback, &ctx));
    EXPECT_EQ(AV_ERR_OK, OH_VideoDecoder_Destroy(codec));
    holders_.pop_back(); // 已销毁，TearDown 不再重复 Destroy
}

/**
 * @tc.name: VDecReclaimCapi_RegisterReclaimCallback_InvalidArgs_001
 * @tc.desc: TC-004/005/006 codec=NULL / 传入编码器实例 / callback=NULL → AV_ERR_INVALID_VAL
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimCapiTest, RegisterReclaimCallback_InvalidArgs_001, TestSize.Level1)
{
    EXPECT_EQ(AV_ERR_INVALID_VAL, OH_VideoDecoder_RegisterReclaimCallback(nullptr, CapiReclaimCallback, nullptr));

    OH_AVCodec *codec = OH_VideoDecoder_CreateByName(hwInfo_.name.c_str());
    ASSERT_NE(nullptr, codec);
    holders_.push_back(codec);
    EXPECT_EQ(AV_ERR_INVALID_VAL, OH_VideoDecoder_RegisterReclaimCallback(codec, nullptr, nullptr));

    OH_AVCodec *encoder = OH_VideoEncoder_CreateByMime("video/avc");
    if (encoder != nullptr) {
        EXPECT_EQ(AV_ERR_INVALID_VAL, OH_VideoDecoder_RegisterReclaimCallback(encoder, CapiReclaimCallback, nullptr));
        EXPECT_EQ(AV_ERR_OK, OH_VideoEncoder_Destroy(encoder));
    } else {
        std::cout << "no video encoder on board, skip encoder-magic check" << std::endl;
    }
}

/**
 * @tc.name: VDecReclaimCapi_RegisterReclaimCallback_Duplicate_001
 * @tc.desc: TC-009 重复注册被拒（仅允许一次，AV_ERR_OPERATE_NOT_PERMIT）
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimCapiTest, RegisterReclaimCallback_Duplicate_001, TestSize.Level1)
{
    OH_AVCodec *codec = OH_VideoDecoder_CreateByName(hwInfo_.name.c_str());
    ASSERT_NE(nullptr, codec);
    holders_.push_back(codec);
    CapiCbCtx ctx;
    EXPECT_EQ(AV_ERR_OK, OH_VideoDecoder_RegisterReclaimCallback(codec, CapiReclaimCallback, &ctx));
    EXPECT_EQ(AV_ERR_OPERATE_NOT_PERMIT, OH_VideoDecoder_RegisterReclaimCallback(codec, CapiReclaimCallback, &ctx));
    EXPECT_EQ(AV_ERR_OK, OH_VideoDecoder_Destroy(codec));
    holders_.pop_back();
}

/**
 * @tc.name: VDecReclaimCapi_RegisterReclaimCallback_AfterPrepare_001
 * @tc.desc: TC-008 Prepare 之后注册。契约仅建议"Prepare 之前"（服务端不做状态校验），
 *           断言当前实现行为：注册成功
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimCapiTest, RegisterReclaimCallback_AfterPrepare_001, TestSize.Level1)
{
    OH_AVCodec *codec = OH_VideoDecoder_CreateByName(hwInfo_.name.c_str());
    ASSERT_NE(nullptr, codec);
    holders_.push_back(codec);
    ASSERT_EQ(AV_ERR_OK, RegisterNoopCallback(codec));
    OH_AVFormat *format = MakeCapiFormat();
    ASSERT_NE(nullptr, format);
    ASSERT_EQ(AV_ERR_OK, OH_VideoDecoder_Configure(codec, format));
    ASSERT_EQ(AV_ERR_OK, OH_VideoDecoder_Prepare(codec));
    OH_AVFormat_Destroy(format);
    CapiCbCtx ctx;
    EXPECT_EQ(AV_ERR_OK, OH_VideoDecoder_RegisterReclaimCallback(codec, CapiReclaimCallback, &ctx));
    EXPECT_EQ(AV_ERR_OK, OH_VideoDecoder_Destroy(codec));
    holders_.pop_back();
}

/**
 * @tc.name: VDecReclaimCapi_ErrCode_ValueAndMapping_001
 * @tc.desc: TC-010/TC-122 AV_ERR_RECLAIM 值（13）与 AVCS_ERR_RECLAIM 双码映射一致
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimCapiTest, ErrCode_ValueAndMapping_001, TestSize.Level1)
{
    EXPECT_EQ(13, static_cast<int32_t>(AV_ERR_RECLAIM));
    EXPECT_EQ(static_cast<int32_t>(AV_ERR_RECLAIM),
              static_cast<int32_t>(AVCSErrorToOHAVErrCode(AVCS_ERR_RECLAIM)));
}

/**
 * @tc.name: VDecReclaimCapi_NoReclaim_NoCallback_001
 * @tc.desc: TC-058 未过水位的订阅实例正常生命周期内不投递回调
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimCapiTest, NoReclaim_NoCallback_001, TestSize.Level1)
{
    OH_AVCodec *codec = OH_VideoDecoder_CreateByName(hwInfo_.name.c_str());
    ASSERT_NE(nullptr, codec);
    holders_.push_back(codec);
    CapiCbCtx ctx;
    ASSERT_EQ(AV_ERR_OK, RegisterNoopCallback(codec));
    ASSERT_EQ(AV_ERR_OK, OH_VideoDecoder_RegisterReclaimCallback(codec, CapiReclaimCallback, &ctx));
    sleep(1);
    EXPECT_EQ(0, ctx.cbCount.load());
    EXPECT_EQ(AV_ERR_OK, OH_VideoDecoder_Destroy(codec));
    holders_.pop_back();
}

/**
 * @tc.name: VDecReclaimCapi_CreateLatency_Watermark_001
 * @tc.desc: TC-066 水位线下/达到水线的 create 时延打印（预期仅打印）
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimCapiTest, CreateLatency_Watermark_001, TestSize.Level1)
{
    const int32_t limit = CreateLimit();
    for (int32_t i = 0; i < limit; i++) {
        int64_t begin = NowNs();
        OH_AVCodec *codec = OH_VideoDecoder_CreateByName(hwInfo_.name.c_str());
        int64_t costUs = (NowNs() - begin) / 1000;
        std::cout << "[TC-066] capi create #" << i << " ret=" << (codec != nullptr ? "OK" : "FAIL")
                  << " latency=" << costUs << "us" << std::endl;
        if (codec == nullptr) {
            break;
        }
        holders_.push_back(codec);
    }
    EXPECT_FALSE(holders_.empty());
}

/**
 * @tc.name: VDecReclaimCapi_StartLatency_001
 * @tc.desc: TC-067 start 时延打印（低负载 & 实例数逼近上限；DMA 真实耗尽不可注入，仅打印）
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimCapiTest, StartLatency_001, TestSize.Level1)
{
    OH_AVCodec *codec = OH_VideoDecoder_CreateByName(hwInfo_.name.c_str());
    ASSERT_NE(nullptr, codec);
    holders_.push_back(codec);
    ASSERT_EQ(AV_ERR_OK, RegisterNoopCallback(codec));
    OH_AVFormat *format = MakeCapiFormat();
    ASSERT_NE(nullptr, format);
    ASSERT_EQ(AV_ERR_OK, OH_VideoDecoder_Configure(codec, format));
    int64_t begin = NowNs();
    int32_t ret = OH_VideoDecoder_Start(codec);
    std::cout << "[TC-067] capi start(low load) ret=" << ret << " latency=" << (NowNs() - begin) / 1000
              << "us" << std::endl;
    EXPECT_TRUE(ret == AV_ERR_OK || ret == AV_ERR_NO_MEMORY || ret == AV_ERR_INSUFFICIENT_HARDWARE_RESOURCES);
    if (ret == AV_ERR_OK) {
        (void)OH_VideoDecoder_Stop(codec);
    }
    OH_AVFormat_Destroy(format);
    EXPECT_EQ(AV_ERR_OK, OH_VideoDecoder_Destroy(codec));
    holders_.pop_back();

    const int32_t limit = CreateLimit();
    for (int32_t i = 0; i < limit; i++) {
        OH_AVCodec *fill = OH_VideoDecoder_CreateByName(hwInfo_.name.c_str());
        if (fill == nullptr) {
            break;
        }
        holders_.push_back(fill);
    }
    OH_AVCodec *codec2 = OH_VideoDecoder_CreateByName(hwInfo_.name.c_str());
    if (codec2 != nullptr) {
        holders_.push_back(codec2);
        (void)RegisterNoopCallback(codec2);
        OH_AVFormat *format2 = MakeCapiFormat();
        if (format2 != nullptr) {
            (void)OH_VideoDecoder_Configure(codec2, format2);
            begin = NowNs();
            int32_t ret2 = OH_VideoDecoder_Start(codec2);
            std::cout << "[TC-067] capi start(under pressure) ret=" << ret2 << " latency="
                      << (NowNs() - begin) / 1000 << "us" << std::endl;
            if (ret2 == AV_ERR_OK) {
                (void)OH_VideoDecoder_Stop(codec2);
            }
            OH_AVFormat_Destroy(format2);
        }
    }
}

/**
 * @tc.name: VDecReclaimCapi_Reclaimed_PostBehavior_001
 * @tc.desc: 订阅实例跨进程被真实回收（TC-022/026）：userData 透传（TC-002）、回调恰一次
 *           （TC-057）、派发线程名（TC-056）、置位先于派发（TC-020 等价观测）、回收后
 *           接口契约（TC-010/011/012/TC-007）、触发进程自身实例不被回收（TC-044，父侧）
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimCapiTest, Reclaimed_PostBehavior_001, TestSize.Level1)
{
    if (hwInfo_.maxInstances == 1) {
        GTEST_SKIP() << "single hw instance board, cannot build watermark pressure";
    }
    const std::string tag = "capi-post-reclaim";
    RemoveFile(TagPath(tag, ".ready"));
    RemoveFile(TagPath(tag, ".result"));
    pid_t pid = SpawnSelf("--capi-post-reclaim");
    ASSERT_GT(pid, 0);
    ASSERT_TRUE(WaitFile(TagPath(tag, ".ready"), WAIT_READY_MS));

    OH_AVCodec *ownSub = OH_VideoDecoder_CreateByName(hwInfo_.name.c_str());
    ASSERT_NE(nullptr, ownSub);
    holders_.push_back(ownSub);
    CapiCbCtx ownCtx;
    ASSERT_EQ(AV_ERR_OK, OH_VideoDecoder_RegisterReclaimCallback(ownSub, CapiOrderingCallback, &ownCtx));

    const int32_t limit = CreateLimit();
    for (int32_t i = 0; i < limit && !ExistsFile(TagPath(tag, ".result")); i++) {
        OH_AVCodec *fill = OH_VideoDecoder_CreateByName(hwInfo_.name.c_str());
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
    EXPECT_EQ(1, KvGetInt(kv, "udOk", 0));                                     // TC-002
    EXPECT_EQ(std::string("AvcodecReclaim"), KvGet(kv, "threadName", ""));      // TC-056
    EXPECT_EQ(static_cast<int64_t>(AV_ERR_RECLAIM), KvGetInt(kv, "entryConfigure", 0)); // TC-020
    for (const char *key : {"sConfigure", "sPrepare", "sStart", "sStop", "sFlush", "sReset", "sSetParameter",
                            "sPushInputData", "sFreeOutputData", "sRegisterAgain"}) {
        EXPECT_EQ(static_cast<int64_t>(AV_ERR_RECLAIM), KvGetInt(kv, key, 0)) << "key=" << key; // TC-010/007
    }
    EXPECT_EQ(1, KvGetInt(kv, "sGetOutputDescriptionNull", 0));                 // TC-011
    EXPECT_EQ(1, KvGetInt(kv, "pGetInputBufferNull", 0));
    EXPECT_EQ(1, KvGetInt(kv, "pGetOutputBufferNull", 0));
    EXPECT_EQ(static_cast<int64_t>(AV_ERR_OK), KvGetInt(kv, "sDestroy", -1));   // TC-012 白名单
    EXPECT_EQ(0, ownCtx.cbCount.load());                                       // TC-044
}

/**
 * @tc.name: VDecReclaimCapi_Reclaimed_DestroyInCallback_001
 * @tc.desc: TC-015/TC-016 回调内直接 Destroy（头文件明示允许）：不崩、Destroy 返回 OK、
 *           userData/线程名正常；回调路径到此为止不再触碰 codec
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimCapiTest, Reclaimed_DestroyInCallback_001, TestSize.Level1)
{
    if (hwInfo_.maxInstances == 1) {
        GTEST_SKIP() << "single hw instance board, cannot build watermark pressure";
    }
    const std::string tag = "capi-destroy-in-cb";
    RemoveFile(TagPath(tag, ".ready"));
    RemoveFile(TagPath(tag, ".result"));
    pid_t pid = SpawnSelf("--capi-destroy-in-cb");
    ASSERT_GT(pid, 0);
    ASSERT_TRUE(WaitFile(TagPath(tag, ".ready"), WAIT_READY_MS));

    const int32_t limit = CreateLimit();
    for (int32_t i = 0; i < limit && !ExistsFile(TagPath(tag, ".result")); i++) {
        OH_AVCodec *fill = OH_VideoDecoder_CreateByName(hwInfo_.name.c_str());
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
    EXPECT_EQ(1, KvGetInt(kv, "udOk", 0));
    EXPECT_EQ(std::string("AvcodecReclaim"), KvGet(kv, "threadName", ""));
    EXPECT_EQ(static_cast<int64_t>(AV_ERR_OK), KvGetInt(kv, "destroyRet", -1)); // 回调内 Destroy 正常
    EXPECT_EQ(1, KvGetInt(kv, "noCrash", 0));                                   // helper 全程存活
}

/**
 * @tc.name: VDecReclaimCapi_Reclaimed_Ordering_001
 * @tc.desc: TC-013/TC-014 排序保证（C API）：hammer 观测首个 AV_ERR_RECLAIM 与回调投递
 *           时序；口径"已投递"，仅断言窗口有界与恰一次
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimCapiTest, Reclaimed_Ordering_001, TestSize.Level1)
{
    if (hwInfo_.maxInstances == 1) {
        GTEST_SKIP() << "single hw instance board, cannot build watermark pressure";
    }
    const std::string tag = "capi-ordering";
    RemoveFile(TagPath(tag, ".ready"));
    RemoveFile(TagPath(tag, ".result"));
    pid_t pid = SpawnSelf("--capi-ordering");
    ASSERT_GT(pid, 0);
    ASSERT_TRUE(WaitFile(TagPath(tag, ".ready"), WAIT_READY_MS));

    const int32_t limit = CreateLimit();
    for (int32_t i = 0; i < limit && !ExistsFile(TagPath(tag, ".result")); i++) {
        OH_AVCodec *fill = OH_VideoDecoder_CreateByName(hwInfo_.name.c_str());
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
    EXPECT_NE(0, firstErrNs);
    EXPECT_NE(0, entryNs);
    int64_t delta = firstErrNs - entryNs;
    std::cout << "[TC-013] capi firstErr-entry delta=" << delta / 1000 << "us"
              << " (负值=错误码先于回调体执行，L2 已投递口径允许)" << std::endl;
    EXPECT_LT(delta, 5LL * 1000000000LL);
    EXPECT_GT(delta, -5LL * 1000000000LL);
}

/**
 * @tc.name: VDecReclaimCapi_Unsubscribed_NotReclaimed_001
 * @tc.desc: TC-045/TC-058 未订阅实例不被实例级回收（水位超过后回调为 0、实例仍可用）
 * @tc.type: FUNC
 */
HWTEST_F(VDecReclaimCapiTest, Unsubscribed_NotReclaimed_001, TestSize.Level1)
{
    if (hwInfo_.maxInstances == 1) {
        GTEST_SKIP() << "single hw instance board, cannot build watermark pressure";
    }
    const std::string tag = "capi-nosub";
    RemoveFile(TagPath(tag, ".ready"));
    RemoveFile(TagPath(tag, ".result"));
    pid_t pid = SpawnSelf("--capi-nosub");
    ASSERT_GT(pid, 0);
    ASSERT_TRUE(WaitFile(TagPath(tag, ".ready"), WAIT_READY_MS));

    const int32_t limit = CreateLimit();
    for (int32_t i = 0; i < limit && !ExistsFile(TagPath(tag, ".result")); i++) {
        OH_AVCodec *fill = OH_VideoDecoder_CreateByName(hwInfo_.name.c_str());
        if (fill == nullptr) {
            break;
        }
        holders_.push_back(fill);
    }
    ASSERT_TRUE(WaitFile(TagPath(tag, ".result"), WAIT_RESULT_MS + 4000));
    auto kv = ParseKv(TagPath(tag, ".result"));
    StopHelper(pid);

    EXPECT_EQ(0, KvGetInt(kv, "reclaimed", -1));
    EXPECT_EQ(1, KvGetInt(kv, "usable", 0));
}
} // namespace

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--capi-post-reclaim") == 0) {
            return HelperPostReclaimCapi(true);
        }
        if (strcmp(argv[i], "--capi-nosub") == 0) {
            return HelperPostReclaimCapi(false);
        }
        if (strcmp(argv[i], "--capi-destroy-in-cb") == 0) {
            return HelperDestroyInCallbackCapi();
        }
        if (strcmp(argv[i], "--capi-ordering") == 0) {
            return HelperOrderingCapi();
        }
    }
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
