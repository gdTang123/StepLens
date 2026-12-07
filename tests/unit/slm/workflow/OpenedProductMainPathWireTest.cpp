#include "app/OpenedMainPathWire.h"
#include "core/CancelToken.h"
#include "core/ProgressSink.h"
#include "io/ILoader.h"
#include "model/DocumentModel.h"
#include "model/DocumentRelease.h"
#include "slm/common/Checksum.h"
#include "slm/ui/OpenedDocumentShape.h"
#include "slm/workflow/MainDataFlow.h"
#include "slm/workflow/TaskPackDirResolve.h"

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
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-opened-product-wire";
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

std::string readText(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool hasSuccessfulFourTaskPackFiles(const std::filesystem::path& packDir) {
    const auto part = packDir / "part-compensated.stl";
    const auto support = packDir / "support.stl";
    const auto compensation = packDir / "compensation.stl";
    const auto manifest = packDir / "task-manifest.txt";
    if (!std::filesystem::is_regular_file(part) || !std::filesystem::is_regular_file(support) ||
        !std::filesystem::is_regular_file(compensation) || !std::filesystem::is_regular_file(manifest)) {
        return false;
    }
    return part.lexically_normal() != support.lexically_normal() &&
           part.lexically_normal() != compensation.lexically_normal() &&
           support.lexically_normal() != compensation.lexically_normal() &&
           manifest.lexically_normal() != part.lexically_normal();
}

bool pathContainsSegment(const std::filesystem::path& path, std::string_view segment) {
    for (const auto& part : path) {
        const auto u8 = part.u8string();
        const std::string asUtf8(reinterpret_cast<const char*>(u8.data()), u8.size());
        if (asUtf8 == segment) {
            return true;
        }
    }
    return false;
}

} // namespace

// 契约第 7.1 + 方案 N：默认不注入过程/任务包目录；中段双 BREP + 自动任务包四文件。
TEST(SlmOpenedProductMainPathWire, OpenedShapeRunsMainPathAutoResolvesMidDir) {
    const auto dir = tempDir();
    const auto original = dir / "product-wire-ok.step";
    ASSERT_TRUE(writeBoxStep(original));
    const auto bytesBefore = readText(original);
    auto model = loadDocument(original);
    ASSERT_TRUE(model);

    const auto outcome =
        steplens::app::runOpenedMainPathAfterShapeReady(*model, std::nullopt, original, "step");
    ASSERT_FALSE(outcome.skippedNoPlacedShape);
    ASSERT_TRUE(outcome.configured);
    ASSERT_TRUE(outcome.ran);
    ASSERT_TRUE(outcome.ok) << outcome.trace;
    EXPECT_TRUE(outcome.mayExport);
    EXPECT_TRUE(outcome.taskPackSaved) << outcome.trace;
    EXPECT_TRUE(outcome.midBrepReloadedCompensation);
    EXPECT_FALSE(outcome.uniformScaleEnteredDelivery);
    EXPECT_FALSE(outcome.midProcessDirectory.empty());
    EXPECT_FALSE(outcome.taskPackDirectory.empty());

    const auto partBrep = outcome.midProcessDirectory / "mid-part-process.brep";
    const auto compBrep = outcome.midProcessDirectory / "mid-compensation-solid.brep";
    EXPECT_TRUE(std::filesystem::is_regular_file(partBrep));
    EXPECT_TRUE(std::filesystem::is_regular_file(compBrep));
    EXPECT_NE(partBrep.lexically_normal(), compBrep.lexically_normal());

    EXPECT_TRUE(hasSuccessfulFourTaskPackFiles(outcome.taskPackDirectory));
    const std::string manifest = readText(outcome.taskPackDirectory / "task-manifest.txt");
    EXPECT_NE(manifest.find("not-machine-ready"), std::string::npos);
    EXPECT_NE(manifest.find("STL-for-BuildStar-geometry-exchange-only"), std::string::npos);

    EXPECT_TRUE(pathContainsSegment(outcome.midProcessDirectory, "mid-brep-process"));
    EXPECT_TRUE(pathContainsSegment(outcome.taskPackDirectory, "task-pack"));
    EXPECT_FALSE(pathContainsSegment(outcome.taskPackDirectory, "mid-brep-process"));
    EXPECT_NE(outcome.midProcessDirectory.lexically_normal(), outcome.taskPackDirectory.lexically_normal());

    EXPECT_NE(outcome.trace.find("mid-brep-process-dir-auto-resolved"), std::string::npos);
    EXPECT_NE(outcome.trace.find("mid-brep-reloaded-compensation"), std::string::npos);
    EXPECT_NE(outcome.trace.find("slice-compensation-solid"), std::string::npos);
    EXPECT_NE(outcome.trace.find("opened-mainpath-wire-invoked"), std::string::npos);
    EXPECT_NE(outcome.trace.find("process-mid-brep-not-machine-ready"), std::string::npos);
    EXPECT_NE(outcome.trace.find("not-LOCK-ARCH-1-or-3-unconditional-close"), std::string::npos);
    EXPECT_NE(outcome.trace.find("task-pack-dir-auto-resolved"), std::string::npos);
    EXPECT_NE(outcome.trace.find("task-pack-saved"), std::string::npos);
    EXPECT_EQ(outcome.trace.find("task-pack-dir-explicit"), std::string::npos);
    EXPECT_EQ(readText(original), bytesBefore);

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

// 方案 N：不得导出（超包络）→ 失败闭合，不得写成功四文件/原件。
TEST(SlmOpenedProductMainPathWire, MayExportFalseDoesNotSaveTaskPack) {
    const auto dir = tempDir();
    const auto original = dir / "product-wire-no-export.step";
    ASSERT_TRUE(writeBoxStep(original));
    const auto bytesBefore = readText(original);
    auto model = loadDocument(original);
    ASSERT_TRUE(model);

    steplens::app::OpenedMainPathWireOptions options;
    options.forceSecondPassEnvelopeOverflowForTest = true;
    const auto outcome =
        steplens::app::runOpenedMainPathAfterShapeReady(*model, std::nullopt, original, "step", options);
    ASSERT_FALSE(outcome.skippedNoPlacedShape);
    ASSERT_TRUE(outcome.configured);
    ASSERT_TRUE(outcome.ran);
    EXPECT_FALSE(outcome.ok);
    EXPECT_FALSE(outcome.mayExport);
    EXPECT_FALSE(outcome.taskPackSaved);
    EXPECT_TRUE(outcome.taskPackDirectory.empty());
    EXPECT_NE(outcome.trace.find("task-pack-not-saved-may-export-false"), std::string::npos);
    EXPECT_EQ(outcome.trace.find("task-pack-saved"), std::string::npos);
    EXPECT_EQ(outcome.trace.find("task-pack-dir-auto-resolved"), std::string::npos);
    EXPECT_EQ(readText(original), bytesBefore);

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

// 方案 N：任务包目录自动解析失败 → 失败闭合，不得静默成功，不得写原件。
TEST(SlmOpenedProductMainPathWire, TaskPackAutoResolveFailClosesNoSilentSuccess) {
    const auto dir = tempDir();
    const auto original = dir / "product-wire-pack-resolve-fail.step";
    ASSERT_TRUE(writeBoxStep(original));
    const auto bytesBefore = readText(original);
    auto model = loadDocument(original);
    ASSERT_TRUE(model);

    steplens::app::OpenedMainPathWireOptions options;
    options.forceTaskPackDirAutoResolveFailForTest = true;
    const auto outcome =
        steplens::app::runOpenedMainPathAfterShapeReady(*model, std::nullopt, original, "step", options);
    ASSERT_FALSE(outcome.skippedNoPlacedShape);
    ASSERT_TRUE(outcome.configured);
    ASSERT_TRUE(outcome.ran);
    ASSERT_TRUE(outcome.ok) << outcome.trace;
    EXPECT_TRUE(outcome.mayExport); // mayExport ≠ 已落盘
    EXPECT_FALSE(outcome.taskPackSaved);
    EXPECT_TRUE(outcome.taskPackDirectory.empty());
    EXPECT_NE(outcome.trace.find("task-pack-dir-auto-resolve-failed"), std::string::npos);
    EXPECT_NE(outcome.trace.find("task-pack-not-saved"), std::string::npos);
    EXPECT_EQ(outcome.trace.find("task-pack-saved"), std::string::npos);
    EXPECT_EQ(outcome.trace.find("task-pack-dir-auto-resolved"), std::string::npos);
    EXPECT_EQ(readText(original), bytesBefore);

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

// 方案 N：显式注入优先；不得冒充 auto-resolved；四文件仍写出。
TEST(SlmOpenedProductMainPathWire, ExplicitTaskPackDirPreferredHonestMarker) {
    const auto dir = tempDir();
    const auto original = dir / "product-wire-explicit-pack.step";
    const auto packDir = dir / "explicit-task-pack";
    std::filesystem::remove_all(packDir);
    ASSERT_TRUE(writeBoxStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);

    steplens::app::OpenedMainPathWireOptions options;
    options.taskPackDirectory = packDir;
    const auto outcome =
        steplens::app::runOpenedMainPathAfterShapeReady(*model, std::nullopt, original, "step", options);
    ASSERT_TRUE(outcome.ok) << outcome.trace;
    EXPECT_TRUE(outcome.mayExport);
    EXPECT_TRUE(outcome.taskPackSaved);
    EXPECT_EQ(outcome.taskPackDirectory.lexically_normal(), packDir.lexically_normal());
    EXPECT_TRUE(hasSuccessfulFourTaskPackFiles(packDir));
    EXPECT_NE(outcome.trace.find("task-pack-dir-explicit"), std::string::npos);
    EXPECT_NE(outcome.trace.find("task-pack-saved"), std::string::npos);
    EXPECT_EQ(outcome.trace.find("task-pack-dir-auto-resolved"), std::string::npos);
    EXPECT_FALSE(pathContainsSegment(outcome.midProcessDirectory, "task-pack"));

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

// 契约第 7.3：仅 AABB / 无形体拷贝不得当中段绿，也不得伪任务包成功。
TEST(SlmOpenedProductMainPathWire, AabbOnlyMustNotFakeMidPathGreen) {
    steplens::slm::workflow::OpenedAabbFlowConfig aabbOnly;
    aabbOnly.localBoxMm = steplens::slm::layout::LocalAabbMm{{0, 0, 0}, {10, 20, 30}};
    aabbOnly.pose = steplens::slm::layout::RigidPoseMm{};
    aabbOnly.partId = "opened-step";
    aabbOnly.sourcePath = "aabb-only-not-a-file.step";
    aabbOnly.openFormat = "step";
    aabbOnly.checksum = "aabb-only";
    // placedShapeMm 故意保持空：走既有 opened-without-placed-shape 闭门。
    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(aabbOnly));
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_FALSE(flow.midBrepReloadedCompensation());
    const std::string trace = flow.serializeTrace();
    EXPECT_EQ(trace.find("mid-brep-reloaded-compensation"), std::string::npos);
    EXPECT_EQ(trace.find("mid-brep-process-dir-auto-resolved"), std::string::npos);
    EXPECT_EQ(trace.find("slice-compensation-solid"), std::string::npos);
    EXPECT_EQ(trace.find("task-pack-saved"), std::string::npos);
}

// 契约第 7.3：合成路径不得出现 opened 中段重载成功标记 / 任务包自动保存标记。
TEST(SlmOpenedProductMainPathWire, SyntheticPathHasNoOpenedMidReloadSuccess) {
    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    ASSERT_TRUE(flow.runMainPath()) << flow.serializeTrace();
    EXPECT_TRUE(flow.mayExport());
    EXPECT_FALSE(flow.midBrepReloadedCompensation());
    EXPECT_FALSE(flow.uniformScaleEnteredDelivery());
    const std::string trace = flow.serializeTrace();
    EXPECT_EQ(trace.find("mid-brep-reloaded-compensation"), std::string::npos);
    EXPECT_EQ(trace.find("mid-brep-process-dir-auto-resolved"), std::string::npos);
    EXPECT_EQ(trace.find("opened-mainpath-wire-invoked"), std::string::npos);
    EXPECT_EQ(trace.find("task-pack-dir-auto-resolved"), std::string::npos);
    EXPECT_EQ(trace.find("task-pack-saved"), std::string::npos);
}

// 契约第 7.2：中段自动解析失败须 mayExport==false 且含 not-memory-only-second-pass-fallback。
TEST(SlmOpenedProductMainPathWire, AutoResolveFailClosesNoMemoryFallback) {
    const auto dir = tempDir();
    const auto original = dir / "product-wire-fail.step";
    ASSERT_TRUE(writeBoxStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());
    const auto checksum = steplens::slm::checksumFile(original);
    ASSERT_TRUE(checksum.has_value());

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted->aabb.localBoxMm;
    cfg.pose = extracted->aabb.suggestedPose;
    cfg.placedShapeMm = extracted->placedShapeMm;
    cfg.partId = extracted->aabb.partId;
    cfg.sourcePath = original;
    cfg.openFormat = "step";
    cfg.checksum = *checksum;
    // 空 midProcessDirectory + 强制自动解析失败（与产品默认不注入同构）。

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    flow.setForceMidBrepAutoResolveFailForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_FALSE(flow.midBrepReloadedCompensation());
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("mid-brep-process-dir-auto-resolve-failed"), std::string::npos);
    EXPECT_NE(trace.find("not-memory-only-second-pass-fallback"), std::string::npos);
    EXPECT_EQ(trace.find("slice-compensation-solid"), std::string::npos);
    EXPECT_EQ(trace.find("task-pack-saved"), std::string::npos);

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

// 方案 N 辅助：自动目录落在 task-pack，且与 mid-brep-process 互异。
TEST(SlmOpenedProductMainPathWire, TaskPackDirResolveDoesNotReuseMidBrepProcess) {
    const auto dir = tempDir();
    const auto original = dir / "resolve-pack-identity.step";
    ASSERT_TRUE(writeBoxStep(original));
    const auto checksum = steplens::slm::checksumFile(original);
    ASSERT_TRUE(checksum.has_value());

    const auto resolved = steplens::slm::workflow::resolveTaskPackDirectory({}, original, *checksum,
                                                                            "opened-step", "step", false);
    ASSERT_TRUE(resolved.ok);
    EXPECT_TRUE(resolved.autoResolved);
    EXPECT_FALSE(resolved.usedExplicit);
    EXPECT_TRUE(pathContainsSegment(resolved.directory, "task-pack"));
    EXPECT_FALSE(pathContainsSegment(resolved.directory, "mid-brep-process"));

    const auto forced = steplens::slm::workflow::resolveTaskPackDirectory({}, original, *checksum,
                                                                          "opened-step", "step", true);
    EXPECT_FALSE(forced.ok);
    EXPECT_EQ(forced.failMarker, "task-pack-dir-auto-resolve-failed");
}
