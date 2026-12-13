#include "core/CancelToken.h"
#include "core/ProgressSink.h"
#include "io/ILoader.h"
#include "model/DocumentModel.h"
#include "model/DocumentRelease.h"
#include "slm/common/Checksum.h"
#include "slm/common/ProcessWindow.h"
#include "slm/common/TaskSession.h"
#include "slm/deform/DeformPrediction.h"
#include "slm/deform/DeformTypes.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/slice/SlicePreview.h"
#include "slm/ui/OpenedDocumentShape.h"
#include "slm/workflow/MainDataFlow.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <IGESControl_Writer.hxx>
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

bool writeBoxIges(const std::filesystem::path& path) {
    IGESControl_Writer writer;
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape();
    if (!writer.AddShape(box)) {
        return false;
    }
    return static_cast<bool>(writer.Write(pathUtf8(path).c_str(), false));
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
    const auto dir = std::filesystem::temp_directory_path() / "steplens-slm-opened-shape-flow";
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

bool pointNearAny(const steplens::slm::slice::SliceContour& c, double x, double y, double tol) {
    for (const auto& p : c.points) {
        if (std::abs(p.x - x) <= tol && std::abs(p.y - y) <= tol) {
            return true;
        }
    }
    return false;
}

bool contourMatchesRectCorners(const steplens::slm::slice::SliceContour& c,
                               const steplens::slm::layout::LocalAabbMm& local,
                               const steplens::slm::layout::RigidPoseMm& pose, double tol) {
    const steplens::slm::layout::Vec3Mm corners[4] = {
        {local.min.x, local.min.y, 0.0},
        {local.max.x, local.min.y, 0.0},
        {local.max.x, local.max.y, 0.0},
        {local.min.x, local.max.y, 0.0},
    };
    for (const auto& corner : corners) {
        const auto w = steplens::slm::layout::transformLocalPointYaw(corner, pose);
        if (!pointNearAny(c, w.x, w.y, tol)) {
            return false;
        }
    }
    return true;
}

steplens::slm::workflow::OpenedAabbFlowConfig
makeCfg(const steplens::slm::ui::OpenedDocumentShapeResult& extracted, const std::filesystem::path& path,
        const std::string& format, const std::string& checksum, const std::filesystem::path& midDir) {
    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted.aabb.localBoxMm;
    cfg.pose = extracted.aabb.suggestedPose;
    cfg.placedShapeMm = extracted.placedShapeMm;
    cfg.partId = extracted.aabb.partId;
    cfg.sourcePath = path;
    cfg.openFormat = format;
    cfg.checksum = checksum;
    cfg.rotationLimitNote = extracted.aabb.rotationLimitNote;
    cfg.midProcessDirectory = midDir;
    return cfg;
}

} // namespace

TEST(SlmOpenedShapeSliceMainDataFlow, StepBoxYawZeroSlicesCompensationSolidNotOpenedPart) {
    const auto dir = tempDir();
    const auto original = dir / "opened-shape-box.step";
    const auto packDir = dir / "pack-opened-shape-box";
    const auto midDir = dir / "mid-opened-shape-box";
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
    EXPECT_GT(extracted->aabb.suggestedPose.translation.z, 0.0);

    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(makeCfg(*extracted, original, "step", *checksumBefore, midDir));
    ASSERT_TRUE(flow.openedShapeConfigured());
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_TRUE(flow.mayExport());
    ASSERT_TRUE(flow.hasCompensationSolidMm());
    EXPECT_TRUE(flow.midBrepReloadedCompensation());
    EXPECT_TRUE(std::filesystem::is_regular_file(midDir / "mid-part-process.brep"));
    EXPECT_TRUE(std::filesystem::is_regular_file(midDir / "mid-compensation-solid.brep"));

    const auto& slice = flow.slicePreview();
    EXPECT_TRUE(slice.hasPlacedShapeMm());
    EXPECT_TRUE(slice.slicingCompensationSolid());
    EXPECT_DOUBLE_EQ(slice.layerThicknessMm(), steplens::slm::ProcessWindowRecord::layerThicknessMm());

    const auto first = flow.configuredFirstPassPart();

    // 对照：同一夹具下打开件截面 vs 补偿 Solid 截面；非零释放场须可区分。
    steplens::slm::slice::SlicePreview openedOnly;
    openedOnly.setPlacedShapeMm(extracted->placedShapeMm);
    openedOnly.rebuildLayers();
    EXPECT_EQ(openedOnly.layerCount(), 500u);

    // 方案 U：工作流切片层范围含第二遍未抑制支撑；对照须叠同组支撑棱柱，否则 layerCount 会系统性偏小。
    // 支撑棱柱从 SupportPlan::exportableSupports 独立重建，不取自被测 slice.supportPrisms()。
    // 仍验证主路径切的是补偿 Solid（非打开件），不得削弱「跟补偿、不跟打开件」断言。
    std::vector<steplens::slm::slice::SupportPrismMm> independentSupports;
    const auto exportable = flow.secondPassSupportPlan().exportableSupports();
    independentSupports.reserve(exportable.size());
    for (const auto& s : exportable) {
        independentSupports.push_back(steplens::slm::slice::SupportPrismMm{s.localBox, s.pose});
    }
    steplens::slm::slice::SlicePreview compOnly;
    compOnly.setPlacedShapeMm(flow.compensationSolidMm());
    compOnly.markSlicingCompensationSolid(true);
    compOnly.setSupportPrisms(std::move(independentSupports));
    compOnly.rebuildLayers();
    ASSERT_GT(compOnly.layerCount(), 0u);
    EXPECT_EQ(slice.layerCount(), compOnly.layerCount());
    EXPECT_FALSE(slice.supportPrisms().empty()) << flow.serializeTrace();
    EXPECT_EQ(slice.supportPrisms().size(), exportable.size()) << flow.serializeTrace();
    EXPECT_GT(slice.layerCount(), openedOnly.layerCount());

    const std::size_t midIdx = std::min<std::size_t>(200, slice.layerCount() / 2);
    const auto* mid = slice.layerAt(midIdx);
    ASSERT_NE(mid, nullptr);
    ASSERT_FALSE(mid->contours.empty());
    const auto* openedMid = openedOnly.layerAt(std::min(midIdx, openedOnly.layerCount() - 1));
    ASSERT_NE(openedMid, nullptr);
    ASSERT_FALSE(openedMid->contours.empty());
    EXPECT_TRUE(contourMatchesRectCorners(openedMid->contours.front(), first.localBox, first.pose, 1e-3));
    const auto* compMid = compOnly.layerAt(midIdx);
    ASSERT_NE(compMid, nullptr);
    ASSERT_FALSE(compMid->contours.empty());

    const auto& flowPts = mid->contours.front().points;
    const auto& openedPts = openedMid->contours.front().points;
    const auto& compPts = compMid->contours.front().points;
    ASSERT_FALSE(flowPts.empty());
    ASSERT_FALSE(openedPts.empty());
    ASSERT_FALSE(compPts.empty());
    auto sampleMinX = [](const steplens::slm::slice::SliceContour& c) {
        double m = c.points.front().x;
        for (const auto& p : c.points) {
            m = std::min(m, p.x);
        }
        return m;
    };
    auto sampleAreaProxy = [](const steplens::slm::slice::SliceContour& c) {
        double minX = c.points.front().x;
        double maxX = minX;
        double minY = c.points.front().y;
        double maxY = minY;
        for (const auto& p : c.points) {
            minX = std::min(minX, p.x);
            maxX = std::max(maxX, p.x);
            minY = std::min(minY, p.y);
            maxY = std::max(maxY, p.y);
        }
        return (maxX - minX) * (maxY - minY);
    };
    const double openedMinX = sampleMinX(openedMid->contours.front());
    const double compMinX = sampleMinX(compMid->contours.front());
    const double flowMinX = sampleMinX(mid->contours.front());
    const double openedArea = sampleAreaProxy(openedMid->contours.front());
    const double compArea = sampleAreaProxy(compMid->contours.front());
    const bool distinguishable = std::abs(openedMinX - compMinX) > 1e-4 ||
                                 std::abs(openedArea - compArea) > 1e-3 || openedPts.size() != compPts.size();
    EXPECT_TRUE(distinguishable);
    // 工作流切片须跟补偿 Solid，不得跟打开件矩形四角。
    EXPECT_NEAR(flowMinX, compMinX, 1e-3);
    EXPECT_FALSE(contourMatchesRectCorners(mid->contours.front(), first.localBox, first.pose, 1e-3));

    // 第二遍补偿世界 AABB 矩形不得当作通过条件。
    steplens::slm::deform::DeformPrediction pred;
    pred.configureCantileverFixture(first.localBox.sizeX(), first.localBox.sizeY(), first.localBox.sizeZ(),
                                    10, 9);
    pred.setTrialInherentStrain(steplens::slm::deform::InherentStrain{-2.0e-3, -2.0e-3, -1.0e-3});
    (void)pred.runBuildState();
    (void)pred.runReleaseStep();
    const auto body = pred.makeCompensationFromRelease();
    ASSERT_FALSE(body.points.empty());
    double cminX = body.points.front().x;
    double cmaxX = cminX;
    double cminY = body.points.front().y;
    double cmaxY = cminY;
    double cminZ = body.points.front().z;
    double cmaxZ = cminZ;
    for (const auto& p : body.points) {
        cminX = std::min(cminX, p.x);
        cmaxX = std::max(cmaxX, p.x);
        cminY = std::min(cminY, p.y);
        cmaxY = std::max(cmaxY, p.y);
        cminZ = std::min(cminZ, p.z);
        cmaxZ = std::max(cmaxZ, p.z);
    }
    steplens::slm::layout::LocalAabbMm compLocal{{cminX, cminY, cminZ}, {cmaxX, cmaxY, cmaxZ}};
    const auto compWorld = steplens::slm::layout::worldAabbFromLocalYaw(compLocal, first.pose);
    const bool matchesCompAabbCorners =
        pointNearAny(mid->contours.front(), compWorld.min.x, compWorld.min.y, 1e-3) &&
        pointNearAny(mid->contours.front(), compWorld.max.x, compWorld.min.y, 1e-3) &&
        pointNearAny(mid->contours.front(), compWorld.max.x, compWorld.max.y, 1e-3) &&
        pointNearAny(mid->contours.front(), compWorld.min.x, compWorld.max.y, 1e-3) &&
        !(std::abs(compWorld.sizeX() - 10.0) <= 1e-3 && std::abs(compWorld.sizeY() - 20.0) <= 1e-3);
    if (std::abs(compWorld.sizeX() - 10.0) > 0.5 || std::abs(compWorld.sizeY() - 20.0) > 0.5) {
        EXPECT_FALSE(matchesCompAabbCorners);
    }

    EXPECT_EQ(flow.saveTaskPackDirectory(*session, original).reason,
              steplens::slm::SaveRejectReason::TargetIsOriginalPath);
    ASSERT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason, steplens::slm::SaveRejectReason::Ok);
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "part-compensated.stl"));
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "compensation.stl"));
    EXPECT_NE((packDir / "part-compensated.stl").lexically_normal(),
              (packDir / "compensation.stl").lexically_normal());
    EXPECT_TRUE(std::filesystem::is_regular_file(packDir / "slice-preview-opened-brep.txt"));
    {
        std::ifstream in(packDir / "slice-preview-opened-brep.txt");
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_NE(text.find("not-machine-ready-slice"), std::string::npos);
        EXPECT_NE(text.find("not-real-mesh-two-pass"), std::string::npos);
        EXPECT_NE(text.find("not-LOCK-ARCH-1-or-3-unconditional-close"), std::string::npos);
        EXPECT_NE(text.find("slice-compensation-solid"), std::string::npos);
        EXPECT_EQ(text.find("slice-opens-part-not-compensation"), std::string::npos);
    }
    EXPECT_TRUE(session->originalUnchanged());
    EXPECT_EQ(readBytes(original), bytesBefore);

    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("opened_shape_source=1"), std::string::npos);
    EXPECT_NE(trace.find("slice-compensation-solid"), std::string::npos);
    EXPECT_NE(trace.find("mid-brep-reloaded-compensation"), std::string::npos);
    EXPECT_NE(trace.find("not-LOCK-ARCH-1-or-3-unconditional-close"), std::string::npos);
    // 成功主标签：SlicePreview 成功步须含 slice-compensation-solid，不得再以切开件为主标签。
    // （rotationLimitNote / D1 拒切诚实字样可在其它步残留，不得当作成功主标签。）
    bool sliceOkSeen = false;
    for (const auto& r : flow.records()) {
        if (r.stage == steplens::slm::workflow::FlowStage::SlicePreview && r.ok) {
            sliceOkSeen = true;
            EXPECT_NE(r.note.find("slice-compensation-solid"), std::string::npos);
            EXPECT_NE(r.note.find("mid-brep-reloaded-compensation"), std::string::npos);
            EXPECT_EQ(r.note.find("slice-opens-part-not-compensation"), std::string::npos);
        }
    }
    EXPECT_TRUE(sliceOkSeen);

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedShapeSliceMainDataFlow, IgesBoxYawZeroAlsoSlicesOpenedShape) {
    const auto dir = tempDir();
    const auto original = dir / "opened-shape-box.iges";
    const auto midDir = dir / "mid-opened-shape-iges";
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

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(
        makeCfg(*extracted, original, "iges", session->original().checksum, midDir));
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_TRUE(flow.slicePreview().slicingCompensationSolid());
    EXPECT_GT(flow.slicePreview().layerCount(), 0u);
    EXPECT_NE(flow.serializeTrace().find("slice-compensation-solid"), std::string::npos);
    EXPECT_NE(flow.serializeTrace().find("mid-brep-reloaded-compensation"), std::string::npos);
    EXPECT_EQ(flow.configuredFirstPassPart().id, "opened-iges");
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedShapeSliceMainDataFlow, YawPiOver4SlicesCompensationSolidNotWorldAabb) {
    const auto dir = tempDir();
    const auto original = dir / "opened-shape-yaw.step";
    const auto midDir = dir / "mid-opened-shape-yaw";
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeBoxStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());

    steplens::slm::layout::RigidPoseMm pose = extracted->aabb.suggestedPose;
    // 偏航后局部负向角点会移出原点附近；显式平移保证世界 AABB 仍在成形缸内且 zmin>0。
    pose.translation = {120.0, 130.0, std::max(5.0, extracted->aabb.suggestedPose.translation.z)};
    pose.yawRadians = 0.25 * 3.14159265358979323846;
    auto placed = steplens::slm::ui::copyOpenedShapePlacedMm(*model, std::nullopt, pose);
    ASSERT_TRUE(placed.has_value());

    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = extracted->aabb.localBoxMm;
    cfg.pose = pose;
    cfg.placedShapeMm = *placed;
    cfg.partId = "opened-step";
    cfg.sourcePath = original;
    cfg.openFormat = "step";
    cfg.midProcessDirectory = midDir;

    const auto worldAabb = steplens::slm::layout::worldAabbFromLocalYaw(cfg.localBoxMm, pose);
    EXPECT_GT(worldAabb.sizeX(), 10.0 + 1e-6);
    EXPECT_GT(worldAabb.min.z, 0.0);
    EXPECT_GE(worldAabb.min.x, 0.0);
    EXPECT_GE(worldAabb.min.y, 0.0);

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    ASSERT_TRUE(flow.runMainPath()) << flow.serializeTrace();
    EXPECT_TRUE(flow.slicePreview().slicingCompensationSolid());
    const auto* layer = flow.slicePreview().layerAt(50);
    ASSERT_NE(layer, nullptr);
    ASSERT_FALSE(layer->contours.empty());
    // 不得再以打开件旋转矩形四角为成功条件；也不得等于世界 AABB 四角。
    EXPECT_FALSE(contourMatchesRectCorners(layer->contours.front(), extracted->aabb.localBoxMm, pose, 1e-3));
    EXPECT_FALSE(pointNearAny(layer->contours.front(), worldAabb.min.x, worldAabb.min.y, 1e-3) &&
                 pointNearAny(layer->contours.front(), worldAabb.max.x, worldAabb.min.y, 1e-3) &&
                 pointNearAny(layer->contours.front(), worldAabb.max.x, worldAabb.max.y, 1e-3) &&
                 pointNearAny(layer->contours.front(), worldAabb.min.x, worldAabb.max.y, 1e-3));
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("slice-compensation-solid"), std::string::npos);
    EXPECT_NE(trace.find("mid-brep-reloaded-compensation"), std::string::npos);

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedShapeSliceMainDataFlow, CylinderCompensationSectionDistinctFromOpenedPart) {
    const auto dir = tempDir();
    const auto original = dir / "opened-shape-cyl.step";
    const auto midDir = dir / "mid-opened-shape-cyl";
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeCylinderStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(makeCfg(*extracted, original, "step", "cyl-test", midDir));
    ASSERT_TRUE(flow.runMainPath());
    const auto& slice = flow.slicePreview();
    EXPECT_TRUE(slice.slicingCompensationSolid());
    const auto* layer = slice.layerAt(120);
    ASSERT_NE(layer, nullptr);
    ASSERT_FALSE(layer->contours.empty());
    const auto& c = layer->contours.front();
    const auto pose = flow.configuredFirstPassPart().pose;
    const double cx = pose.translation.x;
    const double cy = pose.translation.y;

    steplens::slm::slice::SlicePreview openedOnly;
    openedOnly.setPlacedShapeMm(extracted->placedShapeMm);
    openedOnly.rebuildLayers();
    const auto* openedLayer = openedOnly.layerAt(120);
    ASSERT_NE(openedLayer, nullptr);
    ASSERT_FALSE(openedLayer->contours.empty());
    const auto& oc = openedLayer->contours.front();
    double openedRMin = 1e9;
    double openedRMax = 0.0;
    for (const auto& p : oc.points) {
        const double r = std::hypot(p.x - cx, p.y - cy);
        openedRMin = std::min(openedRMin, r);
        openedRMax = std::max(openedRMax, r);
    }
    EXPECT_NEAR(openedRMin, 5.0, 0.2);
    EXPECT_NEAR(openedRMax, 5.0, 0.2);

    double flowRMin = 1e9;
    double flowRMax = 0.0;
    for (const auto& p : c.points) {
        const double r = std::hypot(p.x - cx, p.y - cy);
        flowRMin = std::min(flowRMin, r);
        flowRMax = std::max(flowRMax, r);
    }
    // 补偿截面与打开件圆轮廓至少一处可区分（半径包络或采样点数）。
    EXPECT_TRUE(std::abs(flowRMin - openedRMin) > 1e-3 || std::abs(flowRMax - openedRMax) > 1e-3 ||
                c.points.size() != oc.points.size());
    const auto world =
        steplens::slm::layout::worldAabbFromLocalYaw(flow.configuredFirstPassPart().localBox, pose);
    EXPECT_FALSE(pointNearAny(c, world.min.x, world.min.y, 0.25));
    EXPECT_NE(flow.serializeTrace().find("slice-compensation-solid"), std::string::npos);
    EXPECT_NE(flow.serializeTrace().find("mid-brep-reloaded-compensation"), std::string::npos);

    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedShapeSliceMainDataFlow, NoLiftStillFailsFirstSupport) {
    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = steplens::slm::layout::makeBoxFromOrigin(10.0, 20.0, 30.0);
    cfg.pose.translation = {10.0, 10.0, 0.0};
    cfg.pose.yawRadians = 0.0;
    cfg.partId = "opened-step";
    cfg.openFormat = "step";
    // 无形体也可：第一遍支撑闸门应先失败，不得用合成夹具掩盖。
    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
}

TEST(SlmOpenedShapeSliceMainDataFlow, SyntheticFixtureStillAabbAndPasses) {
    steplens::slm::workflow::MainDataFlow flow;
    flow.configureDefaultSyntheticFixture();
    EXPECT_FALSE(flow.openedShapeConfigured());
    ASSERT_TRUE(flow.runMainPath());
    EXPECT_FALSE(flow.slicePreview().hasPlacedShapeMm());
    EXPECT_FALSE(flow.slicePreview().slicingCompensationSolid());
    EXPECT_EQ(flow.configuredFirstPassPart().id, "first-pass-fixture");
    const std::string trace = flow.serializeTrace();
    EXPECT_EQ(trace.find("slice-compensation-solid"), std::string::npos);
    EXPECT_EQ(trace.find("mid-brep-reloaded-compensation"), std::string::npos);
    EXPECT_NE(trace.find("not-opened-compensation-solid-slice"), std::string::npos);
}

TEST(SlmOpenedShapeSliceMainDataFlow, MissingCompensationSolidAtSliceFailsClosed) {
    const auto dir = tempDir();
    const auto original = dir / "opened-missing-comp.step";
    const auto packDir = dir / "pack-missing-comp";
    const auto midDir = dir / "mid-missing-comp";
    std::filesystem::remove_all(packDir);
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeBoxStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(
        makeCfg(*extracted, original, "step", session->original().checksum, midDir));
    flow.setForceMissingCompensationSolidAtSliceForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_FALSE(flow.hasStage(steplens::slm::workflow::FlowStage::TaskPackReady, true));
    EXPECT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason,
              steplens::slm::SaveRejectReason::IoFailure);
    EXPECT_FALSE(std::filesystem::exists(packDir / "part-compensated.stl"));
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("compensation-solid-missing-at-slice"), std::string::npos);
    EXPECT_NE(trace.find("not-opened-part-slice-fallback"), std::string::npos);
    EXPECT_EQ(trace.find("slice-compensation-solid"), std::string::npos);
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

TEST(SlmOpenedShapeSliceMainDataFlow, CompensationSolidCopyFailClosedNoOpenedFallback) {
    const auto dir = tempDir();
    const auto original = dir / "opened-copy-fail.step";
    const auto packDir = dir / "pack-copy-fail";
    const auto midDir = dir / "mid-copy-fail";
    std::filesystem::remove_all(packDir);
    std::filesystem::remove_all(midDir);
    std::filesystem::create_directories(midDir);
    ASSERT_TRUE(writeBoxStep(original));
    auto model = loadDocument(original);
    ASSERT_TRUE(model);
    const auto extracted = steplens::slm::ui::extractOpenedDocumentShapeMm(
        *model, std::nullopt, original, "step", steplens::slm::ui::kDefaultOpenedLiftZMm);
    ASSERT_TRUE(extracted.has_value());
    auto session = steplens::slm::TaskSession::openOriginal(original, "step");
    ASSERT_TRUE(session.has_value());

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(
        makeCfg(*extracted, original, "step", session->original().checksum, midDir));
    flow.setForceCompensationSliceCopyFailForTest(true);
    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());
    EXPECT_EQ(flow.saveTaskPackDirectory(*session, packDir).reason,
              steplens::slm::SaveRejectReason::IoFailure);
    EXPECT_FALSE(std::filesystem::exists(packDir / "support.stl"));
    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("compensation-solid-slice-copy-failed"), std::string::npos);
    EXPECT_NE(trace.find("not-opened-part-slice-fallback"), std::string::npos);
    EXPECT_EQ(trace.find("slice-compensation-solid"), std::string::npos);
    model.reset();
    EXPECT_TRUE(steplens::model::waitForDocumentRelease(std::chrono::seconds(30)));
}

// opened 无形体：FirstSupport 禁止静默 AABB 支撑；D1 切片闭门仍保留在 runSliceAndPack。
TEST(SlmOpenedShapeSliceMainDataFlow, OpenedWithoutPlacedShapeRejectsSliceAndExport) {
    steplens::slm::workflow::OpenedAabbFlowConfig cfg;
    cfg.localBoxMm = steplens::slm::layout::makeBoxFromOrigin(10.0, 20.0, 30.0);
    cfg.pose.translation = {12.0, 14.0, 5.0};
    cfg.pose.yawRadians = 0.0;
    // 故意不填 placedShapeMm。
    cfg.partId = "opened-step";
    cfg.openFormat = "step";

    steplens::slm::workflow::MainDataFlow flow;
    flow.configureFromOpenedAabbMm(std::move(cfg));
    ASSERT_TRUE(flow.openedAabbSourceConfigured());
    EXPECT_FALSE(flow.openedShapeConfigured());

    EXPECT_FALSE(flow.runMainPath());
    EXPECT_FALSE(flow.mayExport());

    // 方案 S：无形体在 FirstSupport 即拒绝，不得静默生成 AABB 支撑。
    EXPECT_TRUE(flow.hasStage(steplens::slm::workflow::FlowStage::FirstSupport, false));
    EXPECT_FALSE(flow.hasStage(steplens::slm::workflow::FlowStage::TaskPackReady, true));
    EXPECT_EQ(flow.slicePreview().layerCount(), 0u);

    const std::string trace = flow.serializeTrace();
    EXPECT_NE(trace.find("opened_aabb_source=1"), std::string::npos);
    EXPECT_NE(trace.find("opened_shape_source=0"), std::string::npos);
    EXPECT_NE(trace.find("support-reject"), std::string::npos);
    EXPECT_EQ(trace.find("source=synthetic-or-second-pass-aabb-prism"), std::string::npos);
}
