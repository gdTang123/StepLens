#include "slm/deform/DeformPrediction.h"
#include "slm/deform/DeformTypes.h"

#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <cmath>
#include <gtest/gtest.h>

namespace {

steplens::slm::deform::InherentStrain trialShrinkStrain() {
    return steplens::slm::deform::InherentStrain{-2.0e-3, -2.0e-3, -1.0e-3};
}

TopoDS_Shape placedBox10(double liftZ) {
    TopoDS_Shape box = BRepPrimAPI_MakeBox(10.0, 10.0, 30.0).Shape();
    gp_Trsf tr;
    tr.SetTranslation(gp_Vec(20.0, 20.0, liftZ));
    return BRepBuilderAPI_Transform(box, tr, Standard_True).Shape();
}

TopoDS_Shape placedCylinderInSameAabb(double liftZ) {
    // 直径 10 → 外接 XY 与 10×10 盒相同；高 30。
    TopoDS_Shape cyl =
        BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(5.0, 5.0, 0.0), gp_Dir(0.0, 0.0, 1.0)), 5.0, 30.0).Shape();
    gp_Trsf tr;
    tr.SetTranslation(gp_Vec(20.0, 20.0, liftZ));
    return BRepBuilderAPI_Transform(cyl, tr, Standard_True).Shape();
}

double tipUz(const steplens::slm::deform::DisplacementField& field) {
    double bestX = -1e300;
    double uz = 0.0;
    for (const auto& p : field.probes) {
        if (p.position.x >= bestX) {
            bestX = p.position.x;
            uz = p.displacement.z;
        }
    }
    return uz;
}

} // namespace

TEST(SlmShapeAwareDeform, CylinderVsSameAabbBoxReleaseFieldsDiffer) {
    constexpr double kLift = 5.0;
    const TopoDS_Shape box = placedBox10(kLift);
    const TopoDS_Shape cyl = placedCylinderInSameAabb(kLift);

    steplens::slm::deform::DeformPrediction boxPred;
    steplens::slm::deform::DeformPrediction cylPred;
    ASSERT_TRUE(boxPred.configureFromPlacedShapeMm(box, 10, 9));
    ASSERT_TRUE(cylPred.configureFromPlacedShapeMm(cyl, 10, 9));
    EXPECT_TRUE(boxPred.shapeAwareConfigured());
    EXPECT_TRUE(cylPred.shapeAwareConfigured());
    boxPred.setTrialInherentStrain(trialShrinkStrain());
    cylPred.setTrialInherentStrain(trialShrinkStrain());

    (void)boxPred.runBuildState();
    (void)cylPred.runBuildState();
    const auto boxRelease = boxPred.runReleaseStep();
    const auto cylRelease = cylPred.runReleaseStep();
    ASSERT_EQ(boxRelease.phase, steplens::slm::deform::SolvePhase::Released);
    ASSERT_EQ(cylRelease.phase, steplens::slm::deform::SolvePhase::Released);

    const double uzBox = tipUz(boxRelease);
    const double uzCyl = tipUz(cylRelease);
    ASSERT_GT(uzBox, 0.0);
    ASSERT_GT(uzCyl, 0.0);

    const double absDiff = std::abs(uzBox - uzCyl);
    const double relDiff = absDiff / std::max(std::abs(uzBox), std::abs(uzCyl));
    // 契约硬阈值：相对≥5% 或绝对≥1e-4 mm。面积比约 π/4 应拉开 κ。
    EXPECT_TRUE(relDiff >= 0.05 || absDiff >= 1e-4)
        << "uzBox=" << uzBox << " uzCyl=" << uzCyl << " rel=" << relDiff;

    // 对照：只喂 AABB 尺寸悬臂时两形重合——证明新实现已离开该行为。
    steplens::slm::deform::DeformPrediction aabbOnlyA;
    steplens::slm::deform::DeformPrediction aabbOnlyB;
    aabbOnlyA.configureCantileverFixture(10.0, 10.0, 30.0, 10, 9);
    aabbOnlyB.configureCantileverFixture(10.0, 10.0, 30.0, 10, 9);
    aabbOnlyA.setTrialInherentStrain(trialShrinkStrain());
    aabbOnlyB.setTrialInherentStrain(trialShrinkStrain());
    (void)aabbOnlyA.runBuildState();
    (void)aabbOnlyB.runBuildState();
    const double uzA = tipUz(aabbOnlyA.runReleaseStep());
    const double uzB = tipUz(aabbOnlyB.runReleaseStep());
    EXPECT_NEAR(uzA, uzB, 1e-12);
    // 同 AABB 尺寸悬臂下两形重合；截面感知后圆柱必须离开该重合值。
    EXPECT_GT(std::abs(uzCyl - uzA) / std::max(std::abs(uzCyl), std::abs(uzA)), 0.05);
}

TEST(SlmShapeAwareDeform, NullShapeRejectsWithoutAabbFallback) {
    steplens::slm::deform::DeformPrediction pred;
    EXPECT_FALSE(pred.configureFromPlacedShapeMm(TopoDS_Shape{}, 10, 9));
    EXPECT_FALSE(pred.shapeAwareConfigured());
    EXPECT_NE(pred.lastConfigRejectReason().find("not-aabb-size-fallback"), std::string::npos);
    EXPECT_EQ(pred.lastConfigRejectReason().find("shape-aware-layer-static"), std::string::npos);
}

TEST(SlmShapeAwareDeform, EmptyMidSectionRejectsWithoutAabbFallback) {
    // 上下两段实体、中部空缺：计划层与 AABB Z 相交却无空截面 → 失败闭门。
    TopoDS_Compound gap;
    BRep_Builder builder;
    builder.MakeCompound(gap);
    builder.Add(gap, BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 0.0), gp_Pnt(10.0, 10.0, 4.0)).Shape());
    builder.Add(gap, BRepPrimAPI_MakeBox(gp_Pnt(0.0, 0.0, 26.0), gp_Pnt(10.0, 10.0, 30.0)).Shape());

    steplens::slm::deform::DeformPrediction pred;
    EXPECT_FALSE(pred.configureFromPlacedShapeMm(gap, 10, 9));
    EXPECT_FALSE(pred.shapeAwareConfigured());
    EXPECT_NE(pred.lastConfigRejectReason().find("shape-section-empty"), std::string::npos);
    EXPECT_NE(pred.lastConfigRejectReason().find("not-aabb-size-fallback"), std::string::npos);
    EXPECT_EQ(pred.lastConfigRejectReason().find("shape-aware-layer-static"), std::string::npos);
}

TEST(SlmShapeAwareDeform, AxisAlignedBoxAreaRatioNearUnityMatchesCantileverMagnitude) {
    // 轴对齐盒比值应为 1，释放 tip uz 量级应与同尺寸悬臂可对照（允许探针原点平移差异）。
    constexpr double kLift = 0.0; // 局部悬臂对照用未抬离盒，仅测 deform API
    TopoDS_Shape box = BRepPrimAPI_MakeBox(40.0, 4.0, 4.0).Shape();
    steplens::slm::deform::DeformPrediction shapePred;
    steplens::slm::deform::DeformPrediction sizePred;
    ASSERT_TRUE(shapePred.configureFromPlacedShapeMm(box, 10, 9));
    sizePred.configureCantileverFixture(40.0, 4.0, 4.0, 10, 9);
    shapePred.setTrialInherentStrain(trialShrinkStrain());
    sizePred.setTrialInherentStrain(trialShrinkStrain());
    (void)shapePred.runBuildState();
    (void)sizePred.runBuildState();
    const double uzShape = tipUz(shapePred.runReleaseStep());
    const double uzSize = tipUz(sizePred.runReleaseStep());
    ASSERT_GT(uzShape, 0.0);
    ASSERT_GT(uzSize, 0.0);
    EXPECT_NEAR(uzShape, uzSize, 0.05 * std::max(uzShape, uzSize));
    (void)kLift;
}
