#include "core/CancelToken.h"
#include "core/ProgressSink.h"
#include "io/ILoader.h"
#include "model/DocumentModel.h"
#include "model/DocumentRelease.h"
#include "slm/common/Checksum.h"
#include "slm/common/TaskSession.h"
#include "slm/geom/BuildEnvelope.h"
#include "slm/ui/OpenedDocumentShape.h"
#include "slm/workflow/MainDataFlow.h"

#include <BRepBndLib.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <Bnd_Box.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <STEPControl_Writer.hxx>
#include <TopoDS_Shape.hxx>

#include <algorithm>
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

std::filesystem::path tempDir() {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-gate-second-pass";
    std::filesystem::create_directories(dir);
    return dir;
}

bool writeShapeStep(const std::filesystem::path& path, const TopoDS_Shape& shape) {
    STEPControl_Writer writer;
    if (writer.Transfer(shape, STEPControl_AsIs) != IFSelect_RetDone) {
        return false;
    }
    return writer.Write(pathUtf8(path).c_str()) == IFSelect_RetDone;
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

void aabbOfShape(const TopoDS_Shape& shape, double* xmin, double* ymin, double* zmin, double* xmax,
                 double* ymax, double* zmax) {
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    box.SetGap(0.0);
    box.Get(*xmin, *ymin, *zmin, *xmax, *ymax, *zmax);
}

} // namespace

TEST(SlmGateSecondPass, MidXyOverflowBlockedWhileBottomWouldFit) {
    const auto dir = tempDir();
    const auto original = dir / "wide-mid.step";
    const auto packDir = dir / "pack-mid-overflow";
    const auto midDir = dir / "mid-wide-overflow";
    std::filesystem::remove_all(packDir);
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    // 形体 500×20×30：完整世界 AABB 必超 425；第一遍排版盒刻意只用 20×20（近底尺度）仍在缸内。
    ASSERT_TRUE(writeShapeStep(original, BRepPrimAPI_MakeBox(500.0, 20.0, 30.0).Shape()));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    steplens::slm::layout::RigidPoseMm pose;
    pose.translation = {10.0, 50.0, 5.0};
    pose.yawRadians = 0.0;
    auto placed = steplens::slm::ui::copyOpenedShapePlacedMm(*model, std::nullopt, pose);
    ASSERT_TRUE(placed.has_value());

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = steplens::slm::layout::makeBoxFromOrigin(20.0, 20.0, 30.0);
    cfg.pose = pose;
    cfg.placedShapeMm = *placed;
    cfg.partId = "opened-step";
    cfg.sourcePath = original;
    cfg.openFormat = "step";
    cfg.midProcessDirectory = midDir;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    if (flow.runMainPath()) {
        ADD_FAILURE() << "expected second-pass block\n" << flow.serializeTrace();
        FAIL();
    }
    EXPECT_FALSE(flow.mayExport());
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("second-pass-envelope-overflow"), std::string::npos) << trace;
    EXPECT_EQ(trace.find("second-pass-envelope-ok"), std::string::npos);

    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    EXPECT_NE(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(packDir / "part-compensated.stl"));
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmGateSecondPass, ZTopFullBlocksExport) {
    const auto dir = tempDir();
    const auto original = dir / "box-z.step";
    const auto midDir = dir / "mid-box-z";
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    // 真实几何：抬升后完整世界 AABB 的 max.z>420；第一遍故意只用矮盒过闸。
    // 不靠 setSecondPassEnvelopeOverflowForTest 注入。
    ASSERT_TRUE(writeShapeStep(original, BRepPrimAPI_MakeBox(10.0, 10.0, 430.0).Shape()));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    steplens::slm::layout::RigidPoseMm pose;
    pose.translation = {10.0, 10.0, 5.0};
    pose.yawRadians = 0.0;
    auto placed = steplens::slm::ui::copyOpenedShapePlacedMm(*model, std::nullopt, pose);
    ASSERT_TRUE(placed.has_value());

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = steplens::slm::layout::makeBoxFromOrigin(10.0, 10.0, 30.0);
    cfg.pose = pose;
    cfg.placedShapeMm = *placed;
    cfg.partId = "opened-step";
    cfg.sourcePath = original;
    cfg.openFormat = "step";
    cfg.midProcessDirectory = midDir;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    ASSERT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("second-pass-z-top-full"), std::string::npos) << trace;
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmGateSecondPass, LocalBoxFailClosedNoFirstPassFallback) {
    const auto dir = tempDir();
    const auto original = dir / "box-localfail.step";
    const auto packDir = dir / "pack-localfail";
    const auto midDir = dir / "mid-localfail";
    std::filesystem::remove_all(packDir);
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeShapeStep(original, BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape()));
    const auto bytesBefore = readBytes(original);
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted->aabb.localBoxMm;
    cfg.pose = extracted->aabb.suggestedPose;
    cfg.placedShapeMm = extracted->placedShapeMm;
    cfg.partId = "opened-step";
    cfg.sourcePath = original;
    cfg.openFormat = "step";
    cfg.midProcessDirectory = midDir;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    flow.setSecondPassLocalBoxFailForTest(true);
    ASSERT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("second-pass-local-box-failed"), std::string::npos);
    EXPECT_NE(trace.find("not-first-pass-localbox-fallback"), std::string::npos);

    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    EXPECT_NE(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_EQ(readBytes(original), bytesBefore);
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmGateSecondPass, OpenedSuccessKeepsCompensationSolidMarkers) {
    const auto dir = tempDir();
    const auto original = dir / "box-ok.step";
    const auto packDir = dir / "pack-ok";
    const auto midDir = dir / "mid-box-ok";
    std::filesystem::remove_all(packDir);
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeShapeStep(original, BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape()));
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
    cfg.midProcessDirectory = midDir;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_TRUE(flow.mayExport());
    EXPECT_FALSE(flow.uniformScaleEnteredDelivery());
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("second-pass-envelope-ok"), std::string::npos);
    EXPECT_NE(trace.find("editable-adjust-available"), std::string::npos);
    EXPECT_NE(trace.find("not-full-auto-regen"), std::string::npos);
    EXPECT_NE(trace.find("compensation-solid-contact"), std::string::npos);
    EXPECT_NE(trace.find("not-loft-body-contact"), std::string::npos);
    EXPECT_NE(trace.find("real-compensation-mesh-support-min"), std::string::npos);
    EXPECT_NE(trace.find("compensation-solid-mesh-driven"), std::string::npos);
    EXPECT_EQ(trace.find("not-real-compensation-mesh-support"), std::string::npos);
    EXPECT_NE(trace.find("surface-inverse-solid"), std::string::npos);
    EXPECT_NE(trace.find("slice-compensation-solid"), std::string::npos);
    EXPECT_NE(trace.find("mid-brep-reloaded-compensation"), std::string::npos);
    bool sliceOkSeen = false;
    for (const auto& r : flow.records()) {
        if (r.stage == steplens::slm::workflow::FlowStage::SlicePreview && r.ok) {
            sliceOkSeen = true;
            EXPECT_NE(r.note.find("slice-compensation-solid"), std::string::npos);
            EXPECT_NE(r.note.find("mid-brep-reloaded-compensation"), std::string::npos);
            EXPECT_EQ(r.note.find("slice-opens-part-not-compensation"), std::string::npos);
        }
    }
    EXPECT_TRUE(sliceOkSeen);
    ASSERT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmGateSecondPass, SyntheticPathHasNoOpenedGateSuccessMark) {
    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    ASSERT_TRUE(flow.runMainPath());
    const std::string trace = flow.serializeTrace();
    EXPECT_EQ(trace.find("second-pass-envelope-ok"), std::string::npos);
    EXPECT_EQ(trace.find("compensation-solid-contact"), std::string::npos);
    EXPECT_EQ(trace.find("surface-inverse-solid"), std::string::npos);
    EXPECT_EQ(trace.find("slice-compensation-solid"), std::string::npos);
    EXPECT_EQ(trace.find("mid-brep-reloaded-compensation"), std::string::npos);
    EXPECT_FALSE(flow.uniformScaleEnteredDelivery());
}

TEST(SlmGateSecondPass, ProgrammaticAdjustThenExportAfterInterference) {
    const auto dir = tempDir();
    const auto original = dir / "box-adj.step";
    const auto packDir = dir / "pack-adj";
    const auto midDir = dir / "mid-box-adj";
    std::filesystem::remove_all(packDir);
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeShapeStep(original, BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape()));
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
    cfg.midProcessDirectory = midDir;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    flow.setSecondPassInterferenceForTest(true);
    ASSERT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_NE(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);

    EXPECT_FALSE(flow.applySecondPassEditableAdjust()); // 未调用 SupportPlan API

    ASSERT_GE(flow.secondPassSupportPlan().supportCount(), 1u);
    const std::string id = flow.secondPassSupportPlan().supports().front().id;
    const auto pose = flow.secondPassSupportPlan().supports().front().pose;
    // 方案 U 后切片层范围含未抑制支撑：高度须接到补偿实体底面，避免支撑顶与实体底之间出现空层
    // 导致 continueAfterSecondPassOk→runSliceAndPack 失败。不得只用第一遍 liftZ（补偿底常略高）。
    ASSERT_TRUE(flow.hasCompensationSolidMm());
    double cx0 = 0, cy0 = 0, cz0 = 0, cx1 = 0, cy1 = 0, cz1 = 0;
    aabbOfShape(flow.compensationSolidMm(), &cx0, &cy0, &cz0, &cx1, &cy1, &cz1);
    (void)cx0;
    (void)cy0;
    (void)cx1;
    (void)cy1;
    (void)cz1;
    const double supportHeight = std::max(1.0, cz0 - pose.translation.z);
    ASSERT_TRUE(flow.secondPassSetGeometry(
        id, steplens::slm::layout::makeBoxFromOrigin(4.0, 4.0, supportHeight), pose));
    ASSERT_TRUE(flow.applySecondPassEditableAdjust());
    ASSERT_TRUE(flow.continueAfterSecondPassOk()) << flow.serializeTrace();
    EXPECT_TRUE(flow.mayExport());
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("second-pass-envelope-ok"), std::string::npos);
    EXPECT_NE(trace.find("editable-adjust-available"), std::string::npos);
    EXPECT_NE(trace.find("not-full-auto-regen"), std::string::npos);
    EXPECT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}
