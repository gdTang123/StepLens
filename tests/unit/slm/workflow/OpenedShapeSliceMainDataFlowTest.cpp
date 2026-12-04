#include "core/CancelToken.h"
#include "core/ProgressSink.h"
#include "io/ILoader.h"
#include "model/DocumentModel.h"
#include "model/DocumentRelease.h"
#include "slm/common/Checksum.h"
#include "slm/common/ProcessWindow.h"
#include "slm/common/TaskSession.h"
#include "slm/deform/DeformPrediction.h"
#include "slm/deform/DeformTypes.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/ui/OpenedDocumentShape.h"
#include "slm/workflow/MainDataFlow.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <IGESControl_Writer.hxx>
#include <STEPControl_Writer.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <chrono>
#include <cmath>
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

bool writeBoxIges(const std::filesystem::path& path) {
    IGESControl_Writer writer;
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape();
    if (!writer.AddShape(box)) {
        return false;
    }
    return static_cast<bool>(writer.Write(pathUtf8(path).c_str(), false));
}

bool writeCylinderStep(const std::filesystem::path& path) {
    STEPControl_Writer writer;
    const TopoDS_Shape cyl =
        BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)), 5.0, 30.0).Shape();
    if (writer.Transfer(cyl, STEPControl_AsIs) != IFSelect_RetDone) {
        return false;
    }
    return writer.Write(pathUtf8(path).c_str()) == IFSelect_RetDone;
}

std::filesystem::path tempDir() {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-opened-shape-flow";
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

bool pointNearAny(const steplens::slm::slice::SliceContour& c, double x, double y, double tol) {
    for (const auto& p : c.points) {
        if (std::abs(p.x - x) <= tol && std::abs(p.y - y) <= tol) {
            return true;
        }
    }
    return false;
}

bool contourMatchesRectCorners(const steplens::slm::slice::SliceContour& c,
                               const steplens::slm::layout::LocalAabbMm& local,
                               const steplens::slm::layout::RigidPoseMm& pose, double tol) {
    const steplens::slm::layout::Vec3Mm corners[4] = {
        {local.min.x, local.min.y, 0.0},
        {local.max.x, local.min.y, 0.0},
        {local.max.x, local.max.y, 0.0},
        {local.min.x, local.max.y, 0.0},
    };
    for (const auto& corner : corners) {
        const auto w = steplens::slm::layout::transformLocalPointYaw(corner, pose);
        if (!pointNearAny(c, w.x, w.y, tol)) {
            return false;
        }
    }
    return true;
}

steplens::slm::workflow::OpenedAabbFlowConfig
makeCfg(const steplens::slm::ui::OpenedDocumentShapeResult& extracted, const std::filesystem::path& path,
        const std::string& format, const std::string& checksum) {
    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted.aabb.localBoxMm;
    cfg.pose = extracted.aabb.suggestedPose;
    cfg.placedShapeMm = extracted.placedShapeMm;
    cfg.partId = extracted.aabb.partId;
    cfg.sourcePath = path;
    cfg.openFormat = format;
    cfg.checksum = checksum;
    cfg.rotationLimitNote = extracted.aabb.rotationLimitNote;
    return cfg;
}

} // namespace

TEST(SlmOpenedShapeSliceMainDataFlow, StepBoxYawZeroSlicesOpenedPartNotCompensationAabb) {
    const auto dir = tempDir();
    const auto original = dir / "opened-shape-box.step";
    const auto packDir = dir / "pack-opened-shape-box";
    std::filesystem::remove_all(packDir);
    ASSERT_TRUE(writeBoxStep(original));
    const auto bytesBefore = readBytes(original);
    const auto checksumBefore = steplens::slm::checksumFile(original);
    ASSERT_TRUE(checksumBefore.has_value());

    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());
    EXPECT_GT(extracted->aabb.suggestedPose.translation.z, 0.0);

    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(makeCfg(*extracted, original, "step", *checksumBefore));
    ASSERT_TRUE(flow.openedShapeConfigured());
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_TRUE(flow.mayExport());

    const auto& slice = flow.slicePreview();
    EXPECT_TRUE(slice.hasPlacedShapeMm());
    EXPECT_EQ(slice.layerCount(), 500u);
    EXPECT_DOUBLE_EQ(slice.layerThicknessMm(), steplens::slm::ProcessWindowRecord::layerThicknessMm());

    const auto first = flow.configuredFirstPassPart();
    const auto* mid = slice.layerAt(200);
    ASSERT_NE(mid, nullptr);
    ASSERT_FALSE(mid->contours.empty());
    EXPECT_TRUE(contourMatchesRectCorners(mid->contours.front(), first.localBox, first.pose, 1e-3));

    // 第二遍补偿世界 AABB 矩形不得当作通过条件。
    steplens::slm::deform::DeformPrediction pred;
    pred.configureCantileverFixture(first.localBox.sizeX(), first.localBox.sizeY(), first.localBox.sizeZ(),
                                    10, 9);
    pred.setTrialInherentStrain(steplens::slm::deform::InherentStrain{-2.0e-3, -2.0e-3, -1.0e-3});
    (void)pred.runBuildState();
    (void)pred.runReleaseStep();
    const auto body = pred.makeCompensationFromRelease();
    ASSERT_FALSE(body.points.empty());
    double cminX = body.points.front().x;
    double cmaxX = cminX;
    double cminY = body.points.front().y;
    double cmaxY = cminY;
    double cminZ = body.points.front().z;
    double cmaxZ = cminZ;
    for (const auto& p : body.points) {
        cminX = std::min(cminX, p.x);
        cmaxX = std::max(cmaxX, p.x);
        cminY = std::min(cminY, p.y);
        cmaxY = std::max(cmaxY, p.y);
        cminZ = std::min(cminZ, p.z);
        cmaxZ = std::max(cmaxZ, p.z);
    }
    steplens::slm::layout::LocalAabbMm compLocal{{cminX, cminY, cminZ}, {cmaxX, cmaxY, cmaxZ}};
    const auto compWorld = steplens::slm::layout::worldAabbFromLocalYaw(compLocal, first.pose);
    const bool matchesCompAabbCorners =
        pointNearAny(mid->contours.front(), compWorld.min.x, compWorld.min.y, 1e-3) &&
        pointNearAny(mid->contours.front(), compWorld.max.x, compWorld.min.y, 1e-3) &&
        pointNearAny(mid->contours.front(), compWorld.max.x, compWorld.max.y, 1e-3) &&
        pointNearAny(mid->contours.front(), compWorld.min.x, compWorld.max.y, 1e-3) &&
        !(std::abs(compWorld.sizeX() - 10.0) <= 1e-3 && std::abs(compWorld.sizeY() - 20.0) <= 1e-3);
    // 若补偿 AABB 与 10×20 明显不同，则截面四角不得同时等于补偿 AABB 四角。
    if (std::abs(compWorld.sizeX() - 10.0) > 0.5 || std::abs(compWorld.sizeY() - 20.0) > 0.5) {
        EXPECT_FALSE(matchesCompAabbCorners);
    }

    EXPECT_EQ(flow.saveTaskPackDirectory(*session, original).reason,
              steplens::slm::SaveRejectReason::TargetIsOriginalPath);
    ASSERT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "slice-preview-opened-brep.txt"));
    {
        std::ifstream in(packDir / "slice-preview-opened-brep.txt");
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_NE(text.find("not-machine-ready-slice"), std::string::npos);
        EXPECT_NE(text.find("not-real-mesh-two-pass"), std::string::npos);
        EXPECT_NE(text.find("not-LOCK-ARCH-1-or-3-unconditional-close"), std::string::npos);
        EXPECT_NE(text.find("opened-brep-horizontal-section"), std::string::npos);
    }
    EXPECT_TRUE(session->originalUnchanged());
    EXPECT_EQ(readBytes(original), bytesBefore);

    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("opened_shape_source=1"), std::string::npos);
    EXPECT_NE(trace.find("not-LOCK-ARCH-1-or-3-unconditional-close"), std::string::npos);

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedShapeSliceMainDataFlow, IgesBoxYawZeroAlsoSlicesOpenedShape) {
    const auto dir = tempDir();
    const auto original = dir / "opened-shape-box.iges";
    ASSERT_TRUE(writeBoxIges(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "iges", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());
    auto session = steplens::slm::TaskSession::openOriginal(original, "iges");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(makeCfg(*extracted, original, "iges", session->original().checksum));
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_EQ(flow.slicePreview().layerCount(), 500u);
    EXPECT_EQ(flow.configuredFirstPassPart().id, "opened-iges");
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedShapeSliceMainDataFlow, YawPiOver4RotatedRectNotWorldAabb) {
    const auto dir = tempDir();
    const auto original = dir / "opened-shape-yaw.step";
    ASSERT_TRUE(writeBoxStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());

    steplens::slm::layout::RigidPoseMm pose = extracted->aabb.suggestedPose;
    // 偏航后局部负向角点会移出原点附近；显式平移保证世界 AABB 仍在成形缸内且 zmin>0。
    pose.translation = {120.0, 130.0, std::max(5.0, extracted->aabb.suggestedPose.translation.z)};
    pose.yawRadians = 0.25 * 3.14159265358979323846;
    auto placed = steplens::slm::ui::copyOpenedShapePlacedMm(*model, std::nullopt, pose);
    ASSERT_TRUE(placed.has_value());

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted->aabb.localBoxMm;
    cfg.pose = pose;
    cfg.placedShapeMm = *placed;
    cfg.partId = "opened-step";
    cfg.sourcePath = original;
    cfg.openFormat = "step";

    const auto worldAabb = steplens::slm::layout::worldAabbFromLocalYaw(cfg.localBoxMm, pose);
    EXPECT_GT(worldAabb.sizeX(), 10.0 + 1e-6);
    EXPECT_GT(worldAabb.min.z, 0.0);
    EXPECT_GE(worldAabb.min.x, 0.0);
    EXPECT_GE(worldAabb.min.y, 0.0);

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    ASSERT_TRUE(flow.runMainPath()) << flow.serializeTrace();
    const auto* layer = flow.slicePreview().layerAt(50);
    ASSERT_NE(layer, nullptr);
    ASSERT_FALSE(layer->contours.empty());
    EXPECT_TRUE(contourMatchesRectCorners(layer->contours.front(), extracted->aabb.localBoxMm, pose, 1e-3));
    EXPECT_FALSE(pointNearAny(layer->contours.front(), worldAabb.min.x, worldAabb.min.y, 1e-3) &&
                 pointNearAny(layer->contours.front(), worldAabb.max.x, worldAabb.min.y, 1e-3) &&
                 pointNearAny(layer->contours.front(), worldAabb.max.x, worldAabb.max.y, 1e-3) &&
                 pointNearAny(layer->contours.front(), worldAabb.min.x, worldAabb.max.y, 1e-3));

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedShapeSliceMainDataFlow, CylinderSectionIsNotAabbRectangle) {
    const auto dir = tempDir();
    const auto original = dir / "opened-shape-cyl.step";
    ASSERT_TRUE(writeCylinderStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(makeCfg(*extracted, original, "step", "cyl-test"));
    ASSERT_TRUE(flow.runMainPath());
    const auto& slice = flow.slicePreview();
    const auto* layer = slice.layerAt(120);
    ASSERT_NE(layer, nullptr);
    ASSERT_FALSE(layer->contours.empty());
    const auto& c = layer->contours.front();
    const auto pose = flow.configuredFirstPassPart().pose;
    const double cx = pose.translation.x;
    const double cy = pose.translation.y;
    double rMin = 1e9;
    double rMax = 0.0;
    for (const auto& p : c.points) {
        const double r = std::hypot(p.x - cx, p.y - cy);
        rMin = std::min(rMin, r);
        rMax = std::max(rMax, r);
    }
    EXPECT_NEAR(rMin, 5.0, 0.2);
    EXPECT_NEAR(rMax, 5.0, 0.2);
    const auto world =
        steplens::slm::layout::worldAabbFromLocalYaw(flow.configuredFirstPassPart().localBox, pose);
    EXPECT_FALSE(pointNearAny(c, world.min.x, world.min.y, 0.25));

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedShapeSliceMainDataFlow, NoLiftStillFailsFirstSupport) {
    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = steplens::slm::layout::makeBoxFromOrigin(10.0, 20.0, 30.0);
    cfg.pose.translation = {10.0, 10.0, 0.0};
    cfg.pose.yawRadians = 0.0;
    cfg.partId = "opened-step";
    cfg.openFormat = "step";
    // 无形体也可：第一遍支撑闸门应先失败，不得用合成夹具掩盖。
    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
}

TEST(SlmOpenedShapeSliceMainDataFlow, SyntheticFixtureStillAabbAndPasses) {
    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    EXPECT_FALSE(flow.openedShapeConfigured());
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_FALSE(flow.slicePreview().hasPlacedShapeMm());
    EXPECT_EQ(flow.configuredFirstPassPart().id, "first-pass-fixture");
}

// D1：opened 已标记但未放入工艺形体时，禁止切第二遍世界 AABB 矩形层并过闸门。
TEST(SlmOpenedShapeSliceMainDataFlow, OpenedWithoutPlacedShapeRejectsSliceAndExport) {
    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = steplens::slm::layout::makeBoxFromOrigin(10.0, 20.0, 30.0);
    cfg.pose.translation = {12.0, 14.0, 5.0};
    cfg.pose.yawRadians = 0.0;
    // 故意不填 placedShapeMm。
    cfg.partId = "opened-step";
    cfg.openFormat = "step";

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    ASSERT_TRUE(flow.openedAabbSourceConfigured());
    EXPECT_FALSE(flow.openedShapeConfigured());

    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());

    // 硬断言：未写入任何切片层，也未持有形体；不是「成功切出第二遍 AABB 矩形」。
    EXPECT_FALSE(flow.slicePreview().hasPlacedShapeMm());
    EXPECT_EQ(flow.slicePreview().layerCount(), 0u);
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::SlicePreview, false));
    EXPECT_FALSE(flow.hasStage(steplens::slm::workflow::FlowStage::TaskPackReady, true));

    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("opened_aabb_source=1"), std::string::npos);
    EXPECT_NE(trace.find("opened_shape_source=0"), std::string::npos);
    EXPECT_NE(trace.find("d1-reject"), std::string::npos);
    EXPECT_EQ(trace.find("source=synthetic-or-second-pass-aabb-prism"), std::string::npos);
}
