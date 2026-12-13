#include "core/CancelToken.h"
#include "core/ProgressSink.h"
#include "io/ILoader.h"
#include "model/DocumentModel.h"
#include "model/DocumentRelease.h"
#include "slm/common/Checksum.h"
#include "slm/common/TaskSession.h"
#include "slm/ui/OpenedDocumentShape.h"
#include "slm/workflow/MainDataFlow.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <STEPControl_Writer.hxx>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace {

std::string pathUtf8(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

bool writeBoxStep(const std::filesystem::path& path) {
    STEPControl_Writer writer;
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape();
    if (writer.Transfer(box, STEPControl_AsIs) != IFSelect_RetDone) {
        return false;
    }
    return writer.Write(pathUtf8(path).c_str()) == IFSelect_RetDone;
}

std::filesystem::path tempDir() {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-mid-brep-flow";
    std::filesystem::create_directories(dir);
    return dir;
}

std::shared_ptr<const steplens::model::DocumentModel> loadDocument(const std::filesystem::path& path) {
    steplens::ProgressSink sink;
    sink.reset(static_cast<std::uint64_t>(std::filesystem::file_size(path)));
    auto loader = steplens::io::makeLoader(path);
    if (!loader) {
        return nullptr;
    }
    auto loaded = loader->load(path, {}, sink, steplens::CancelToken{});
    if (!loaded.ok()) {
        return nullptr;
    }
    auto built =
        steplens::model::DocumentModel::build(std::move(loaded.value()), sink, steplens::CancelToken{});
    if (!built.ok()) {
        return nullptr;
    }
    return built.value();
}

std::vector<std::uint8_t> readBytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

steplens::slm::workflow::OpenedAabbFlowConfig
makeOpenedCfg(const steplens::slm::ui::OpenedDocumentShapeResult& extracted,
              const std::filesystem::path& original, const std::filesystem::path& midDir,
              const std::string& checksum) {
    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted.aabb.localBoxMm;
    cfg.pose = extracted.aabb.suggestedPose;
    cfg.placedShapeMm = extracted.placedShapeMm;
    cfg.partId = extracted.aabb.partId;
    cfg.sourcePath = original;
    cfg.openFormat = "step";
    cfg.checksum = checksum;
    cfg.rotationLimitNote = extracted.aabb.rotationLimitNote;
    cfg.midProcessDirectory = midDir;
    return cfg;
}

bool traceHasOpenedSecondPassOrSliceSuccess(const steplens::slm::workflow::MainDataFlow& flow) {
    for (const auto& r : flow.records()) {
        if (!r.ok) {
            continue;
        }
        if (r.stage == steplens::slm::workflow::FlowStage::SecondLayoutSupportCheck &&
            r.note.find("compensation-solid-contact") != std::string::npos) {
            return true;
        }
        if (r.stage == steplens::slm::workflow::FlowStage::SlicePreview &&
            r.note.find("slice-compensation-solid") != std::string::npos) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST(SlmMidBrepMainDataFlow, OpenedWritesDistinctMidBrepsAndReloadsDriver) {
    const auto dir = tempDir();
    const auto original = dir / "mid-ok.step";
    const auto midDir = dir / "mid-ok-process";
    const auto packDir = dir / "pack-mid-ok";
    std::filesystem::remove_all(midDir);
    std::filesystem::remove_all(packDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeBoxStep(original));
    const auto checksumBefore = steplens::slm::checksumFile(original);
    ASSERT_TRUE(checksumBefore.has_value());

    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(makeOpenedCfg(*extracted, original, midDir, *checksumBefore));
    ASSERT_TRUE(flow.runMainPath()) << flow.serializeTrace();
    EXPECT_TRUE(flow.mayExport());
    EXPECT_TRUE(flow.midBrepReloadedCompensation());
    EXPECT_TRUE(flow.hasCompensationSolidMemoryCopyMm());
    EXPECT_FALSE(flow.uniformScaleEnteredDelivery());

    const auto partBrep = midDir / "mid-part-process.brep";
    const auto compBrep = midDir / "mid-compensation-solid.brep";
    EXPECT_TRUE(std::filesystem::is_regular_file(partBrep));
    EXPECT_TRUE(std::filesystem::is_regular_file(compBrep));
    EXPECT_NE(partBrep.lexically_normal(), compBrep.lexically_normal());

    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("mid-brep-reloaded-compensation"), std::string::npos);
    EXPECT_NE(trace.find("slice-compensation-solid"), std::string::npos);
    EXPECT_NE(trace.find("mid_brep_reloaded_compensation=1"), std::string::npos);

    bool midOk = false;
    bool sliceOk = false;
    for (const auto& r : flow.records()) {
        if (r.stage == steplens::slm::workflow::FlowStage::MidCompensationBrep && r.ok) {
            midOk = true;
            EXPECT_NE(r.note.find("mid-brep-reloaded-compensation"), std::string::npos);
            EXPECT_NE(r.note.find("process-mid-brep-not-machine-ready"), std::string::npos);
        }
        if (r.stage == steplens::slm::workflow::FlowStage::SlicePreview && r.ok) {
            sliceOk = true;
            EXPECT_NE(r.note.find("slice-compensation-solid"), std::string::npos);
            EXPECT_NE(r.note.find("mid-brep-reloaded-compensation"), std::string::npos);
        }
    }
    EXPECT_TRUE(midOk);
    EXPECT_TRUE(sliceOk);

    ASSERT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "part-compensated.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "compensation.stl"));
    EXPECT_NE((packDir / "part-compensated.stl").lexically_normal(),
              (packDir / "compensation.stl").lexically_normal());

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmMidBrepMainDataFlow, ForcedWriteFailClosesNoMemoryFallback) {
    const auto dir = tempDir();
    const auto original = dir / "mid-write-fail.step";
    const auto midDir = dir / "mid-write-fail-process";
    const auto packDir = dir / "pack-mid-write-fail";
    std::filesystem::remove_all(midDir);
    std::filesystem::remove_all(packDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeBoxStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(makeOpenedCfg(*extracted, original, midDir, session->original().checksum));
    flow.setForceMidBrepWriteFailForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_FALSE(flow.midBrepReloadedCompensation());
    EXPECT_FALSE(traceHasOpenedSecondPassOrSliceSuccess(flow));
    EXPECT_NE(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(packDir / "part-compensated.stl"));
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("mid-brep-write-forced-fail"), std::string::npos);
    EXPECT_NE(trace.find("not-memory-only-second-pass-fallback"), std::string::npos);
    EXPECT_EQ(trace.find("slice-compensation-solid"), std::string::npos);
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmMidBrepMainDataFlow, ForcedReloadFailClosesNoMemoryFallback) {
    const auto dir = tempDir();
    const auto original = dir / "mid-reload-fail.step";
    const auto midDir = dir / "mid-reload-fail-process";
    const auto packDir = dir / "pack-mid-reload-fail";
    std::filesystem::remove_all(midDir);
    std::filesystem::remove_all(packDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeBoxStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(makeOpenedCfg(*extracted, original, midDir, session->original().checksum));
    flow.setForceMidBrepReloadFailForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_TRUE(flow.hasCompensationSolidMemoryCopyMm());
    EXPECT_FALSE(flow.hasCompensationSolidMm());
    EXPECT_FALSE(traceHasOpenedSecondPassOrSliceSuccess(flow));
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("mid-brep-reload-forced-fail"), std::string::npos);
    EXPECT_NE(trace.find("not-memory-only-second-pass-fallback"), std::string::npos);
    EXPECT_EQ(trace.find("slice-compensation-solid"), std::string::npos);
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmMidBrepMainDataFlow, ForcedNonSolidReloadCloses) {
    const auto dir = tempDir();
    const auto original = dir / "mid-nonsolid.step";
    const auto midDir = dir / "mid-nonsolid-process";
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeBoxStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(makeOpenedCfg(*extracted, original, midDir, "nonsolid"));
    flow.setForceMidBrepReloadNonSolidForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("mid-brep-reloaded-not-solid"), std::string::npos);
    EXPECT_NE(trace.find("not-memory-only-second-pass-fallback"), std::string::npos);
    EXPECT_FALSE(traceHasOpenedSecondPassOrSliceSuccess(flow));
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmMidBrepMainDataFlow, CorruptCompensationFileBeforeReloadCloses) {
    const auto dir = tempDir();
    const auto original = dir / "mid-corrupt.step";
    const auto midDir = dir / "mid-corrupt-process";
    const auto packDir = dir / "pack-mid-corrupt";
    std::filesystem::remove_all(midDir);
    std::filesystem::remove_all(packDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeBoxStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(makeOpenedCfg(*extracted, original, midDir, session->original().checksum));
    flow.setForceMidBrepCorruptFileBeforeReloadForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_NE(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("mid-brep-reload-failed-or-empty"), std::string::npos);
    EXPECT_NE(trace.find("not-memory-only-second-pass-fallback"), std::string::npos);
    EXPECT_FALSE(traceHasOpenedSecondPassOrSliceSuccess(flow));
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmMidBrepMainDataFlow, SameRolePathsRejectNoExport) {
    const auto dir = tempDir();
    const auto original = dir / "mid-same-path.step";
    const auto midDir = dir / "mid-same-path-process";
    const auto packDir = dir / "pack-mid-same-path";
    std::filesystem::remove_all(midDir);
    std::filesystem::remove_all(packDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeBoxStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(makeOpenedCfg(*extracted, original, midDir, session->original().checksum));
    flow.setForceMidBrepSameRolePathsForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_NE(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("mid-brep-same-role-path-reject"), std::string::npos);
    EXPECT_NE(trace.find("not-memory-only-second-pass-fallback"), std::string::npos);
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmMidBrepMainDataFlow, WriteOriginalPathRejectedChecksumUnchanged) {
    const auto dir = tempDir();
    const auto original = dir / "mid-orig-path.step";
    const auto midDir = dir / "mid-orig-path-process";
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeBoxStep(original));
    const auto bytesBefore = readBytes(original);
    const auto checksumBefore = steplens::slm::checksumFile(original);
    ASSERT_TRUE(checksumBefore.has_value());
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(makeOpenedCfg(*extracted, original, midDir, *checksumBefore));
    flow.setForceMidBrepWriteOriginalPathForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_EQ(readBytes(original), bytesBefore);
    EXPECT_EQ(steplens::slm::checksumFile(original), checksumBefore);
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("mid-brep-target-is-original-path"), std::string::npos);
    EXPECT_NE(trace.find("not-memory-only-second-pass-fallback"), std::string::npos);
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmMidBrepMainDataFlow, SyntheticPathHasNoOpenedMidReloadMark) {
    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_FALSE(flow.midBrepReloadedCompensation());
    const std::string trace = flow.serializeTrace();
    EXPECT_EQ(trace.find("mid-brep-reloaded-compensation"), std::string::npos);
    EXPECT_EQ(trace.find("mid_brep_reloaded_compensation=1"), std::string::npos);
    EXPECT_NE(trace.find("not-opened-compensation-solid-slice"), std::string::npos);
    EXPECT_FALSE(flow.uniformScaleEnteredDelivery());
}

TEST(SlmMidBrepMainDataFlow, OpenedAutoResolvesProcessDirWithoutInjection) {
    // 方案 L：不设 midProcessDirectory、不调用 setMidProcessDirectory，仍须自动解析并走完 K。
    const auto dir = tempDir();
    const auto original = dir / "mid-auto-dir.step";
    const auto packDir = dir / "pack-mid-auto-dir";
    std::filesystem::remove_all(packDir);
    ASSERT_TRUE(writeBoxStep(original));
    const auto checksumBefore = steplens::slm::checksumFile(original);
    ASSERT_TRUE(checksumBefore.has_value());

    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted->aabb.localBoxMm;
    cfg.pose = extracted->aabb.suggestedPose;
    cfg.placedShapeMm = extracted->placedShapeMm;
    cfg.partId = "opened-step";
    cfg.sourcePath = original;
    cfg.openFormat = "step";
    cfg.checksum = *checksumBefore;
    // 故意不注入 midProcessDirectory，也不调用 setMidProcessDirectory。

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    ASSERT_TRUE(flow.runMainPath()) << flow.serializeTrace();
    EXPECT_TRUE(flow.mayExport());
    EXPECT_TRUE(flow.midBrepReloadedCompensation());
    EXPECT_FALSE(flow.uniformScaleEnteredDelivery());
    EXPECT_FALSE(flow.midProcessDirectory().empty());

    const auto partBrep = flow.midProcessDirectory() / "mid-part-process.brep";
    const auto compBrep = flow.midProcessDirectory() / "mid-compensation-solid.brep";
    EXPECT_TRUE(std::filesystem::is_regular_file(partBrep));
    EXPECT_TRUE(std::filesystem::is_regular_file(compBrep));
    EXPECT_NE(partBrep.lexically_normal(), compBrep.lexically_normal());
    EXPECT_NE(flow.midProcessDirectory().u8string().find(u8"mid-brep-process"), std::u8string::npos);

    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("mid-brep-process-dir-auto-resolved"), std::string::npos);
    EXPECT_NE(trace.find("mid-brep-reloaded-compensation"), std::string::npos);
    EXPECT_NE(trace.find("slice-compensation-solid"), std::string::npos);
    EXPECT_EQ(trace.find("mid-brep-process-dir-missing"), std::string::npos);

    ASSERT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmMidBrepMainDataFlow, ForcedAutoResolveFailClosesNoMemoryFallback) {
    const auto dir = tempDir();
    const auto original = dir / "mid-auto-fail.step";
    const auto packDir = dir / "pack-mid-auto-fail";
    std::filesystem::remove_all(packDir);
    ASSERT_TRUE(writeBoxStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted->aabb.localBoxMm;
    cfg.pose = extracted->aabb.suggestedPose;
    cfg.placedShapeMm = extracted->placedShapeMm;
    cfg.partId = "opened-step";
    cfg.sourcePath = original;
    cfg.openFormat = "step";
    cfg.checksum = session->original().checksum;
    // 空目录 + 强制自动解析失败。

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    flow.setForceMidBrepAutoResolveFailForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_FALSE(flow.midBrepReloadedCompensation());
    EXPECT_FALSE(traceHasOpenedSecondPassOrSliceSuccess(flow));
    EXPECT_NE(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("mid-brep-process-dir-auto-resolve-failed"), std::string::npos);
    EXPECT_NE(trace.find("not-memory-only-second-pass-fallback"), std::string::npos);
    EXPECT_EQ(trace.find("slice-compensation-solid"), std::string::npos);
    EXPECT_EQ(trace.find("mid-brep-reloaded-compensation"), std::string::npos);
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmMidBrepMainDataFlow, ExplicitInjectionSkipsAutoResolvedMarker) {
    // 显式合法目录：与方案 K 一致，不强制出现 auto-resolved 字样。
    const auto dir = tempDir();
    const auto original = dir / "mid-explicit.step";
    const auto midDir = dir / "mid-explicit-process";
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeBoxStep(original));
    const auto checksumBefore = steplens::slm::checksumFile(original);
    ASSERT_TRUE(checksumBefore.has_value());
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(makeOpenedCfg(*extracted, original, midDir, *checksumBefore));
    ASSERT_TRUE(flow.runMainPath()) << flow.serializeTrace();
    EXPECT_TRUE(flow.mayExport());
    EXPECT_TRUE(flow.midBrepReloadedCompensation());
    const auto partBrep = midDir / "mid-part-process.brep";
    const auto compBrep = midDir / "mid-compensation-solid.brep";
    EXPECT_TRUE(std::filesystem::is_regular_file(partBrep));
    EXPECT_TRUE(std::filesystem::is_regular_file(compBrep));
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("mid-brep-reloaded-compensation"), std::string::npos);
    EXPECT_NE(trace.find("slice-compensation-solid"), std::string::npos);
    EXPECT_EQ(trace.find("mid-brep-process-dir-auto-resolved"), std::string::npos);
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}
