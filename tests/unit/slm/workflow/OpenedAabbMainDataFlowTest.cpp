#include "core/CancelToken.h"
#include "core/ProgressSink.h"
#include "io/ILoader.h"
#include "model/DocumentModel.h"
#include "model/DocumentRelease.h"
#include "slm/common/Checksum.h"
#include "slm/common/TaskSession.h"
#include "slm/deform/DeformPrediction.h"
#include "slm/deform/DeformTypes.h"
#include "slm/ui/OpenedDocumentAabb.h"
#include "slm/ui/OpenedDocumentShape.h"
#include "slm/workflow/MainDataFlow.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <IGESControl_Writer.hxx>
#include <STEPControl_Writer.hxx>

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

std::filesystem::path tempDir() {
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-opened-flow";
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

std::vector<std::uint8_t> readBytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

} // namespace

TEST(SlmOpenedAabbMainDataFlow, StepOpenedPathWithLiftWritesPackAndKeepsOriginal) {
    const auto dir = tempDir();
    const auto original = dir / "customer-min-box.step";
    const auto packDir = dir / "pack-opened-step";
    const auto midDir = dir / "mid-opened-step";
    std::filesystem::remove_all(packDir);
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeBoxStep(original));
    const auto bytesBefore = readBytes(original);
    const auto checksumBefore = steplens::slm::checksumFile(original);
    ASSERT_TRUE(checksumBefore.has_value());

    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    // D1：opened 须携带工艺形体；不可再只配 AABB 并切第二遍世界 AABB。
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());

    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted->aabb.localBoxMm;
    cfg.pose = extracted->aabb.suggestedPose;
    cfg.placedShapeMm = extracted->placedShapeMm;
    cfg.partId = extracted->aabb.partId;
    cfg.sourcePath = original;
    cfg.openFormat = "step";
    cfg.checksum = *checksumBefore;
    cfg.rotationLimitNote = extracted->aabb.rotationLimitNote;
    cfg.midProcessDirectory = midDir;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    ASSERT_TRUE(flow.openedAabbSourceConfigured());
    ASSERT_TRUE(flow.openedShapeConfigured());
    const auto first = flow.configuredFirstPassPart();
    EXPECT_EQ(first.id, "opened-step");
    EXPECT_NE(first.id, "first-pass-fixture");
    const auto world = steplens::slm::layout::worldAabbFromLocalYaw(first.localBox, first.pose);
    EXPECT_NEAR(world.sizeX(), 10.0, 1e-6);
    EXPECT_NEAR(world.sizeY(), 20.0, 1e-6);
    EXPECT_NEAR(world.sizeZ(), 30.0, 1e-6);
    EXPECT_GT(world.min.z, 0.0);
    const bool exactSyntheticWorld =
        std::abs(world.min.x - 10.0) <= 1e-9 && std::abs(world.max.x - 50.0) <= 1e-9 &&
        std::abs(world.min.y - 10.0) <= 1e-9 && std::abs(world.max.y - 14.0) <= 1e-9 &&
        std::abs(world.min.z - 5.0) <= 1e-9 && std::abs(world.max.z - 9.0) <= 1e-9;
    EXPECT_FALSE(exactSyntheticWorld);

    if (!flow.runMainPath()) {
        ADD_FAILURE() << flow.serializeTrace();
        FAIL();
    }
    EXPECT_TRUE(flow.mayExport());
    EXPECT_TRUE(flow.releaseWasSeparateStep());

    EXPECT_EQ(flow.saveTaskPackDirectory(*session, original).reason,
              steplens::slm::SaveRejectReason::TargetIsOriginalPath);
    ASSERT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "part-compensated.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "support.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "compensation.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "first-pass-source-aabb.txt"));
    EXPECT_TRUE(session->originalUnchanged());
    EXPECT_EQ(session->original().checksum, *checksumBefore);
    EXPECT_EQ(readBytes(original), bytesBefore);

    // C1：opened 补偿为表面取反 Solid 导出 STL（盒棱柱离散可为 36 顶点；不得仍是空/探针 loft 集）。
    steplens::slm::deform::DeformPrediction pred;
    ASSERT_TRUE(pred.configureFromPlacedShapeMm(extracted->placedShapeMm, 10, 9));
    pred.setTrialInherentStrain(steplens::slm::deform::InherentStrain{-2.0e-3, -2.0e-3, -1.0e-3});
    (void)pred.runBuildState();
    (void)pred.runReleaseStep();
    std::string solidFail;
    const TopoDS_Shape solid = pred.makeCompensationSolidFromRelease(&solidFail);
    ASSERT_FALSE(solid.IsNull()) << solidFail;
    const auto compVerts = parseStlVertices(packDir / "compensation.stl");
    ASSERT_FALSE(compVerts.empty());
    EXPECT_GE(compVerts.size(), 24u);
    const std::string packTrace = flow.serializeTrace();
    EXPECT_NE(packTrace.find("surface-inverse-solid"), std::string::npos);
    EXPECT_NE(packTrace.find("not-loft-prism-fallback"), std::string::npos);

    // C2：第二遍对象不是第一遍 10×20×30 仅改 id 的精确世界盒。
    const auto partVerts = parseStlVertices(packDir / "part-compensated.stl");
    ASSERT_FALSE(partVerts.empty());
    EXPECT_GE(partVerts.size(), 24u);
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
    const bool exactFirstPassWorld =
        std::abs(partMinX - world.min.x) <= 1e-9 && std::abs(partMaxX - world.max.x) <= 1e-9 &&
        std::abs(partMinY - world.min.y) <= 1e-9 && std::abs(partMaxY - world.max.y) <= 1e-9 &&
        std::abs(partMinZ - world.min.z) <= 1e-9 && std::abs(partMaxZ - world.max.z) <= 1e-9;
    EXPECT_FALSE(exactFirstPassWorld);

    {
        std::ifstream in(packDir / "first-pass-source-aabb.txt");
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_NE(text.find("opened_aabb_source=1"), std::string::npos);
        EXPECT_NE(text.find("part_id=opened-step"), std::string::npos);
        EXPECT_NE(text.find("not-real-mesh-two-pass"), std::string::npos);
    }

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedAabbMainDataFlow, IgesOpenedPathWithLiftSucceeds) {
    const auto dir = tempDir();
    const auto original = dir / "customer-min-box.iges";
    const auto packDir = dir / "pack-opened-iges";
    const auto midDir = dir / "mid-opened-iges";
    std::filesystem::remove_all(packDir);
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeBoxIges(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "iges", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());
    auto session = steplens::slm::TaskSession::openOriginal(original, "iges");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted->aabb.localBoxMm;
    cfg.pose = extracted->aabb.suggestedPose;
    cfg.placedShapeMm = extracted->placedShapeMm;
    cfg.partId = extracted->aabb.partId;
    cfg.sourcePath = original;
    cfg.openFormat = "iges";
    cfg.checksum = session->original().checksum;
    cfg.rotationLimitNote = extracted->aabb.rotationLimitNote;
    cfg.midProcessDirectory = midDir;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    ASSERT_TRUE(flow.openedShapeConfigured());
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_EQ(flow.configuredFirstPassPart().id, "opened-iges");
    ASSERT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "compensation.stl"));
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedAabbMainDataFlow, NoLiftFailsFirstSupport) {
    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = steplens::slm::layout::makeBoxFromOrigin(10.0, 20.0, 30.0);
    cfg.pose.translation = {10.0, 10.0, 0.0};
    cfg.pose.yawRadians = 0.0;
    cfg.partId = "opened-step";
    cfg.openFormat = "step";

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    const auto world = steplens::slm::layout::worldAabbFromLocalYaw(flow.configuredFirstPassPart().localBox,
                                                                    flow.configuredFirstPassPart().pose);
    EXPECT_LE(world.min.z, 0.0);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::FirstSupport, false));
}

TEST(SlmOpenedAabbMainDataFlow, SecondPassEnvelopeStillBlocksExport) {
    const auto dir = tempDir();
    const auto original = dir / "opened-env-gate.step";
    const auto blocked = dir / "pack-opened-env-fail";
    std::filesystem::remove_all(blocked);
    ASSERT_TRUE(writeBoxStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentAabbMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted->localBoxMm;
    cfg.pose = extracted->suggestedPose;
    cfg.partId = extracted->partId;
    cfg.sourcePath = original;
    cfg.openFormat = "step";
    cfg.checksum = session->original().checksum;

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    flow.setSecondPassEnvelopeOverflowForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_NE(flow.saveTaskPackDirectory(*session, blocked).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_FALSE(std::filesystem::exists(blocked / "part-compensated.stl"));
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedAabbMainDataFlow, SyntheticFixtureStillUsesFirstPassFixtureId) {
    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    EXPECT_FALSE(flow.openedAabbSourceConfigured());
    EXPECT_EQ(flow.configuredFirstPassPart().id, "first-pass-fixture");
    ASSERT_TRUE(flow.runMainPath());
}
