#include "slm/workflow/MainDataFlow.h"

#include "slm/common/ProcessWindow.h"
#include "slm/export/AsciiStlWriter.h"
#include "slm/export/TaskPackTypes.h"
#include "slm/geom/BuildEnvelope.h"
#include "slm/layout/LayoutTypes.h"
#include "slm/support/SupportCheck.h"
#include "slm/support/SupportTypes.h"

#include <BRepAlgoAPI_Section.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <Poly_Triangulation.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_FormatVersion.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shell.hxx>
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace steplens::slm::workflow {
namespace {

const char* stageName(FlowStage stage) {
    switch (stage) {
    case FlowStage::FirstLayout:
        return "first-layout";
    case FlowStage::FirstSupport:
        return "first-support";
    case FlowStage::DeformBuild:
        return "deform-build";
    case FlowStage::DeformRelease:
        return "deform-release-separate";
    case FlowStage::CompensationInvert:
        return "compensation-invert";
    case FlowStage::SecondLayoutSupportCheck:
        return "second-layout-support-check";
    case FlowStage::SecondEditableAdjust:
        return "second-editable-adjust-not-full-auto-regen";
    case FlowStage::SlicePreview:
        return "slice-preview";
    case FlowStage::TaskPackReady:
        return "task-pack-ready";
    case FlowStage::MidCompensationBrep:
        return "mid-compensation-brep-process-not-machine-ready";
    }
    return "unknown";
}

std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

bool sameFilesystemPath(const std::filesystem::path& a, const std::filesystem::path& b) {
    if (a.empty() || b.empty()) {
        return false;
    }
    std::error_code ec;
    const auto ra = std::filesystem::weakly_canonical(a, ec);
    if (ec) {
        return a.lexically_normal() == b.lexically_normal();
    }
    const auto rb = std::filesystem::weakly_canonical(b, ec);
    if (ec) {
        return ra.lexically_normal() == b.lexically_normal();
    }
    return ra == rb;
}

// 方案 L：打开件身份 → 稳定安全路径段（FNV-1a 64 十六进制；禁止空段/固定通配名冒充成功）。
std::string midBrepProcessIdentitySegment(const std::string& material) {
    if (material.empty()) {
        return {};
    }
    std::uint64_t hash = 14695981039346656037ull;
    constexpr std::uint64_t kPrime = 1099511628211ull;
    for (unsigned char ch : material) {
        hash ^= ch;
        hash *= kPrime;
    }
    std::ostringstream out;
    out << std::hex << std::nouppercase << std::setfill('0') << std::setw(16) << hash;
    return out.str();
}

std::string normalizeSourcePathKey(const std::filesystem::path& sourcePath) {
    if (sourcePath.empty()) {
        return {};
    }
    std::error_code ec;
    const auto canon = std::filesystem::weakly_canonical(sourcePath, ec);
    return pathToUtf8(ec ? sourcePath.lexically_normal() : canon);
}

// 同 identity 固定文件名并发：独占锁文件；抢不到则失败闭合，禁止静默互盖后当成功。
struct MidBrepProcessDirLock {
#ifdef _WIN32
    HANDLE handle = INVALID_HANDLE_VALUE;
    [[nodiscard]] bool ok() const noexcept {
        return handle != INVALID_HANDLE_VALUE;
    }
    MidBrepProcessDirLock() = default;
    MidBrepProcessDirLock(const MidBrepProcessDirLock&) = delete;
    MidBrepProcessDirLock& operator=(const MidBrepProcessDirLock&) = delete;
    MidBrepProcessDirLock(MidBrepProcessDirLock&& other) noexcept : handle(other.handle) {
        other.handle = INVALID_HANDLE_VALUE;
    }
    MidBrepProcessDirLock& operator=(MidBrepProcessDirLock&& other) noexcept {
        if (this != &other) {
            if (ok()) {
                CloseHandle(handle);
            }
            handle = other.handle;
            other.handle = INVALID_HANDLE_VALUE;
        }
        return *this;
    }
    ~MidBrepProcessDirLock() {
        if (ok()) {
            CloseHandle(handle);
            handle = INVALID_HANDLE_VALUE;
        }
    }
#else
    std::ofstream stream;
    [[nodiscard]] bool ok() const noexcept {
        return static_cast<bool>(stream);
    }
    MidBrepProcessDirLock() = default;
    MidBrepProcessDirLock(const MidBrepProcessDirLock&) = delete;
    MidBrepProcessDirLock& operator=(const MidBrepProcessDirLock&) = delete;
    MidBrepProcessDirLock(MidBrepProcessDirLock&&) noexcept = default;
    MidBrepProcessDirLock& operator=(MidBrepProcessDirLock&&) noexcept = default;
#endif
};

MidBrepProcessDirLock tryAcquireMidBrepProcessDirLock(const std::filesystem::path& directory) {
    MidBrepProcessDirLock lock;
    const std::filesystem::path lockPath = directory / "mid-brep-process.lock";
#ifdef _WIN32
    const std::wstring wide = lockPath.wstring();
    lock.handle = CreateFileW(wide.c_str(), GENERIC_WRITE, 0 /* no share */, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
#else
    lock.stream.open(lockPath, std::ios::binary | std::ios::trunc);
#endif
    return lock;
}

bool probeDirectoryWritable(const std::filesystem::path& directory) {
    const std::filesystem::path probe = directory / "mid-brep-process-write-probe.tmp";
    {
        std::ofstream out(probe, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }
        out << "probe\n";
        if (!out) {
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::remove(probe, ec);
    return !ec || !std::filesystem::exists(probe);
}

bool shapeIsSolid(const TopoDS_Shape& shape) {
    if (shape.IsNull()) {
        return false;
    }
    if (shape.ShapeType() == TopAbs_SOLID) {
        return true;
    }
    TopExp_Explorer solidIt(shape, TopAbs_SOLID);
    return solidIt.More();
}

bool writeShapeAsBrepFile(const TopoDS_Shape& shape, const std::filesystem::path& path) {
    if (shape.IsNull() || path.empty()) {
        return false;
    }
    std::error_code ec;
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return false;
        }
    }
    // 过程中间 BREP：几何往返，不带三角化（默认 Write 会带 triangulation，易扰动后续 AABB）。
    BRepBuilderAPI_Copy copier(shape);
    TopoDS_Shape toWrite = copier.Shape();
    if (toWrite.IsNull()) {
        return false;
    }
    BRepTools::Clean(toWrite);
    const std::string utf8 = pathToUtf8(path);
    return BRepTools::Write(toWrite, utf8.c_str(), Standard_False, Standard_False,
                            TopTools_FormatVersion_CURRENT);
}

bool readShapeFromBrepFile(const std::filesystem::path& path, TopoDS_Shape& out) {
    out.Nullify();
    if (path.empty() || !std::filesystem::is_regular_file(path)) {
        return false;
    }
    std::error_code ec;
    const auto sz = std::filesystem::file_size(path, ec);
    if (ec || sz == 0) {
        return false;
    }
    BRep_Builder builder;
    TopoDS_Shape loaded;
    const std::string utf8 = pathToUtf8(path);
    if (!BRepTools::Read(loaded, utf8.c_str(), builder) || loaded.IsNull()) {
        return false;
    }
    BRepTools::Clean(loaded);
    out = loaded;
    return true;
}

// 将局部系实体先拷贝再施加 RigidPoseMm（不与调用方共享 TShape）。
TopoDS_Shape copyAndPlaceMm(const TopoDS_Shape& localShape, const layout::RigidPoseMm& pose) {
    if (localShape.IsNull()) {
        return {};
    }
    BRepBuilderAPI_Copy copier(localShape);
    TopoDS_Shape copied = copier.Shape();
    if (copied.IsNull()) {
        return {};
    }
    gp_Trsf rotate;
    if (std::abs(pose.yawRadians) > 1e-15) {
        rotate.SetRotation(gp_Ax1(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)), pose.yawRadians);
    }
    gp_Trsf translate;
    translate.SetTranslation(gp_Vec(pose.translation.x, pose.translation.y, pose.translation.z));
    BRepBuilderAPI_Transform placed(copied, translate.Multiplied(rotate), Standard_True);
    return placed.Shape();
}

// 由 loftTopCenterlinePrism 同构三角面缝成实体（过程几何本身，非局部/世界 AABB 重建盒）。
TopoDS_Shape solidFromLoftCenterlinePrismTriangles(const std::vector<export_::StlTriangle>& tris) {
    if (tris.empty()) {
        return {};
    }
    BRepBuilderAPI_Sewing sewer(1.0e-4);
    for (const export_::StlTriangle& t : tris) {
        BRepBuilderAPI_MakePolygon poly(gp_Pnt(t.a.x, t.a.y, t.a.z), gp_Pnt(t.b.x, t.b.y, t.b.z),
                                        gp_Pnt(t.c.x, t.c.y, t.c.z), Standard_True);
        if (!poly.IsDone()) {
            continue;
        }
        BRepBuilderAPI_MakeFace face(poly.Wire(), Standard_True);
        if (!face.IsDone()) {
            continue;
        }
        sewer.Add(face.Face());
    }
    sewer.Perform();
    const TopoDS_Shape sewn = sewer.SewedShape();
    if (sewn.IsNull()) {
        return {};
    }
    if (sewn.ShapeType() == TopAbs_SOLID) {
        return sewn;
    }
    TopExp_Explorer shellIt(sewn, TopAbs_SHELL);
    if (!shellIt.More()) {
        return {};
    }
    BRepBuilderAPI_MakeSolid solidMaker(TopoDS::Shell(shellIt.Current()));
    if (!solidMaker.IsDone()) {
        return {};
    }
    return solidMaker.Shape();
}

// 已摆放的中线放样过程几何：先由 loft 三角形构实体，再拷贝+位姿。
TopoDS_Shape placedLoftCenterlinePrismSolidMm(const std::vector<export_::StlTriangle>& localLoftTris,
                                              const layout::RigidPoseMm& pose) {
    const TopoDS_Shape localSolid = solidFromLoftCenterlinePrismTriangles(localLoftTris);
    return copyAndPlaceMm(localSolid, pose);
}

layout::LocalAabbMm localAabbFromShapeMm(const TopoDS_Shape& shape) {
    layout::LocalAabbMm box{{0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}};
    if (shape.IsNull()) {
        return box;
    }
    Bnd_Box bnd;
    BRepBndLib::AddOptimal(shape, bnd, Standard_False);
    bnd.SetGap(0.0);
    if (bnd.IsVoid()) {
        return box;
    }
    Standard_Real xmin = 0.0;
    Standard_Real ymin = 0.0;
    Standard_Real zmin = 0.0;
    Standard_Real xmax = 0.0;
    Standard_Real ymax = 0.0;
    Standard_Real zmax = 0.0;
    bnd.Get(xmin, ymin, zmin, xmax, ymax, zmax);
    box.min = {xmin, ymin, zmin};
    box.max = {xmax, ymax, zmax};
    return box;
}

// 第二遍排版盒：优先近底水平截面外接（与方案 S 足迹闸同层），避免整实体 AABB 大于底面轮廓。
layout::LocalAabbMm localAabbFromShapeBottomSectionMm(const TopoDS_Shape& shape) {
    layout::LocalAabbMm full = localAabbFromShapeMm(shape);
    if (shape.IsNull()) {
        return full;
    }
    const double zmin = full.min.z;
    const double extentZ = full.max.z - full.min.z;
    if (!(extentZ > 1e-9)) {
        return full;
    }
    const double zSample = zmin + std::min(0.2, std::max(0.05, 0.02 * extentZ));
    const gp_Pln plane(gp_Pnt(0.0, 0.0, zSample), gp_Dir(0.0, 0.0, 1.0));
    BRepAlgoAPI_Section section(shape, plane, Standard_False);
    section.ComputePCurveOn1(Standard_True);
    section.Approximation(Standard_True);
    section.Build();
    if (!section.IsDone()) {
        return full;
    }
    Bnd_Box secBox;
    BRepBndLib::Add(section.Shape(), secBox);
    secBox.SetGap(0.0);
    if (secBox.IsVoid()) {
        return full;
    }
    Standard_Real xmin = 0.0;
    Standard_Real ymin = 0.0;
    Standard_Real z0 = 0.0;
    Standard_Real xmax = 0.0;
    Standard_Real ymax = 0.0;
    Standard_Real z1 = 0.0;
    secBox.Get(xmin, ymin, z0, xmax, ymax, z1);
    if (!(xmax > xmin) || !(ymax > ymin)) {
        return full;
    }
    layout::LocalAabbMm box = full;
    box.min.x = xmin;
    box.min.y = ymin;
    box.max.x = xmax;
    box.max.y = ymax;
    return box;
}

// 对补偿 Solid 拷贝做辅助离散以写 STL（非活文档 Tessellator::run；≠ 真实网格两遍）。
std::vector<export_::StlTriangle> trianglesFromSolidMm(const TopoDS_Shape& solid) {
    std::vector<export_::StlTriangle> tris;
    if (solid.IsNull()) {
        return tris;
    }
    BRepBuilderAPI_Copy copier(solid);
    TopoDS_Shape meshShape = copier.Shape();
    if (meshShape.IsNull()) {
        return tris;
    }
    BRepMesh_IncrementalMesh mesher(meshShape, 0.2, Standard_False, 0.5, Standard_True);
    (void)mesher;
    for (TopExp_Explorer faceIt(meshShape, TopAbs_FACE); faceIt.More(); faceIt.Next()) {
        const TopoDS_Face face = TopoDS::Face(faceIt.Current());
        TopLoc_Location loc;
        const Handle(Poly_Triangulation) triangulation = BRep_Tool::Triangulation(face, loc);
        if (triangulation.IsNull()) {
            continue;
        }
        const gp_Trsf tr = loc.Transformation();
        const bool reverse = face.Orientation() == TopAbs_REVERSED;
        for (int i = 1; i <= triangulation->NbTriangles(); ++i) {
            int n1 = 0;
            int n2 = 0;
            int n3 = 0;
            triangulation->Triangle(i).Get(n1, n2, n3);
            if (reverse) {
                std::swap(n2, n3);
            }
            const gp_Pnt p1 = triangulation->Node(n1).Transformed(tr);
            const gp_Pnt p2 = triangulation->Node(n2).Transformed(tr);
            const gp_Pnt p3 = triangulation->Node(n3).Transformed(tr);
            tris.push_back({{p1.X(), p1.Y(), p1.Z()}, {p2.X(), p2.Y(), p2.Z()}, {p3.X(), p3.Y(), p3.Z()}});
        }
    }
    return tris;
}

std::vector<export_::StlTriangle> trianglesForSupportPrism(const support::SupportDefinition& support) {
    const layout::WorldAabbMm world = support::worldAabbOf(support);
    // 有偏航时 worldAabb 是外包；导出用局部八顶点变换以保持真实棱柱。
    const layout::Vec3Mm corners[8] = {
        {support.localBox.min.x, support.localBox.min.y, support.localBox.min.z},
        {support.localBox.max.x, support.localBox.min.y, support.localBox.min.z},
        {support.localBox.max.x, support.localBox.max.y, support.localBox.min.z},
        {support.localBox.min.x, support.localBox.max.y, support.localBox.min.z},
        {support.localBox.min.x, support.localBox.min.y, support.localBox.max.z},
        {support.localBox.max.x, support.localBox.min.y, support.localBox.max.z},
        {support.localBox.max.x, support.localBox.max.y, support.localBox.max.z},
        {support.localBox.min.x, support.localBox.max.y, support.localBox.max.z},
    };
    export_::StlVec3Mm w[8];
    for (int i = 0; i < 8; ++i) {
        const auto p = layout::transformLocalPointYaw(corners[i], support.pose);
        w[i] = {p.x, p.y, p.z};
    }
    std::vector<export_::StlTriangle> tris;
    auto push = [&](const export_::StlVec3Mm& a, const export_::StlVec3Mm& b, const export_::StlVec3Mm& c) {
        tris.push_back({a, b, c});
    };
    // 底 / 顶 / 侧面（外向近似）
    push(w[0], w[1], w[2]);
    push(w[0], w[2], w[3]);
    push(w[4], w[6], w[5]);
    push(w[4], w[7], w[6]);
    push(w[0], w[4], w[5]);
    push(w[0], w[5], w[1]);
    push(w[1], w[5], w[6]);
    push(w[1], w[6], w[2]);
    push(w[2], w[6], w[7]);
    push(w[2], w[7], w[3]);
    push(w[3], w[7], w[4]);
    push(w[3], w[4], w[0]);
    (void)world;
    return tris;
}

} // namespace

void MainDataFlow::reset() {
    m_layout1.clear();
    m_support1.clear();
    m_layout2.clear();
    m_support2.clear();
    m_slice.clear();
    m_pack.clear();
    m_records.clear();
    m_releaseWasSeparate = false;
    m_uniformScaleInDelivery = false;
    m_mayExport = false;
    m_secondPassOk = false;
    m_compensationSolidContact = false;
    m_forceSecondEnvelopeFail = false;
    m_forceSecondInterference = false;
    m_forceSecondLocalBoxFail = false;
    m_forceSliceEmpty = false;
    m_forceCompensationSliceCopyFail = false;
    m_forceMissingCompensationAtSlice = false;
    m_forceMidBrepWriteFail = false;
    m_forceMidBrepReloadFail = false;
    m_forceMidBrepReloadNonSolid = false;
    m_forceMidBrepCorruptBeforeReload = false;
    m_forceMidBrepSameRolePaths = false;
    m_forceMidBrepWriteOriginalPath = false;
    m_forceMidBrepAutoResolveFail = false;
    m_midProcessDirectoryAutoResolved = false;
    m_slicedCompensationSolid = false;
    m_secondPassLocalBoxFailed = false;
    m_secondPassProgrammaticEdit = false;
    m_secondPassLocalBoxFailNote.clear();
    m_placedShapeMm.Nullify();
    m_compensationSolidMm.Nullify();
    m_compensationSolidMemoryCopyMm.Nullify();
    m_midBrepReloaded = false;
    m_midProcessDirectory.clear();
}

void MainDataFlow::configureDefaultSyntheticFixture() {
    m_openedSource = false;
    m_localBox = layout::makeBoxFromOrigin(40.0, 4.0, 4.0);
    m_pose.translation = {10.0, 10.0, 5.0};
    m_pose.yawRadians = 0.0;
    m_placedShapeMm.Nullify();
    m_compensationSolidMm.Nullify();
    m_compensationSolidMemoryCopyMm.Nullify();
    m_midBrepReloaded = false;
    m_compensationSolidContact = false;
    m_partId = "first-pass-fixture";
    m_sourcePath.clear();
    m_midProcessDirectory.clear();
    m_midProcessDirectoryAutoResolved = false;
    m_sourceFormat.clear();
    m_sourceChecksum.clear();
    m_rotationLimitNote.clear();
    m_partSx = 40.0;
    m_partSy = 4.0;
    m_partSz = 4.0;
    m_partTz = 5.0;
}

void MainDataFlow::configureFromOpenedAabbMm(OpenedAabbFlowConfig config) {
    m_openedSource = true;
    m_localBox = config.localBoxMm;
    m_pose = config.pose;
    m_placedShapeMm = std::move(config.placedShapeMm);
    m_compensationSolidMm.Nullify();
    m_compensationSolidMemoryCopyMm.Nullify();
    m_midBrepReloaded = false;
    m_compensationSolidContact = false;
    m_partId = config.partId.empty() ? std::string("opened-step") : std::move(config.partId);
    if (m_partId == "first-pass-fixture") {
        m_partId = "opened-step";
    }
    m_sourcePath = std::move(config.sourcePath);
    m_midProcessDirectory = std::move(config.midProcessDirectory);
    m_midProcessDirectoryAutoResolved = false;
    m_sourceFormat = std::move(config.openFormat);
    m_sourceChecksum = std::move(config.checksum);
    m_rotationLimitNote = std::move(config.rotationLimitNote);
    m_partSx = m_localBox.sizeX();
    m_partSy = m_localBox.sizeY();
    m_partSz = m_localBox.sizeZ();
    m_partTz = m_pose.translation.z;
}

void MainDataFlow::setSecondPassEnvelopeOverflowForTest(bool enabled) {
    m_forceSecondEnvelopeFail = enabled;
}

void MainDataFlow::setSecondPassInterferenceForTest(bool enabled) {
    m_forceSecondInterference = enabled;
}

void MainDataFlow::setSecondPassLocalBoxFailForTest(bool enabled) {
    m_forceSecondLocalBoxFail = enabled;
}

void MainDataFlow::setSliceEmptyLayerForTest(bool enabled) {
    m_forceSliceEmpty = enabled;
}

void MainDataFlow::setForceCompensationSliceCopyFailForTest(bool enabled) {
    m_forceCompensationSliceCopyFail = enabled;
}

void MainDataFlow::setForceMissingCompensationSolidAtSliceForTest(bool enabled) {
    m_forceMissingCompensationAtSlice = enabled;
}

void MainDataFlow::setMidProcessDirectory(std::filesystem::path directory) {
    m_midProcessDirectory = std::move(directory);
    m_midProcessDirectoryAutoResolved = false;
}

const std::filesystem::path& MainDataFlow::midProcessDirectory() const noexcept {
    return m_midProcessDirectory;
}

void MainDataFlow::setForceMidBrepWriteFailForTest(bool enabled) {
    m_forceMidBrepWriteFail = enabled;
}

void MainDataFlow::setForceMidBrepReloadFailForTest(bool enabled) {
    m_forceMidBrepReloadFail = enabled;
}

void MainDataFlow::setForceMidBrepReloadNonSolidForTest(bool enabled) {
    m_forceMidBrepReloadNonSolid = enabled;
}

void MainDataFlow::setForceMidBrepCorruptFileBeforeReloadForTest(bool enabled) {
    m_forceMidBrepCorruptBeforeReload = enabled;
}

void MainDataFlow::setForceMidBrepSameRolePathsForTest(bool enabled) {
    m_forceMidBrepSameRolePaths = enabled;
}

void MainDataFlow::setForceMidBrepWriteOriginalPathForTest(bool enabled) {
    m_forceMidBrepWriteOriginalPath = enabled;
}

void MainDataFlow::setForceMidBrepAutoResolveFailForTest(bool enabled) {
    m_forceMidBrepAutoResolveFail = enabled;
}

void MainDataFlow::record(FlowStage stage, bool ok, std::string note) {
    FlowStepRecord r;
    r.stage = stage;
    r.ok = ok;
    r.note = std::move(note);
    m_records.push_back(std::move(r));
}

const std::vector<FlowStepRecord>& MainDataFlow::records() const noexcept {
    return m_records;
}

bool MainDataFlow::releaseWasSeparateStep() const noexcept {
    return m_releaseWasSeparate;
}

bool MainDataFlow::uniformScaleEnteredDelivery() const noexcept {
    return m_uniformScaleInDelivery;
}

bool MainDataFlow::mayExport() const noexcept {
    return m_mayExport;
}

bool MainDataFlow::hasStage(FlowStage stage, bool requireOk) const noexcept {
    bool seen = false;
    for (const FlowStepRecord& r : m_records) {
        if (r.stage != stage) {
            continue;
        }
        seen = true;
        if (!requireOk || r.ok) {
            return true;
        }
    }
    return requireOk ? false : seen;
}

bool MainDataFlow::openedAabbSourceConfigured() const noexcept {
    return m_openedSource;
}

bool MainDataFlow::openedShapeConfigured() const noexcept {
    return m_openedSource && !m_placedShapeMm.IsNull();
}

layout::PlacedPart MainDataFlow::configuredFirstPassPart() const {
    return makeFirstPassPart();
}

const support::SupportPlan& MainDataFlow::secondPassSupportPlan() const noexcept {
    return m_support2;
}

const slice::SlicePreview& MainDataFlow::slicePreview() const noexcept {
    return m_slice;
}

bool MainDataFlow::hasCompensationSolidMm() const noexcept {
    return !m_compensationSolidMm.IsNull();
}

const TopoDS_Shape& MainDataFlow::compensationSolidMm() const noexcept {
    return m_compensationSolidMm;
}

bool MainDataFlow::hasCompensationSolidMemoryCopyMm() const noexcept {
    return !m_compensationSolidMemoryCopyMm.IsNull();
}

const TopoDS_Shape& MainDataFlow::compensationSolidMemoryCopyMm() const noexcept {
    return m_compensationSolidMemoryCopyMm;
}

bool MainDataFlow::midBrepReloadedCompensation() const noexcept {
    return m_midBrepReloaded;
}

layout::PlacedPart MainDataFlow::makeFirstPassPart() const {
    layout::PlacedPart part;
    part.id = m_partId;
    part.localBox = m_localBox;
    part.pose = m_pose;
    return part;
}

std::vector<export_::StlTriangle> MainDataFlow::makeCompensationLoftTriangles() const {
    const deform::CompensationBody body = m_deform.makeCompensationFromRelease();
    std::vector<export_::StlVec3Mm> centerline;
    centerline.reserve(body.points.size());
    for (const deform::Vec3Mm& p : body.points) {
        centerline.push_back({p.x, p.y, p.z});
    }
    return export_::loftTopCenterlinePrism(centerline, m_partSy);
}

layout::PlacedPart MainDataFlow::makeSecondPassPart() {
    layout::PlacedPart part;
    part.id = "second-pass-compensated";
    part.pose = makeFirstPassPart().pose;
    m_secondPassLocalBoxFailed = false;
    m_secondPassLocalBoxFailNote.clear();
    if (m_forceSecondEnvelopeFail) {
        // 顶满成形缸 Z=420，第二遍包络应失败。保留既有闸门测例注入行为。
        part.localBox = layout::makeBoxFromOrigin(10.0, 10.0, 420.0);
        part.pose.translation = {10.0, 10.0, 0.0};
        m_secondPassSupportSizingBox = part.localBox;
        return part;
    }
    // opened：包络/干涉 = 完整局部 AABB；方案 S 支撑截面 = 近底缩盒。
    if (m_openedSource && !m_compensationSolidMm.IsNull()) {
        if (m_forceSecondLocalBoxFail) {
            m_secondPassLocalBoxFailed = true;
            m_secondPassLocalBoxFailNote = "second-pass-local-box-failed;not-first-pass-localbox-fallback";
            part.localBox = {{0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}};
            m_secondPassSupportSizingBox = part.localBox;
            return part;
        }
        gp_Trsf invRotate;
        if (std::abs(part.pose.yawRadians) > 1e-15) {
            invRotate.SetRotation(gp_Ax1(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)),
                                  -part.pose.yawRadians);
        }
        gp_Trsf invTranslate;
        invTranslate.SetTranslation(
            gp_Vec(-part.pose.translation.x, -part.pose.translation.y, -part.pose.translation.z));
        const gp_Trsf toLocal = invRotate.Multiplied(invTranslate);
        BRepBuilderAPI_Copy copier(m_compensationSolidMm);
        TopoDS_Shape localShape = copier.Shape();
        if (!localShape.IsNull()) {
            BRepBuilderAPI_Transform xform(localShape, toLocal, Standard_True);
            localShape = xform.Shape();
            if (!localShape.IsNull()) {
                part.localBox = localAabbFromShapeMm(localShape);
                m_secondPassSupportSizingBox = localAabbFromShapeBottomSectionMm(localShape);
                return part;
            }
        }
        m_secondPassLocalBoxFailed = true;
        m_secondPassLocalBoxFailNote = "second-pass-local-box-failed;not-first-pass-localbox-fallback";
        part.localBox = {{0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}};
        m_secondPassSupportSizingBox = part.localBox;
        return part;
    }
    const std::vector<export_::StlTriangle> tris = makeCompensationLoftTriangles();
    const layout::WorldAabbMm localAabb = export_::aabbOfTriangles(tris);
    part.localBox = layout::LocalAabbMm{{localAabb.min.x, localAabb.min.y, localAabb.min.z},
                                        {localAabb.max.x, localAabb.max.y, localAabb.max.z}};
    m_secondPassSupportSizingBox = part.localBox;
    return part;
}

std::string MainDataFlow::mapSecondPassGateMarkers(bool layoutOk, bool supportOk,
                                                   EnvelopeVerdict layoutVerdict,
                                                   EnvelopeVerdict supportVerdict,
                                                   const std::string& supportMessage) {
    std::ostringstream note;
    if (layoutOk && supportOk) {
        note << "second-pass-envelope-ok";
        return note.str();
    }
    if (!layoutOk) {
        if (layoutVerdict == EnvelopeVerdict::RejectZTopFull ||
            layoutVerdict == EnvelopeVerdict::RejectExceedsZ) {
            note << "second-pass-z-top-full";
        } else {
            note << "second-pass-envelope-overflow";
        }
    }
    if (!supportOk) {
        if (!note.str().empty()) {
            note << ";";
        }
        if (supportMessage.find("second-pass-obvious-interference") != std::string::npos ||
            supportMessage.find("明显交叉") != std::string::npos ||
            supportMessage.find("进入已摆放形体内部") != std::string::npos ||
            supportMessage.find("支撑世界包围盒交叉") != std::string::npos) {
            note << "second-pass-obvious-interference";
        } else if (supportVerdict == EnvelopeVerdict::RejectZTopFull ||
                   supportVerdict == EnvelopeVerdict::RejectExceedsZ) {
            note << "second-pass-z-top-full";
        } else if (supportVerdict != EnvelopeVerdict::Accept) {
            note << "second-pass-envelope-overflow";
        } else {
            note << "second-pass-obvious-interference";
        }
    }
    return note.str();
}

bool MainDataFlow::autoResolveMidProcessDirectoryIfEmpty(std::string& failWhy) {
    // 方案 L：显式非空优先，不得被自动解析覆盖。
    if (!m_midProcessDirectory.empty()) {
        return true;
    }
    m_midProcessDirectoryAutoResolved = false;
    if (m_forceMidBrepAutoResolveFail) {
        failWhy = "mid-brep-process-dir-auto-resolve-failed";
        return false;
    }

    const std::string pathKey = normalizeSourcePathKey(m_sourcePath);
    std::string idTail;
    if (!m_sourceChecksum.empty()) {
        idTail = m_sourceChecksum;
    } else if (!m_partId.empty() || !m_sourceFormat.empty()) {
        idTail = m_partId + "+" + m_sourceFormat;
    }
    if (pathKey.empty() && idTail.empty()) {
        // 身份无法导出稳定安全路径段：失败闭合，不得拼空段或固定通配名。
        failWhy = "mid-brep-process-dir-auto-resolve-failed";
        return false;
    }

    std::ostringstream material;
    material << pathKey << '|' << idTail;
    const std::string identity = midBrepProcessIdentitySegment(material.str());
    if (identity.empty()) {
        failWhy = "mid-brep-process-dir-auto-resolve-failed";
        return false;
    }

    std::filesystem::path resolved;
    try {
        resolved = std::filesystem::temp_directory_path() / "StepLens" / "mid-brep-process" / identity;
    } catch (const std::filesystem::filesystem_error&) {
        failWhy = "mid-brep-process-dir-auto-resolve-failed";
        return false;
    }

    if (!m_sourcePath.empty() && sameFilesystemPath(resolved, m_sourcePath)) {
        failWhy = "mid-brep-process-dir-auto-resolve-failed";
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(resolved, ec);
    if (ec || !std::filesystem::is_directory(resolved)) {
        failWhy = "mid-brep-process-dir-auto-resolve-failed";
        return false;
    }
    if (!probeDirectoryWritable(resolved)) {
        failWhy = "mid-brep-process-dir-auto-resolve-failed";
        return false;
    }

    m_midProcessDirectory = std::move(resolved);
    m_midProcessDirectoryAutoResolved = true;
    return true;
}

bool MainDataFlow::persistAndReloadMidCompensationBrep() {
    // 方案 K：过程中间 BREP（BRepTools/.brep）≠ 上机 BREP；不得静默退回仅内存 Solid。
    // 方案 L：空过程目录时先自动解析合法目录，再完整走 K。
    m_midBrepReloaded = false;
    m_compensationSolidMemoryCopyMm.Nullify();

    auto failClosed = [this](const std::string& why) {
        std::ostringstream note;
        note << why << ";not-memory-only-second-pass-fallback" << ";process-mid-brep-not-machine-ready"
             << ";not-LOCK-ARCH-1-or-3-unconditional-close";
        if (m_deform.realMeshTwoPassMin()) {
            note << ";real-mesh-two-pass-min";
        } else {
            note << ";not-real-mesh-two-pass";
        }
        record(FlowStage::MidCompensationBrep, false, note.str());
        m_compensationSolidMm.Nullify();
        m_midBrepReloaded = false;
        m_mayExport = false;
        return false;
    };

    if (!m_openedSource) {
        return failClosed("mid-brep-opened-only");
    }
    if (m_compensationSolidMm.IsNull()) {
        return failClosed("mid-brep-compensation-solid-missing");
    }

    // Solid 非空之后、拼中段路径之前：空目录自动解析（显式非空不覆盖）。
    {
        std::string resolveWhy;
        if (!autoResolveMidProcessDirectoryIfEmpty(resolveWhy)) {
            return failClosed(resolveWhy.empty() ? "mid-brep-process-dir-auto-resolve-failed" : resolveWhy);
        }
    }
    if (m_midProcessDirectory.empty()) {
        // 自动解析后仍无合法目录：并入 auto-resolve-failed（不再单独用 mid-brep-process-dir-missing）。
        return failClosed("mid-brep-process-dir-auto-resolve-failed");
    }

    // 同 identity 并发互斥：写出/重载期间独占锁；抢不到则失败闭合。
    MidBrepProcessDirLock processDirLock;
    if (m_midProcessDirectoryAutoResolved) {
        processDirLock = tryAcquireMidBrepProcessDirLock(m_midProcessDirectory);
        if (!processDirLock.ok()) {
            return failClosed("mid-brep-process-dir-auto-resolve-failed");
        }
    }

    std::filesystem::path partPath = m_midProcessDirectory / "mid-part-process.brep";
    std::filesystem::path compPath = m_midProcessDirectory / "mid-compensation-solid.brep";
    if (m_forceMidBrepSameRolePaths) {
        partPath = compPath;
    }
    if (m_forceMidBrepWriteOriginalPath) {
        if (m_sourcePath.empty()) {
            return failClosed("mid-brep-original-path-missing");
        }
        compPath = m_sourcePath;
    }

    if (sameFilesystemPath(partPath, compPath)) {
        return failClosed("mid-brep-same-role-path-reject");
    }
    if (!m_sourcePath.empty() &&
        (sameFilesystemPath(partPath, m_sourcePath) || sameFilesystemPath(compPath, m_sourcePath))) {
        return failClosed("mid-brep-target-is-original-path");
    }

    if (m_forceMidBrepWriteFail) {
        return failClosed("mid-brep-write-forced-fail");
    }

    // 零件角色过程件：已摆放打开件拷贝（路径必须与补偿驱动不同）。
    if (m_placedShapeMm.IsNull()) {
        return failClosed("mid-brep-part-process-shape-missing");
    }
    if (!writeShapeAsBrepFile(m_placedShapeMm, partPath)) {
        return failClosed("mid-brep-part-process-write-failed");
    }
    if (!writeShapeAsBrepFile(m_compensationSolidMm, compPath)) {
        return failClosed("mid-brep-compensation-write-failed");
    }
    if (!std::filesystem::is_regular_file(partPath) || !std::filesystem::is_regular_file(compPath)) {
        return failClosed("mid-brep-file-missing-after-write");
    }

    // 对照拷贝仅测例用；第二遍驱动必须来自重载。
    m_compensationSolidMemoryCopyMm = m_compensationSolidMm;

    if (m_forceMidBrepCorruptBeforeReload) {
        std::ofstream corrupt(compPath, std::ios::binary | std::ios::trunc);
        if (!corrupt) {
            return failClosed("mid-brep-corrupt-inject-failed");
        }
        corrupt << "not-a-brep-corrupt-for-test\n";
        corrupt.close();
    }

    if (m_forceMidBrepReloadFail) {
        return failClosed("mid-brep-reload-forced-fail");
    }

    TopoDS_Shape reloaded;
    if (!readShapeFromBrepFile(compPath, reloaded)) {
        return failClosed("mid-brep-reload-failed-or-empty");
    }
    if (m_forceMidBrepReloadNonSolid || !shapeIsSolid(reloaded)) {
        return failClosed("mid-brep-reloaded-not-solid");
    }

    m_compensationSolidMm = reloaded;
    m_midBrepReloaded = true;

    std::ostringstream note;
    note << "mid-brep-reloaded-compensation" << ";process-mid-brep-not-machine-ready"
         << ";mid-part-process.brep" << ";mid-compensation-solid.brep" << ";not-memory-only-second-pass"
         << ";not-LOCK-ARCH-1-or-3-unconditional-close" << ";not-calibrated";
    if (m_deform.realMeshTwoPassMin()) {
        note << ";real-mesh-two-pass-min";
    } else {
        note << ";not-real-mesh-two-pass";
    }
    if (m_midProcessDirectoryAutoResolved) {
        note << ";mid-brep-process-dir-auto-resolved";
    }
    record(FlowStage::MidCompensationBrep, true, note.str());
    return true;
}

bool MainDataFlow::runSecondPassChecks(bool regenerateSupports) {
    if (regenerateSupports) {
        m_layout2.clear();
        m_support2.clear();
    }
    const layout::PlacedPart secondFull = makeSecondPassPart();
    if (m_secondPassLocalBoxFailed) {
        std::ostringstream note;
        note << "layout=fail; support=fail; " << m_secondPassLocalBoxFailNote
             << "; editable-adjust-available;not-full-auto-regen";
        if (m_openedSource) {
            note << "; not-real-compensation-mesh-support";
        }
        record(FlowStage::SecondLayoutSupportCheck, false, note.str());
        m_secondPassOk = false;
        m_compensationSolidContact = false;
        return false;
    }

    m_layout2.clear();
    m_layout2.placePart(secondFull);
    const auto layoutCheck = m_layout2.check();

    // 另用补偿 Solid 完整世界 AABB 对照缸体（不得只靠近底缩盒过闸）。
    EnvelopeVerdict solidEnvelope = EnvelopeVerdict::Accept;
    if (m_openedSource && !m_compensationSolidMm.IsNull()) {
        Bnd_Box solidBox;
        BRepBndLib::Add(m_compensationSolidMm, solidBox);
        solidBox.SetGap(0.0);
        if (!solidBox.IsVoid()) {
            const layout::WorldAabbMm solidWorld{
                {solidBox.CornerMin().X(), solidBox.CornerMin().Y(), solidBox.CornerMin().Z()},
                {solidBox.CornerMax().X(), solidBox.CornerMax().Y(), solidBox.CornerMax().Z()}};
            solidEnvelope =
                checkConservativeAabbExtentsMm(solidWorld.sizeX(), solidWorld.sizeY(), solidWorld.sizeZ());
            if (solidEnvelope == EnvelopeVerdict::Accept) {
                if (solidWorld.min.x < 0.0 || solidWorld.min.y < 0.0 || solidWorld.min.z < 0.0 ||
                    solidWorld.max.x > BuildEnvelopeMm::kWidthX ||
                    solidWorld.max.y > BuildEnvelopeMm::kDepthY) {
                    solidEnvelope = EnvelopeVerdict::RejectExceedsXY;
                } else if (solidWorld.max.z > BuildEnvelopeMm::kHeightZ) {
                    solidEnvelope = EnvelopeVerdict::RejectExceedsZ;
                } else if (solidWorld.max.z == BuildEnvelopeMm::kHeightZ) {
                    solidEnvelope = EnvelopeVerdict::RejectZTopFull;
                }
            }
        }
    }

    bool compensationSolidReady = false;
    if (m_openedSource) {
        if (m_compensationSolidMm.IsNull()) {
            std::ostringstream note;
            note << "layout=fail; support=fail; compensation-solid-missing;非 loft "
                    "回退;not-loft-prism-fallback;"
                    "not-aabb-fallback;not-real-compensation-mesh-support;"
                    "editable-adjust-available;not-full-auto-regen";
            record(FlowStage::SecondLayoutSupportCheck, false, note.str());
            m_secondPassOk = false;
            m_compensationSolidContact = false;
            return false;
        }
        BRepBuilderAPI_Copy copier(m_compensationSolidMm);
        const TopoDS_Shape placedSolid = copier.Shape();
        if (placedSolid.IsNull()) {
            std::ostringstream note;
            note << "layout=fail; support=fail; compensation-solid-copy-failed;非 loft "
                    "回退;not-loft-prism-fallback;"
                    "not-aabb-fallback;not-real-compensation-mesh-support;"
                    "editable-adjust-available;not-full-auto-regen";
            record(FlowStage::SecondLayoutSupportCheck, false, note.str());
            m_secondPassOk = false;
            m_compensationSolidContact = false;
            return false;
        }
        if (regenerateSupports) {
            // 方案 Q：足迹来自补偿网格；夹具用完整实体盒钳制（不再用近底缩盒 40% 规则棱柱）。
            // 方案 T：不得因第一遍位姿 translation.z<=0 且补偿实体世界底面<=0 而跳过调用；
            // 贴板悬垂仍走 generateFromCompensationMesh（近底/贴底面簇不算悬垂，真正悬垂簇保留）。
            // 包络因 solidWorld.min.z<0 拒绝的情况不关闭、不写成已贯通。
            m_support2.setFixturePart(secondFull);
            m_support2.setPlacedFixtureShapeMm(placedSolid);
            m_support2.setLoftBodyContact(false);
            (void)m_support2.generateFromCompensationMesh();
        } else {
            m_support2.setFixturePart(secondFull);
            m_support2.setPlacedFixtureShapeMm(placedSolid);
            m_support2.setLoftBodyContact(false);
        }
        compensationSolidReady = true;
        m_compensationSolidContact = true;
    } else {
        m_compensationSolidContact = false;
        if (regenerateSupports) {
            m_support2.setFixturePart(secondFull);
            m_support2.clearPlacedFixtureShapeMm();
            if (!(secondFull.pose.translation.z > 0.0) &&
                secondFull.localBox.min.z + secondFull.pose.translation.z <= 0.0) {
            } else {
                (void)m_support2.generateEditableSupports();
            }
        } else {
            m_support2.setFixturePart(secondFull);
        }
    }

    if (regenerateSupports && m_forceSecondInterference && m_support2.supportCount() > 0) {
        const std::string id = m_support2.supports().front().id;
        layout::RigidPoseMm pose = m_support2.supports().front().pose;
        (void)m_support2.setGeometry(id, layout::makeBoxFromOrigin(16.0, 4.0, m_partTz + 20.0), pose);
    }

    const auto supportCheck = m_support2.check();
    const bool layoutOk = layoutCheck.mayExport() && solidEnvelope == EnvelopeVerdict::Accept;
    const bool supportOk = supportCheck.mayExport();
    const bool ok = layoutOk && supportOk;

    EnvelopeVerdict layoutVerdict = layoutCheck.envelopeVerdict;
    if (layoutCheck.mayExport() && solidEnvelope != EnvelopeVerdict::Accept) {
        layoutVerdict = solidEnvelope;
    }

    std::ostringstream note;
    note << "layout=" << (layoutOk ? "pass" : "fail") << "; support=" << (supportOk ? "pass" : "fail")
         << "; editable-adjust-available;not-full-auto-regen";
    if (compensationSolidReady) {
        const std::string gate = mapSecondPassGateMarkers(layoutOk, supportOk, layoutVerdict,
                                                          supportCheck.envelopeVerdict, supportCheck.message);
        if (!gate.empty()) {
            note << "; " << gate;
        }
        note << "; compensation-solid-contact;not-loft-body-contact";
        if (ok && m_support2.lastGenerateMeshDriven()) {
            note << "; real-compensation-mesh-support-min;compensation-solid-mesh-driven"
                    ";not-calibrated;not-compensation-effect"
                    ";not-LOCK-ARCH-1-or-3-unconditional-close;not-machine-ready";
        } else {
            // 网格失败、回退未发生、或校核未过：不得写正向标记。
            note << "; not-real-compensation-mesh-support";
            if (m_support2.lastGenerateMeshFailed()) {
                note << "; compensation-mesh-generate-failed";
            }
        }
        if (m_midBrepReloaded) {
            note << "; mid-brep-reloaded-compensation";
        }
    } else if (!ok) {
        // 合成失败路径：可含可检索闸门字样，但不得冒充 opened 加固成功 second-pass-envelope-ok。
        if (!layoutOk && (layoutVerdict == EnvelopeVerdict::RejectZTopFull ||
                          layoutVerdict == EnvelopeVerdict::RejectExceedsZ)) {
            note << "; second-pass-z-top-full";
        } else if (!layoutOk) {
            note << "; second-pass-envelope-overflow";
        }
        if (!supportOk && supportCheck.message.find("明显交叉") != std::string::npos) {
            note << "; second-pass-obvious-interference";
        }
    }
    if (!supportOk) {
        note << "; support-detail=" << supportCheck.message;
        note << "; support-count=" << m_support2.supportCount();
        if (m_support2.lastGenerateRejectedNonPlanarBottom()) {
            note << "; non-planar-bottom";
        }
        // StepLens-1205-108 临时：第二遍支撑校核失败时打印未抑制支撑最近点诊断；不改变判定。
        if (compensationSolidReady && !m_compensationSolidMm.IsNull()) {
            support::dumpSupportNearestPointDiag("second-pass-support-fail", m_compensationSolidMm,
                                                 m_support2.supports());
        }
    }
    record(FlowStage::SecondLayoutSupportCheck, ok, note.str());
    m_secondPassOk = ok;
    return ok;
}

void MainDataFlow::prepareTaskPackRoles() {
    m_pack.clear();
    const layout::PlacedPart second = makeSecondPassPart();
    // opened：取反 Solid 已在板系 → part 用板系三角；compensation 逆变换到局部系。
    std::vector<export_::StlTriangle> worldTris;
    std::vector<export_::StlTriangle> localTris;
    if (m_openedSource && !m_compensationSolidMm.IsNull()) {
        worldTris = trianglesFromSolidMm(m_compensationSolidMm);
        const double c = std::cos(second.pose.yawRadians);
        const double s = std::sin(second.pose.yawRadians);
        localTris.reserve(worldTris.size());
        for (const auto& t : worldTris) {
            export_::StlTriangle out{};
            const auto inv = [&](const export_::StlVec3Mm& w) -> export_::StlVec3Mm {
                const double dx = w.x - second.pose.translation.x;
                const double dy = w.y - second.pose.translation.y;
                return {c * dx + s * dy, -s * dx + c * dy, w.z - second.pose.translation.z};
            };
            out.a = inv(t.a);
            out.b = inv(t.b);
            out.c = inv(t.c);
            localTris.push_back(out);
        }
    } else {
        localTris = makeCompensationLoftTriangles();
        worldTris = export_::transformTrianglesByYawPose(localTris, second.pose);
    }
    // 包络用补偿 Solid 的 B-Rep AABB（与第二遍同源驱动一致）；三角 STL 仅几何交换。
    // 避免过程中间 BREP 往返后 IncrementalMesh 外包膨胀误触支撑体干涉闸。
    layout::WorldAabbMm partWorld = export_::aabbOfTriangles(worldTris);
    if (m_openedSource && !m_compensationSolidMm.IsNull()) {
        Bnd_Box solidBox;
        BRepBndLib::Add(m_compensationSolidMm, solidBox);
        solidBox.SetGap(0.0);
        if (!solidBox.IsVoid()) {
            partWorld = {{solidBox.CornerMin().X(), solidBox.CornerMin().Y(), solidBox.CornerMin().Z()},
                         {solidBox.CornerMax().X(), solidBox.CornerMax().Y(), solidBox.CornerMax().Z()}};
        }
    }
    const std::vector<std::uint8_t> partStl =
        export_::writeAsciiTriangleMeshStl("part-compensated", worldTris);
    m_pack.setRoleMeshStl(export_::TaskPackRole::PartCompensated, partWorld, partStl);

    if (m_openedSource) {
        // opened：Support 角色跟第二遍未抑制生成结果走，不得 setRoleBox(补偿世界 AABB 柱)。
        std::vector<export_::StlTriangle> supportTris;
        layout::WorldAabbMm supportEnv{{0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}};
        bool firstSup = true;
        for (const support::SupportDefinition& s : m_support2.exportableSupports()) {
            auto tris = trianglesForSupportPrism(s);
            supportTris.insert(supportTris.end(), tris.begin(), tris.end());
            const layout::WorldAabbMm w = support::worldAabbOf(s);
            if (firstSup) {
                supportEnv = w;
                firstSup = false;
            } else {
                supportEnv.min.x = std::min(supportEnv.min.x, w.min.x);
                supportEnv.min.y = std::min(supportEnv.min.y, w.min.y);
                supportEnv.min.z = std::min(supportEnv.min.z, w.min.z);
                supportEnv.max.x = std::max(supportEnv.max.x, w.max.x);
                supportEnv.max.y = std::max(supportEnv.max.y, w.max.y);
                supportEnv.max.z = std::max(supportEnv.max.z, w.max.z);
            }
        }
        const std::vector<std::uint8_t> supportStl =
            export_::writeAsciiTriangleMeshStl("support", supportTris);
        m_pack.setRoleMeshStl(export_::TaskPackRole::Support, supportEnv, supportStl);
        // 逐根支撑 + 补偿实体闭门：不得靠并集 AABB「自底板升起」放行穿入柱。
        m_pack.setSupportSolidInterferenceContext(m_compensationSolidMm, m_support2.exportableSupports());
    } else {
        layout::WorldAabbMm supportWorld = partWorld;
        supportWorld.max.z = partWorld.min.z;
        supportWorld.min.z = 0.0;
        if (!(supportWorld.max.z > supportWorld.min.z)) {
            supportWorld.min.z = 0.0;
            supportWorld.max.z = 1.0;
            supportWorld.min.x = partWorld.min.x;
            supportWorld.max.x = partWorld.max.x;
            supportWorld.min.y = partWorld.min.y;
            supportWorld.max.y = partWorld.max.y;
        }
        // 合成对照：面接触 AABB 整柱 setRoleBox 保留。
        m_pack.setRoleBox(export_::TaskPackRole::Support, supportWorld);
    }

    // 补偿角色：取反点集放样网格（变形局部坐标），不是同外形平移 AABB 占位盒。
    // 包络/干涉检查用成形板系 AABB（与 part-compensated 同源），不得用局部盒与世界盒混比。
    const std::vector<std::uint8_t> compStl = export_::writeAsciiTriangleMeshStl("compensation", localTris);
    m_pack.setRoleMeshStl(export_::TaskPackRole::Compensation, partWorld, compStl);
}

bool MainDataFlow::runSliceAndPack() {
    m_slice.clear();
    m_slicedCompensationSolid = false;
    // D1：opened 已标记但打开件形体为空时，禁止静默退回第二遍世界 AABB 矩形层。
    // 不得借 D1 退回补偿 AABB 冒充成功；失败诚实字样可保留 slice-opens-part-not-compensation。
    if (m_openedSource && m_placedShapeMm.IsNull()) {
        record(FlowStage::SlicePreview, false,
               "opened-without-placed-shape;d1-reject;not-second-pass-aabb-prism;"
               "not-machine-ready-slice;not-real-mesh-two-pass;"
               "not-LOCK-ARCH-1-or-3-unconditional-close;slice-opens-part-not-compensation");
        m_mayExport = false;
        return false;
    }
    if (m_forceSliceEmpty) {
        // 测试夹具：空层（仅合成 AABB 棱柱路径；opened 已在上方闭门）。
        m_slice.addSolidPrism(layout::WorldAabbMm{{10.0, 10.0, 0.0}, {30.0, 20.0, 0.12}});
        m_slice.addSolidPrism(layout::WorldAabbMm{{10.0, 10.0, 0.30}, {30.0, 20.0, 0.42}});
    } else if (m_openedSource) {
        // 方案 J：opened 成功路径切第二遍已持有补偿 Solid，禁止静默退回打开件或 AABB。
        if (m_forceMissingCompensationAtSlice) {
            m_compensationSolidMm.Nullify();
        }
        if (m_compensationSolidMm.IsNull() || m_forceCompensationSliceCopyFail) {
            const char* why = m_compensationSolidMm.IsNull() ? "compensation-solid-missing-at-slice"
                                                             : "compensation-solid-slice-copy-failed";
            std::ostringstream failNote;
            failNote << why
                     << ";slice-fail;not-opened-part-slice-fallback;not-second-pass-aabb-prism;"
                        "not-machine-ready-slice;not-LOCK-ARCH-1-or-3-unconditional-close";
            failNote << (m_deform.realMeshTwoPassMin() ? ";real-mesh-two-pass-min"
                                                       : ";not-real-mesh-two-pass");
            record(FlowStage::SlicePreview, false, failNote.str());
            m_mayExport = false;
            return false;
        }
        BRepBuilderAPI_Copy copier(m_compensationSolidMm);
        const TopoDS_Shape sliced = copier.Shape();
        if (sliced.IsNull()) {
            std::ostringstream failNote;
            failNote << "compensation-solid-slice-copy-failed;slice-fail;not-opened-part-slice-fallback;"
                        "not-second-pass-aabb-prism;not-machine-ready-slice;"
                        "not-LOCK-ARCH-1-or-3-unconditional-close";
            failNote << (m_deform.realMeshTwoPassMin() ? ";real-mesh-two-pass-min"
                                                       : ";not-real-mesh-two-pass");
            record(FlowStage::SlicePreview, false, failNote.str());
            m_mayExport = false;
            return false;
        }
        m_slice.setPlacedShapeMm(sliced);
        m_slice.markSlicingCompensationSolid(true);
        // 方案 U：第二遍未抑制支撑水平截面写入对应层；来源 exportableSupports（已排除 suppressed）。
        // 支撑轮廓与补偿 Solid 截面分开保留，不布尔合并。
        {
            const std::vector<support::SupportDefinition> exportable = m_support2.exportableSupports();
            std::vector<slice::SupportPrismMm> supportPrisms;
            supportPrisms.reserve(exportable.size());
            for (const support::SupportDefinition& s : exportable) {
                supportPrisms.push_back(slice::SupportPrismMm{s.localBox, s.pose});
            }
            m_slice.setSupportPrisms(std::move(supportPrisms));
        }
    } else {
        // 合成夹具（m_openedSource==false）：第二遍世界 AABB 矩形层对照。
        const layout::PlacedPart second = makeSecondPassPart();
        const layout::WorldAabbMm world = layout::worldAabbFromLocalYaw(second.localBox, second.pose);
        m_slice.addSolidPrism(world);
    }
    m_slice.rebuildLayers();
    const auto sliceCheck = m_slice.check();
    if (m_openedSource && m_slice.slicingCompensationSolid() && !sliceCheck.mayExport()) {
        // 截面不能形成可导出预览：失败闭门，禁止退回打开件「切出层来就算过」。
        std::ostringstream failNote;
        failNote << sliceCheck.message
                 << ";compensation-solid-slice-not-exportable;not-opened-part-slice-fallback;"
                    "not-second-pass-aabb-prism;not-machine-ready-slice;"
                    "not-LOCK-ARCH-1-or-3-unconditional-close";
        failNote << (m_deform.realMeshTwoPassMin() ? ";real-mesh-two-pass-min" : ";not-real-mesh-two-pass");
        record(FlowStage::SlicePreview, false, failNote.str());
        m_mayExport = false;
        return false;
    }
    {
        std::ostringstream note;
        note << sliceCheck.message << "; layer_thickness_mm=" << ProcessWindowRecord::layerThicknessMm()
             << "; layer_merge=none; not-machine-ready-slice; not-CLI; not-SLC; not-MakeStar-executable"
             << "; not-LOCK-ARCH-1-or-3-unconditional-close";
        note << (m_deform.realMeshTwoPassMin() ? "; real-mesh-two-pass-min" : "; not-real-mesh-two-pass");
        if (m_slice.slicingCompensationSolid()) {
            note << "; slice-compensation-solid" << "; source=compensation-solid-horizontal-section"
                 << "; already-placed-compensation-solid";
            if (!m_slice.supportPrisms().empty()) {
                note << "; second-pass-unsuppressed-support-sections=" << m_slice.supportPrisms().size()
                     << "; support-roles-separate";
            } else {
                note << "; no-unsuppressed-second-pass-support-contours";
            }
            if (m_midBrepReloaded) {
                note << "; mid-brep-reloaded-compensation";
            }
            m_slicedCompensationSolid = sliceCheck.mayExport();
        } else if (m_slice.hasPlacedShapeMm()) {
            // 不应再作为 opened 成功主路径；保留字样仅供非工作流单元对照。
            note << "; slice-opens-part-not-compensation" << "; source=opened-brep-horizontal-section";
        } else {
            note << "; source=synthetic-or-second-pass-aabb-prism" << "; not-opened-compensation-solid-slice";
        }
        record(FlowStage::SlicePreview, sliceCheck.mayExport(), note.str());
    }
    if (!sliceCheck.mayExport()) {
        m_mayExport = false;
        return false;
    }

    prepareTaskPackRoles();
    const auto packCheck = m_pack.check();
    record(FlowStage::TaskPackReady, packCheck.mayExport(), packCheck.message);
    m_mayExport = packCheck.mayExport();
    return m_mayExport;
}

bool MainDataFlow::runMainPath() {
    m_records.clear();
    m_releaseWasSeparate = false;
    m_uniformScaleInDelivery = false;
    m_mayExport = false;
    m_secondPassOk = false;
    m_midBrepReloaded = false;
    m_compensationSolidMemoryCopyMm.Nullify();

    // 1) 第一遍定向/排版
    m_layout1.clear();
    const layout::PlacedPart first = makeFirstPassPart();
    m_layout1.placePart(first);
    const auto layout1 = m_layout1.check();
    {
        const layout::WorldAabbMm world = layout::worldAabbFromLocalYaw(first.localBox, first.pose);
        std::ostringstream note;
        note << layout1.message << "; part_id=" << first.id
             << "; opened_aabb_source=" << (m_openedSource ? 1 : 0) << "; world_min=(" << world.min.x << ","
             << world.min.y << "," << world.min.z << "); world_max=(" << world.max.x << "," << world.max.y
             << "," << world.max.z << ")";
        if (!m_rotationLimitNote.empty()) {
            note << "; " << m_rotationLimitNote;
        }
        record(FlowStage::FirstLayout, layout1.mayExport(), note.str());
    }
    if (!layout1.mayExport()) {
        return false;
    }

    // 2) 第一遍自动支撑
    m_support1.clear();
    if (m_openedSource && m_placedShapeMm.IsNull()) {
        // opened 无形体：禁止静默退回 AABB 棱柱（与 D1 切片闭门并列）。
        record(FlowStage::FirstSupport, false,
               "opened-without-placed-shape;support-reject;not-world-aabb-prism;"
               "not-real-mesh-two-pass;not-LOCK-ARCH-1-or-3-unconditional-close");
        return false;
    }
    m_support1.setFixturePart(first);
    if (m_openedSource) {
        m_support1.setPlacedFixtureShapeMm(m_placedShapeMm);
    } else {
        m_support1.clearPlacedFixtureShapeMm();
    }
    (void)m_support1.generateEditableSupports();
    const auto support1 = m_support1.check();
    {
        std::ostringstream note;
        note << support1.message;
        if (m_openedSource) {
            note << "; placed-shape-face-contact;not-world-aabb-bottom-rectangle";
            if (support1.mayExport() && m_support1.lastGenerateFirstPassMeshDriven()) {
                note << "; real-first-pass-mesh-support-min;opened-placed-shape-mesh-driven"
                        ";not-calibrated;not-compensation-effect"
                        ";not-LOCK-ARCH-1-or-3-unconditional-close;not-machine-ready";
            } else {
                note << "; not-real-first-pass-mesh-support";
            }
        } else {
            note << "; synthetic-world-aabb-prism";
        }
        record(FlowStage::FirstSupport, support1.mayExport(), note.str());
    }
    if (!support1.mayExport()) {
        return false;
    }

    // 3) 建造态：等效残应变 + 按层静力
    m_deform.setTrialInherentStrain(deform::InherentStrain{-2.0e-3, -2.0e-3, -1.0e-3});
    if (m_openedSource) {
        // opened 交付：已摆放工艺拷贝 → 截面感知按层静力；不得静默退 AABB 尺寸悬臂。
        if (m_placedShapeMm.IsNull()) {
            record(FlowStage::DeformBuild, false,
                   "shape-deform-reject;not-aabb-size-fallback;opened-without-placed-shape;"
                   "not-calibrated;not-fem");
            return false;
        }
        if (!m_deform.configureFromPlacedShapeMm(m_placedShapeMm, 10, 9)) {
            std::ostringstream note;
            note << m_deform.lastConfigRejectReason() << ";not-calibrated;not-fem";
            if (note.str().find("not-aabb-size-fallback") == std::string::npos) {
                note << ";not-aabb-size-fallback";
            }
            record(FlowStage::DeformBuild, false, note.str());
            return false;
        }
    } else {
        m_deform.configureCantileverFixture(m_partSx, m_partSy, m_partSz, 10, 9);
    }
    const auto build = m_deform.runBuildState();
    const bool buildOk = build.phase == deform::SolvePhase::Build;
    {
        std::ostringstream note;
        note << "build-state;not-release;not-calibrated";
        if (m_deform.shapeAwareConfigured()) {
            note << ";shape-aware-layer-static;not-aabb-size-only;not-fem";
            if (m_deform.realMeshTwoPassMin()) {
                note << ";real-mesh-two-pass-min;same-topology-two-pass;mesh-dof-driven";
            } else if (m_deform.meshDofBuildSolved()) {
                // 建造态网格自由度已解出，释放步尚未完成：不写正向 two-pass，也不写否定以免污染成功迹。
                note << ";mesh-dof-driven;same-topology-build";
            } else {
                note << ";not-real-mesh-two-pass";
            }
        } else {
            note << ";synthetic-cantilever-rect-size;not-real-mesh-two-pass";
        }
        record(FlowStage::DeformBuild, buildOk, note.str());
    }
    if (!buildOk) {
        return false;
    }

    // 4) 单独释放步（与建造态分相位；网格成功时同一拓扑第二遍）
    const auto release = m_deform.runReleaseStep();
    m_releaseWasSeparate = true;
    const bool releaseOk = release.phase == deform::SolvePhase::Released && release.phase != build.phase;
    {
        std::ostringstream note;
        note << "separate-release-step;not-build-state-displacement";
        if (m_deform.realMeshTwoPassMin()) {
            note << ";real-mesh-two-pass-min;same-topology-two-pass;mesh-dof-driven";
        } else {
            note << ";not-real-mesh-two-pass";
        }
        record(FlowStage::DeformRelease, releaseOk, note.str());
    }
    if (!releaseOk) {
        return false;
    }

    // 对照：均匀三轴缩放可计算，但不进入主路径交付。
    (void)m_deform.uniformTriaxialScaleBaseline(1.001);
    m_uniformScaleInDelivery = false;

    // 5) 补偿：opened → 分层截面取反 Solid；合成 → 探针取反 + loft 对照。
    m_compensationSolidMm.Nullify();
    m_compensationSolidContact = false;
    if (m_openedSource) {
        std::string solidFail;
        m_compensationSolidMm = m_deform.makeCompensationSolidFromRelease(&solidFail);
        const bool compOk = !m_compensationSolidMm.IsNull();
        std::ostringstream note;
        if (compOk) {
            note << "surface-inverse-solid;not-loft-prism-fallback;not-fem;not-calibrated;"
                    "not-compensation-effect;not-LOCK-ARCH-1-or-3-unconditional-close;"
                    "invert-release-displacement;not-uniform-scale-delivery";
            if (m_deform.realMeshTwoPassMin()) {
                note << ";real-mesh-two-pass-min;same-topology-two-pass";
            } else {
                note << ";not-real-mesh-two-pass";
            }
        } else {
            note << solidFail;
            if (note.str().find("not-loft-prism-fallback") == std::string::npos) {
                note << ";not-loft-prism-fallback";
            }
            if (note.str().find("非 loft 回退") == std::string::npos) {
                note << ";非 loft 回退";
            }
            note << ";not-calibrated;not-fem";
        }
        record(FlowStage::CompensationInvert, compOk, note.str());
        if (!compOk) {
            return false;
        }
        // 方案 K：过程中间 BREP 另存并重载；E/J/PACK 必须以重载体为驱动（非上机 BREP）。
        if (!persistAndReloadMidCompensationBrep()) {
            m_mayExport = false;
            return false;
        }
    } else {
        const auto compensation = m_deform.makeCompensationFromRelease();
        const bool compOk = !compensation.points.empty();
        record(FlowStage::CompensationInvert, compOk,
               "invert-release-displacement;not-uniform-scale-delivery;compensation-centerline-loft");
        if (!compOk) {
            return false;
        }
        // 合成路径：不得出现 opened 中段重载成功标记。
        m_midBrepReloaded = false;
        m_compensationSolidMemoryCopyMm.Nullify();
    }

    // 6) 第二遍排版与支撑校核
    if (!runSecondPassChecks()) {
        m_mayExport = false;
        return false;
    }

    // 7–8) 切片 + 任务包准备
    return runSliceAndPack();
}

bool MainDataFlow::secondPassSuppress(const std::string& id) {
    if (!m_support2.suppress(id)) {
        return false;
    }
    m_secondPassProgrammaticEdit = true;
    return true;
}

bool MainDataFlow::secondPassUnsuppress(const std::string& id) {
    if (!m_support2.unsuppress(id)) {
        return false;
    }
    m_secondPassProgrammaticEdit = true;
    return true;
}

bool MainDataFlow::secondPassAdjust(const std::string& id, double offsetXMm, double offsetYMm,
                                    double sectionXMm, double sectionYMm) {
    if (!m_support2.adjust(id, offsetXMm, offsetYMm, sectionXMm, sectionYMm)) {
        return false;
    }
    m_secondPassProgrammaticEdit = true;
    return true;
}

bool MainDataFlow::secondPassSetGeometry(const std::string& id, layout::LocalAabbMm box,
                                         layout::RigidPoseMm pose) {
    if (!m_support2.setGeometry(id, std::move(box), pose)) {
        return false;
    }
    m_secondPassProgrammaticEdit = true;
    return true;
}

bool MainDataFlow::applySecondPassEditableAdjust() {
    // 须先经 SupportPlan API 可编程调整；仅清测试注入不算已调整。非全自动重生成、非 GUI。
    if (!m_secondPassProgrammaticEdit) {
        record(FlowStage::SecondEditableAdjust, false,
               "editable-adjust-rejected;not-test-hook-clear-only;editable-adjust-available;"
               "not-full-auto-regen;not-gui");
        return false;
    }
    m_forceSecondEnvelopeFail = false;
    m_forceSecondInterference = false;
    m_forceSecondLocalBoxFail = false;
    m_secondPassProgrammaticEdit = false;
    const bool ok = runSecondPassChecks(/*regenerateSupports=*/false);
    record(FlowStage::SecondEditableAdjust, ok,
           "programmable-editable-adjust;support-plan-api-edit;not-full-auto-regen;not-gui;"
           "editable-adjust-available");
    if (!ok) {
        m_mayExport = false;
    }
    return ok;
}

bool MainDataFlow::continueAfterSecondPassOk() {
    if (!m_secondPassOk) {
        m_mayExport = false;
        return false;
    }
    return runSliceAndPack();
}

std::string MainDataFlow::serializeTrace() const {
    std::ostringstream out;
    out << "steplens-slm-workflow-v1\n";
    out << "status=unverified;not-machine-ready;not-build-package;not-FAR;not-CLI;not-SLC;"
           "not-MakeStar-executable;not-LOCK-ARCH-1-or-3-unconditional-close;";
    if (m_deform.realMeshTwoPassMin()) {
        out << "real-mesh-two-pass-min\n";
    } else {
        out << "not-real-mesh-two-pass\n";
    }
    out << "note=WP-INT-orchestration-only;calls-published-APIs;not-calibrated;"
           "not-compensation-effect;uniform-scale-contrast-only-not-delivery;"
           "not-LOCK-ARCH-1-or-3-unconditional-close;"
           "support-opened-face-contact";
    if (m_deform.realMeshTwoPassMin()) {
        out << ";real-mesh-two-pass-min;same-topology-two-pass;not-external-fem";
    } else {
        out << ";not-real-mesh-two-pass";
    }
    if (m_slicedCompensationSolid) {
        out << ";slice-compensation-solid;already-placed-compensation-solid";
    } else if (m_openedSource) {
        // opened 未成功切补偿时保留拒切/失败诚实字样，不得当作成功主标签。
        out << ";slice-opens-part-not-compensation";
    } else {
        out << ";not-opened-compensation-solid-slice";
    }
    if (!m_compensationSolidMm.IsNull()) {
        out << ";surface-inverse-solid;not-loft-prism-fallback;not-fem;not-calibrated";
    } else {
        out << ";compensation-centerline-loft";
    }
    if (m_deform.shapeAwareConfigured()) {
        out << ";shape-aware-layer-static;not-aabb-size-only;not-fem;not-calibrated";
    } else {
        out << ";solver-cantilever-rect-along-x";
    }
    if (m_compensationSolidContact && m_support2.hasPlacedFixtureShapeMm() && !m_support2.loftBodyContact()) {
        out << ";compensation-solid-contact;not-loft-body-contact";
        if (m_secondPassOk && m_support2.lastGenerateMeshDriven()) {
            out << ";real-compensation-mesh-support-min;compensation-solid-mesh-driven"
                   ";not-calibrated;not-compensation-effect"
                   ";not-LOCK-ARCH-1-or-3-unconditional-close;not-machine-ready";
        } else {
            out << ";not-real-compensation-mesh-support";
        }
    } else if (m_support2.loftBodyContact() && m_support2.hasPlacedFixtureShapeMm()) {
        out << ";loft-body-contact;not-real-compensation-mesh-support;"
               "contact-loft-outline-not-loft-world-aabb";
    }
    out << "\n";
    out << "opened_aabb_source=" << (m_openedSource ? 1 : 0) << "\n";
    out << "opened_shape_source=" << (openedShapeConfigured() ? 1 : 0) << "\n";
    out << "mid_brep_reloaded_compensation=" << (m_midBrepReloaded ? 1 : 0) << "\n";
    out << "first_pass_part_id=" << m_partId << "\n";
    out << "release_separate=" << (m_releaseWasSeparate ? 1 : 0) << "\n";
    out << "uniform_scale_in_delivery=" << (m_uniformScaleInDelivery ? 1 : 0) << "\n";
    out << "may_export=" << (m_mayExport ? 1 : 0) << "\n";
    out << "layer_thickness_mm=" << ProcessWindowRecord::layerThicknessMm() << "\n";
    out << "device=" << ProcessWindowRecord::device() << "\n";
    out << "material=" << ProcessWindowRecord::material() << "\n";
    out << "steps=" << m_records.size() << "\n";
    for (const FlowStepRecord& r : m_records) {
        out << "step stage=" << stageName(r.stage) << " ok=" << (r.ok ? 1 : 0) << " note=" << r.note << "\n";
    }
    return out.str();
}

std::vector<std::uint8_t> MainDataFlow::serializeFirstPassSourceSummary() const {
    const layout::PlacedPart first = makeFirstPassPart();
    const layout::WorldAabbMm world = layout::worldAabbFromLocalYaw(first.localBox, first.pose);
    std::ostringstream out;
    out << "steplens-slm-first-pass-source-v1\n";
    out << "status=unverified;not-machine-ready;not-build-package;not-real-mesh-two-pass;"
           "not-LOCK-ARCH-1-or-3-unconditional-close;slice-opens-part-not-compensation\n";
    out << "opened_aabb_source=" << (m_openedSource ? 1 : 0) << "\n";
    out << "opened_shape_source=" << (openedShapeConfigured() ? 1 : 0) << "\n";
    out << "part_id=" << first.id << "\n";
    out << "open_format=" << m_sourceFormat << "\n";
    {
        const std::u8string utf8 = m_sourcePath.u8string();
        out << "source_path=" << std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size()) << "\n";
    }
    out << "checksum=" << m_sourceChecksum << "\n";
    out << "local_aabb_mm_min=(" << first.localBox.min.x << "," << first.localBox.min.y << ","
        << first.localBox.min.z << ")\n";
    out << "local_aabb_mm_max=(" << first.localBox.max.x << "," << first.localBox.max.y << ","
        << first.localBox.max.z << ")\n";
    out << "pose_tx=" << first.pose.translation.x << "\n";
    out << "pose_ty=" << first.pose.translation.y << "\n";
    out << "pose_tz=" << first.pose.translation.z << "\n";
    out << "pose_yaw=" << first.pose.yawRadians << "\n";
    out << "world_min=(" << world.min.x << "," << world.min.y << "," << world.min.z << ")\n";
    out << "world_max=(" << world.max.x << "," << world.max.y << "," << world.max.z << ")\n";
    out << "rotation_limit=" << m_rotationLimitNote << "\n";
    out << "solver=cantilever-inherent-strain-simplified;not-fem;not-calibrated\n";
    out << "compensation=centerline-loft;not-occt-surface-invert\n";
    const std::string text = out.str();
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

SaveOutcome MainDataFlow::saveFirstPassSourceSummaryAs(const TaskSession& session,
                                                       const std::filesystem::path& target) const {
    return session.saveProcessResultAs(target, serializeFirstPassSourceSummary());
}

SaveOutcome MainDataFlow::saveTaskPackDirectory(const TaskSession& session,
                                                const std::filesystem::path& directory) const {
    SaveOutcome outcome;
    if (!m_mayExport) {
        outcome.reason = SaveRejectReason::IoFailure;
        return outcome;
    }
    outcome = m_pack.saveCheckedPackDirectory(session, directory);
    if (outcome.reason != SaveRejectReason::Ok) {
        return outcome;
    }
    // 并列落盘 deform 记录（取反点/应变/工艺窗口待写入）；不得覆盖客户原件。
    const SaveOutcome record =
        m_deform.saveCompensationAndRecordAs(session, directory / "deform-compensation-record.txt");
    if (record.reason != SaveRejectReason::Ok) {
        return record;
    }
    if (m_openedSource) {
        const SaveOutcome summary =
            saveFirstPassSourceSummaryAs(session, directory / "first-pass-source-aabb.txt");
        if (summary.reason != SaveRejectReason::Ok) {
            return summary;
        }
        if (openedShapeConfigured()) {
            const SaveOutcome sliceSide = session.saveProcessResultAs(
                directory / "slice-preview-opened-brep.txt", m_slice.serializePreviewRecord());
            if (sliceSide.reason != SaveRejectReason::Ok) {
                return sliceSide;
            }
        }
    }
    return outcome;
}

} // namespace steplens::slm::workflow
