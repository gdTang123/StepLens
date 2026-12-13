#include "slm/common/ProcessWindow.h"
#include "slm/common/TaskSession.h"
#include "slm/deform/DeformPrediction.h"
#include "slm/deform/DeformTypes.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>

namespace {

// A3 可复现容差（毫米）。远小于后续实测仪器误差量级（文献扫描仪约 0.075–0.1 mm）；
// 不得用本容差冒充打印精度；第一闸不使用 0.5 mm。
constexpr double kReproTolMm = 1e-12;

std::filesystem::path tempDir() {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-deform";
    std::filesystem::create_directories(dir);
    return dir;
}

steplens::slm::deform::InherentStrain trialShrinkStrain() {
    // 收缩型、各向异性试验张量（软件门）。不是已校准参数。
    return steplens::slm::deform::InherentStrain{-2.0e-3, -2.0e-3, -1.0e-3};
}

steplens::slm::deform::DeformPrediction makePrediction() {
    steplens::slm::deform::DeformPrediction pred;
    // 悬臂沿 X，建造 +Z，基板 z=0。
    pred.configureCantileverFixture(40.0, 4.0, 4.0, 10, 9);
    pred.setTrialInherentStrain(trialShrinkStrain());
    return pred;
}

} // namespace

TEST(SlmDeformPrediction, ReleaseDeflectsFreeEndAwayFromSubstrate) {
    auto pred = makePrediction();
    const auto build = pred.runBuildState();
    const auto release = pred.runReleaseStep();
    ASSERT_EQ(build.phase, steplens::slm::deform::SolvePhase::Build);
    ASSERT_EQ(release.phase, steplens::slm::deform::SolvePhase::Released);
    ASSERT_NE(build.phase, release.phase);

    const auto* tipBuild = build.findNearest(40.0, 2.0, 4.0);
    const auto* tipRelease = release.findNearest(40.0, 2.0, 4.0);
    ASSERT_NE(tipBuild, nullptr);
    ASSERT_NE(tipRelease, nullptr);
    // 建造态基板约束：自由端法向位移被抑制。
    EXPECT_NEAR(tipBuild->displacement.z, 0.0, 1e-9);
    // A1 形态门：释放后自由端离开基板（z=0）→ uz > 0。不翻转断言。
    EXPECT_GT(tipRelease->displacement.z, 0.0);
}

TEST(SlmDeformPrediction, CompensationRePredictionReducesMaxDeviation) {
    auto pred = makePrediction();
    (void)pred.runBuildState();
    (void)pred.runReleaseStep();
    const double uncompensated = pred.maxDeviationUncompensated();
    ASSERT_GT(uncompensated, 0.0);
    const double after = pred.maxDeviationToNominalAfterCompensationReprediction();
    // A2 数值可逆：补偿后再预测，到名义最大偏差下降。不是打印精度。
    EXPECT_LT(after, uncompensated);
}

TEST(SlmDeformPrediction, DisplacementFieldIsReproducible) {
    auto a = makePrediction();
    auto b = makePrediction();
    (void)a.runBuildState();
    (void)b.runBuildState();
    const auto ra = a.runReleaseStep();
    const auto rb = b.runReleaseStep();
    ASSERT_EQ(ra.probes.size(), rb.probes.size());
    for (std::size_t i = 0; i < ra.probes.size(); ++i) {
        EXPECT_NEAR(ra.probes[i].displacement.x, rb.probes[i].displacement.x, kReproTolMm);
        EXPECT_NEAR(ra.probes[i].displacement.y, rb.probes[i].displacement.y, kReproTolMm);
        EXPECT_NEAR(ra.probes[i].displacement.z, rb.probes[i].displacement.z, kReproTolMm);
    }
}

TEST(SlmDeformPrediction, SaveKeepsOriginalChecksumAndRejectsOverwrite) {
    const auto dir = tempDir();
    const auto original = dir / "customer-part.step";
    const auto outPath = dir / "deform-compensation-record.txt";
    const auto blocked = dir / "should-not-write-deform.txt";
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "DEFORM-ORIGINAL-V1";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    const auto checksum = session->original().checksum;

    auto pred = makePrediction();
    pred.bindProcessWindow(session->processWindow());
    EXPECT_EQ(session->processWindow().scanStrategyStatus(),
              steplens::slm::ProcessFieldStatus::AwaitingSiteOrFarsoonWritten);
    EXPECT_EQ(session->processWindow().heatTreatmentStatus(),
              steplens::slm::ProcessFieldStatus::AwaitingSiteOrFarsoonWritten);
    EXPECT_FALSE(session->processWindow().tryWriteInventedScanStrategy("invented-scan"));
    EXPECT_FALSE(session->processWindow().tryWriteInventedHeatTreatment(true));
    EXPECT_EQ(steplens::slm::ProcessWindowRecord::material(), std::string("TC4"));
    EXPECT_EQ(steplens::slm::ProcessWindowRecord::device(), std::string("FS421M"));
    EXPECT_DOUBLE_EQ(steplens::slm::ProcessWindowRecord::layerThicknessMm(), 0.06);

    (void)pred.runBuildState();
    (void)pred.runReleaseStep();
    ASSERT_FALSE(pred.makeCompensationFromRelease().points.empty());

    // 均匀三轴缩放对照可输出，且标明不是交付方法（序列化中含 contrast-only）。
    const auto baseline = pred.uniformTriaxialScaleBaseline(1.001);
    EXPECT_EQ(baseline.scale, 1.001);
    EXPECT_FALSE(baseline.probes.empty());

    const auto rejected = pred.saveCompensationAndRecordAs(*session, original);
    EXPECT_EQ(rejected.reason, steplens::slm::SaveRejectReason::TargetIsOriginalPath);

    const auto saved = pred.saveCompensationAndRecordAs(*session, outPath);
    EXPECT_EQ(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(outPath));
    EXPECT_TRUE(session->originalUnchanged());
    EXPECT_EQ(session->original().checksum, checksum);
    {
        std::ifstream in(original, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_EQ(body, "DEFORM-ORIGINAL-V1");
    }
    {
        std::ifstream in(outPath, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_NE(body.find("not-calibrated"), std::string::npos);
        EXPECT_NE(body.find("not-uniform-scale"), std::string::npos);
        EXPECT_NE(body.find("not-device-print-layer"), std::string::npos);
    }

    // 无释放结果时不得写出。
    steplens::slm::deform::DeformPrediction empty;
    empty.configureCantileverFixture(40.0, 4.0, 4.0, 10, 9);
    empty.setTrialInherentStrain(trialShrinkStrain());
    const auto noRelease = empty.saveCompensationAndRecordAs(*session, blocked);
    EXPECT_NE(noRelease.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blocked));
}

TEST(SlmDeformPrediction, BuildAndReleasePhasesAreDistinguishable) {
    auto pred = makePrediction();
    const auto build = pred.runBuildState();
    const auto release = pred.runReleaseStep();
    EXPECT_TRUE(pred.buildResult().has_value());
    EXPECT_TRUE(pred.releaseResult().has_value());
    EXPECT_EQ(pred.buildResult()->phase, steplens::slm::deform::SolvePhase::Build);
    EXPECT_EQ(pred.releaseResult()->phase, steplens::slm::deform::SolvePhase::Released);
    const auto* tipB = build.findNearest(40.0, 2.0, 4.0);
    const auto* tipR = release.findNearest(40.0, 2.0, 4.0);
    ASSERT_NE(tipB, nullptr);
    ASSERT_NE(tipR, nullptr);
    EXPECT_NE(tipB->displacement.z, tipR->displacement.z);
}
