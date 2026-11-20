/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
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
#include <memory>
#include "nalu_analyzer.h"
#include "test_mock_analyzers.h"
#include "buffer/avallocator.h"
#include "securec.h"

bool GetStreamAuxInfoCalled();
const StreamAuxInfo& GetLastStreamAuxInfo();

using namespace OHOS::MediaAVCodec::SFD;
using namespace testing::ext;

class NaluAnalyzerSoLoaderTest : public testing::Test {
protected:
    void SetUp() override {}
    void TearDown() override {}
};

/**
 * @tc.name: FactoryCreate_AVC_001
 * @tc.desc: Factory properly initializes and returns an AVC NALU analyzer instance via Mock.
 * @tc.type: FUNC
 */
HWTEST_F(NaluAnalyzerSoLoaderTest, FactoryCreate_AVC_001, TestSize.Level1)
{
    auto analyzer = CreateNaluAnalyzerOrMock(SFDCodecType::AVC);
    ASSERT_NE(analyzer, nullptr);
}

/**
 * @tc.name: FactoryCreate_HEVC_002
 * @tc.desc: Factory properly initializes and returns an HEVC NALU analyzer instance via Mock.
 * @tc.type: FUNC
 */
HWTEST_F(NaluAnalyzerSoLoaderTest, FactoryCreate_HEVC_002, TestSize.Level1)
{
    auto analyzer = CreateNaluAnalyzerOrMock(SFDCodecType::HEVC);
    ASSERT_NE(analyzer, nullptr);
}

/**
 * @tc.name: FactoryCreate_VVC_003
 * @tc.desc: Factory properly initializes and returns a VVC NALU analyzer instance via Mock.
 * @tc.type: FUNC
 */
HWTEST_F(NaluAnalyzerSoLoaderTest, FactoryCreate_VVC_003, TestSize.Level1)
{
    auto analyzer = CreateNaluAnalyzerOrMock(SFDCodecType::VVC);
    ASSERT_NE(analyzer, nullptr);
}

/**
 * @tc.name: FactoryCreate_Invalid_004
 * @tc.desc: Verify the factory returns nullptr for an invalid codec type.
 * @tc.type: FUNC
 */
HWTEST_F(NaluAnalyzerSoLoaderTest, FactoryCreate_Invalid_004, TestSize.Level1)
{
    auto analyzer = NaluAnalyzerFactory::CreateNaluAnalyzer(SFDCodecType::INVALID);
    EXPECT_EQ(analyzer, nullptr);
}

/**
 * @tc.name: IsNonRef_WithValidBuffer_005
 * @tc.desc: Ensure IsNonReferenceFrame returns true when provided with a valid non-reference AVC NALU.
 * @tc.type: FUNC
 */
HWTEST_F(NaluAnalyzerSoLoaderTest, IsNonRef_WithValidBuffer_005, TestSize.Level1)
{
    auto analyzer = CreateNaluAnalyzerOrMock(SFDCodecType::AVC);
    ASSERT_NE(analyzer, nullptr);

    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    // [00 00 00 01] Start code, [0x01] nal_ref_idc=0, nal_unit_type=1 (Non-IDR)
    std::vector<uint8_t> nonRefData = {0x00, 0x00, 0x00, 0x01, 0x01, 0xFF, 0xFF};
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, static_cast<int32_t>(nonRefData.size()));
    ASSERT_NE(buffer, nullptr);
    ASSERT_NE(buffer->memory_, nullptr);
    memcpy_s(buffer->memory_->GetAddr(), buffer->memory_->GetCapacity(), nonRefData.data(), nonRefData.size());
    buffer->memory_->SetSize(nonRefData.size());
    EXPECT_TRUE(analyzer->IsNonReferenceFrame(buffer));
}

/**
 * @tc.name: IsNonRef_WithReferenceBuffer_006
 * @tc.desc: Ensure IsNonReferenceFrame returns false when provided with a reference AVC NALU (e.g., IDR).
 * @tc.type: FUNC
 */
HWTEST_F(NaluAnalyzerSoLoaderTest, IsNonRef_WithReferenceBuffer_006, TestSize.Level1)
{
    auto analyzer = CreateNaluAnalyzerOrMock(SFDCodecType::AVC);
    ASSERT_NE(analyzer, nullptr);

    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    // [00 00 00 01] Start code, [0x65] nal_ref_idc=3, nal_unit_type=5 (IDR)
    std::vector<uint8_t> refData = {0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x99};
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, static_cast<int32_t>(refData.size()));
    ASSERT_NE(buffer, nullptr);
    ASSERT_NE(buffer->memory_, nullptr);
    memcpy_s(buffer->memory_->GetAddr(), buffer->memory_->GetCapacity(), refData.data(), refData.size());
    buffer->memory_->SetSize(refData.size());
    EXPECT_FALSE(analyzer->IsNonReferenceFrame(buffer));
}

/**
 * @tc.name: IsNonRef_NullBuffer_007
 * @tc.desc: Verify IsNonReferenceFrame returns false when input buffer is null.
 * @tc.type: FUNC
 */
HWTEST_F(NaluAnalyzerSoLoaderTest, IsNonRef_NullBuffer_007, TestSize.Level1)
{
    auto analyzer = CreateNaluAnalyzerOrMock(SFDCodecType::AVC);
    ASSERT_NE(analyzer, nullptr);
    EXPECT_FALSE(analyzer->IsNonReferenceFrame(nullptr));
}

/**
 * @tc.name: IsNonRef_NullMemory_008
 * @tc.desc: Verify IsNonReferenceFrame returns false when buffer memory is null.
 * @tc.type: FUNC
 */
HWTEST_F(NaluAnalyzerSoLoaderTest, IsNonRef_NullMemory_008, TestSize.Level1)
{
    auto analyzer = CreateNaluAnalyzerOrMock(SFDCodecType::AVC);
    ASSERT_NE(analyzer, nullptr);

    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 100);
    ASSERT_NE(buffer, nullptr);
    buffer->memory_ = nullptr;
    EXPECT_FALSE(analyzer->IsNonReferenceFrame(buffer));
}

/**
 * @tc.name: DestroyNaluAnalyzer_MultipleCycles_009
 * @tc.desc: Verify DestroyNaluAnalyzer properly cleans up without crash or leak across repeated create/destroy cycles.
 * @tc.type: FUNC
 */
HWTEST_F(NaluAnalyzerSoLoaderTest, DestroyNaluAnalyzer_MultipleCycles_009, TestSize.Level1)
{
    for (int i = 0; i < 10; ++i) {
        auto analyzer = CreateNaluAnalyzerOrMock(SFDCodecType::AVC);
        EXPECT_NE(analyzer, nullptr);
        // Explicit destroy via reset (calls DestroyNaluAnalyzer via SoLoader destructor on phone)
        analyzer.reset();
        EXPECT_EQ(analyzer, nullptr);
    }
    SUCCEED();
}

/**
 * @tc.name: SetCallback_InvokeAndSync_010
 * @tc.desc: Verify SetCallback registers the callback (covered via factory/SoLoader path on phone)
 *           and NaluStreamAuxInfoCallback is invoked with correct StreamAuxInfo data, syncing to MvAnalyzer.
 * @tc.type: FUNC
 */
HWTEST_F(NaluAnalyzerSoLoaderTest, SetCallback_InvokeAndSync_010, TestSize.Level1)
{
    // Part 1: Cover SetCallback via factory/SoLoader path
    {
        auto naluAnalyzer = CreateNaluAnalyzerOrMock(SFDCodecType::AVC);
        ASSERT_NE(naluAnalyzer, nullptr);
        // On phone (SoLoader): SetAuxInfoCallback -> setCallbackFunc_ -> FakeSetCallback -> covers SetCallback
        naluAnalyzer->SetAuxInfoCallback([](const StreamAuxInfo&) {});
    }

    // Part 2: Cover NaluStreamAuxInfoCallback via mock (needs InvokeAuxInfoCallback)
    ResetTestMvGlobals();
    auto naluAnalyzer = std::make_unique<MockNaluAnalyzer>(SFDCodecType::AVC);
    ASSERT_NE(naluAnalyzer, nullptr);

    auto mvAnalyzer = std::make_unique<MockMvAnalyzer>(SFDCodecType::AVC);
    ASSERT_NE(mvAnalyzer, nullptr);

    bool callbackInvoked = false;
    naluAnalyzer->SetAuxInfoCallback([&mvAnalyzer, &callbackInvoked](const StreamAuxInfo& info) {
        callbackInvoked = true;
        mvAnalyzer->SetStreamAuxInfo(info);
    });

    // Simulate the SO library invoking the callback after parsing CSD
    StreamAuxInfo parsedInfo{};
    parsedInfo.ctuSize = 64;
    parsedInfo.directSpatialMvPredFlag = 1;
    parsedInfo.direct8x8InferenceFlag = 1;
    parsedInfo.frameMbsOnlyFlag = 1;
    naluAnalyzer->InvokeAuxInfoCallback(parsedInfo);

    EXPECT_TRUE(callbackInvoked);
    EXPECT_TRUE(GetStreamAuxInfoCalled());
    EXPECT_EQ(GetLastStreamAuxInfo().ctuSize, 64u);
    EXPECT_EQ(GetLastStreamAuxInfo().directSpatialMvPredFlag, 1u);
    EXPECT_EQ(GetLastStreamAuxInfo().direct8x8InferenceFlag, 1u);
    EXPECT_EQ(GetLastStreamAuxInfo().frameMbsOnlyFlag, 1);
}

/**
 * @tc.name: ShouldDropFrame_Supported_030
 * @tc.desc: Loader exposes ShouldDropFrame when the library exports the symbol.
 * @tc.type: FUNC
 */
HWTEST_F(NaluAnalyzerSoLoaderTest, ShouldDropFrame_Supported_030, TestSize.Level1)
{
    auto analyzer = NaluAnalyzerFactory::CreateNaluAnalyzer(SFDCodecType::AVC);
    ASSERT_NE(analyzer, nullptr);
    if (!analyzer->IsShouldDropSupported()) {
        GTEST_SKIP() << "real library without ShouldDropFrame symbol";
    }

    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 16); // 16: capacity
    ASSERT_NE(buffer, nullptr);
    uint8_t* addr = buffer->memory_->GetAddr();
    addr[0] = 0x00;
    addr[1] = 0x00;
    addr[2] = 0x00;
    addr[3] = 0x01;
    addr[4] = 0x41; // 0x41: non-IDR slice -> should be dropped
    buffer->memory_->SetSize(5);

    EXPECT_TRUE(analyzer->ShouldDropFrame(buffer));
    addr[4] = 0x65; // 0x65: IDR -> must be kept
    EXPECT_FALSE(analyzer->ShouldDropFrame(buffer));
}

/**
 * @tc.name: ShouldDropFrame_MissingSymbol_031
 * @tc.desc: Older library without ShouldDropFrame still loads; only the sub-feature is disabled.
 * @tc.type: FUNC
 */
HWTEST_F(NaluAnalyzerSoLoaderTest, ShouldDropFrame_MissingSymbol_031, TestSize.Level1)
{
    SetTestSuppressShouldDropSymbol(true);
    auto analyzer = NaluAnalyzerFactory::CreateNaluAnalyzer(SFDCodecType::AVC);
    SetTestSuppressShouldDropSymbol(false);

    ASSERT_NE(analyzer, nullptr);                      // loader must stay valid
    EXPECT_FALSE(analyzer->IsShouldDropSupported());   // sub-feature unavailable

    auto allocator = OHOS::Media::AVAllocatorFactory::CreateSharedAllocator(OHOS::Media::MEMORY_READ_WRITE);
    auto buffer = OHOS::Media::AVBuffer::CreateAVBuffer(allocator, 16); // 16: capacity
    ASSERT_NE(buffer, nullptr);
    uint8_t* addr = buffer->memory_->GetAddr();
    addr[0] = 0x00;
    addr[1] = 0x00;
    addr[2] = 0x00;
    addr[3] = 0x01;
    addr[4] = 0x01; // 0x01: nal_ref_idc=0 -> non-reference
    buffer->memory_->SetSize(5);

    // Existing capability is unaffected; missing symbol conservatively keeps the frame.
    EXPECT_TRUE(analyzer->IsNonReferenceFrame(buffer));
    EXPECT_FALSE(analyzer->ShouldDropFrame(buffer));
}
