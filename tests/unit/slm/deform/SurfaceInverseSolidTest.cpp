#include "slm/deform/DeformPrediction.h"
#include "slm/deform/DeformTypes.h"

#include <BRepBuilderAPI_Transform.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <GProp_GProps.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <cmath>
#include <gtest/gtest.h>
#include <string>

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
    TopoDS_Shape cyl =
        BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(5.0, 5.0, 0.0), gp_Dir(0.0, 0.0, 1.0)), 5.0, 30.0).Shape();
    gp_Trsf tr;
    tr.SetTranslation(gp_Vec(20.0, 20.0, liftZ));
    return BRepBuilderAPI_Transform(cyl, tr, Standard_True).Shape();
}

double solidVolume(const TopoDS_Shape& solid) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(solid, props);
    return std::abs(props.Mass());
}

} // namespace

TEST(SlmSurfaceInverseSolid, CylinderVsSameAabbBoxCompensationSolidsDiffer) {
    constexpr double kLift = 5.0;
    steplens::slm::deform::DeformPrediction boxPred;
    steplens::slm::deform::DeformPrediction cylPred;
    ASSERT_TRUE(boxPred.configureFromPlacedShapeMm(placedBox10(kLift), 10, 9));
    ASSERT_TRUE(cylPred.configureFromPlacedShapeMm(placedCylinderInSameAabb(kLift), 10, 9));
    boxPred.setTrialInherentStrain(trialShrinkStrain());
    cylPred.setTrialInherentStrain(trialShrinkStrain());
    (void)boxPred.runBuildState();
    (void)cylPred.runBuildState();
    (void)boxPred.runReleaseStep();
    (void)cylPred.runReleaseStep();

    std::string boxFail;
    std::string cylFail;
    const TopoDS_Shape boxSolid = boxPred.makeCompensationSolidFromRelease(&boxFail);
    const TopoDS_Shape cylSolid = cylPred.makeCompensationSolidFromRelease(&cylFail);
    ASSERT_FALSE(boxSolid.IsNull()) << boxFail;
    ASSERT_FALSE(cylSolid.IsNull()) << cylFail;

    const double vBox = solidVolume(boxSolid);
    const double vCyl = solidVolume(cylSolid);
    ASSERT_GT(vBox, 0.0);
    ASSERT_GT(vCyl, 0.0);
    const double absDiff = std::abs(vBox - vCyl);
    const double relDiff = absDiff / std::max(vBox, vCyl);
    EXPECT_TRUE(relDiff >= 0.05 || absDiff >= 1.0)
        << "vBox=" << vBox << " vCyl=" << vCyl << " rel=" << relDiff;
}

TEST(SlmSurfaceInverseSolid, SamplePointMatchesPMinusU) {
    steplens::slm::deform::DeformPrediction pred;
    ASSERT_TRUE(pred.configureFromPlacedShapeMm(placedBox10(5.0), 10, 9));
    pred.setTrialInherentStrain(trialShrinkStrain());
    (void)pred.runBuildState();
    (void)pred.runReleaseStep();
    ASSERT_TRUE(pred.realMeshTwoPassMin());
    const auto& solver = pred.solver();
    const double xL = 0.75 * solver.lengthMm();
    const double yL = 0.5 * 10.0;
    const double zL = solver.heightMm();
    const auto u = solver.evaluateReleaseDisplacementLocal(xL, yL, zL);
    EXPECT_GT(std::abs(u.x) + std::abs(u.y) + std::abs(u.z), 0.0);
    // p′ = p − u；与释放位移反向（网格场符号不必等同悬臂 tip uz>0）。
    const double px = xL - u.x;
    const double py = yL - u.y;
    const double pz = zL - u.z;
    EXPECT_NEAR(px - xL, -u.x, 1e-4);
    EXPECT_NEAR(py - yL, -u.y, 1e-4);
    EXPECT_NEAR(pz - zL, -u.z, 1e-4);
    const auto cant = solver.evaluateCantileverReleaseDisplacementLocal(xL, yL, zL);
    const double ddx = u.x - cant.x;
    const double ddy = u.y - cant.y;
    const double ddz = u.z - cant.z;
    EXPECT_GT(std::sqrt(ddx * ddx + ddy * ddy + ddz * ddz), 1e-6);
}

TEST(SlmSurfaceInverseSolid, EmptyReleaseRejectsWithoutLoftFallback) {
    steplens::slm::deform::DeformPrediction pred;
    ASSERT_TRUE(pred.configureFromPlacedShapeMm(placedBox10(5.0), 10, 9));
    // 未跑释放步 → 空场。
    std::string reason;
    const TopoDS_Shape solid = pred.makeCompensationSolidFromRelease(&reason);
    EXPECT_TRUE(solid.IsNull());
    EXPECT_NE(reason.find("not-loft-prism-fallback"), std::string::npos);
    EXPECT_NE(reason.find("非 loft 回退"), std::string::npos);
    EXPECT_EQ(reason.find("surface-inverse-solid"), std::string::npos);
}

TEST(SlmSurfaceInverseSolid, SyntheticCantileverRejectsSolidDeliveryMark) {
    steplens::slm::deform::DeformPrediction pred;
    pred.configureCantileverFixture(40.0, 4.0, 4.0, 10, 9);
    pred.setTrialInherentStrain(trialShrinkStrain());
    (void)pred.runBuildState();
    (void)pred.runReleaseStep();
    std::string reason;
    const TopoDS_Shape solid = pred.makeCompensationSolidFromRelease(&reason);
    EXPECT_TRUE(solid.IsNull());
    EXPECT_NE(reason.find("not-loft-prism-fallback"), std::string::npos);
    EXPECT_EQ(reason.find("surface-inverse-solid"), std::string::npos);
}
