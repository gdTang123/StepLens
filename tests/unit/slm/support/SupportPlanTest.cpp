#include "slm/common/TaskSession.h"
#include "slm/geom/BuildEnvelope.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/support/SupportCheck.h"
#include "slm/support/SupportPlan.h"
#include "slm/support/SupportTypes.h"

#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

std::filesystem::path tempDir() {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-support";
    std::filesystem::create_directories(dir);
    return dir;
}

steplens::slm::layout::PlacedPart elevatedBox(const std::string& id, double sx, double sy, double sz,
                                              double tx, double ty, double tz) {
    steplens::slm::layout::PlacedPart part;
    part.id = id;
    part.localBox = steplens::slm::layout::makeBoxFromOrigin(sx, sy, sz);
    part.pose.translation = {tx, ty, tz};
    part.pose.yawRadians = 0.0;
    return part;
}

// 已摆放实心盒（成形板系），供 opened 面接触 / 分类器路径。
TopoDS_Shape elevatedBoxSolidMm(double sx, double sy, double sz, double tx, double ty, double tz) {
    const TopoDS_Shape local = BRepPrimAPI_MakeBox(sx, sy, sz).Shape();
    gp_Trsf toWorld;
    toWorld.SetTranslation(gp_Vec(tx, ty, tz));
    BRepBuilderAPI_Transform xform(local, toWorld, Standard_True);
    return xform.Shape();
}

TopoDS_Shape translateShapeMm(const TopoDS_Shape& local, double tx, double ty, double tz) {
    gp_Trsf toWorld;
    toWorld.SetTranslation(gp_Vec(tx, ty, tz));
    BRepBuilderAPI_Transform xform(local, toWorld, Standard_True);
    return xform.Shape();
}

// 与 40×20×10 实心盒同外包：近底两分离垫块 + 指定高度的桥（悬垂下表面）。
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

// 与 40×20×10 实心盒同外包，但近底为两分离垫块（下表面网格不同）。
TopoDS_Shape twoPadBridgeLocalMm() {
    return twoPadOverhangLocalMm(6.0, 4.0);
}

void aabbOfShape(const TopoDS_Shape& shape, double* xmin, double* ymin, double* zmin, double* xmax,
                 double* ymax, double* zmax) {
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    box.SetGap(0.0);
    box.Get(*xmin, *ymin, *zmin, *xmax, *ymax, *zmax);
}
// 悬垂下表面绕 Y 微倾，使朝下簇 minZ 明显低于簇质心高度（模拟补偿网格翘曲）。
// 用于钉死：柱高若误用整簇 minZ，顶面贴合闸会失败。
TopoDS_Shape twoPadTiltedOverhangOnPlateMm(double tx, double ty, double tiltRadians) {
    const TopoDS_Shape raw = twoPadOverhangLocalMm(6.0, 4.0);
    gp_Trsf tilt;
    tilt.SetRotation(gp_Ax1(gp_Pnt(20.0, 10.0, 6.0), gp_Dir(0.0, 1.0, 0.0)), tiltRadians);
    BRepBuilderAPI_Transform tiltedX(raw, tilt, Standard_True);
    double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
    aabbOfShape(tiltedX.Shape(), &xmin, &ymin, &zmin, &xmax, &ymax, &zmax);
    gp_Trsf place;
    place.SetTranslation(gp_Vec(tx - xmin, ty - ymin, -zmin));
    BRepBuilderAPI_Transform placedX(tiltedX.Shape(), place, Standard_True);
    return placedX.Shape();
}


} // namespace

TEST(SlmSupportPlan, GeneratesEditableSupportForElevatedFixture) {
    steplens::slm::support::SupportPlan plan;
    // 底面 z=20 > 0 的夹具零件。
    plan.setFixturePart(elevatedBox("fixture", 40.0, 30.0, 25.0, 50.0, 60.0, 20.0));
    EXPECT_EQ(plan.generateEditableSupports(), 1u);
    ASSERT_EQ(plan.supportCount(), 1u);
    EXPECT_FALSE(plan.supports().front().suppressed);
    const auto world = steplens::slm::support::worldAabbOf(plan.supports().front());
    EXPECT_NEAR(world.min.z, 0.0, 1e-9);
    EXPECT_NEAR(world.max.z, 20.0, 1e-9);
    EXPECT_TRUE(plan.check().mayExport());
}

TEST(SlmSupportPlan, SuppressRemovesSupportFromExportSet) {
    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(elevatedBox("fixture", 40.0, 30.0, 25.0, 50.0, 60.0, 20.0));
    ASSERT_EQ(plan.generateEditableSupports(), 1u);
    const std::string id = plan.supports().front().id;
    ASSERT_TRUE(plan.suppress(id));
    EXPECT_TRUE(plan.find(id)->suppressed);
    EXPECT_TRUE(plan.exportableSupports().empty());
    EXPECT_EQ(plan.check().status, steplens::slm::support::SupportCheckStatus::EmptyActiveSet);
    EXPECT_FALSE(plan.check().mayExport());
}

TEST(SlmSupportPlan, LocalAdjustChangesMeasurableGeometry) {
    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(elevatedBox("fixture", 40.0, 30.0, 25.0, 50.0, 60.0, 20.0));
    ASSERT_EQ(plan.generateEditableSupports(), 1u);
    const std::string id = plan.supports().front().id;
    const auto before = steplens::slm::support::worldAabbOf(*plan.find(id));
    ASSERT_TRUE(plan.adjust(id, 5.0, -3.0, 8.0, 7.0));
    const auto after = steplens::slm::support::worldAabbOf(*plan.find(id));
    EXPECT_NEAR(after.sizeX(), 8.0, 1e-9);
    EXPECT_NEAR(after.sizeY(), 7.0, 1e-9);
    EXPECT_NEAR(after.sizeZ(), before.sizeZ(), 1e-9);
    const double beforeCx = 0.5 * (before.min.x + before.max.x);
    const double afterCx = 0.5 * (after.min.x + after.max.x);
    const double beforeCy = 0.5 * (before.min.y + before.max.y);
    const double afterCy = 0.5 * (after.min.y + after.max.y);
    EXPECT_NEAR(afterCx - beforeCx, 5.0, 1e-9);
    EXPECT_NEAR(afterCy - beforeCy, -3.0, 1e-9);
}

TEST(SlmSupportPlan, InterferenceFailsOnDeepOverlapAndPassesOnLegalContact) {
    steplens::slm::support::SupportPlan legal;
    legal.setFixturePart(elevatedBox("fixture", 40.0, 30.0, 25.0, 50.0, 60.0, 20.0));
    ASSERT_EQ(legal.generateEditableSupports(), 1u);
    auto result = legal.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::Pass);
    EXPECT_TRUE(result.mayExport());

    steplens::slm::support::SupportPlan deep;
    deep.setFixturePart(elevatedBox("fixture", 40.0, 30.0, 25.0, 50.0, 60.0, 20.0));
    ASSERT_EQ(deep.generateEditableSupports(), 1u);
    const std::string deepId = deep.supports().front().id;
    // 局部调整：把支撑高度拉到穿入零件深处（远超附着带）。
    steplens::slm::layout::RigidPoseMm deepPose = deep.supports().front().pose;
    ASSERT_TRUE(
        deep.setGeometry(deepId, steplens::slm::layout::makeBoxFromOrigin(16.0, 12.0, 35.0), deepPose));
    result = deep.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::InterferenceFailed);
    EXPECT_NE(result.message.find("second-pass-obvious-interference"), std::string::npos);
    EXPECT_FALSE(result.mayExport());
}

// 独立打中 opened 分类器 IN 枝：须有已摆放 Solid；穿入且超 0.5 mm 附着带 → InterferenceFailed。
// 若「顶须贴 zmin」短路分类器、或删掉 supportPenetratesSolidAboveAttachmentBand，本测应失败
// （只会落到 FootprintFailed / 仅 AABB 字样，缺 classifier-in-above-attachment-band）。
TEST(SlmSupportPlan, OpenedClassifierInAboveAttachmentBandFails) {
    const double sx = 40.0;
    const double sy = 30.0;
    const double sz = 25.0;
    const double tx = 50.0;
    const double ty = 60.0;
    const double tz = 20.0;

    steplens::slm::support::SupportPlan legal;
    legal.setFixturePart(elevatedBox("fixture", sx, sy, sz, tx, ty, tz));
    legal.setPlacedFixtureShapeMm(elevatedBoxSolidMm(sx, sy, sz, tx, ty, tz));
    legal.setLoftBodyContact(false);
    ASSERT_EQ(legal.generateEditableSupports(), 1u);
    auto result = legal.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::Pass) << result.message;
    EXPECT_TRUE(result.mayExport());
    EXPECT_EQ(result.message.find("classifier-in-above-attachment-band"), std::string::npos);

    steplens::slm::support::SupportPlan penetrate;
    penetrate.setFixturePart(elevatedBox("fixture", sx, sy, sz, tx, ty, tz));
    penetrate.setPlacedFixtureShapeMm(elevatedBoxSolidMm(sx, sy, sz, tx, ty, tz));
    penetrate.setLoftBodyContact(false);
    ASSERT_EQ(penetrate.generateEditableSupports(), 1u);
    const std::string id = penetrate.supports().front().id;
    steplens::slm::layout::RigidPoseMm pose = penetrate.supports().front().pose;
    // 顶远超 zmin+0.5，中心 XY 落在 Solid 内 → 分类器 IN。
    ASSERT_TRUE(penetrate.setGeometry(id, steplens::slm::layout::makeBoxFromOrigin(16.0, 12.0, 35.0), pose));
    result = penetrate.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::InterferenceFailed)
        << result.message;
    EXPECT_NE(result.message.find("second-pass-obvious-interference"), std::string::npos) << result.message;
    EXPECT_NE(result.message.find("进入已摆放形体内部"), std::string::npos) << result.message;
    EXPECT_NE(result.message.find("classifier-in-above-attachment-band"), std::string::npos)
        << result.message;
    EXPECT_EQ(result.message.find("支撑顶面未落在已摆放形体底面附着带内"), std::string::npos)
        << result.message;
    EXPECT_FALSE(result.mayExport());
}

TEST(SlmSupportPlan, UnsuppressedSupportPairAabbCrossFails) {
    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(elevatedBox("fixture", 80.0, 80.0, 25.0, 50.0, 60.0, 20.0));
    ASSERT_EQ(plan.generateEditableSupports(), 1u);
    ASSERT_EQ(plan.generateEditableSupports(), 1u);
    ASSERT_EQ(plan.supportCount(), 2u);
    const std::string id0 = plan.supports()[0].id;
    const std::string id1 = plan.supports()[1].id;
    steplens::slm::layout::RigidPoseMm pose0{{55.0, 65.0, 0.0}, 0.0};
    steplens::slm::layout::RigidPoseMm pose1{{58.0, 68.0, 0.0}, 0.0};
    ASSERT_TRUE(plan.setGeometry(id0, steplens::slm::layout::makeBoxFromOrigin(10.0, 10.0, 20.0), pose0));
    ASSERT_TRUE(plan.setGeometry(id1, steplens::slm::layout::makeBoxFromOrigin(10.0, 10.0, 20.0), pose1));
    const auto result = plan.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::InterferenceFailed);
    EXPECT_NE(result.message.find("second-pass-obvious-interference"), std::string::npos);
    EXPECT_FALSE(result.mayExport());
}

TEST(SlmSupportPlan, RejectsEnvelopeOverflowAndTopFullZ420) {
    steplens::slm::support::SupportPlan overZ;
    overZ.setFixturePart(elevatedBox("fixture", 10.0, 10.0, 10.0, 10.0, 10.0, 50.0));
    ASSERT_EQ(overZ.generateEditableSupports(), 1u);
    steplens::slm::layout::RigidPoseMm tallPose{{10.0, 10.0, 0.0}, 0.0};
    ASSERT_TRUE(overZ.setGeometry(overZ.supports().front().id,
                                  steplens::slm::layout::makeBoxFromOrigin(10.0, 10.0, 500.0), tallPose));
    auto result = overZ.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::EnvelopeFailed);
    EXPECT_EQ(result.envelopeVerdict, steplens::slm::EnvelopeVerdict::RejectExceedsZ);
    EXPECT_FALSE(result.mayExport());

    steplens::slm::support::SupportPlan topFull;
    topFull.setFixturePart(elevatedBox("fixture", 10.0, 10.0, 10.0, 10.0, 10.0, 50.0));
    ASSERT_EQ(topFull.generateEditableSupports(), 1u);
    steplens::slm::layout::RigidPoseMm topPose{{10.0, 10.0, 0.0}, 0.0};
    ASSERT_TRUE(topFull.setGeometry(topFull.supports().front().id,
                                    steplens::slm::layout::makeBoxFromOrigin(10.0, 10.0, 420.0), topPose));
    result = topFull.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::EnvelopeFailed);
    EXPECT_EQ(result.envelopeVerdict, steplens::slm::EnvelopeVerdict::RejectZTopFull);
    EXPECT_FALSE(result.mayExport());

    steplens::slm::support::SupportPlan overXy;
    overXy.setFixturePart(elevatedBox("fixture", 10.0, 10.0, 10.0, 10.0, 10.0, 20.0));
    ASSERT_EQ(overXy.generateEditableSupports(), 1u);
    steplens::slm::layout::RigidPoseMm xyPose{{400.0, 10.0, 0.0}, 0.0}; // max.x = 450 > 425
    ASSERT_TRUE(overXy.setGeometry(overXy.supports().front().id,
                                   steplens::slm::layout::makeBoxFromOrigin(50.0, 50.0, 20.0), xyPose));
    result = overXy.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::EnvelopeFailed);
    EXPECT_FALSE(result.mayExport());
}

TEST(SlmSupportPlan, CompensationMeshSameAabbDifferentBottomYieldsDifferentSupports) {
    const double tx = 80.0;
    const double ty = 90.0;
    const double tz = 15.0;
    const TopoDS_Shape solidBox = elevatedBoxSolidMm(40.0, 20.0, 10.0, tx, ty, tz);
    const TopoDS_Shape twoPad = translateShapeMm(twoPadBridgeLocalMm(), tx, ty, tz);

    double bx0 = 0, by0 = 0, bz0 = 0, bx1 = 0, by1 = 0, bz1 = 0;
    double px0 = 0, py0 = 0, pz0 = 0, px1 = 0, py1 = 0, pz1 = 0;
    aabbOfShape(solidBox, &bx0, &by0, &bz0, &bx1, &by1, &bz1);
    aabbOfShape(twoPad, &px0, &py0, &pz0, &px1, &py1, &pz1);
    EXPECT_NEAR(bx0, px0, 1.0e-3);
    EXPECT_NEAR(by0, py0, 1.0e-3);
    EXPECT_NEAR(bz0, pz0, 1.0e-3);
    EXPECT_NEAR(bx1, px1, 1.0e-3);
    EXPECT_NEAR(by1, py1, 1.0e-3);
    EXPECT_NEAR(bz1, pz1, 1.0e-3);

    auto partFor = [&](const TopoDS_Shape& shape, const char* id) {
        double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
        aabbOfShape(shape, &xmin, &ymin, &zmin, &xmax, &ymax, &zmax);
        steplens::slm::layout::PlacedPart part;
        part.id = id;
        part.localBox = {{0.0, 0.0, 0.0}, {xmax - xmin, ymax - ymin, zmax - zmin}};
        part.pose.translation = {xmin, ymin, zmin};
        part.pose.yawRadians = 0.0;
        return part;
    };

    steplens::slm::support::SupportPlan boxPlan;
    boxPlan.setFixturePart(partFor(solidBox, "box"));
    boxPlan.setPlacedFixtureShapeMm(solidBox);
    ASSERT_GE(boxPlan.generateFromCompensationMesh(), 1u);
    EXPECT_TRUE(boxPlan.lastGenerateMeshDriven());
    EXPECT_FALSE(boxPlan.lastGenerateMeshFailed());

    steplens::slm::support::SupportPlan padPlan;
    padPlan.setFixturePart(partFor(twoPad, "pads"));
    padPlan.setPlacedFixtureShapeMm(twoPad);
    ASSERT_GE(padPlan.generateFromCompensationMesh(), 1u);
    EXPECT_TRUE(padPlan.lastGenerateMeshDriven());

    // 方案 R 后 generateEditableSupports（有形体）走第一遍网格，不再是与网格无关的 40% 规则棱柱。
    // 此处仅确认第二遍 generateFromCompensationMesh 口径未被改回规则棱柱；第一遍差异见 FirstPass* 测例。
    steplens::slm::support::SupportPlan boxFirst;
    boxFirst.setFixturePart(partFor(solidBox, "box-first"));
    boxFirst.setPlacedFixtureShapeMm(solidBox);
    ASSERT_GE(boxFirst.generateEditableSupports(), 1u);
    EXPECT_TRUE(boxFirst.lastGenerateFirstPassMeshDriven());
    EXPECT_FALSE(boxFirst.lastGenerateMeshDriven());

    const auto& boxSup = boxPlan.exportableSupports();
    const auto& padSup = padPlan.exportableSupports();
    ASSERT_FALSE(boxSup.empty());
    ASSERT_FALSE(padSup.empty());
    bool different = boxSup.size() != padSup.size();
    if (!different) {
        const auto bw = steplens::slm::support::worldAabbOf(boxSup.front());
        const auto pw = steplens::slm::support::worldAabbOf(padSup.front());
        const double bcx = 0.5 * (bw.min.x + bw.max.x);
        const double bcy = 0.5 * (bw.min.y + bw.max.y);
        const double pcx = 0.5 * (pw.min.x + pw.max.x);
        const double pcy = 0.5 * (pw.min.y + pw.max.y);
        different = std::abs(bcx - pcx) > 2.0 || std::abs(bcy - pcy) > 2.0 ||
                    std::abs(bw.sizeX() - pw.sizeX()) > 2.0 || std::abs(bw.sizeY() - pw.sizeY()) > 2.0;
    }
    EXPECT_TRUE(different) << "mesh-driven supports must differ for same AABB / different bottom mesh";
    EXPECT_GE(padSup.size(), 2u) << "two-pad bottom mesh should yield multiple supports";

    EXPECT_TRUE(boxPlan.check().mayExport()) << boxPlan.check().message;
    EXPECT_TRUE(padPlan.check().mayExport()) << padPlan.check().message;

    const auto boxBytes = boxPlan.serializeForSave();
    const std::string boxText(boxBytes.begin(), boxBytes.end());
    EXPECT_NE(boxText.find(steplens::slm::support::kRealCompensationMeshSupportMin), std::string::npos);
    EXPECT_NE(boxText.find(steplens::slm::support::kCompensationSolidMeshDriven), std::string::npos);
    EXPECT_NE(boxText.find("not-calibrated"), std::string::npos);
    EXPECT_NE(boxText.find("not-compensation-effect"), std::string::npos);
    EXPECT_NE(boxText.find("not-LOCK-ARCH-1-or-3-unconditional-close"), std::string::npos);
    EXPECT_NE(boxText.find("not-machine-ready"), std::string::npos);
    EXPECT_EQ(boxText.find(steplens::slm::support::kNotRealCompensationMeshSupport), std::string::npos);
}

TEST(SlmSupportPlan, CompensationMeshTopAdheresToBottomSurface) {
    const TopoDS_Shape solid = elevatedBoxSolidMm(30.0, 24.0, 12.0, 70.0, 80.0, 18.0);
    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(elevatedBox("mesh-adhere", 30.0, 24.0, 12.0, 70.0, 80.0, 18.0));
    plan.setPlacedFixtureShapeMm(solid);
    ASSERT_GE(plan.generateFromCompensationMesh(), 1u);
    EXPECT_TRUE(plan.lastGenerateMeshDriven());
    const auto checked = plan.check();
    EXPECT_TRUE(checked.mayExport()) << checked.message;
    for (const auto& support : plan.exportableSupports()) {
        const auto world = steplens::slm::support::worldAabbOf(support);
        EXPECT_NEAR(world.max.z, 18.0, steplens::slm::support::kAttachmentBandMm + 1.0e-3);
        EXPECT_GT(world.min.z, -1.0e-9);
    }
}

// 近底两垫块相同、AABB 相同，但更高悬垂下表面高度不同 → 第二遍支撑集合可测不同。
// 既有近底两垫块对照不能代替本条（差异须来自更高悬垂层，而非仅近底）。
TEST(SlmSupportPlan, CompensationMeshSameBottomDifferentOverhangYieldsDifferentSupports) {
    const double tx = 85.0;
    const double ty = 95.0;
    const double tz = 16.0;
    // 同外包 40×20×10：桥下表面分别在局部 z=6 与 z=8。
    const TopoDS_Shape lowOverhang = translateShapeMm(twoPadOverhangLocalMm(6.0, 4.0), tx, ty, tz);
    const TopoDS_Shape highOverhang = translateShapeMm(twoPadOverhangLocalMm(8.0, 2.0), tx, ty, tz);

    double ax0 = 0, ay0 = 0, az0 = 0, ax1 = 0, ay1 = 0, az1 = 0;
    double bx0 = 0, by0 = 0, bz0 = 0, bx1 = 0, by1 = 0, bz1 = 0;
    aabbOfShape(lowOverhang, &ax0, &ay0, &az0, &ax1, &ay1, &az1);
    aabbOfShape(highOverhang, &bx0, &by0, &bz0, &bx1, &by1, &bz1);
    EXPECT_NEAR(ax0, bx0, 1.0e-3);
    EXPECT_NEAR(ay0, by0, 1.0e-3);
    EXPECT_NEAR(az0, bz0, 1.0e-3);
    EXPECT_NEAR(ax1, bx1, 1.0e-3);
    EXPECT_NEAR(ay1, by1, 1.0e-3);
    EXPECT_NEAR(az1, bz1, 1.0e-3);

    auto partFor = [&](const TopoDS_Shape& shape, const char* id) {
        double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
        aabbOfShape(shape, &xmin, &ymin, &zmin, &xmax, &ymax, &zmax);
        steplens::slm::layout::PlacedPart part;
        part.id = id;
        part.localBox = {{0.0, 0.0, 0.0}, {xmax - xmin, ymax - ymin, zmax - zmin}};
        part.pose.translation = {xmin, ymin, zmin};
        part.pose.yawRadians = 0.0;
        return part;
    };

    steplens::slm::support::SupportPlan lowPlan;
    lowPlan.setFixturePart(partFor(lowOverhang, "overhang-low"));
    lowPlan.setPlacedFixtureShapeMm(lowOverhang);
    ASSERT_GE(lowPlan.generateFromCompensationMesh(), 1u);
    EXPECT_TRUE(lowPlan.lastGenerateMeshDriven());

    steplens::slm::support::SupportPlan highPlan;
    highPlan.setFixturePart(partFor(highOverhang, "overhang-high"));
    highPlan.setPlacedFixtureShapeMm(highOverhang);
    ASSERT_GE(highPlan.generateFromCompensationMesh(), 1u);
    EXPECT_TRUE(highPlan.lastGenerateMeshDriven());

    const auto& lowSup = lowPlan.exportableSupports();
    const auto& highSup = highPlan.exportableSupports();
    ASSERT_FALSE(lowSup.empty());
    ASSERT_FALSE(highSup.empty());

    auto maxTopZ = [](const std::vector<steplens::slm::support::SupportDefinition>& supports) {
        double mz = -1.0e9;
        for (const auto& s : supports) {
            mz = std::max(mz, steplens::slm::support::worldAabbOf(s).max.z);
        }
        return mz;
    };
    const double lowTop = maxTopZ(lowSup);
    const double highTop = maxTopZ(highSup);
    // 悬垂下表面分别约 tz+6 与 tz+8；最高支撑顶须可测不同。
    EXPECT_NEAR(lowTop, tz + 6.0, 1.0);
    EXPECT_NEAR(highTop, tz + 8.0, 1.0);
    EXPECT_GT(std::abs(highTop - lowTop), 1.0) << "higher overhang underside must change support top height";

    bool different = lowSup.size() != highSup.size() || std::abs(highTop - lowTop) > 1.0;
    if (!different) {
        for (std::size_t i = 0; i < lowSup.size() && i < highSup.size(); ++i) {
            const auto lw = steplens::slm::support::worldAabbOf(lowSup[i]);
            const auto hw = steplens::slm::support::worldAabbOf(highSup[i]);
            if (std::abs(lw.max.z - hw.max.z) > 1.0 || std::abs(lw.sizeX() - hw.sizeX()) > 2.0 ||
                std::abs(lw.sizeY() - hw.sizeY()) > 2.0) {
                different = true;
                break;
            }
        }
    }
    EXPECT_TRUE(different) << "same AABB/near-bottom but different overhang must differ supports";

    // 须同时保留近底垫块支撑与更高悬垂支撑（高度分层聚类，不得并成一簇）。
    EXPECT_GE(lowSup.size(), 3u) << "two pads + overhang underside should yield >=3 supports";
    EXPECT_GE(highSup.size(), 3u);

    EXPECT_TRUE(lowPlan.check().mayExport()) << lowPlan.check().message;
    EXPECT_TRUE(highPlan.check().mayExport()) << highPlan.check().message;

    const auto bytes = lowPlan.serializeForSave();
    const std::string text(bytes.begin(), bytes.end());
    EXPECT_NE(text.find(steplens::slm::support::kRealCompensationMeshSupportMin), std::string::npos);
    EXPECT_NE(text.find(steplens::slm::support::kCompensationSolidMeshDriven), std::string::npos);
    EXPECT_NE(text.find("not-calibrated"), std::string::npos);
    EXPECT_NE(text.find("not-compensation-effect"), std::string::npos);
    EXPECT_NE(text.find("not-LOCK-ARCH-1-or-3-unconditional-close"), std::string::npos);
    EXPECT_NE(text.find("not-machine-ready"), std::string::npos);
    EXPECT_EQ(text.find(steplens::slm::support::kNotRealCompensationMeshSupport), std::string::npos);
}

// 网格驱动：柱身边缘进入实体、中心线仍在空腔 → InterferenceFailed 且不得导出。
// 仅采中心线会漏判；不得与中心穿入测例互相替代。
TEST(SlmSupportPlan, MeshDrivenColumnEdgePenetrationCenterInCavityFails) {
    const double tx = 90.0;
    const double ty = 100.0;
    const double tz = 14.0;
    const TopoDS_Shape overhang = translateShapeMm(twoPadOverhangLocalMm(6.0, 4.0), tx, ty, tz);

    double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
    aabbOfShape(overhang, &xmin, &ymin, &zmin, &xmax, &ymax, &zmax);
    steplens::slm::layout::PlacedPart part;
    part.id = "edge-penetrate";
    part.localBox = {{0.0, 0.0, 0.0}, {xmax - xmin, ymax - ymin, zmax - zmin}};
    part.pose.translation = {xmin, ymin, zmin};
    part.pose.yawRadians = 0.0;

    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(part);
    plan.setPlacedFixtureShapeMm(overhang);
    ASSERT_GE(plan.generateFromCompensationMesh(), 1u);
    EXPECT_TRUE(plan.lastGenerateMeshDriven());
    ASSERT_TRUE(plan.check().mayExport()) << plan.check().message;

    // 左垫块 x∈[tx,tx+10]；间隙 (tx+10,tx+30)。中心 tx+20，半宽 11 → 左缘 tx+9 入垫块。
    // 顶低于桥下表面（tz+6），避免中心线穿桥；仅边缘入垫块实体。
    const auto edgeBox = steplens::slm::layout::makeBoxFromOrigin(22.0, 8.0, tz + 4.0);
    steplens::slm::layout::RigidPoseMm edgePose;
    edgePose.translation = {tx + 20.0 - 11.0, ty + 6.0, 0.0};

    std::string keepId;
    for (const auto& s : plan.supports()) {
        if (keepId.empty()) {
            keepId = s.id;
            continue;
        }
        ASSERT_TRUE(plan.suppress(s.id));
    }
    ASSERT_FALSE(keepId.empty());
    ASSERT_TRUE(plan.setGeometry(keepId, edgeBox, edgePose));

    const auto world = steplens::slm::support::worldAabbOf(*plan.find(keepId));
    EXPECT_NEAR(world.min.z, 0.0, 1.0e-6);
    EXPECT_LT(world.max.z, tz + 6.0);
    const double cx = 0.5 * (world.min.x + world.max.x);
    EXPECT_GT(cx, tx + 10.0);
    EXPECT_LT(cx, tx + 30.0);
    EXPECT_LT(world.min.x, tx + 10.0);

    const auto result = plan.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::InterferenceFailed)
        << result.message;
    EXPECT_NE(result.message.find("classifier-in-above-attachment-band"), std::string::npos)
        << result.message;
    EXPECT_FALSE(result.mayExport());
}

// 网格驱动：自底板升起、顶面不超过实体顶，但柱身在高于近底附着带处进入实体 → InterferenceFailed。
// 近底单点采样会漏判（中心在底空腔）；既有浮空/撑出顶面失败测例不能代替本条。
TEST(SlmSupportPlan, MeshDrivenFloorRisePenetrationAboveAttachmentBandFails) {
    const double tx = 90.0;
    const double ty = 100.0;
    const double tz = 14.0;
    const TopoDS_Shape overhang = translateShapeMm(twoPadOverhangLocalMm(6.0, 4.0), tx, ty, tz);

    double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
    aabbOfShape(overhang, &xmin, &ymin, &zmin, &xmax, &ymax, &zmax);
    steplens::slm::layout::PlacedPart part;
    part.id = "overhang-penetrate";
    part.localBox = {{0.0, 0.0, 0.0}, {xmax - xmin, ymax - ymin, zmax - zmin}};
    part.pose.translation = {xmin, ymin, zmin};
    part.pose.yawRadians = 0.0;

    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(part);
    plan.setPlacedFixtureShapeMm(overhang);
    ASSERT_GE(plan.generateFromCompensationMesh(), 1u);
    EXPECT_TRUE(plan.lastGenerateMeshDriven());
    ASSERT_TRUE(plan.check().mayExport()) << plan.check().message;

    // 选最高顶面支撑（悬垂下表面簇），拉高使其穿过桥体仍不超过实体顶。
    std::string targetId;
    double bestTop = -1.0e9;
    steplens::slm::layout::LocalAabbMm targetBox{};
    steplens::slm::layout::RigidPoseMm targetPose{};
    for (const auto& s : plan.exportableSupports()) {
        const auto w = steplens::slm::support::worldAabbOf(s);
        if (w.max.z > bestTop) {
            bestTop = w.max.z;
            targetId = s.id;
            targetBox = s.localBox;
            targetPose = s.pose;
        }
    }
    ASSERT_FALSE(targetId.empty());
    EXPECT_NEAR(bestTop, tz + 6.0, 1.0);

    const double penetrateTop = zmax - 0.3; // ≤ 实体顶，且深入桥体（桥约 tz+6..tz+10）
    ASSERT_GT(penetrateTop, tz + 6.5);
    const double height = penetrateTop - targetPose.translation.z;
    ASSERT_GT(height, 0.0);
    ASSERT_TRUE(plan.setGeometry(
        targetId, steplens::slm::layout::makeBoxFromOrigin(targetBox.sizeX(), targetBox.sizeY(), height),
        targetPose));
    const auto penetrated = steplens::slm::support::worldAabbOf(*plan.find(targetId));
    EXPECT_NEAR(penetrated.min.z, 0.0, 1.0e-6);
    EXPECT_LE(penetrated.max.z, zmax + 1.0e-9);
    EXPECT_GT(penetrated.max.z, tz + 6.5);

    const auto result = plan.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::InterferenceFailed)
        << result.message;
    EXPECT_NE(result.message.find("second-pass-obvious-interference"), std::string::npos) << result.message;
    EXPECT_NE(result.message.find("classifier-in-above-attachment-band"), std::string::npos)
        << result.message;
    EXPECT_FALSE(result.mayExport());
}

// 网格驱动：窄刺落在既有 9 点截面采样之外（四分点），点采样会漏判；交集体积须失败且不得导出。
TEST(SlmSupportPlan, MeshDrivenNarrowSectionInteriorPenetrationFails) {
    const double tx = 90.0;
    const double ty = 100.0;
    const double tz = 14.0;
    // 两垫块 + 桥，并在空腔四分点处加细刺（不落在中心/角/边中点）。
    const TopoDS_Shape padsBridge = twoPadOverhangLocalMm(6.0, 4.0);
    // 计划柱：中心 (20,10)、半宽 10×6 → 截面 x[10,30] y[4,16]；9 点 x∈{10,20,30} y∈{4,10,16}。
    // 四分点 (15,7) 落在点阵空隙；细刺 0.8×0.8×[2,5.5]。
    const TopoDS_Shape spike = BRepPrimAPI_MakeBox(gp_Pnt(14.6, 6.6, 2.0), gp_Pnt(15.4, 7.4, 5.5)).Shape();
    BRepAlgoAPI_Fuse fuseSpike(padsBridge, spike);
    fuseSpike.Build();
    ASSERT_TRUE(fuseSpike.IsDone());
    const TopoDS_Shape overhang = translateShapeMm(fuseSpike.Shape(), tx, ty, tz);

    double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
    aabbOfShape(overhang, &xmin, &ymin, &zmin, &xmax, &ymax, &zmax);
    steplens::slm::layout::PlacedPart part;
    part.id = "narrow-section-penetrate";
    part.localBox = {{0.0, 0.0, 0.0}, {xmax - xmin, ymax - ymin, zmax - zmin}};
    part.pose.translation = {xmin, ymin, zmin};
    part.pose.yawRadians = 0.0;

    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(part);
    plan.setPlacedFixtureShapeMm(overhang);
    ASSERT_GE(plan.generateFromCompensationMesh(), 1u);
    EXPECT_TRUE(plan.lastGenerateMeshDriven());
    ASSERT_TRUE(plan.check().mayExport()) << plan.check().message;

    const auto narrowBox = steplens::slm::layout::makeBoxFromOrigin(20.0, 12.0, tz + 5.5);
    steplens::slm::layout::RigidPoseMm narrowPose;
    narrowPose.translation = {tx + 20.0 - 10.0, ty + 10.0 - 6.0, 0.0};

    std::string keepId;
    for (const auto& s : plan.supports()) {
        if (keepId.empty()) {
            keepId = s.id;
            continue;
        }
        ASSERT_TRUE(plan.suppress(s.id));
    }
    ASSERT_FALSE(keepId.empty());
    ASSERT_TRUE(plan.setGeometry(keepId, narrowBox, narrowPose));

    const auto world = steplens::slm::support::worldAabbOf(*plan.find(keepId));
    EXPECT_NEAR(world.min.z, 0.0, 1.0e-6);
    EXPECT_GT(world.max.z, zmin + 0.5);
    EXPECT_LT(world.max.z, tz + 6.0);
    // 确认既有 9 点 XY 均不落入细刺外包（回归：点采样会漏、体积交不得漏）。
    const double spikeX0 = tx + 14.6;
    const double spikeX1 = tx + 15.4;
    const double spikeY0 = ty + 6.6;
    const double spikeY1 = ty + 7.4;
    const double sampleXs[3] = {world.min.x, 0.5 * (world.min.x + world.max.x), world.max.x};
    const double sampleYs[3] = {world.min.y, 0.5 * (world.min.y + world.max.y), world.max.y};
    for (double sx : sampleXs) {
        for (double sy : sampleYs) {
            EXPECT_FALSE(sx >= spikeX0 && sx <= spikeX1 && sy >= spikeY0 && sy <= spikeY1)
                << "sample (" << sx << "," << sy << ") must miss narrow spike";
        }
    }

    const auto result = plan.check();
    EXPECT_EQ(result.status, steplens::slm::support::SupportCheckStatus::InterferenceFailed)
        << result.message;
    EXPECT_NE(result.message.find("classifier-in-above-attachment-band"), std::string::npos)
        << result.message;
    EXPECT_FALSE(result.mayExport());
}

TEST(SlmSupportPlan, CompensationMeshFailureKeepsNegativeMarker) {
    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(elevatedBox("mesh-fail", 20.0, 20.0, 10.0, 40.0, 50.0, 12.0));
    // 空形体：网格化失败，不得写正向标记，须保留否定串。
    plan.setPlacedFixtureShapeMm(TopoDS_Shape());
    EXPECT_EQ(plan.generateFromCompensationMesh(), 0u);
    EXPECT_FALSE(plan.lastGenerateMeshDriven());
    EXPECT_TRUE(plan.lastGenerateMeshFailed());
    EXPECT_FALSE(plan.check().mayExport());
    const auto bytes = plan.serializeForSave();
    const std::string text(bytes.begin(), bytes.end());
    EXPECT_EQ(text.find(steplens::slm::support::kRealCompensationMeshSupportMin), std::string::npos);
    EXPECT_NE(text.find(steplens::slm::support::kNotRealCompensationMeshSupport), std::string::npos);
}

// 方案 R：AABB 接近、下表面三角面不同 → 第一遍支撑集合可测不同（不得仅靠近底截面缩放单根棱柱）。
TEST(SlmSupportPlan, FirstPassMeshSameAabbDifferentBottomYieldsDifferentSupports) {
    const double tx = 80.0;
    const double ty = 90.0;
    const double tz = 15.0;
    const TopoDS_Shape solidBox = elevatedBoxSolidMm(40.0, 20.0, 10.0, tx, ty, tz);
    const TopoDS_Shape twoPad = translateShapeMm(twoPadBridgeLocalMm(), tx, ty, tz);

    double bx0 = 0, by0 = 0, bz0 = 0, bx1 = 0, by1 = 0, bz1 = 0;
    double px0 = 0, py0 = 0, pz0 = 0, px1 = 0, py1 = 0, pz1 = 0;
    aabbOfShape(solidBox, &bx0, &by0, &bz0, &bx1, &by1, &bz1);
    aabbOfShape(twoPad, &px0, &py0, &pz0, &px1, &py1, &pz1);
    EXPECT_NEAR(bx0, px0, 1.0e-3);
    EXPECT_NEAR(by0, py0, 1.0e-3);
    EXPECT_NEAR(bz0, pz0, 1.0e-3);
    EXPECT_NEAR(bx1, px1, 1.0e-3);
    EXPECT_NEAR(by1, py1, 1.0e-3);
    EXPECT_NEAR(bz1, pz1, 1.0e-3);

    auto partFor = [&](const TopoDS_Shape& shape, const char* id) {
        double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
        aabbOfShape(shape, &xmin, &ymin, &zmin, &xmax, &ymax, &zmax);
        steplens::slm::layout::PlacedPart part;
        part.id = id;
        part.localBox = {{0.0, 0.0, 0.0}, {xmax - xmin, ymax - ymin, zmax - zmin}};
        part.pose.translation = {xmin, ymin, zmin};
        part.pose.yawRadians = 0.0;
        return part;
    };

    steplens::slm::support::SupportPlan boxPlan;
    boxPlan.setFixturePart(partFor(solidBox, "first-box"));
    boxPlan.setPlacedFixtureShapeMm(solidBox);
    ASSERT_GE(boxPlan.generateEditableSupports(), 1u);
    EXPECT_TRUE(boxPlan.lastGenerateFirstPassMeshDriven());
    EXPECT_FALSE(boxPlan.lastGenerateMeshDriven());
    EXPECT_FALSE(boxPlan.lastGenerateFirstPassMeshFailed());

    steplens::slm::support::SupportPlan padPlan;
    padPlan.setFixturePart(partFor(twoPad, "first-pads"));
    padPlan.setPlacedFixtureShapeMm(twoPad);
    ASSERT_GE(padPlan.generateEditableSupports(), 1u);
    EXPECT_TRUE(padPlan.lastGenerateFirstPassMeshDriven());
    EXPECT_FALSE(padPlan.lastGenerateMeshDriven());

    const auto& boxSup = boxPlan.exportableSupports();
    const auto& padSup = padPlan.exportableSupports();
    ASSERT_FALSE(boxSup.empty());
    ASSERT_FALSE(padSup.empty());
    bool different = boxSup.size() != padSup.size();
    if (!different) {
        const auto bw = steplens::slm::support::worldAabbOf(boxSup.front());
        const auto pw = steplens::slm::support::worldAabbOf(padSup.front());
        const double bcx = 0.5 * (bw.min.x + bw.max.x);
        const double bcy = 0.5 * (bw.min.y + bw.max.y);
        const double pcx = 0.5 * (pw.min.x + pw.max.x);
        const double pcy = 0.5 * (pw.min.y + pw.max.y);
        different = std::abs(bcx - pcx) > 2.0 || std::abs(bcy - pcy) > 2.0 ||
                    std::abs(bw.sizeX() - pw.sizeX()) > 2.0 || std::abs(bw.sizeY() - pw.sizeY()) > 2.0 ||
                    std::abs(bw.max.z - pw.max.z) > 1.0;
    }
    EXPECT_TRUE(different) << "first-pass mesh supports must differ for same AABB / different underside";
    EXPECT_GE(padSup.size(), 2u) << "two-pad underside should yield multiple first-pass supports";

    EXPECT_TRUE(boxPlan.check().mayExport()) << boxPlan.check().message;
    EXPECT_TRUE(padPlan.check().mayExport()) << padPlan.check().message;

    const auto boxBytes = boxPlan.serializeForSave();
    const std::string boxText(boxBytes.begin(), boxBytes.end());
    EXPECT_NE(boxText.find(steplens::slm::support::kRealFirstPassMeshSupportMin), std::string::npos);
    EXPECT_NE(boxText.find(steplens::slm::support::kOpenedPlacedShapeMeshDriven), std::string::npos);
    EXPECT_NE(boxText.find("not-calibrated"), std::string::npos);
    EXPECT_NE(boxText.find("not-compensation-effect"), std::string::npos);
    EXPECT_NE(boxText.find("not-LOCK-ARCH-1-or-3-unconditional-close"), std::string::npos);
    EXPECT_NE(boxText.find("not-machine-ready"), std::string::npos);
    EXPECT_EQ(boxText.find(steplens::slm::support::kRealCompensationMeshSupportMin), std::string::npos);
    EXPECT_EQ(boxText.find(steplens::slm::support::kNotRealFirstPassMeshSupport), std::string::npos);
}

// 方案 R：高于近底带的朝下悬垂面 → 第一遍支撑顶面落到对应下表面。
TEST(SlmSupportPlan, FirstPassMeshOverhangTopLandsOnDownwardSurface) {
    const double tx = 85.0;
    const double ty = 95.0;
    const double tz = 16.0;
    const TopoDS_Shape lowOverhang = translateShapeMm(twoPadOverhangLocalMm(6.0, 4.0), tx, ty, tz);
    const TopoDS_Shape highOverhang = translateShapeMm(twoPadOverhangLocalMm(8.0, 2.0), tx, ty, tz);

    auto partFor = [&](const TopoDS_Shape& shape, const char* id) {
        double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
        aabbOfShape(shape, &xmin, &ymin, &zmin, &xmax, &ymax, &zmax);
        steplens::slm::layout::PlacedPart part;
        part.id = id;
        part.localBox = {{0.0, 0.0, 0.0}, {xmax - xmin, ymax - ymin, zmax - zmin}};
        part.pose.translation = {xmin, ymin, zmin};
        part.pose.yawRadians = 0.0;
        return part;
    };

    steplens::slm::support::SupportPlan lowPlan;
    lowPlan.setFixturePart(partFor(lowOverhang, "first-overhang-low"));
    lowPlan.setPlacedFixtureShapeMm(lowOverhang);
    ASSERT_GE(lowPlan.generateEditableSupports(), 1u);
    EXPECT_TRUE(lowPlan.lastGenerateFirstPassMeshDriven());
    EXPECT_FALSE(lowPlan.lastGenerateMeshDriven());

    steplens::slm::support::SupportPlan highPlan;
    highPlan.setFixturePart(partFor(highOverhang, "first-overhang-high"));
    highPlan.setPlacedFixtureShapeMm(highOverhang);
    ASSERT_GE(highPlan.generateEditableSupports(), 1u);
    EXPECT_TRUE(highPlan.lastGenerateFirstPassMeshDriven());

    auto maxTopZ = [](const std::vector<steplens::slm::support::SupportDefinition>& supports) {
        double mz = -1.0e9;
        for (const auto& s : supports) {
            mz = std::max(mz, steplens::slm::support::worldAabbOf(s).max.z);
        }
        return mz;
    };
    const double lowTop = maxTopZ(lowPlan.exportableSupports());
    const double highTop = maxTopZ(highPlan.exportableSupports());
    EXPECT_NEAR(lowTop, tz + 6.0, 1.0);
    EXPECT_NEAR(highTop, tz + 8.0, 1.0);
    EXPECT_GT(std::abs(highTop - lowTop), 1.0);
    EXPECT_GE(lowPlan.exportableSupports().size(), 3u);
    EXPECT_GE(highPlan.exportableSupports().size(), 3u);
    EXPECT_TRUE(lowPlan.check().mayExport()) << lowPlan.check().message;
    EXPECT_TRUE(highPlan.check().mayExport()) << highPlan.check().message;
}

// 贴板件（全局 zmin<=0）仍须布置高于底板的悬垂下表面；不得照搬第二遍贴板跳过。
TEST(SlmSupportPlan, FirstPassMeshKeepsOverhangWhenPartSitsOnPlate) {
    const double tx = 90.0;
    const double ty = 100.0;
    const double tz = 0.0; // 贴板
    const TopoDS_Shape overhang = translateShapeMm(twoPadOverhangLocalMm(6.0, 4.0), tx, ty, tz);
    double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
    aabbOfShape(overhang, &xmin, &ymin, &zmin, &xmax, &ymax, &zmax);
    EXPECT_NEAR(zmin, 0.0, 1.0e-6);

    steplens::slm::layout::PlacedPart part;
    part.id = "first-plate-overhang";
    part.localBox = {{0.0, 0.0, 0.0}, {xmax - xmin, ymax - ymin, zmax - zmin}};
    part.pose.translation = {xmin, ymin, zmin};
    part.pose.yawRadians = 0.0;

    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(part);
    plan.setPlacedFixtureShapeMm(overhang);
    ASSERT_GE(plan.generateEditableSupports(), 1u);
    EXPECT_TRUE(plan.lastGenerateFirstPassMeshDriven());
    EXPECT_FALSE(plan.lastGenerateMeshDriven());

    double maxTop = -1.0e9;
    for (const auto& s : plan.exportableSupports()) {
        maxTop = std::max(maxTop, steplens::slm::support::worldAabbOf(s).max.z);
    }
    EXPECT_NEAR(maxTop, 6.0, 1.0);
    EXPECT_TRUE(plan.check().mayExport()) << plan.check().message;

    // 方案 T 改口径（非方案 R 回归）：第二遍贴板悬垂须布置支撑，顶面落到悬垂下表面。
    steplens::slm::support::SupportPlan tPlan;
    tPlan.setFixturePart(part);
    tPlan.setPlacedFixtureShapeMm(overhang);
    ASSERT_GE(tPlan.generateFromCompensationMesh(), 1u);
    EXPECT_TRUE(tPlan.lastGenerateMeshDriven());
    EXPECT_FALSE(tPlan.lastGenerateMeshFailed());
    double tMaxTop = -1.0e9;
    for (const auto& s : tPlan.exportableSupports()) {
        tMaxTop = std::max(tMaxTop, steplens::slm::support::worldAabbOf(s).max.z);
    }
    EXPECT_NEAR(tMaxTop, 6.0, 1.0);
    EXPECT_TRUE(tPlan.check().mayExport()) << tPlan.check().message;
    const auto tBytes = tPlan.serializeForSave();
    const std::string tText(tBytes.begin(), tBytes.end());
    EXPECT_NE(tText.find(steplens::slm::support::kRealCompensationMeshSupportMin), std::string::npos);
    EXPECT_NE(tText.find(steplens::slm::support::kCompensationSolidMeshDriven), std::string::npos);
    EXPECT_EQ(tText.find(steplens::slm::support::kRealFirstPassMeshSupportMin), std::string::npos);
    EXPECT_NE(tText.find("not-calibrated"), std::string::npos);
    EXPECT_NE(tText.find("not-compensation-effect"), std::string::npos);
    EXPECT_NE(tText.find("not-LOCK-ARCH-1-or-3-unconditional-close"), std::string::npos);
    EXPECT_NE(tText.find("not-machine-ready"), std::string::npos);
}

// 方案 T Out 1：贴板补偿体有高于底板的悬垂 → 第二遍生成支撑，顶面落到悬垂下表面。
TEST(SlmSupportPlan, SecondPassPlateOverhangKeepsSupports) {
    const double tx = 92.0;
    const double ty = 102.0;
    const double tz = 0.0;
    const TopoDS_Shape overhang = translateShapeMm(twoPadOverhangLocalMm(6.0, 4.0), tx, ty, tz);
    double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
    aabbOfShape(overhang, &xmin, &ymin, &zmin, &xmax, &ymax, &zmax);
    EXPECT_NEAR(zmin, 0.0, 1.0e-6);

    steplens::slm::layout::PlacedPart part;
    part.id = "second-plate-overhang";
    part.localBox = {{0.0, 0.0, 0.0}, {xmax - xmin, ymax - ymin, zmax - zmin}};
    part.pose.translation = {xmin, ymin, zmin};
    part.pose.yawRadians = 0.0;

    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(part);
    plan.setPlacedFixtureShapeMm(overhang);
    ASSERT_GE(plan.generateFromCompensationMesh(), 1u);
    EXPECT_TRUE(plan.lastGenerateMeshDriven());
    EXPECT_FALSE(plan.lastGenerateFirstPassMeshDriven());

    double maxTop = -1.0e9;
    for (const auto& s : plan.exportableSupports()) {
        const auto w = steplens::slm::support::worldAabbOf(s);
        EXPECT_NEAR(w.min.z, 0.0, 1.0e-6);
        maxTop = std::max(maxTop, w.max.z);
    }
    EXPECT_NEAR(maxTop, 6.0, 1.0);
    // Out 3（支撑侧）：贴板悬垂不得因空支撑停在 EmptyActiveSet（包络 min.z<0 另论，本测不改包络）。
    EXPECT_NE(plan.check().status, steplens::slm::support::SupportCheckStatus::EmptyActiveSet);
    EXPECT_TRUE(plan.check().mayExport()) << plan.check().message;
}

// 方案 T Out 2：两个贴板补偿体 AABB 接近、悬垂下表面不同 → 第二遍支撑集合可测不同。

// 补偿式翘曲：悬垂下表面倾斜 → 簇 minZ 低于质心；柱高须用面积加权高度才能贴合过闸。
// 回归 #342/#343：不得把 height 写回 c.minZ。
TEST(SlmSupportPlan, SecondPassTiltedOverhangTopUsesClusterCentroidHeight) {
    const double tx = 93.0;
    const double ty = 103.0;
    // ~2.3°：桥跨约 40 mm 时下表面高低差约 1.6 mm，大于附着带 0.5 mm。
    const TopoDS_Shape overhang = twoPadTiltedOverhangOnPlateMm(tx, ty, 0.04);
    double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
    aabbOfShape(overhang, &xmin, &ymin, &zmin, &xmax, &ymax, &zmax);
    EXPECT_NEAR(zmin, 0.0, 1.0e-6);

    steplens::slm::layout::PlacedPart part;
    part.id = "second-tilted-overhang";
    part.localBox = {{0.0, 0.0, 0.0}, {xmax - xmin, ymax - ymin, zmax - zmin}};
    part.pose.translation = {xmin, ymin, zmin};
    part.pose.yawRadians = 0.0;

    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(part);
    plan.setPlacedFixtureShapeMm(overhang);
    ASSERT_GE(plan.generateFromCompensationMesh(), 1u);
    EXPECT_TRUE(plan.lastGenerateMeshDriven());

    double maxTop = -1.0e9;
    for (const auto& s : plan.exportableSupports()) {
        const auto w = steplens::slm::support::worldAabbOf(s);
        EXPECT_NEAR(w.min.z, 0.0, 1.0e-6);
        maxTop = std::max(maxTop, w.max.z);
    }
    EXPECT_GT(maxTop, 1.0);
    // 贴合闸：若 height 仍用整簇 minZ，顶面距翘曲下表面会超过 0.5 mm。
    EXPECT_TRUE(plan.check().mayExport()) << plan.check().message;
}

TEST(SlmSupportPlan, SecondPassPlateSameAabbDifferentOverhangYieldsDifferentSupports) {
    const double tx = 88.0;
    const double ty = 98.0;
    const double tz = 0.0;
    const TopoDS_Shape lowOverhang = translateShapeMm(twoPadOverhangLocalMm(6.0, 4.0), tx, ty, tz);
    const TopoDS_Shape highOverhang = translateShapeMm(twoPadOverhangLocalMm(8.0, 2.0), tx, ty, tz);

    double ax0 = 0, ay0 = 0, az0 = 0, ax1 = 0, ay1 = 0, az1 = 0;
    double bx0 = 0, by0 = 0, bz0 = 0, bx1 = 0, by1 = 0, bz1 = 0;
    aabbOfShape(lowOverhang, &ax0, &ay0, &az0, &ax1, &ay1, &az1);
    aabbOfShape(highOverhang, &bx0, &by0, &bz0, &bx1, &by1, &bz1);
    EXPECT_NEAR(ax0, bx0, 1.0e-3);
    EXPECT_NEAR(ay0, by0, 1.0e-3);
    EXPECT_NEAR(az0, bz0, 1.0e-3);
    EXPECT_NEAR(ax1, bx1, 1.0e-3);
    EXPECT_NEAR(ay1, by1, 1.0e-3);
    EXPECT_NEAR(az1, bz1, 1.0e-3);
    EXPECT_NEAR(az0, 0.0, 1.0e-6);

    auto partFor = [&](const TopoDS_Shape& shape, const char* id) {
        double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
        aabbOfShape(shape, &xmin, &ymin, &zmin, &xmax, &ymax, &zmax);
        steplens::slm::layout::PlacedPart part;
        part.id = id;
        part.localBox = {{0.0, 0.0, 0.0}, {xmax - xmin, ymax - ymin, zmax - zmin}};
        part.pose.translation = {xmin, ymin, zmin};
        part.pose.yawRadians = 0.0;
        return part;
    };

    steplens::slm::support::SupportPlan lowPlan;
    lowPlan.setFixturePart(partFor(lowOverhang, "plate-overhang-low"));
    lowPlan.setPlacedFixtureShapeMm(lowOverhang);
    ASSERT_GE(lowPlan.generateFromCompensationMesh(), 1u);
    EXPECT_TRUE(lowPlan.lastGenerateMeshDriven());

    steplens::slm::support::SupportPlan highPlan;
    highPlan.setFixturePart(partFor(highOverhang, "plate-overhang-high"));
    highPlan.setPlacedFixtureShapeMm(highOverhang);
    ASSERT_GE(highPlan.generateFromCompensationMesh(), 1u);
    EXPECT_TRUE(highPlan.lastGenerateMeshDriven());

    auto maxTopZ = [](const std::vector<steplens::slm::support::SupportDefinition>& supports) {
        double mz = -1.0e9;
        for (const auto& s : supports) {
            mz = std::max(mz, steplens::slm::support::worldAabbOf(s).max.z);
        }
        return mz;
    };
    const double lowTop = maxTopZ(lowPlan.exportableSupports());
    const double highTop = maxTopZ(highPlan.exportableSupports());
    EXPECT_NEAR(lowTop, 6.0, 1.0);
    EXPECT_NEAR(highTop, 8.0, 1.0);
    EXPECT_GT(std::abs(highTop - lowTop), 1.0);
    EXPECT_TRUE(lowPlan.exportableSupports().size() != highPlan.exportableSupports().size() ||
                std::abs(highTop - lowTop) > 1.0);
}

// 签署澄清 2：位姿 translation.z>0，但补偿实体世界底面不高于 0 时，第二遍仍须布置悬垂支撑
// （旧口径：MainDataFlow 不跳过调用，但 SupportPlan 368 仍提前返回）。
TEST(SlmSupportPlan, SecondPassPoseLiftedButSolidBottomOnPlateKeepsOverhang) {
    const double tx = 94.0;
    const double ty = 104.0;
    const double solidTz = 0.0;
    const TopoDS_Shape overhang = translateShapeMm(twoPadOverhangLocalMm(6.0, 4.0), tx, ty, solidTz);
    double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
    aabbOfShape(overhang, &xmin, &ymin, &zmin, &xmax, &ymax, &zmax);
    EXPECT_NEAR(zmin, 0.0, 1.0e-6);

    steplens::slm::layout::PlacedPart part;
    part.id = "pose-z-gt0-solid-on-plate";
    // 第一遍位姿 translation.z>0，局部盒 min.z 为负 → 世界底面仍为 0。
    part.pose.translation = {xmin, ymin, 2.0};
    part.localBox = {{0.0, 0.0, -2.0}, {xmax - xmin, ymax - ymin, zmax - 2.0}};
    part.pose.yawRadians = 0.0;
    EXPECT_GT(part.pose.translation.z, 0.0);
    EXPECT_LE(part.localBox.min.z + part.pose.translation.z, 0.0);

    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(part);
    plan.setPlacedFixtureShapeMm(overhang);
    ASSERT_GE(plan.generateFromCompensationMesh(), 1u);
    EXPECT_TRUE(plan.lastGenerateMeshDriven());
    double maxTop = -1.0e9;
    for (const auto& s : plan.exportableSupports()) {
        maxTop = std::max(maxTop, steplens::slm::support::worldAabbOf(s).max.z);
    }
    EXPECT_NEAR(maxTop, 6.0, 1.0);
    EXPECT_TRUE(plan.check().mayExport()) << plan.check().message;
}

// 方案 T Out 5：贴板且无高于底板的悬垂簇 → 空结果，EmptyActiveSet 挡住；不得写正向标记。
TEST(SlmSupportPlan, SecondPassPlateNoOverhangEmptyActiveSetBlocks) {
    const double tx = 96.0;
    const double ty = 106.0;
    const double tz = 0.0;
    const TopoDS_Shape solid = elevatedBoxSolidMm(40.0, 20.0, 10.0, tx, ty, tz);
    double xmin = 0, ymin = 0, zmin = 0, xmax = 0, ymax = 0, zmax = 0;
    aabbOfShape(solid, &xmin, &ymin, &zmin, &xmax, &ymax, &zmax);
    EXPECT_NEAR(zmin, 0.0, 1.0e-6);

    steplens::slm::layout::PlacedPart part;
    part.id = "second-plate-no-overhang";
    part.localBox = {{0.0, 0.0, 0.0}, {xmax - xmin, ymax - ymin, zmax - zmin}};
    part.pose.translation = {xmin, ymin, zmin};
    part.pose.yawRadians = 0.0;

    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(part);
    plan.setPlacedFixtureShapeMm(solid);
    EXPECT_EQ(plan.generateFromCompensationMesh(), 0u);
    EXPECT_FALSE(plan.lastGenerateMeshDriven());
    EXPECT_FALSE(plan.lastGenerateMeshFailed()) << "plate + no overhang must not be marked mesh-failed";
    EXPECT_EQ(plan.check().status, steplens::slm::support::SupportCheckStatus::EmptyActiveSet);
    EXPECT_FALSE(plan.check().mayExport());
    const auto bytes = plan.serializeForSave();
    const std::string text(bytes.begin(), bytes.end());
    EXPECT_EQ(text.find(steplens::slm::support::kRealCompensationMeshSupportMin), std::string::npos);
    EXPECT_NE(text.find(steplens::slm::support::kNotRealCompensationMeshSupport), std::string::npos);
}

TEST(SlmSupportPlan, FirstPassMeshFailureKeepsNegativeMarker) {
    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(elevatedBox("first-fail", 20.0, 20.0, 10.0, 40.0, 50.0, 12.0));
    // 非 Null 空复合体：AABB 无效 → 网格失败；不得静默退回 AABB 路径（Null 形体会走世界 AABB）。
    TopoDS_Compound empty;
    BRep_Builder builder;
    builder.MakeCompound(empty);
    plan.setPlacedFixtureShapeMm(empty);
    EXPECT_TRUE(plan.hasPlacedFixtureShapeMm());
    EXPECT_EQ(plan.generateEditableSupports(), 0u);
    EXPECT_FALSE(plan.lastGenerateFirstPassMeshDriven());
    EXPECT_TRUE(plan.lastGenerateFirstPassMeshFailed());
    EXPECT_FALSE(plan.lastGenerateMeshDriven());
    EXPECT_FALSE(plan.check().mayExport());
    const auto bytes = plan.serializeForSave();
    const std::string text(bytes.begin(), bytes.end());
    EXPECT_EQ(text.find(steplens::slm::support::kRealFirstPassMeshSupportMin), std::string::npos);
    EXPECT_EQ(text.find(steplens::slm::support::kRealCompensationMeshSupportMin), std::string::npos);
    EXPECT_NE(text.find(steplens::slm::support::kNotRealFirstPassMeshSupport), std::string::npos);
}

TEST(SlmSupportPlan, FirstPassEmptyActiveSetStillBlocksExport) {
    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(elevatedBox("first-empty", 40.0, 20.0, 10.0, 80.0, 90.0, 15.0));
    plan.setPlacedFixtureShapeMm(elevatedBoxSolidMm(40.0, 20.0, 10.0, 80.0, 90.0, 15.0));
    ASSERT_GE(plan.generateEditableSupports(), 1u);
    ASSERT_TRUE(plan.lastGenerateFirstPassMeshDriven());
    for (const auto& s : plan.supports()) {
        ASSERT_TRUE(plan.suppress(s.id));
    }
    EXPECT_TRUE(plan.exportableSupports().empty());
    EXPECT_EQ(plan.check().status, steplens::slm::support::SupportCheckStatus::EmptyActiveSet);
    EXPECT_FALSE(plan.check().mayExport());
}

TEST(SlmSupportPlan, FailedCheckDoesNotWriteAndSaveKeepsOriginalChecksum) {
    const auto dir = tempDir();
    const auto original = dir / "customer-part.step";
    const auto supportOut = dir / "support-result.txt";
    const auto blockedPath = dir / "should-not-write-support.txt";
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "SUPPORT-ORIGINAL-V1";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    const auto checksum = session->original().checksum;

    steplens::slm::support::SupportPlan plan;
    plan.setFixturePart(elevatedBox("fixture", 40.0, 30.0, 25.0, 50.0, 60.0, 20.0));
    ASSERT_EQ(plan.generateEditableSupports(), 1u);
    ASSERT_TRUE(plan.check().mayExport());

    const auto rejected = plan.saveCheckedResultAs(*session, original);
    EXPECT_EQ(rejected.reason, steplens::slm::SaveRejectReason::TargetIsOriginalPath);

    const auto saved = plan.saveCheckedResultAs(*session, supportOut);
    EXPECT_EQ(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(supportOut));
    EXPECT_TRUE(session->originalUnchanged());
    EXPECT_EQ(session->original().checksum, checksum);
    {
        std::ifstream in(original, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_EQ(body, "SUPPORT-ORIGINAL-V1");
    }

    // 检查失败不得写出目标文件。
    steplens::slm::layout::RigidPoseMm badPose{{10.0, 10.0, 0.0}, 0.0};
    ASSERT_TRUE(plan.setGeometry(plan.supports().front().id,
                                 steplens::slm::layout::makeBoxFromOrigin(
                                     10.0, 10.0, steplens::slm::BuildEnvelopeMm::kForbiddenOneMeter),
                                 badPose));
    EXPECT_FALSE(plan.check().mayExport());
    const auto blocked = plan.saveCheckedResultAs(*session, blockedPath);
    EXPECT_NE(blocked.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blockedPath));
}
