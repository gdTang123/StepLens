#include "app/OpenedMainPathWire.h"
#include "core/CancelToken.h"
#include "core/ProgressSink.h"
#include "io/ILoader.h"
#include "model/DocumentModel.h"
#include "model/DocumentRelease.h"
#include "slm/common/Checksum.h"
#include "slm/ui/OpenedDocumentShape.h"
#include "slm/workflow/MainDataFlow.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <STEPControl_Writer.hxx>

#include <chrono>
#include <filesystem>
#include <gtest/gtest.h>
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

} // namespace

// 契约第 7.1：产品 opened 薄接线（默认不注入过程目录）须自动解析双 BREP 并保留切片主标签。
TEST(SlmOpenedProductMainPathWire, OpenedShapeRunsMainPathAutoResolvesMidDir) {
    const auto dir = tempDir();
    const auto original = dir / "product-wire-ok.step";
    ASSERT_TRUE(writeBoxStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);

    const auto outcome =
        steplens::app::runOpenedMainPathAfterShapeReady(*model, std::nullopt, original, "step");
    ASSERT_FALSE(outcome.skippedNoPlacedShape);
    ASSERT_TRUE(outcome.configured);
    ASSERT_TRUE(outcome.ran);
    ASSERT_TRUE(outcome.ok) << outcome.trace;
    EXPECT_TRUE(outcome.mayExport);
    EXPECT_TRUE(outcome.midBrepReloadedCompensation);
    EXPECT_FALSE(outcome.uniformScaleEnteredDelivery);
    EXPECT_FALSE(outcome.midProcessDirectory.empty());

    const auto partBrep = outcome.midProcessDirectory / "mid-part-process.brep";
    const auto compBrep = outcome.midProcessDirectory / "mid-compensation-solid.brep";
    EXPECT_TRUE(std::filesystem::is_regular_file(partBrep));
    EXPECT_TRUE(std::filesystem::is_regular_file(compBrep));
    EXPECT_NE(partBrep.lexically_normal(), compBrep.lexically_normal());

    EXPECT_NE(outcome.trace.find("mid-brep-process-dir-auto-resolved"), std::string::npos);
    EXPECT_NE(outcome.trace.find("mid-brep-reloaded-compensation"), std::string::npos);
    EXPECT_NE(outcome.trace.find("slice-compensation-solid"), std::string::npos);
    EXPECT_NE(outcome.trace.find("opened-mainpath-wire-invoked"), std::string::npos);
    EXPECT_NE(outcome.trace.find("process-mid-brep-not-machine-ready"), std::string::npos);
    EXPECT_NE(outcome.trace.find("not-LOCK-ARCH-1-or-3-unconditional-close"), std::string::npos);

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

// 契约第 7.3：仅 AABB / 无形体拷贝不得当中段绿。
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
}

// 契约第 7.3：合成路径不得出现 opened 中段重载成功标记。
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
}

// 契约第 7.2：自动解析失败须 mayExport==false 且含 not-memory-only-second-pass-fallback。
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

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}
