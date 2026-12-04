#include "core/CancelToken.h"
#include "core/ProgressSink.h"
#include "io/ILoader.h"
#include "model/DocumentModel.h"
#include "model/DocumentRelease.h"
#include "slm/common/Checksum.h"
#include "slm/common/TaskSession.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/support/SupportCheck.h"
#include "slm/support/SupportPlan.h"
#include "slm/ui/OpenedDocumentShape.h"
#include "slm/workflow/MainDataFlow.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <IFSelect_ReturnStatus.hxx>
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
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-opened-shape-support";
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

struct StlVertex {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

std::vector<StlVertex> parseStlVertices(const std::filesystem::path& path) {
    std::ifstream in(path);
    std::vector<StlVertex> verts;
    std::string token;
    while (in >> token) {
        if (token != "vertex") {
            continue;
        }
        StlVertex v;
        in >> v.x >> v.y >> v.z;
        verts.push_back(v);
    }
    return verts;
}

bool pointInRotatedRect(double x, double y, const steplens::slm::layout::LocalAabbMm& local,
                        const steplens::slm::layout::RigidPoseMm& pose, double tol) {
    const double c = std::cos(pose.yawRadians);
    const double s = std::sin(pose.yawRadians);
    const double dx = x - pose.translation.x;
    const double dy = y - pose.translation.y;
    const double lx = c * dx + s * dy;
    const double ly = -s * dx + c * dy;
    return lx >= local.min.x - tol && lx <= local.max.x + tol && ly >= local.min.y - tol &&
           ly <= local.max.y + tol;
}

steplens::slm::support::SupportDefinition oldWorldAabbPrism(const steplens::slm::layout::PlacedPart& part) {
    const auto partWorld = steplens::slm::layout::worldAabbFromLocalYaw(part.localBox, part.pose);
    steplens::slm::support::SupportDefinition support;
    support.id = "old-aabb";
    const double cx = 0.5 * (partWorld.min.x + partWorld.max.x);
    const double cy = 0.5 * (partWorld.min.y + partWorld.max.y);
    const double sectionX = std::max(1.0, 0.4 * partWorld.sizeX());
    const double sectionY = std::max(1.0, 0.4 * partWorld.sizeY());
    support.localBox = steplens::slm::layout::makeBoxFromOrigin(sectionX, sectionY, partWorld.min.z);
    support.pose.translation = {cx - 0.5 * sectionX, cy - 0.5 * sectionY, 0.0};
    support.pose.yawRadians = 0.0;
    return support;
}

} // namespace

TEST(SlmOpenedShapeSupportMainDataFlow, YawZeroBoxFaceContactElevatedAndKeepsOriginal) {
    const auto dir = tempDir();
    const auto original = dir / "sup-box.step";
    const auto packDir = dir / "pack-sup-box";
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

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted->aabb.localBoxMm;
    cfg.pose = extracted->aabb.suggestedPose;
    cfg.placedShapeMm = extracted->placedShapeMm;
    cfg.partId = extracted->aabb.partId;
    cfg.sourcePath = original;
    cfg.openFormat = "step";
    cfg.checksum = *checksumBefore;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_TRUE(flow.mayExport());

    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    EXPECT_EQ(flow.saveTaskPackDirectory(*session, original).reason,
              steplens::slm::SaveRejectReason::TargetIsOriginalPath);
    ASSERT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_EQ(readBytes(original), bytesBefore);

    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("placed-shape-face-contact"), std::string::npos);
    EXPECT_NE(trace.find("loft-body-contact"), std::string::npos);

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedShapeSupportMainDataFlow, YawPiOver4InsideRotatedRectNotOldAabbPrism) {
    const auto dir = tempDir();
    const auto original = dir / "sup-yaw.step";
    ASSERT_TRUE(writeBoxStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());

    steplens::slm::layout::RigidPoseMm pose = extracted->aabb.suggestedPose;
    pose.translation = {120.0, 130.0, std::max(5.0, pose.translation.z)};
    pose.yawRadians = 0.25 * 3.14159265358979323846;
    auto placed = steplens::slm::ui::copyOpenedShapePlacedMm(*model, std::nullopt, pose);
    ASSERT_TRUE(placed.has_value());

    steplens::slm::layout::PlacedPart part;
    part.id = "opened-step";
    part.localBox = extracted->aabb.localBoxMm;
    part.pose = pose;

    // 旧世界 AABB 40% 偏航 0 棱柱：对 π/4 的 10×20 不得通过外形足迹校核。
    const auto oldPrism = oldWorldAabbPrism(part);
    const auto oldCheck = steplens::slm::support::checkSupports(
        steplens::slm::support::SupportPlan::deviceId(), part, {oldPrism}, &(*placed));
    EXPECT_FALSE(oldCheck.mayExport());
    EXPECT_EQ(oldCheck.status, steplens::slm::support::SupportCheckStatus::FootprintFailed);

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted->aabb.localBoxMm;
    cfg.pose = pose;
    cfg.placedShapeMm = *placed;
    cfg.partId = "opened-step";
    cfg.sourcePath = original;
    cfg.openFormat = "step";

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    ASSERT_TRUE(flow.runMainPath());

    steplens::slm::support::SupportPlan probe;
    probe.setFixturePart(part);
    probe.setPlacedFixtureShapeMm(*placed);
    ASSERT_EQ(probe.generateEditableSupports(), 1u);
    ASSERT_TRUE(probe.check().mayExport());
    const auto& sup = probe.supports().front();
    const steplens::slm::layout::Vec3Mm topCorners[4] = {
        {sup.localBox.min.x, sup.localBox.min.y, sup.localBox.max.z},
        {sup.localBox.max.x, sup.localBox.min.y, sup.localBox.max.z},
        {sup.localBox.max.x, sup.localBox.max.y, sup.localBox.max.z},
        {sup.localBox.min.x, sup.localBox.max.y, sup.localBox.max.z},
    };
    for (const auto& lc : topCorners) {
        const auto w = steplens::slm::layout::transformLocalPointYaw(lc, sup.pose);
        EXPECT_TRUE(pointInRotatedRect(w.x, w.y, part.localBox, pose, 1e-3));
    }
    EXPECT_NEAR(std::abs(sup.pose.yawRadians), std::abs(pose.yawRadians), 1e-12);

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedShapeSupportMainDataFlow, CylinderSupportInsideCircleNotAabbRect) {
    const auto dir = tempDir();
    const auto original = dir / "sup-cyl.step";
    const auto packDir = dir / "pack-sup-cyl";
    std::filesystem::remove_all(packDir);
    ASSERT_TRUE(writeCylinderStep(original));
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

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    ASSERT_TRUE(flow.runMainPath());

    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    ASSERT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    ASSERT_TRUE(std::filesystem::is_regular_file(packDir / "support.stl"));

    const auto pose = flow.configuredFirstPassPart().pose;
    const double cx = pose.translation.x;
    const double cy = pose.translation.y;
    constexpr double kRadius = 5.0;

    steplens::slm::support::SupportPlan probe;
    probe.setFixturePart(flow.configuredFirstPassPart());
    probe.setPlacedFixtureShapeMm(extracted->placedShapeMm);
    ASSERT_EQ(probe.generateEditableSupports(), 1u);
    const auto& sup = probe.supports().front();
    const steplens::slm::layout::Vec3Mm topCorners[4] = {
        {sup.localBox.min.x, sup.localBox.min.y, sup.localBox.max.z},
        {sup.localBox.max.x, sup.localBox.min.y, sup.localBox.max.z},
        {sup.localBox.max.x, sup.localBox.max.y, sup.localBox.max.z},
        {sup.localBox.min.x, sup.localBox.max.y, sup.localBox.max.z},
    };
    for (const auto& lc : topCorners) {
        const auto w = steplens::slm::layout::transformLocalPointYaw(lc, sup.pose);
        EXPECT_LE(std::hypot(w.x - cx, w.y - cy), kRadius + 1e-3);
    }

    // 任务包 support.stl 跟第二遍未抑制支撑（放样体接触），不得写成圆柱世界 AABB 底面矩形整柱。
    const auto cylWorld =
        steplens::slm::layout::worldAabbFromLocalYaw(flow.configuredFirstPassPart().localBox, pose);
    const auto verts = parseStlVertices(packDir / "support.stl");
    ASSERT_FALSE(verts.empty());
    double zTop = verts.front().z;
    double zBot = verts.front().z;
    double minX = verts.front().x;
    double maxX = verts.front().x;
    double minY = verts.front().y;
    double maxY = verts.front().y;
    for (const auto& v : verts) {
        zTop = std::max(zTop, v.z);
        zBot = std::min(zBot, v.z);
        minX = std::min(minX, v.x);
        maxX = std::max(maxX, v.x);
        minY = std::min(minY, v.y);
        maxY = std::max(maxY, v.y);
    }
    const bool matchesCylAabbColumn =
        std::abs(minX - cylWorld.min.x) <= 0.2 && std::abs(maxX - cylWorld.max.x) <= 0.2 &&
        std::abs(minY - cylWorld.min.y) <= 0.2 && std::abs(maxY - cylWorld.max.y) <= 0.2 &&
        std::abs(zBot) <= 0.2 && std::abs(zTop - cylWorld.min.z) <= 0.2;
    EXPECT_FALSE(matchesCylAabbColumn);
    EXPECT_NE(flow.serializeTrace().find("loft-body-contact"), std::string::npos);
    (void)cx;
    (void)cy;
    (void)kRadius;

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedShapeSupportMainDataFlow, SyntheticFixtureStillUsesAabbSupports) {
    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_EQ(flow.configuredFirstPassPart().id, "first-pass-fixture");
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("synthetic-world-aabb-prism"), std::string::npos);
}

TEST(SlmOpenedShapeSupportMainDataFlow, OpenedWithoutShapeRejectsAtFirstSupport) {
    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = steplens::slm::layout::makeBoxFromOrigin(10.0, 20.0, 30.0);
    cfg.pose.translation = {20.0, 20.0, 5.0};
    cfg.partId = "opened-step";
    cfg.openFormat = "step";

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::FirstSupport, false));
    EXPECT_NE(flow.serializeTrace().find("support-reject"), std::string::npos);
}
