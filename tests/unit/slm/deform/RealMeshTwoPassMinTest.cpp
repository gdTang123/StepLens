#include "slm/deform/DeformPrediction.h"
#include "slm/deform/DeformTypes.h"

#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <cmath>
#include <gtest/gtest.h>
#include <string>

namespace {

steplens::slm::deform::InherentStrain trialShrinkStrain() {
    return steplens::slm::deform::InherentStrain{-2.0e-3, -2.0e-3, -1.0e-3};
}

TopoDS_Shape placedBox() {
    TopoDS_Shape box = BRepPrimAPI_MakeBox(40.0, 4.0, 4.0).Shape();
    gp_Trsf tr;
    tr.SetTranslation(gp_Vec(10.0, 5.0, 0.0));
    return BRepBuilderAPI_Transform(box, tr, Standard_True).Shape();
}

std::string recordText(const steplens::slm::deform::DeformPrediction& pred) {
    const auto bytes = pred.serializeCompensationAndStrainRecord();
    return std::string(bytes.begin(), bytes.end());
}

} // namespace

TEST(SlmRealMeshTwoPassMin, OpenedShapeAwareMarksRealMeshTwoPassMinDistinctFromCantilever) {
    steplens::slm::deform::DeformPrediction meshPred;
    ASSERT_TRUE(meshPred.configureFromPlacedShapeMm(placedBox(), 10, 9));
    EXPECT_TRUE(meshPred.shapeAwareConfigured());
    EXPECT_TRUE(meshPred.realMeshTwoPassMin());
    EXPECT_GT(meshPred.solver().meshNodeCount(), 9u);

    meshPred.setTrialInherentStrain(trialShrinkStrain());
    const auto build = meshPred.runBuildState();
    const auto release = meshPred.runReleaseStep();
    ASSERT_EQ(build.phase, steplens::slm::deform::SolvePhase::Build);
    ASSERT_EQ(release.phase, steplens::slm::deform::SolvePhase::Released);
    EXPECT_EQ(build.probes.size(), meshPred.solver().meshNodeCount());
    EXPECT_EQ(release.probes.size(), meshPred.solver().meshNodeCount());
    EXPECT_EQ(build.probes.size(), release.probes.size());
    ASSERT_GE(build.probes.size(), 2u);
    // 同一拓扑：建造/释放探针位置一致，位移相位可区分。
    EXPECT_NEAR(build.probes.front().position.x, release.probes.front().position.x, 1e-12);
    EXPECT_NEAR(build.probes.back().position.x, release.probes.back().position.x, 1e-12);
    EXPECT_NE(build.phase, release.phase);
    EXPECT_GT(release.maxAbsDisplacement(), build.maxAbsDisplacement());

    const std::string meshRecord = recordText(meshPred);
    EXPECT_NE(meshRecord.find("real-mesh-two-pass-min"), std::string::npos);
    EXPECT_NE(meshRecord.find("same-topology-two-pass"), std::string::npos);
    EXPECT_NE(meshRecord.find("not-calibrated"), std::string::npos);
    EXPECT_NE(meshRecord.find("not-compensation-effect"), std::string::npos);
    EXPECT_NE(meshRecord.find("not-LOCK-ARCH-1-or-3-unconditional-close"), std::string::npos);
    EXPECT_EQ(meshRecord.find("not-real-mesh-two-pass"), std::string::npos);

    steplens::slm::deform::DeformPrediction cantilever;
    cantilever.configureCantileverFixture(40.0, 4.0, 4.0, 10, 9);
    EXPECT_FALSE(cantilever.realMeshTwoPassMin());
    cantilever.setTrialInherentStrain(trialShrinkStrain());
    (void)cantilever.runBuildState();
    (void)cantilever.runReleaseStep();
    const std::string cantRecord = recordText(cantilever);
    EXPECT_NE(cantRecord.find("not-real-mesh-two-pass"), std::string::npos);
    EXPECT_EQ(cantRecord.find("real-mesh-two-pass-min"), std::string::npos);
    EXPECT_LT(cantilever.solver().meshNodeCount(), meshPred.solver().meshNodeCount());

    // 数值可逆门仍可算，不得写成打印精度/补偿效果已验证。
    EXPECT_GE(meshPred.maxDeviationUncompensated(), 0.0);
    EXPECT_NEAR(meshPred.maxDeviationToNominalAfterCompensationReprediction(), 0.0, 1e-6);
}

TEST(SlmRealMeshTwoPassMin, CompensationSolidStillBuildsUnderMeshTwoPass) {
    steplens::slm::deform::DeformPrediction pred;
    ASSERT_TRUE(pred.configureFromPlacedShapeMm(placedBox(), 10, 9));
    ASSERT_TRUE(pred.realMeshTwoPassMin());
    pred.setTrialInherentStrain(trialShrinkStrain());
    (void)pred.runBuildState();
    (void)pred.runReleaseStep();
    std::string reason;
    const TopoDS_Shape solid = pred.makeCompensationSolidFromRelease(&reason);
    ASSERT_FALSE(solid.IsNull()) << reason;
}
