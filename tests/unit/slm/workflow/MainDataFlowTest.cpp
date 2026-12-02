#include "slm/common/TaskSession.h"
#include "slm/workflow/MainDataFlow.h"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>

namespace {

std::filesystem::path tempDir() {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-workflow";
    std::filesystem::create_directories(dir);
    return dir;
}

} // namespace

TEST(SlmMainDataFlow, SuccessfulTwoPassPathWritesTaskPackAndKeepsReleaseSeparate) {
    const auto dir = tempDir();
    const auto original = dir / "customer-workflow.step";
    const auto packDir = dir / "pack-ok";
    std::filesystem::remove_all(packDir);
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "WORKFLOW-ORIGINAL-V1";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    const auto checksum = session->original().checksum;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_TRUE(flow.mayExport());
    EXPECT_TRUE(flow.releaseWasSeparateStep());
    EXPECT_FALSE(flow.uniformScaleEnteredDelivery());
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::DeformRelease, true));
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::CompensationInvert, true));
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::TaskPackReady, true));

    const auto saved = flow.saveTaskPackDirectory(*session, packDir);
    EXPECT_EQ(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "part-compensated.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "support.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "compensation.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "task-manifest.txt"));
    EXPECT_TRUE(session->originalUnchanged());
    EXPECT_EQ(session->original().checksum, checksum);
}

TEST(SlmMainDataFlow, SecondPassEnvelopeFailureDoesNotExport) {
    const auto dir = tempDir();
    const auto blocked = dir / "pack-second-envelope-fail";
    std::filesystem::remove_all(blocked);
    {
        std::ofstream out(dir / "orig-env.step", std::ios::binary | std::ios::trunc);
        out << "WF-ENV";
    }
    auto session = steplens::slm::TaskSession::openOriginal(dir / "orig-env.step", "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    flow.setSecondPassEnvelopeOverflowForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::SecondLayoutSupportCheck, false));
    const auto saved = flow.saveTaskPackDirectory(*session, blocked);
    EXPECT_NE(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blocked / "part-compensated.stl"));
}

TEST(SlmMainDataFlow, SecondPassInterferenceFailureDoesNotExport) {
    const auto dir = tempDir();
    const auto blocked = dir / "pack-second-interference-fail";
    std::filesystem::remove_all(blocked);
    {
        std::ofstream out(dir / "orig-int.step", std::ios::binary | std::ios::trunc);
        out << "WF-INT";
    }
    auto session = steplens::slm::TaskSession::openOriginal(dir / "orig-int.step", "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    flow.setSecondPassInterferenceForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    const auto saved = flow.saveTaskPackDirectory(*session, blocked);
    EXPECT_NE(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blocked / "task-manifest.txt"));
}

TEST(SlmMainDataFlow, SliceFailureDoesNotExport) {
    const auto dir = tempDir();
    const auto blocked = dir / "pack-slice-fail";
    std::filesystem::remove_all(blocked);
    {
        std::ofstream out(dir / "orig-slice.step", std::ios::binary | std::ios::trunc);
        out << "WF-SLICE";
    }
    auto session = steplens::slm::TaskSession::openOriginal(dir / "orig-slice.step", "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    flow.setSliceEmptyLayerForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::SlicePreview, false));
    const auto saved = flow.saveTaskPackDirectory(*session, blocked);
    EXPECT_NE(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blocked / "support.stl"));
}

TEST(SlmMainDataFlow, SaveRejectsOriginalPathAndKeepsChecksum) {
    const auto dir = tempDir();
    const auto original = dir / "customer-keep.step";
    const auto packDir = dir / "pack-keep";
    std::filesystem::remove_all(packDir);
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "WORKFLOW-KEEP";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    const auto checksum = session->original().checksum;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_EQ(flow.saveTaskPackDirectory(*session, original).reason,
              steplens::slm::SaveRejectReason::TargetIsOriginalPath);
    EXPECT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(session->originalUnchanged());
    EXPECT_EQ(session->original().checksum, checksum);
}

TEST(SlmMainDataFlow, TraceMarksUnverifiedNonMachineReadyNonBuildFile) {
    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    ASSERT_TRUE(flow.runMainPath());
    const std::string text = flow.serializeTrace();
    EXPECT_NE(text.find("unverified"), std::string::npos);
    EXPECT_NE(text.find("not-machine-ready"), std::string::npos);
    EXPECT_NE(text.find("not-build-package"), std::string::npos);
    EXPECT_NE(text.find("not-FAR"), std::string::npos);
    EXPECT_NE(text.find("not-CLI"), std::string::npos);
    EXPECT_NE(text.find("not-SLC"), std::string::npos);
    EXPECT_NE(text.find("not-MakeStar-executable"), std::string::npos);
    EXPECT_NE(text.find("uniform_scale_in_delivery=0"), std::string::npos);
    EXPECT_NE(text.find("release_separate=1"), std::string::npos);
    EXPECT_NE(text.find("deform-release-separate"), std::string::npos);
}

TEST(SlmMainDataFlow, SecondPassEditableAdjustRecoversWithoutFullAutoRegen) {
    const auto dir = tempDir();
    const auto packDir = dir / "pack-adjust";
    std::filesystem::remove_all(packDir);
    {
        std::ofstream out(dir / "orig-adj.step", std::ios::binary | std::ios::trunc);
        out << "WF-ADJ";
    }
    auto session = steplens::slm::TaskSession::openOriginal(dir / "orig-adj.step", "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    flow.setSecondPassEnvelopeOverflowForTest(true);
    ASSERT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());

    // 可编程可编辑调整（非全自动重生成、非 GUI）后继续。
    ASSERT_TRUE(flow.applySecondPassEditableAdjust());
    ASSERT_TRUE(flow.continueAfterSecondPassOk());
    EXPECT_TRUE(flow.mayExport());
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::SecondEditableAdjust, true));
    const std::string text = flow.serializeTrace();
    EXPECT_NE(text.find("not-full-auto-regen"), std::string::npos);

    EXPECT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "part-compensated.stl"));
}
