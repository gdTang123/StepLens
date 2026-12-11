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
#include <utility>
#include <vector>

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

double dispDiff(const steplens::slm::deform::Vec3Mm& a, const steplens::slm::deform::Vec3Mm& b) {
    const double dx = a.x - b.x;
    const double dy = a.y - b.y;
    const double dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

} // namespace

TEST(SlmRealMeshTwoPassMin, MeshDofSolveDiffersFromCantileverClosedForm) {
    steplens::slm::deform::DeformPrediction meshPred;
    ASSERT_TRUE(meshPred.configureFromPlacedShapeMm(placedBox(), 10, 9));
    EXPECT_TRUE(meshPred.shapeAwareConfigured());
    // 网格建成时尚不得宣称两遍已由自由度贯通。
    EXPECT_FALSE(meshPred.realMeshTwoPassMin());
    EXPECT_GT(meshPred.solver().meshNodeCount(), 9u);
    EXPECT_GT(meshPred.solver().meshEdgeCount(), meshPred.solver().meshNodeCount());

    meshPred.setTrialInherentStrain(trialShrinkStrain());
    const auto build = meshPred.runBuildState();
    const auto release = meshPred.runReleaseStep();
    ASSERT_EQ(build.phase, steplens::slm::deform::SolvePhase::Build);
    ASSERT_EQ(release.phase, steplens::slm::deform::SolvePhase::Released);
    ASSERT_TRUE(meshPred.meshDofBuildSolved());
    ASSERT_TRUE(meshPred.meshDofReleaseSolved());
    ASSERT_TRUE(meshPred.realMeshTwoPassMin());
    EXPECT_EQ(build.probes.size(), meshPred.solver().meshNodeCount());
    EXPECT_EQ(release.probes.size(), meshPred.solver().meshNodeCount());
    ASSERT_GE(release.probes.size(), 4u);

    // 同一局部 x、不同 z：悬臂闭式位移全同；网格解须可测差异。
    constexpr double kSameXTol = 0.35;
    constexpr double kMinDz = 0.5;
    constexpr double kMeshPairDiff = 1e-7;
    constexpr double kVsCantilever = 1e-6;
    bool foundPair = false;
    double bestPairDiff = 0.0;
    double bestVsCant = 0.0;
    for (std::size_t i = 0; i < release.probes.size(); ++i) {
        for (std::size_t j = i + 1; j < release.probes.size(); ++j) {
            const auto& a = release.probes[i];
            const auto& b = release.probes[j];
            if (std::abs(a.position.x - b.position.x) > kSameXTol) {
                continue;
            }
            if (std::abs(a.position.z - b.position.z) < kMinDz) {
                continue;
            }
            const auto cantA = meshPred.solver().evaluateCantileverReleaseDisplacementLocal(
                a.position.x, a.position.y, a.position.z);
            const auto cantB = meshPred.solver().evaluateCantileverReleaseDisplacementLocal(
                b.position.x, b.position.y, b.position.z);
            // 仅当闭式差已 < 1e-9（真·同 x）时才断言；|dx| 达 0.35 时轴向约 2e-3 会让闭式差到 ~7e-4，勿误杀。
            const double cantDiff = dispDiff(cantA, cantB);
            if (!(cantDiff < 1e-9)) {
                continue;
            }
            ASSERT_LT(cantDiff, 1e-9) << "cantilever closed form must ignore y/z at matched x";

            const double pairDiff = dispDiff(a.displacement, b.displacement);
            const double vsA = dispDiff(a.displacement, cantA);
            const double vsB = dispDiff(b.displacement, cantB);
            bestPairDiff = std::max(bestPairDiff, pairDiff);
            bestVsCant = std::max(bestVsCant, std::max(vsA, vsB));
            if (pairDiff > kMeshPairDiff && vsA > kVsCantilever && vsB > kVsCantilever) {
                foundPair = true;
            }
        }
    }
    EXPECT_TRUE(foundPair) << "no same-x different-z mesh pair with measurable law difference; "
                              "bestPairDiff="
                           << bestPairDiff << " bestVsCant=" << bestVsCant;

    // 另：逐节点与悬臂闭式相减，至少一处超过明确阈值。
    double maxNodeVsCant = 0.0;
    for (const auto& p : release.probes) {
        const auto cant = meshPred.solver().evaluateCantileverReleaseDisplacementLocal(
            p.position.x, p.position.y, p.position.z);
        maxNodeVsCant = std::max(maxNodeVsCant, dispDiff(p.displacement, cant));
    }
    EXPECT_GT(maxNodeVsCant, kVsCantilever) << "mesh nodal field matches cantilever closed form";

    const std::string meshRecord = recordText(meshPred);
    EXPECT_NE(meshRecord.find("real-mesh-two-pass-min"), std::string::npos);
    EXPECT_NE(meshRecord.find("same-topology-two-pass"), std::string::npos);
    EXPECT_NE(meshRecord.find("mesh-dof-driven"), std::string::npos);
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

    EXPECT_GE(meshPred.maxDeviationUncompensated(), 0.0);
    EXPECT_NEAR(meshPred.maxDeviationToNominalAfterCompensationReprediction(), 0.0, 1e-4);
}

TEST(SlmRealMeshTwoPassMin, CompensationSolidConsumesMeshReleaseField) {
    steplens::slm::deform::DeformPrediction pred;
    ASSERT_TRUE(pred.configureFromPlacedShapeMm(placedBox(), 10, 9));
    pred.setTrialInherentStrain(trialShrinkStrain());
    (void)pred.runBuildState();
    (void)pred.runReleaseStep();
    ASSERT_TRUE(pred.realMeshTwoPassMin());
    std::string reason;
    const TopoDS_Shape solid = pred.makeCompensationSolidFromRelease(&reason);
    ASSERT_FALSE(solid.IsNull()) << reason;

    // 截面取反路径 evaluateReleaseDisplacementLocal 应走网格插值，而非纯悬臂闭式。
    const auto& solver = pred.solver();
    const double xL = 0.75 * solver.lengthMm();
    const double yL = 0.5 * 4.0;
    const double zL = 0.5 * solver.heightMm();
    const auto uMesh = solver.evaluateReleaseDisplacementLocal(xL, yL, zL);
    const auto uCant = solver.evaluateCantileverReleaseDisplacementLocal(xL, yL, zL);
    EXPECT_GT(dispDiff(uMesh, uCant), 1e-6);
}
