#include "slm/common/TaskSession.h"
#include "slm/deform/DeformPrediction.h"
#include "slm/deform/DeformTypes.h"
#include "slm/workflow/MainDataFlow.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <string>
#include <vector>

namespace {

std::filesystem::path tempDir() {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-workflow";
    std::filesystem::create_directories(dir);
    return dir;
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

bool vertexNear(const std::vector<StlVertex>& verts, double x, double y, double z, double tol) {
    for (const StlVertex& v : verts) {
        if (std::abs(v.x - x) <= tol && std::abs(v.y - y) <= tol && std::abs(v.z - z) <= tol) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST(SlmMainDataFlow, SuccessfulTwoPassPathWritesTaskPackAndKeepsReleaseSeparate) {
    const auto dir = tempDir();
    const auto original = dir / "customer-workflow.step";
    const auto packDir = dir / "pack-ok";
    std::filesystem::remove_all(packDir);
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "WORKFLOW-ORIGINAL-V1";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    const auto checksum = session->original().checksum;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_TRUE(flow.mayExport());
    EXPECT_TRUE(flow.releaseWasSeparateStep());
    EXPECT_FALSE(flow.uniformScaleEnteredDelivery());
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::DeformRelease, true));
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::CompensationInvert, true));
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::TaskPackReady, true));

    const auto saved = flow.saveTaskPackDirectory(*session, packDir);
    EXPECT_EQ(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "part-compensated.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "support.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "compensation.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "task-manifest.txt"));
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "deform-compensation-record.txt"));
    EXPECT_TRUE(session->originalUnchanged());
    EXPECT_EQ(session->original().checksum, checksum);
}

TEST(SlmMainDataFlow, CompensationStlMatchesInvertedReleasePointsNotTranslatedPlaceholder) {
    const auto dir = tempDir();
    const auto original = dir / "customer-comp-mesh.step";
    const auto packDir = dir / "pack-comp-mesh";
    std::filesystem::remove_all(packDir);
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "WORKFLOW-COMP-MESH";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    ASSERT_TRUE(flow.runMainPath());
    ASSERT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);

    // 与主路径相同夹具/应变，独立复算取反点作为证伪基准。
    steplens::slm::deform::DeformPrediction pred;
    pred.configureCantileverFixture(40.0, 4.0, 4.0, 10, 9);
    pred.setTrialInherentStrain(steplens::slm::deform::InherentStrain{-2.0e-3, -2.0e-3, -1.0e-3});
    (void)pred.runBuildState();
    (void)pred.runReleaseStep();
    const auto body = pred.makeCompensationFromRelease();
    ASSERT_FALSE(body.points.empty());

    const auto compVerts = parseStlVertices(packDir / "compensation.stl");
    ASSERT_FALSE(compVerts.empty());
    for (const steplens::slm::deform::Vec3Mm& p : body.points) {
        EXPECT_TRUE(vertexNear(compVerts, p.x, p.y, p.z, 1e-9));
    }

    // 旧占位：partWorld 沿 X 平移 sizeX()+10。补偿顶点不得全体落在该平移盒上。
    const auto partVerts = parseStlVertices(packDir / "part-compensated.stl");
    ASSERT_FALSE(partVerts.empty());
    double partMinX = partVerts.front().x;
    double partMaxX = partVerts.front().x;
    for (const StlVertex& v : partVerts) {
        partMinX = std::min(partMinX, v.x);
        partMaxX = std::max(partMaxX, v.x);
    }
    const double dx = (partMaxX - partMinX) + 10.0;
    std::size_t translatedHits = 0;
    for (const StlVertex& cv : compVerts) {
        if (vertexNear(partVerts, cv.x - dx, cv.y, cv.z, 1e-6)) {
            ++translatedHits;
        }
    }
    EXPECT_LT(translatedHits, compVerts.size());

    {
        std::ifstream in(packDir / "deform-compensation-record.txt");
        std::string bodyText((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_NE(bodyText.find("compensation_points="), std::string::npos);
        EXPECT_NE(bodyText.find("unverified"), std::string::npos);
    }
}

TEST(SlmMainDataFlow, SecondPassEnvelopeFailureDoesNotExport) {
    const auto dir = tempDir();
    const auto blocked = dir / "pack-second-envelope-fail";
    std::filesystem::remove_all(blocked);
    {
        std::ofstream out(dir / "orig-env.step", std::ios::binary | std::ios::trunc);
        out << "WF-ENV";
    }
    auto session = steplens::slm::TaskSession::openOriginal(dir / "orig-env.step", "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    flow.setSecondPassEnvelopeOverflowForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::SecondLayoutSupportCheck, false));
    const auto saved = flow.saveTaskPackDirectory(*session, blocked);
    EXPECT_NE(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blocked / "part-compensated.stl"));
}

TEST(SlmMainDataFlow, SecondPassInterferenceFailureDoesNotExport) {
    const auto dir = tempDir();
    const auto blocked = dir / "pack-second-interference-fail";
    std::filesystem::remove_all(blocked);
    {
        std::ofstream out(dir / "orig-int.step", std::ios::binary | std::ios::trunc);
        out << "WF-INT";
    }
    auto session = steplens::slm::TaskSession::openOriginal(dir / "orig-int.step", "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    flow.setSecondPassInterferenceForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    const auto saved = flow.saveTaskPackDirectory(*session, blocked);
    EXPECT_NE(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blocked / "task-manifest.txt"));
}

TEST(SlmMainDataFlow, SliceFailureDoesNotExport) {
    const auto dir = tempDir();
    const auto blocked = dir / "pack-slice-fail";
    std::filesystem::remove_all(blocked);
    {
        std::ofstream out(dir / "orig-slice.step", std::ios::binary | std::ios::trunc);
        out << "WF-SLICE";
    }
    auto session = steplens::slm::TaskSession::openOriginal(dir / "orig-slice.step", "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    flow.setSliceEmptyLayerForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::SlicePreview, false));
    const auto saved = flow.saveTaskPackDirectory(*session, blocked);
    EXPECT_NE(saved.reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blocked / "support.stl"));
}

TEST(SlmMainDataFlow, SaveRejectsOriginalPathAndKeepsChecksum) {
    const auto dir = tempDir();
    const auto original = dir / "customer-keep.step";
    const auto packDir = dir / "pack-keep";
    std::filesystem::remove_all(packDir);
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "WORKFLOW-KEEP";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());
    const auto checksum = session->original().checksum;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_EQ(flow.saveTaskPackDirectory(*session, original).reason,
              steplens::slm::SaveRejectReason::TargetIsOriginalPath);
    EXPECT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(session->originalUnchanged());
    EXPECT_EQ(session->original().checksum, checksum);
}

TEST(SlmMainDataFlow, TraceMarksUnverifiedNonMachineReadyNonBuildFile) {
    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    ASSERT_TRUE(flow.runMainPath());
    const std::string text = flow.serializeTrace();
    EXPECT_NE(text.find("unverified"), std::string::npos);
    EXPECT_NE(text.find("not-machine-ready"), std::string::npos);
    EXPECT_NE(text.find("not-build-package"), std::string::npos);
    EXPECT_NE(text.find("not-FAR"), std::string::npos);
    EXPECT_NE(text.find("not-CLI"), std::string::npos);
    EXPECT_NE(text.find("not-SLC"), std::string::npos);
    EXPECT_NE(text.find("not-MakeStar-executable"), std::string::npos);
    EXPECT_NE(text.find("uniform_scale_in_delivery=0"), std::string::npos);
    EXPECT_NE(text.find("release_separate=1"), std::string::npos);
    EXPECT_NE(text.find("deform-release-separate"), std::string::npos);
}

TEST(SlmMainDataFlow, SecondPassUsesCompensationMeshAndPlateFrameRoles) {
    const auto dir = tempDir();
    const auto original = dir / "customer-c2-frames.step";
    const auto packDir = dir / "pack-c2-frames";
    std::filesystem::remove_all(packDir);
    {
        std::ofstream out(original, std::ios::binary | std::ios::trunc);
        out << "WORKFLOW-C2-FRAMES";
    }
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    ASSERT_TRUE(flow.runMainPath());
    ASSERT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);

    steplens::slm::deform::DeformPrediction pred;
    pred.configureCantileverFixture(40.0, 4.0, 4.0, 10, 9);
    pred.setTrialInherentStrain(steplens::slm::deform::InherentStrain{-2.0e-3, -2.0e-3, -1.0e-3});
    (void)pred.runBuildState();
    (void)pred.runReleaseStep();
    const auto body = pred.makeCompensationFromRelease();
    ASSERT_FALSE(body.points.empty());

    const auto compVerts = parseStlVertices(packDir / "compensation.stl");
    const auto partVerts = parseStlVertices(packDir / "part-compensated.stl");
    ASSERT_FALSE(compVerts.empty());
    ASSERT_FALSE(partVerts.empty());

    // compensation.stl 仍在变形局部系；不得全体落到世界平移 (10,10,5) 附近。
    double compMinX = compVerts.front().x;
    double compMaxX = compVerts.front().x;
    double compMinY = compVerts.front().y;
    double compMaxY = compVerts.front().y;
    std::size_t worldShiftedHits = 0;
    for (const StlVertex& v : compVerts) {
        compMinX = std::min(compMinX, v.x);
        compMaxX = std::max(compMaxX, v.x);
        compMinY = std::min(compMinY, v.y);
        compMaxY = std::max(compMaxY, v.y);
        if (v.x >= 9.0 && std::abs(v.y - 10.0) <= 0.5 && std::abs(v.z - 5.0) <= 0.5) {
            ++worldShiftedHits;
        }
    }
    EXPECT_GE(compMinX, -1e-9);
    EXPECT_LE(compMaxX, 41.0);
    EXPECT_GE(compMinY, -1e-9);
    EXPECT_LE(compMaxY, 4.0 + 1e-9);
    EXPECT_LT(worldShiftedHits, compVerts.size());

    for (const steplens::slm::deform::Vec3Mm& p : body.points) {
        EXPECT_TRUE(vertexNear(compVerts, p.x, p.y, p.z, 1e-9));
        // part-compensated：同一取反点经第二遍默认位姿 +(10,10,5)。
        EXPECT_TRUE(vertexNear(partVerts, p.x + 10.0, p.y + 10.0, p.z + 5.0, 1e-9));
    }

    // 第二遍零件不是第一遍 40×4×4 仅改 id 的合成盒：part-compensated 顶点数应远大于盒体 8 角/24 顶点写法。
    // ASCII 盒体 12 三角 × 3 = 36 顶点行；放样网格显著更多，且 AABB 尺寸与精确 40×4×4 世界盒不同。
    EXPECT_GT(partVerts.size(), 36u);
    double partMinX = partVerts.front().x;
    double partMaxX = partVerts.front().x;
    double partMinY = partVerts.front().y;
    double partMaxY = partVerts.front().y;
    double partMinZ = partVerts.front().z;
    double partMaxZ = partVerts.front().z;
    for (const StlVertex& v : partVerts) {
        partMinX = std::min(partMinX, v.x);
        partMaxX = std::max(partMaxX, v.x);
        partMinY = std::min(partMinY, v.y);
        partMaxY = std::max(partMaxY, v.y);
        partMinZ = std::min(partMinZ, v.z);
        partMaxZ = std::max(partMaxZ, v.z);
    }
    const bool exactFirstPassWorldBox =
        std::abs(partMinX - 10.0) <= 1e-9 && std::abs(partMaxX - 50.0) <= 1e-9 &&
        std::abs(partMinY - 10.0) <= 1e-9 && std::abs(partMaxY - 14.0) <= 1e-9 &&
        std::abs(partMinZ - 5.0) <= 1e-9 && std::abs(partMaxZ - 9.0) <= 1e-9;
    EXPECT_FALSE(exactFirstPassWorldBox);

    {
        std::ifstream in(packDir / "task-manifest.txt");
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_NE(text.find("compensation.coordinate_system="), std::string::npos);
        EXPECT_NE(text.find("变形局部"), std::string::npos);
        EXPECT_NE(text.find("part-compensated.coordinate_system="), std::string::npos);
        EXPECT_NE(text.find("support.coordinate_system="), std::string::npos);
        EXPECT_NE(text.find("不是成形板系"), std::string::npos);
        EXPECT_NE(text.find("envelope_collision_frame="), std::string::npos);
    }
}

TEST(SlmMainDataFlow, SecondPassEditableAdjustRecoversWithoutFullAutoRegen) {
    const auto dir = tempDir();
    const auto packDir = dir / "pack-adjust";
    std::filesystem::remove_all(packDir);
    {
        std::ofstream out(dir / "orig-adj.step", std::ios::binary | std::ios::trunc);
        out << "WF-ADJ";
    }
    auto session = steplens::slm::TaskSession::openOriginal(dir / "orig-adj.step", "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    flow.setSecondPassInterferenceForTest(true);
    ASSERT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());

    // 仅清测试注入不得算已调整。
    EXPECT_FALSE(flow.applySecondPassEditableAdjust());
    EXPECT_FALSE(flow.mayExport());

    // 经 SupportPlan API 缩短穿入支撑后重校（非全自动重生成、非 GUI）。
    ASSERT_GE(flow.secondPassSupportPlan().supportCount(), 1u);
    const std::string id = flow.secondPassSupportPlan().supports().front().id;
    const auto pose = flow.secondPassSupportPlan().supports().front().pose;
    ASSERT_TRUE(
        flow.secondPassSetGeometry(id, steplens::slm::layout::makeBoxFromOrigin(4.0, 4.0, 5.0), pose));
    ASSERT_TRUE(flow.applySecondPassEditableAdjust());
    ASSERT_TRUE(flow.continueAfterSecondPassOk());
    EXPECT_TRUE(flow.mayExport());
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::SecondEditableAdjust, true));
    const std::string text = flow.serializeTrace();
    EXPECT_NE(text.find("not-full-auto-regen"), std::string::npos);
    EXPECT_NE(text.find("editable-adjust-available"), std::string::npos);
    EXPECT_NE(text.find("support-plan-api-edit"), std::string::npos);

    EXPECT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "part-compensated.stl"));
}
