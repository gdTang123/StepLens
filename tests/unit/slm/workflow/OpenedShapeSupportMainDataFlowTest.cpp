#include "core/CancelToken.h"
#include "core/ProgressSink.h"
#include "io/ILoader.h"
#include "model/DocumentModel.h"
#include "model/DocumentRelease.h"
#include "slm/common/Checksum.h"
#include "slm/common/TaskSession.h"
#include "slm/export/AsciiStlWriter.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/support/SupportCheck.h"
#include "slm/support/SupportPlan.h"
#include "slm/ui/OpenedDocumentShape.h"
#include "slm/workflow/MainDataFlow.h"

#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <Bnd_Box.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <STEPControl_Writer.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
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

// 与 SupportPlanTest 同构：近底两分离垫块 + 指定高度桥（悬垂下表面）。未验证。
TopoDS_Shape twoPadOverhangLocalMm(double overhangZmin, double overhangThickness) {
    const TopoDS_Shape left = BRepPrimAPI_MakeBox(10.0, 20.0, 10.0).Shape();
    gp_Trsf rightMove;
    rightMove.SetTranslation(gp_Vec(30.0, 0.0, 0.0));
    BRepBuilderAPI_Transform rightX(BRepPrimAPI_MakeBox(10.0, 20.0, 10.0).Shape(), rightMove, Standard_True);
    gp_Trsf bridgeMove;
    bridgeMove.SetTranslation(gp_Vec(0.0, 0.0, overhangZmin));
    BRepBuilderAPI_Transform bridgeX(BRepPrimAPI_MakeBox(40.0, 20.0, overhangThickness).Shape(), bridgeMove,
                                     Standard_True);
    BRepAlgoAPI_Fuse fusePads(left, rightX.Shape());
    fusePads.Build();
    BRepAlgoAPI_Fuse fuseAll(fusePads.Shape(), bridgeX.Shape());
    fuseAll.Build();
    return fuseAll.Shape();
}

bool writeShapeStep(const std::filesystem::path& path, const TopoDS_Shape& shape) {
    STEPControl_Writer writer;
    if (writer.Transfer(shape, STEPControl_AsIs) != IFSelect_RetDone) {
        return false;
    }
    return writer.Write(pathUtf8(path).c_str()) == IFSelect_RetDone;
}

void aabbOfShape(const TopoDS_Shape& shape, double* xmin, double* ymin, double* zmin, double* xmax,
                 double* ymax, double* zmax) {
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    box.SetGap(0.0);
    box.Get(*xmin, *ymin, *zmin, *xmax, *ymax, *zmax);
}

// StepLens-1205-105：临时诊断，不改变断言；区分 #342 / #343。读完 Windows CI 后删除。
void dumpOpenedSupportDiag(const char* testTag, const steplens::slm::workflow::MainDataFlow& flow,
                           bool runMainPathOk) {
    std::fprintf(stderr, "STEPLENS-1205-105-DIAG %s runMainPathOk=%d\n", testTag, runMainPathOk ? 1 : 0);
    if (flow.hasCompensationSolidMm()) {
        double x0 = 0, y0 = 0, z0 = 0, x1 = 0, y1 = 0, z1 = 0;
        aabbOfShape(flow.compensationSolidMm(), &x0, &y0, &z0, &x1, &y1, &z1);
        std::fprintf(stderr,
                     "STEPLENS-1205-105-DIAG %s compensationSolid world.min.z=%.9g world.max.z=%.9g\n",
                     testTag, z0, z1);
    } else {
        std::fprintf(stderr, "STEPLENS-1205-105-DIAG %s compensationSolid missing\n", testTag);
    }
    const auto& support2 = flow.secondPassSupportPlan();
    const auto check2 = support2.check();
    std::fprintf(stderr,
                 "STEPLENS-1205-105-DIAG %s supportCheck status=%d message=%s supportCount=%zu "
                 "meshDriven=%d meshFailed=%d\n",
                 testTag, static_cast<int>(check2.status), check2.message.c_str(),
                 support2.exportableSupports().size(), support2.lastGenerateMeshDriven() ? 1 : 0,
                 support2.lastGenerateMeshFailed() ? 1 : 0);
    std::size_t i = 0;
    for (const auto& s : support2.exportableSupports()) {
        ++i;
        const auto w = steplens::slm::support::worldAabbOf(s);
        std::fprintf(stderr,
                     "STEPLENS-1205-105-DIAG %s support[%zu] id=%s world.min.z=%.9g world.max.z=%.9g\n",
                     testTag, i, s.id.c_str(), w.min.z, w.max.z);
    }
    std::fflush(stderr);
}

} // namespace

TEST(SlmOpenedShapeSupportMainDataFlow, YawZeroBoxFaceContactElevatedAndKeepsOriginal) {
    const auto dir = tempDir();
    const auto original = dir / "sup-box.step";
    const auto packDir = dir / "pack-sup-box";
    const auto midDir = dir / "mid-sup-box";
    std::filesystem::remove_all(packDir);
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

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted->aabb.localBoxMm;
    cfg.pose = extracted->aabb.suggestedPose;
    cfg.placedShapeMm = extracted->placedShapeMm;
    cfg.partId = extracted->aabb.partId;
    cfg.sourcePath = original;
    cfg.openFormat = "step";
    cfg.checksum = *checksumBefore;
    cfg.midProcessDirectory = midDir;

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

    const auto& support2 = flow.secondPassSupportPlan();
    EXPECT_FALSE(support2.loftBodyContact());
    EXPECT_TRUE(support2.hasPlacedFixtureShapeMm());
    ASSERT_GE(support2.exportableSupports().size(), 1u);
    EXPECT_TRUE(support2.check().mayExport());

    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("placed-shape-face-contact"), std::string::npos);
    EXPECT_NE(trace.find("real-first-pass-mesh-support-min"), std::string::npos);
    EXPECT_NE(trace.find("opened-placed-shape-mesh-driven"), std::string::npos);
    EXPECT_EQ(trace.find("not-real-first-pass-mesh-support"), std::string::npos);
    EXPECT_NE(trace.find("surface-inverse-solid"), std::string::npos);
    EXPECT_NE(trace.find("not-loft-prism-fallback"), std::string::npos);
    EXPECT_NE(trace.find("compensation-solid-contact"), std::string::npos);
    EXPECT_NE(trace.find("not-loft-body-contact"), std::string::npos);
    EXPECT_NE(trace.find("real-compensation-mesh-support-min"), std::string::npos);
    EXPECT_NE(trace.find("compensation-solid-mesh-driven"), std::string::npos);
    EXPECT_EQ(trace.find("not-real-compensation-mesh-support"), std::string::npos);
    // 旧 loft 交付标记（避免与 not-loft-body-contact 子串误匹配）。
    EXPECT_EQ(trace.find("contact-loft-outline-not-loft-world-aabb"), std::string::npos);
    EXPECT_NE(trace.find("second-layout-support-check"), std::string::npos);
    EXPECT_NE(trace.find("shape-aware-layer-static"), std::string::npos);
    EXPECT_NE(trace.find("not-aabb-size-only"), std::string::npos);
    EXPECT_NE(trace.find("not-fem"), std::string::npos);
    EXPECT_NE(trace.find("not-calibrated"), std::string::npos);
    EXPECT_NE(trace.find("real-mesh-two-pass-min"), std::string::npos);
    EXPECT_NE(trace.find("same-topology-two-pass"), std::string::npos);
    EXPECT_NE(trace.find("not-compensation-effect"), std::string::npos);
    EXPECT_NE(trace.find("not-LOCK-ARCH-1-or-3-unconditional-close"), std::string::npos);
    EXPECT_EQ(trace.find("not-real-mesh-two-pass"), std::string::npos);
    EXPECT_FALSE(flow.uniformScaleEnteredDelivery());
    EXPECT_FALSE(flow.secondPassSupportPlan().loftBodyContact());

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedShapeSupportMainDataFlow, YawPiOver4InsideRotatedRectNotOldAabbPrism) {
    const auto dir = tempDir();
    const auto original = dir / "sup-yaw.step";
    const auto midDir = dir / "mid-sup-yaw";
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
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
    cfg.midProcessDirectory = midDir;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    if (!flow.runMainPath()) {
        ADD_FAILURE() << flow.serializeTrace();
        FAIL();
    }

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
    const auto midDir = dir / "mid-sup-cyl";
    std::filesystem::remove_all(packDir);
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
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
    cfg.midProcessDirectory = midDir;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    ASSERT_TRUE(flow.runMainPath());

    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    ASSERT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    ASSERT_TRUE(std::filesystem::is_regular_file(packDir / "support.stl"));

    const auto first = flow.configuredFirstPassPart();
    const double cx = first.pose.translation.x + 0.5 * (first.localBox.min.x + first.localBox.max.x);
    const double cy = first.pose.translation.y + 0.5 * (first.localBox.min.y + first.localBox.max.y);
    constexpr double kRadius = 5.0;

    // 第一遍：流外平行 SupportPlan 证明圆内接触（不得单独充当任务包已闭合）。
    steplens::slm::support::SupportPlan probe;
    probe.setFixturePart(first);
    probe.setPlacedFixtureShapeMm(extracted->placedShapeMm);
    ASSERT_EQ(probe.generateEditableSupports(), 1u);
    for (const auto& lc : {steplens::slm::layout::Vec3Mm{probe.supports().front().localBox.min.x,
                                                         probe.supports().front().localBox.min.y,
                                                         probe.supports().front().localBox.max.z},
                           steplens::slm::layout::Vec3Mm{probe.supports().front().localBox.max.x,
                                                         probe.supports().front().localBox.min.y,
                                                         probe.supports().front().localBox.max.z},
                           steplens::slm::layout::Vec3Mm{probe.supports().front().localBox.max.x,
                                                         probe.supports().front().localBox.max.y,
                                                         probe.supports().front().localBox.max.z},
                           steplens::slm::layout::Vec3Mm{probe.supports().front().localBox.min.x,
                                                         probe.supports().front().localBox.max.y,
                                                         probe.supports().front().localBox.max.z}}) {
        const auto w = steplens::slm::layout::transformLocalPointYaw(lc, probe.supports().front().pose);
        EXPECT_LE(std::hypot(w.x - cx, w.y - cy), kRadius + 1e-3);
    }

    // D3：任务包须跟第二遍；排除「补偿世界 AABB 整柱」（旧 setRoleBox），并核顶面在补偿实体轮廓内。
    const auto& support2 = flow.secondPassSupportPlan();
    ASSERT_FALSE(support2.loftBodyContact());
    ASSERT_GE(support2.exportableSupports().size(), 1u);
    const auto loftPart = support2.fixturePart();
    ASSERT_TRUE(loftPart.has_value());
    const auto loftWorld = steplens::slm::layout::worldAabbFromLocalYaw(loftPart->localBox, loftPart->pose);
    // 旧 setRoleBox(补偿世界 AABB 柱)：z 从 0 接到世界 zmin，XY=世界 AABB。
    steplens::slm::layout::WorldAabbMm oldRoleBoxColumn = loftWorld;
    oldRoleBoxColumn.min.z = 0.0;
    oldRoleBoxColumn.max.z = loftWorld.min.z;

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
    const bool matchesCompensationAabbColumn =
        std::abs(minX - oldRoleBoxColumn.min.x) <= 0.25 && std::abs(maxX - oldRoleBoxColumn.max.x) <= 0.25 &&
        std::abs(minY - oldRoleBoxColumn.min.y) <= 0.25 && std::abs(maxY - oldRoleBoxColumn.max.y) <= 0.25 &&
        std::abs(zBot) <= 0.25 && std::abs(zTop - oldRoleBoxColumn.max.z) <= 0.25;
    EXPECT_FALSE(matchesCompensationAabbColumn);

    int topCount = 0;
    for (const auto& v : verts) {
        if (std::abs(v.z - zTop) > 1e-3) {
            continue;
        }
        ++topCount;
        EXPECT_TRUE(pointInRotatedRect(v.x, v.y, loftPart->localBox, loftPart->pose, 0.35));
    }
    EXPECT_GE(topCount, 4);

    // 流内第二遍支撑顶面亦须落在放样局部盒（过程几何底面矩形）内。
    // 注意：exportableSupports() 返回临时 vector，不可绑 const& 到 front()。
    const steplens::slm::support::SupportDefinition s2 = support2.exportableSupports().front();
    for (const auto& lc :
         {steplens::slm::layout::Vec3Mm{s2.localBox.min.x, s2.localBox.min.y, s2.localBox.max.z},
          steplens::slm::layout::Vec3Mm{s2.localBox.max.x, s2.localBox.min.y, s2.localBox.max.z},
          steplens::slm::layout::Vec3Mm{s2.localBox.max.x, s2.localBox.max.y, s2.localBox.max.z},
          steplens::slm::layout::Vec3Mm{s2.localBox.min.x, s2.localBox.max.y, s2.localBox.max.z}}) {
        const auto w = steplens::slm::layout::transformLocalPointYaw(lc, s2.pose);
        EXPECT_TRUE(pointInRotatedRect(w.x, w.y, loftPart->localBox, loftPart->pose, 1e-3))
            << "corner world=(" << w.x << "," << w.y << ")";
    }

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedShapeSupportMainDataFlow, ProcessOutlineNotAabbMakeBoxFalsifiable) {
    // D1 可证伪：过程轮廓（圆柱）≠ 其局部 AABB。旧 MakeBox(AABB) 上「贴满底面」棱柱过闸，
    // 对圆柱足迹失败；对圆柱面接触生成的 40% 棱柱通过。不得把底面巧合写成已闭合。
    constexpr double kRadius = 5.0;
    constexpr double kHeight = 30.0;
    constexpr double kLift = 5.0;
    TopoDS_Shape cyl =
        BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)), kRadius, kHeight)
            .Shape();
    gp_Trsf tr;
    tr.SetTranslation(gp_Vec(40.0, 40.0, kLift));
    BRepBuilderAPI_Transform placedXform(cyl, tr, Standard_True);
    const TopoDS_Shape placedCyl = placedXform.Shape();

    steplens::slm::layout::PlacedPart part;
    part.id = "process-cyl";
    part.localBox =
        steplens::slm::layout::LocalAabbMm{{-kRadius, -kRadius, 0.0}, {kRadius, kRadius, kHeight}};
    part.pose.translation = {40.0, 40.0, kLift};
    part.pose.yawRadians = 0.0;

    const auto partWorld = steplens::slm::layout::worldAabbFromLocalYaw(part.localBox, part.pose);
    TopoDS_Shape aabbBox =
        BRepPrimAPI_MakeBox(gp_Pnt(part.localBox.min.x, part.localBox.min.y, part.localBox.min.z),
                            part.localBox.sizeX(), part.localBox.sizeY(), part.localBox.sizeZ())
            .Shape();
    BRepBuilderAPI_Transform placedBoxXform(aabbBox, tr, Standard_True);
    const TopoDS_Shape placedAabbBox = placedBoxXform.Shape();

    // 旧：贴满 AABB 底面的棱柱（类似 setRoleBox/MakeBox 整柱截面）——对 AABB 盒可过，对圆柱失败。
    steplens::slm::support::SupportDefinition fullAabbFootprint;
    fullAabbFootprint.id = "full-aabb";
    fullAabbFootprint.localBox = steplens::slm::layout::makeBoxFromOrigin(
        part.localBox.sizeX(), part.localBox.sizeY(), partWorld.min.z);
    fullAabbFootprint.pose.translation = {partWorld.min.x, partWorld.min.y, 0.0};
    fullAabbFootprint.pose.yawRadians = 0.0;
    const auto onBox = steplens::slm::support::checkSupports(steplens::slm::support::SupportPlan::deviceId(),
                                                             part, {fullAabbFootprint}, &placedAabbBox);
    EXPECT_TRUE(onBox.mayExport());
    const auto onCyl = steplens::slm::support::checkSupports(steplens::slm::support::SupportPlan::deviceId(),
                                                             part, {fullAabbFootprint}, &placedCyl);
    EXPECT_FALSE(onCyl.mayExport());
    EXPECT_EQ(onCyl.status, steplens::slm::support::SupportCheckStatus::FootprintFailed);

    // 新：对圆柱过程几何面接触生成 → 通过。
    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(part);
    plan.setPlacedFixtureShapeMm(placedCyl);
    ASSERT_EQ(plan.generateEditableSupports(), 1u);
    EXPECT_TRUE(plan.check().mayExport());
}

TEST(SlmOpenedShapeSupportMainDataFlow, SyntheticFixtureStillUsesAabbSupports) {
    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_EQ(flow.configuredFirstPassPart().id, "first-pass-fixture");
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("synthetic-world-aabb-prism"), std::string::npos);
    // D2：合成成功路径页眉不得含 loft-body-contact。
    EXPECT_EQ(trace.find("loft-body-contact"), std::string::npos);
    EXPECT_FALSE(flow.secondPassSupportPlan().loftBodyContact());
    // 变形：合成不得冒充 shape-aware-layer-static / surface-inverse-solid / 网格两遍。
    EXPECT_EQ(trace.find("shape-aware-layer-static"), std::string::npos);
    EXPECT_EQ(trace.find("surface-inverse-solid"), std::string::npos);
    EXPECT_EQ(trace.find("mid-brep-reloaded-compensation"), std::string::npos);
    EXPECT_EQ(trace.find("real-mesh-two-pass-min"), std::string::npos);
    EXPECT_NE(trace.find("not-real-mesh-two-pass"), std::string::npos);
    EXPECT_NE(trace.find("solver-cantilever-rect-along-x"), std::string::npos);
    EXPECT_NE(trace.find("compensation-centerline-loft"), std::string::npos);
    EXPECT_FALSE(flow.uniformScaleEnteredDelivery());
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
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("support-reject"), std::string::npos);
    // D2：FirstSupport 即失败时页眉不得含 loft-body-contact。
    EXPECT_EQ(trace.find("loft-body-contact"), std::string::npos);
    EXPECT_FALSE(flow.secondPassSupportPlan().loftBodyContact());
    // opened 失败路径不得出现 shape-aware-layer-static。
    EXPECT_EQ(trace.find("shape-aware-layer-static"), std::string::npos);
}

// 方案 T 契约 Out 3（主流程）：贴板补偿实体有高于底板的悬垂，且包络未因 solidWorld.min.z<0 失败时，
// opened 第二遍经 MainDataFlow 调用 generateFromCompensationMesh，不得因空支撑停在 EmptyActiveSet。
// 未验证；非上机；非已校准；非产品验收。
TEST(SlmOpenedShapeSupportMainDataFlow, SecondPassPlateOverhangKeepsSupportsViaMainDataFlow) {
    const auto dir = tempDir();
    const auto original = dir / "sup-plate-overhang-out3.step";
    const auto midDir = dir / "mid-sup-plate-overhang-out3";
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeShapeStep(original, twoPadOverhangLocalMm(6.0, 4.0)));

    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    // liftZ=0 抽取后强制世界 zmin=0：STEP/熔合 AABB 微负 z 会被第一遍包络按 XY 拒绝。
    const auto extracted =
        steplens::slm::ui::extractOpenedDocumentShapeMm(*model, std::nullopt, original, "step", 0.0);
    ASSERT_TRUE(extracted.has_value());
    // 前置：抽取器在 liftZ=0 时给出的建议位姿 z 须为 0（读 suggestedPose，须在改写 pose 之前）。
    EXPECT_NEAR(extracted->aabb.suggestedPose.translation.z, 0.0, 1e-9);

    // 原对象：抽取器摆放拷贝的世界底面约贴板（容差保持 1e-3，不因微负 z 放宽）。
    double px0 = 0, py0 = 0, pz0 = 0, px1 = 0, py1 = 0, pz1 = 0;
    aabbOfShape(extracted->placedShapeMm, &px0, &py0, &pz0, &px1, &py1, &pz1);
    EXPECT_NEAR(pz0, 0.0, 1e-3);

    steplens::slm::layout::LocalAabbMm local = extracted->aabb.localBoxMm;
    steplens::slm::layout::RigidPoseMm pose = extracted->aabb.suggestedPose;
    pose.translation.z = -local.min.z; // local.min.z + pose.z == 0（贴板）；不得代替上方 suggestedPose 断言
    auto placed = steplens::slm::ui::copyOpenedShapePlacedMm(*model, std::nullopt, pose);
    ASSERT_TRUE(placed.has_value());

    // 强制底面为 0 的重摆拷贝：构造自洽检查（非替代上方原对象 pz0）。
    double rx0 = 0, ry0 = 0, rz0 = 0, rx1 = 0, ry1 = 0, rz1 = 0;
    aabbOfShape(*placed, &rx0, &ry0, &rz0, &rx1, &ry1, &rz1);
    (void)rx0;
    (void)ry0;
    (void)rx1;
    (void)ry1;
    EXPECT_NEAR(rz0, 0.0, 1e-3);
    EXPECT_NEAR(local.min.z + pose.translation.z, 0.0, 1e-12);

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = local;
    cfg.pose = pose;
    cfg.placedShapeMm = *placed;
    cfg.partId = "opened-step";
    cfg.sourcePath = original;
    cfg.openFormat = "step";
    cfg.midProcessDirectory = midDir;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    const bool mainOk342 = flow.runMainPath();
    dumpOpenedSupportDiag("#342", flow, mainOk342);
    if (!mainOk342) {
        // 包络因 solidWorld.min.z<0 拒绝不得写成 Out 3 已贯通。
        ASSERT_TRUE(flow.hasCompensationSolidMm());
        double cx0 = 0, cy0 = 0, cz0 = 0, cx1 = 0, cy1 = 0, cz1 = 0;
        aabbOfShape(flow.compensationSolidMm(), &cx0, &cy0, &cz0, &cx1, &cy1, &cz1);
        if (cz0 < 0.0) {
            ADD_FAILURE() << "包络因补偿实体 solidWorld.min.z<0 失败，不得写成 Out 3 已贯通；min.z=" << cz0
                          << "\n"
                          << flow.serializeTrace();
            FAIL();
        }
        ADD_FAILURE() << flow.serializeTrace();
        FAIL();
    }

    ASSERT_TRUE(flow.hasCompensationSolidMm());
    double sx0 = 0, sy0 = 0, sz0 = 0, sx1 = 0, sy1 = 0, sz1 = 0;
    aabbOfShape(flow.compensationSolidMm(), &sx0, &sy0, &sz0, &sx1, &sy1, &sz1);
    ASSERT_GE(sz0, 0.0) << "补偿实体底面低于 0 时不得把本测写成 Out 3 已贯通";
    EXPECT_NEAR(sz0, 0.0, 1.0);

    const auto& support2 = flow.secondPassSupportPlan();
    const auto check2 = support2.check();
    // 除非网格化失败或校核失败，不得停在 EmptyActiveSet。
    if (!support2.lastGenerateMeshFailed() &&
        check2.status != steplens::slm::support::SupportCheckStatus::InterferenceFailed &&
        check2.status != steplens::slm::support::SupportCheckStatus::FootprintFailed &&
        check2.status != steplens::slm::support::SupportCheckStatus::EnvelopeFailed &&
        check2.status != steplens::slm::support::SupportCheckStatus::NonPlanarBottom) {
        EXPECT_NE(check2.status, steplens::slm::support::SupportCheckStatus::EmptyActiveSet)
            << check2.message;
        EXPECT_FALSE(support2.exportableSupports().empty()) << check2.message;
    }
    EXPECT_TRUE(support2.lastGenerateMeshDriven()) << flow.serializeTrace();
    EXPECT_FALSE(support2.lastGenerateMeshFailed());
    ASSERT_GE(support2.exportableSupports().size(), 1u);

    double maxTop = -1.0e9;
    for (const auto& s : support2.exportableSupports()) {
        const auto w = steplens::slm::support::worldAabbOf(s);
        EXPECT_NEAR(w.min.z, 0.0, 1.0e-3);
        maxTop = std::max(maxTop, w.max.z);
    }
    // 支撑顶面落到悬垂下表面附近（源桥底约 6 mm；补偿取反后允许 ±2 mm）。
    EXPECT_NEAR(maxTop, 6.0, 2.0) << flow.serializeTrace();
    EXPECT_GT(maxTop, 1.0);

    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("compensation-solid-mesh-driven"), std::string::npos) << trace;
    EXPECT_NE(trace.find("real-compensation-mesh-support-min"), std::string::npos) << trace;
    EXPECT_EQ(trace.find("not-real-compensation-mesh-support"), std::string::npos) << trace;
    EXPECT_NE(trace.find("mid-brep-reloaded-compensation"), std::string::npos) << trace;
    EXPECT_NE(trace.find("compensation-solid-contact"), std::string::npos) << trace;
    EXPECT_NE(trace.find("second-layout-support-check"), std::string::npos) << trace;

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

// 签署澄清 2（主流程）：第一遍位姿 translation.z>0，补偿实体世界底面（localBox.min.z+pose.z）不高于 0
// 时，opened 第二遍仍须经 MainDataFlow 布置悬垂支撑。不得只直接调用 generateFromCompensationMesh。
// 未验证；非上机；非已校准；非产品验收。
TEST(SlmOpenedShapeSupportMainDataFlow, SecondPassPoseLiftedButSolidBottomOnPlateViaMainDataFlow) {
    const auto dir = tempDir();
    const auto original = dir / "sup-pose-z-gt0-solid-on-plate.step";
    const auto midDir = dir / "mid-sup-pose-z-gt0-solid-on-plate";
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeShapeStep(original, twoPadOverhangLocalMm(6.0, 4.0)));

    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted =
        steplens::slm::ui::extractOpenedDocumentShapeMm(*model, std::nullopt, original, "step", 0.0);
    ASSERT_TRUE(extracted.has_value());

    // 原对象：抽取器摆放拷贝的世界底面约贴板（容差保持 1e-3，不因微负 z 放宽）。
    double px0 = 0, py0 = 0, pz0 = 0, px1 = 0, py1 = 0, pz1 = 0;
    aabbOfShape(extracted->placedShapeMm, &px0, &py0, &pz0, &px1, &py1, &pz1);
    EXPECT_NEAR(pz0, 0.0, 1e-3);

    steplens::slm::layout::LocalAabbMm local = extracted->aabb.localBoxMm;
    steplens::slm::layout::RigidPoseMm platePose = extracted->aabb.suggestedPose;
    // 先消掉 STEP AABB 微负 z，使贴板摆放世界底面精确为 0。
    platePose.translation.z = -local.min.z;
    auto placed = steplens::slm::ui::copyOpenedShapePlacedMm(*model, std::nullopt, platePose);
    ASSERT_TRUE(placed.has_value());

    // 强制底面为 0 的重摆拷贝：构造自洽检查（非替代上方原对象 pz0）。
    double rx0 = 0, ry0 = 0, rz0 = 0, rx1 = 0, ry1 = 0, rz1 = 0;
    aabbOfShape(*placed, &rx0, &ry0, &rz0, &rx1, &ry1, &rz1);
    (void)rx0;
    (void)ry0;
    (void)rx1;
    (void)ry1;
    EXPECT_NEAR(rz0, 0.0, 1e-3);

    // 形体仍贴板；第一遍位姿 translation.z>0，局部盒下移使世界底面仍为 0。
    constexpr double kPoseLiftZ = 2.0;
    steplens::slm::layout::RigidPoseMm pose = platePose;
    pose.translation.z += kPoseLiftZ;
    local.min.z -= kPoseLiftZ;
    local.max.z -= kPoseLiftZ;
    EXPECT_GT(pose.translation.z, 0.0);
    EXPECT_NEAR(local.min.z + pose.translation.z, 0.0, 1e-12);
    EXPECT_LE(local.min.z + pose.translation.z, 0.0);

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = local;
    cfg.pose = pose;
    cfg.placedShapeMm = *placed; // 世界底面仍≈0
    cfg.partId = "opened-step";
    cfg.sourcePath = original;
    cfg.openFormat = "step";
    cfg.midProcessDirectory = midDir;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    ASSERT_GT(flow.configuredFirstPassPart().pose.translation.z, 0.0);
    EXPECT_LE(flow.configuredFirstPassPart().localBox.min.z +
                  flow.configuredFirstPassPart().pose.translation.z,
              0.0);

    const bool mainOk343 = flow.runMainPath();
    dumpOpenedSupportDiag("#343", flow, mainOk343);
    if (!mainOk343) {
        ADD_FAILURE() << flow.serializeTrace();
        FAIL();
    }

    ASSERT_TRUE(flow.hasCompensationSolidMm());
    double sx0 = 0, sy0 = 0, sz0 = 0, sx1 = 0, sy1 = 0, sz1 = 0;
    aabbOfShape(flow.compensationSolidMm(), &sx0, &sy0, &sz0, &sx1, &sy1, &sz1);
    EXPECT_LE(sz0, 1.0e-3) << "补偿实体世界底面须不高于约 0";
    EXPECT_GE(sz0, -1.0e-3);

    const auto second = flow.secondPassSupportPlan().fixturePart();
    ASSERT_TRUE(second.has_value());
    EXPECT_GT(second->pose.translation.z, 0.0);
    EXPECT_LE(second->localBox.min.z + second->pose.translation.z, 0.0)
        << "local.min.z=" << second->localBox.min.z << " pose.z=" << second->pose.translation.z;

    const auto& support2 = flow.secondPassSupportPlan();
    EXPECT_TRUE(support2.lastGenerateMeshDriven()) << flow.serializeTrace();
    EXPECT_FALSE(support2.lastGenerateMeshFailed());
    ASSERT_GE(support2.exportableSupports().size(), 1u) << support2.check().message;
    EXPECT_NE(support2.check().status, steplens::slm::support::SupportCheckStatus::EmptyActiveSet);

    double maxTop = -1.0e9;
    for (const auto& s : support2.exportableSupports()) {
        maxTop = std::max(maxTop, steplens::slm::support::worldAabbOf(s).max.z);
    }
    EXPECT_NEAR(maxTop, 6.0, 2.0) << flow.serializeTrace();

    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("compensation-solid-mesh-driven"), std::string::npos) << trace;
    EXPECT_NE(trace.find("real-compensation-mesh-support-min"), std::string::npos) << trace;
    EXPECT_NE(trace.find("mid-brep-reloaded-compensation"), std::string::npos) << trace;

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}
