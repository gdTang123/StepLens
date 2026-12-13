#include "slm/support/SupportPlan.h"

#include <BRepAlgoAPI_Section.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <Poly_Triangulation.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_HSequenceOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <utility>
#include <vector>

namespace steplens::slm::support {
namespace {

bool shapeHasNearPlanarBottomContour(const TopoDS_Shape& shape, double zSample) {
    const gp_Pln plane(gp_Pnt(0.0, 0.0, zSample), gp_Dir(0.0, 0.0, 1.0));
    BRepAlgoAPI_Section section(shape, plane, Standard_False);
    section.ComputePCurveOn1(Standard_True);
    section.Approximation(Standard_True);
    section.Build();
    if (!section.IsDone()) {
        return false;
    }
    Handle(TopTools_HSequenceOfShape) edges = new TopTools_HSequenceOfShape();
    for (TopExp_Explorer edgeIt(section.Shape(), TopAbs_EDGE); edgeIt.More(); edgeIt.Next()) {
        edges->Append(edgeIt.Current());
    }
    if (edges->Length() == 0) {
        return false;
    }
    Handle(TopTools_HSequenceOfShape) wires;
    ShapeAnalysis_FreeBounds::ConnectEdgesToWires(edges, 1.0e-4, Standard_False, wires);
    return !wires.IsNull() && wires->Length() > 0;
}

struct DownTriangle {
    double cx = 0.0;
    double cy = 0.0;
    double cz = 0.0;
    double minZ = 0.0;
    double maxZ = 0.0; // 1205-108 临时：三角面三顶点最高 z，仅诊断
    double minX = 0.0;
    double maxX = 0.0;
    double minY = 0.0;
    double maxY = 0.0;
    double area = 0.0;
};

// 补偿实体离散三角化后收集朝下三角面（外法向 Z 分量显著为负）。
bool collectDownwardTriangles(const TopoDS_Shape& shape, std::vector<DownTriangle>* out) {
    if (out == nullptr || shape.IsNull()) {
        return false;
    }
    out->clear();
    BRepBuilderAPI_Copy copier(shape);
    TopoDS_Shape meshShape = copier.Shape();
    if (meshShape.IsNull()) {
        return false;
    }
    BRepMesh_IncrementalMesh mesher(meshShape, 0.35, Standard_False, 0.7, Standard_True);
    (void)mesher;

    for (TopExp_Explorer faceIt(meshShape, TopAbs_FACE); faceIt.More(); faceIt.Next()) {
        const TopoDS_Face face = TopoDS::Face(faceIt.Current());
        TopLoc_Location loc;
        const Handle(Poly_Triangulation) triangulation = BRep_Tool::Triangulation(face, loc);
        if (triangulation.IsNull() || triangulation->NbTriangles() <= 0) {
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
            const gp_Vec ab(p1, p2);
            const gp_Vec ac(p1, p3);
            const gp_Vec cross = ab.Crossed(ac);
            const double twiceArea = cross.Magnitude();
            if (!(twiceArea > 1.0e-12)) {
                continue;
            }
            const double nz = cross.Z() / twiceArea;
            // 朝下：外法向指向 -Z。
            if (!(nz < -0.35)) {
                continue;
            }
            DownTriangle tri;
            tri.cx = (p1.X() + p2.X() + p3.X()) / 3.0;
            tri.cy = (p1.Y() + p2.Y() + p3.Y()) / 3.0;
            tri.cz = (p1.Z() + p2.Z() + p3.Z()) / 3.0;
            tri.minZ = std::min({p1.Z(), p2.Z(), p3.Z()});
            tri.maxZ = std::max({p1.Z(), p2.Z(), p3.Z()});
            tri.minX = std::min({p1.X(), p2.X(), p3.X()});
            tri.maxX = std::max({p1.X(), p2.X(), p3.X()});
            tri.minY = std::min({p1.Y(), p2.Y(), p3.Y()});
            tri.maxY = std::max({p1.Y(), p2.Y(), p3.Y()});
            tri.area = 0.5 * twiceArea;
            out->push_back(tri);
        }
    }
    return !out->empty();
}

int findClusterRoot(std::vector<int>& parent, int i) {
    while (parent[static_cast<std::size_t>(i)] != i) {
        const int parentIdx = parent[static_cast<std::size_t>(i)];
        parent[static_cast<std::size_t>(i)] = parent[static_cast<std::size_t>(parentIdx)];
        i = parent[static_cast<std::size_t>(i)];
    }
    return i;
}

void uniteCluster(std::vector<int>& parent, int a, int b) {
    const int ra = findClusterRoot(parent, a);
    const int rb = findClusterRoot(parent, b);
    if (ra != rb) {
        parent[static_cast<std::size_t>(rb)] = ra;
    }
}

struct DownCluster {
    double cx = 0.0;
    double cy = 0.0;
    double cz = 0.0;
    double minZ = 0.0;
    double maxZ = 0.0; // 1205-108 临时：簇内朝下三角面顶点最高 z，仅诊断打印用
    double minX = 0.0;
    double maxX = 0.0;
    double minY = 0.0;
    double maxY = 0.0;
    double area = 0.0;
    int count = 0;
};

std::vector<DownCluster> clusterDownwardTriangles(const std::vector<DownTriangle>& tris, double joinMm,
                                                  double joinZMm) {
    const int n = static_cast<int>(tris.size());
    std::vector<int> parent(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        parent[static_cast<std::size_t>(i)] = i;
    }
    // XY 外包膨胀相交且高度接近才连通：不同高度悬垂下表面不得仅因 XY 重叠并簇。
    for (int i = 0; i < n; ++i) {
        const DownTriangle& a = tris[static_cast<std::size_t>(i)];
        for (int j = i + 1; j < n; ++j) {
            const DownTriangle& b = tris[static_cast<std::size_t>(j)];
            const bool overlapX = a.maxX + joinMm >= b.minX && b.maxX + joinMm >= a.minX;
            const bool overlapY = a.maxY + joinMm >= b.minY && b.maxY + joinMm >= a.minY;
            const bool nearZ = std::abs(a.cz - b.cz) <= joinZMm;
            if (overlapX && overlapY && nearZ) {
                uniteCluster(parent, i, j);
            }
        }
    }
    std::vector<DownCluster> clusters(static_cast<std::size_t>(n));
    std::vector<char> used(static_cast<std::size_t>(n), 0);
    for (int i = 0; i < n; ++i) {
        const int r = findClusterRoot(parent, i);
        DownCluster& c = clusters[static_cast<std::size_t>(r)];
        const DownTriangle& t = tris[static_cast<std::size_t>(i)];
        if (!used[static_cast<std::size_t>(r)]) {
            used[static_cast<std::size_t>(r)] = 1;
            c.minX = t.minX;
            c.maxX = t.maxX;
            c.minY = t.minY;
            c.maxY = t.maxY;
            c.minZ = t.minZ;
            c.maxZ = t.maxZ;
        } else {
            c.minX = std::min(c.minX, t.minX);
            c.maxX = std::max(c.maxX, t.maxX);
            c.minY = std::min(c.minY, t.minY);
            c.maxY = std::max(c.maxY, t.maxY);
            c.minZ = std::min(c.minZ, t.minZ);
            c.maxZ = std::max(c.maxZ, t.maxZ);
        }
        c.cx += t.cx * t.area;
        c.cy += t.cy * t.area;
        c.cz += t.cz * t.area;
        c.area += t.area;
        c.count += 1;
    }
    std::vector<DownCluster> out;
    out.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        if (!used[static_cast<std::size_t>(i)] || !(clusters[static_cast<std::size_t>(i)].area > 1.0e-8)) {
            continue;
        }
        DownCluster c = clusters[static_cast<std::size_t>(i)];
        c.cx /= c.area;
        c.cy /= c.area;
        c.cz /= c.area;
        out.push_back(c);
    }
    return out;
}

} // namespace

void SupportPlan::clear() {
    m_part.reset();
    m_placedShapeMm.Nullify();
    m_loftBodyContact = false;
    m_rejectedNonPlanarBottom = false;
    m_meshDriven = false;
    m_meshGenerateFailed = false;
    m_firstPassMeshDriven = false;
    m_firstPassMeshFailed = false;
    m_firstPassMeshAttempted = false;
    m_supports.clear();
    m_nextId = 1;
}

void SupportPlan::setFixturePart(layout::PlacedPart part) {
    m_part = std::move(part);
}

const std::optional<layout::PlacedPart>& SupportPlan::fixturePart() const noexcept {
    return m_part;
}

void SupportPlan::setPlacedFixtureShapeMm(TopoDS_Shape placedShapeMm) {
    m_placedShapeMm = std::move(placedShapeMm);
    m_rejectedNonPlanarBottom = false;
    // 不在此清除 meshDriven：可编辑调整后重校核需保留方案 Q 来源标记。
}

void SupportPlan::clearPlacedFixtureShapeMm() {
    m_placedShapeMm.Nullify();
    m_loftBodyContact = false;
    m_rejectedNonPlanarBottom = false;
    m_meshDriven = false;
    m_meshGenerateFailed = false;
    m_firstPassMeshDriven = false;
    m_firstPassMeshFailed = false;
    m_firstPassMeshAttempted = false;
}

bool SupportPlan::hasPlacedFixtureShapeMm() const noexcept {
    return !m_placedShapeMm.IsNull();
}

void SupportPlan::setLoftBodyContact(bool enabled) noexcept {
    m_loftBodyContact = enabled;
}

bool SupportPlan::loftBodyContact() const noexcept {
    return m_loftBodyContact;
}

bool SupportPlan::lastGenerateRejectedNonPlanarBottom() const noexcept {
    return m_rejectedNonPlanarBottom;
}

bool SupportPlan::lastGenerateMeshDriven() const noexcept {
    return m_meshDriven;
}

bool SupportPlan::lastGenerateMeshFailed() const noexcept {
    return m_meshGenerateFailed;
}

bool SupportPlan::lastGenerateFirstPassMeshDriven() const noexcept {
    return m_firstPassMeshDriven;
}

bool SupportPlan::lastGenerateFirstPassMeshFailed() const noexcept {
    return m_firstPassMeshFailed;
}

std::size_t SupportPlan::generateFromWorldAabb() {
    m_meshDriven = false;
    m_meshGenerateFailed = false;
    m_firstPassMeshDriven = false;
    m_firstPassMeshFailed = false;
    m_firstPassMeshAttempted = false;
    const layout::WorldAabbMm partWorld = layout::worldAabbFromLocalYaw(m_part->localBox, m_part->pose);
    if (!(partWorld.min.z > 0.0)) {
        return 0;
    }

    const double cx = 0.5 * (partWorld.min.x + partWorld.max.x);
    const double cy = 0.5 * (partWorld.min.y + partWorld.max.y);
    const double sectionX = std::max(1.0, 0.4 * partWorld.sizeX());
    const double sectionY = std::max(1.0, 0.4 * partWorld.sizeY());
    const double height = partWorld.min.z;

    SupportDefinition support;
    support.id = "sup-" + std::to_string(m_nextId++);
    support.localBox = layout::makeBoxFromOrigin(sectionX, sectionY, height);
    support.pose.translation = {cx - 0.5 * sectionX, cy - 0.5 * sectionY, 0.0};
    support.pose.yawRadians = 0.0;
    support.suppressed = false;
    m_supports.push_back(std::move(support));
    return 1;
}

std::size_t SupportPlan::appendRulePrismFromFixtureLocalBox(double heightZ) {
    const double sectionX = std::max(1.0, 0.4 * m_part->localBox.sizeX());
    const double sectionY = std::max(1.0, 0.4 * m_part->localBox.sizeY());
    const double height = heightZ;

    const layout::Vec3Mm localCenter = {
        0.5 * (m_part->localBox.min.x + m_part->localBox.max.x),
        0.5 * (m_part->localBox.min.y + m_part->localBox.max.y),
        m_part->localBox.min.z,
    };
    const layout::Vec3Mm worldCenter = layout::transformLocalPointYaw(localCenter, m_part->pose);

    layout::RigidPoseMm supportPose;
    supportPose.yawRadians = m_part->pose.yawRadians;
    const double c = std::cos(supportPose.yawRadians);
    const double s = std::sin(supportPose.yawRadians);
    const double lx = 0.5 * sectionX;
    const double ly = 0.5 * sectionY;
    supportPose.translation.x = worldCenter.x - c * lx + s * ly;
    supportPose.translation.y = worldCenter.y - s * lx - c * ly;
    supportPose.translation.z = 0.0;

    SupportDefinition support;
    support.id = "sup-" + std::to_string(m_nextId++);
    support.localBox = layout::makeBoxFromOrigin(sectionX, sectionY, height);
    support.pose = supportPose;
    support.suppressed = false;
    m_supports.push_back(std::move(support));
    return 1;
}

std::size_t SupportPlan::appendSupportsFromDownwardMesh(bool allowPlateLevelPart, bool* meshFailed,
                                                        const char* dumpClustersDiagTag) {
    if (meshFailed != nullptr) {
        *meshFailed = false;
    }
    if (!m_part.has_value() || !hasPlacedFixtureShapeMm()) {
        if (meshFailed != nullptr) {
            *meshFailed = true;
        }
        return 0;
    }

    Bnd_Box box;
    BRepBndLib::Add(m_placedShapeMm, box);
    box.SetGap(0.0);
    if (box.IsVoid()) {
        if (meshFailed != nullptr) {
            *meshFailed = true;
        }
        return 0;
    }
    const double zmin = box.CornerMin().Z();
    if (!allowPlateLevelPart && !(zmin > 0.0)) {
        // 方案 Q：底面贴板提前返回；不算网格失败，也不得写正向网格驱动标记。
        return 0;
    }

    std::vector<DownTriangle> down;
    if (!collectDownwardTriangles(m_placedShapeMm, &down)) {
        if (meshFailed != nullptr) {
            *meshFailed = true;
        }
        return 0;
    }
    // 纳入全部朝下三角面（含高于近底带的悬垂下表面），不得只取近底带。

    const double yaw = m_part->pose.yawRadians;
    const double cYaw = std::cos(yaw);
    const double sYaw = std::sin(yaw);
    const auto toLocalXy = [&](double wx, double wy) -> std::pair<double, double> {
        const double dx = wx - m_part->pose.translation.x;
        const double dy = wy - m_part->pose.translation.y;
        return {cYaw * dx + sYaw * dy, -sYaw * dx + cYaw * dy};
    };

    std::vector<DownTriangle> localTris;
    localTris.reserve(down.size());
    for (const DownTriangle& t : down) {
        DownTriangle local = t;
        const auto cxy = toLocalXy(t.cx, t.cy);
        local.cx = cxy.first;
        local.cy = cxy.second;
        const auto p00 = toLocalXy(t.minX, t.minY);
        const auto p10 = toLocalXy(t.maxX, t.minY);
        const auto p11 = toLocalXy(t.maxX, t.maxY);
        const auto p01 = toLocalXy(t.minX, t.maxY);
        local.minX = std::min({p00.first, p10.first, p11.first, p01.first});
        local.maxX = std::max({p00.first, p10.first, p11.first, p01.first});
        local.minY = std::min({p00.second, p10.second, p11.second, p01.second});
        local.maxY = std::max({p00.second, p10.second, p11.second, p01.second});
        localTris.push_back(local);
    }

    const double joinMm = 1.0;
    const double joinZMm = 1.0;
    const std::vector<DownCluster> clusters = clusterDownwardTriangles(localTris, joinMm, joinZMm);
    if (clusters.empty()) {
        if (meshFailed != nullptr) {
            *meshFailed = true;
        }
        return 0;
    }

    double maxArea = 0.0;
    for (const DownCluster& c : clusters) {
        maxArea = std::max(maxArea, c.area);
    }
    const double minArea = std::max(0.25, 0.05 * maxArea);
    // 实体底面靠近底板时，贴着该底面的朝下簇会生成顶面≈zmin 的近底短柱
    // （SupportCheck near-bottom-contour）；须跳过。实体底面明显高于底板时保留底面簇
    // （第一遍抬离件仍可能需要）。不得无条件写成 c.minZ > zmin + kAttachmentBandMm。
    const bool solidBottomNearPlate = !(zmin > kAttachmentBandMm);

    // StepLens-1205-108 临时：打印 generateFromCompensationMesh 实际用到的朝下簇；不改变跳过/高度。
    if (dumpClustersDiagTag != nullptr) {
        std::fprintf(stderr,
                     "STEPLENS-1205-108-DIAG %s downward-clusters count=%zu zmin=%.9g "
                     "solidBottomNearPlate=%d minArea=%.9g kAttachmentBandMm=%.9g "
                     "knownLeftTopZ=5.10125362\n",
                     dumpClustersDiagTag, clusters.size(), zmin, solidBottomNearPlate ? 1 : 0, minArea,
                     kAttachmentBandMm);
        int clusterIdx = 0;
        int matchedKnownTop = 0;
        for (const DownCluster& c : clusters) {
            const int skipAreaOrMinZ = (!(c.area >= minArea) || !(c.minZ > 0.0)) ? 1 : 0;
            const int skipNearBottom106 =
                (solidBottomNearPlate && !(c.minZ > zmin + kAttachmentBandMm)) ? 1 : 0;
            const int equalsKnownLeftTop = (std::abs(c.minZ - 5.10125362) <= 1.0e-6) ? 1 : 0;
            if (equalsKnownLeftTop != 0) {
                matchedKnownTop = 1;
            }
            const int hasHigherDownTris = (c.maxZ > c.minZ + 1.0e-9) ? 1 : 0;
            std::fprintf(stderr,
                         "STEPLENS-1205-108-DIAG %s cluster%d minZ=%.9g areaWeightedCz=%.9g "
                         "maxZ=%.9g xy=[%.9g,%.9g]x[%.9g,%.9g] area=%.9g triCount=%d "
                         "skipAreaOrMinZ=%d skipNearBottom106=%d equalsKnownLeftTopZ=%.9g=%d "
                         "hasHigherDownTris=%d\n",
                         dumpClustersDiagTag, clusterIdx, c.minZ, c.cz, c.maxZ, c.minX, c.maxX, c.minY,
                         c.maxY, c.area, c.count, skipAreaOrMinZ, skipNearBottom106, 5.10125362,
                         equalsKnownLeftTop, hasHigherDownTris);
            ++clusterIdx;
        }
        if (matchedKnownTop == 0) {
            std::fprintf(stderr,
                         "STEPLENS-1205-108-DIAG %s cluster-minZ-vs-knownLeftTopZ=对不上 "
                         "knownLeftTopZ=5.10125362\n",
                         dumpClustersDiagTag);
        } else {
            std::fprintf(stderr,
                         "STEPLENS-1205-108-DIAG %s cluster-minZ-vs-knownLeftTopZ=对上 "
                         "knownLeftTopZ=5.10125362\n",
                         dumpClustersDiagTag);
        }
        std::fflush(stderr);
    }

    std::size_t added = 0;
    for (const DownCluster& c : clusters) {
        if (!(c.area >= minArea) || !(c.minZ > 0.0)) {
            continue;
        }
        if (solidBottomNearPlate && !(c.minZ > zmin + kAttachmentBandMm)) {
            continue;
        }
        const double spanX = std::max(1.0e-6, c.maxX - c.minX);
        const double spanY = std::max(1.0e-6, c.maxY - c.minY);
        double sectionX = std::max(1.0, 0.40 * spanX);
        double sectionY = std::max(1.0, 0.40 * spanY);
        const double shortSpan = std::min(spanX, spanY);
        if (std::abs(spanX - spanY) <= 0.25 * std::max(spanX, spanY)) {
            const double side = std::max(1.0, 0.35 * shortSpan);
            sectionX = side;
            sectionY = side;
        }
        sectionX = std::min(sectionX, std::max(1.0, 0.55 * m_part->localBox.sizeX()));
        sectionY = std::min(sectionY, std::max(1.0, 0.55 * m_part->localBox.sizeY()));

        const double inset = 0.05;
        const double loX = m_part->localBox.min.x + inset;
        const double hiX = m_part->localBox.max.x - inset;
        const double loY = m_part->localBox.min.y + inset;
        const double hiY = m_part->localBox.max.y - inset;
        double cx = std::min(std::max(c.cx, loX), hiX);
        double cy = std::min(std::max(c.cy, loY), hiY);
        double halfX = 0.5 * sectionX;
        double halfY = 0.5 * sectionY;
        halfX = std::min({halfX, cx - loX, hiX - cx});
        halfY = std::min({halfY, cy - loY, hiY - cy});
        if (!(halfX >= 0.5) || !(halfY >= 0.5)) {
            continue;
        }
        sectionX = 2.0 * halfX;
        sectionY = 2.0 * halfY;

        const double height = c.minZ;

        const layout::Vec3Mm localCenter = {cx, cy, m_part->localBox.min.z};
        const layout::Vec3Mm worldCenter = layout::transformLocalPointYaw(localCenter, m_part->pose);

        layout::RigidPoseMm supportPose;
        supportPose.yawRadians = yaw;
        const double lx = 0.5 * sectionX;
        const double ly = 0.5 * sectionY;
        supportPose.translation.x = worldCenter.x - cYaw * lx + sYaw * ly;
        supportPose.translation.y = worldCenter.y - sYaw * lx - cYaw * ly;
        supportPose.translation.z = 0.0;

        SupportDefinition support;
        support.id = "sup-" + std::to_string(m_nextId++);
        support.localBox = layout::makeBoxFromOrigin(sectionX, sectionY, height);
        support.pose = supportPose;
        support.suppressed = false;
        m_supports.push_back(std::move(support));
        ++added;
    }
    if (added == 0) {
        if (meshFailed != nullptr) {
            // 贴板且仅无高于底板的朝下簇：不算网格失败（空结果不得写成已按悬垂布置）。
            *meshFailed = !allowPlateLevelPart || zmin > 0.0;
        }
        return 0;
    }
    return added;
}

std::size_t SupportPlan::generateFromPlacedShape() {
    m_rejectedNonPlanarBottom = false;
    m_meshDriven = false;
    m_meshGenerateFailed = false;
    m_firstPassMeshDriven = false;
    m_firstPassMeshFailed = false;
    m_firstPassMeshAttempted = true;

    Bnd_Box box;
    BRepBndLib::Add(m_placedShapeMm, box);
    box.SetGap(0.0);
    if (box.IsVoid()) {
        m_firstPassMeshFailed = true;
        return 0;
    }
    const double zmin = box.CornerMin().Z();

    // 方案 R：不得仅因 zmin<=0 丢掉高于底板的悬垂；不得照搬方案 Q 贴板提前返回。
    bool meshFailed = false;
    const std::size_t added = appendSupportsFromDownwardMesh(/*allowPlateLevelPart=*/true, &meshFailed);
    if (added > 0) {
        m_firstPassMeshDriven = true;
        m_firstPassMeshFailed = false;
        return added;
    }

    // 网格失败或无可支撑朝下簇：不得写第一遍正向标记。
    // 近底抬离且近平面时允许回退单根规则棱柱（诚实否定标记）；近底非近平面不得静默规则棱柱冒充网格。
    if (meshFailed && zmin > 0.0) {
        const double extentZ = box.CornerMax().Z() - zmin;
        const double zSample = zmin + std::min(0.2, std::max(0.05, 0.02 * extentZ));
        if (shapeHasNearPlanarBottomContour(m_placedShapeMm, zSample)) {
            m_firstPassMeshFailed = false;
            return appendRulePrismFromFixtureLocalBox(zmin);
        }
        m_firstPassMeshFailed = true;
        return 0;
    }
    if (meshFailed) {
        m_firstPassMeshFailed = true;
    }
    // 贴板且无悬垂簇：空结果 → EmptyActiveSet；不得写成已按悬垂网格布置。
    return 0;
}

std::size_t SupportPlan::generateFromCompensationMesh() {
    m_rejectedNonPlanarBottom = false;
    m_meshDriven = false;
    m_meshGenerateFailed = false;
    m_firstPassMeshDriven = false;
    m_firstPassMeshFailed = false;
    m_firstPassMeshAttempted = false;
    if (!m_part.has_value() || !hasPlacedFixtureShapeMm()) {
        m_meshGenerateFailed = true;
        return 0;
    }

    bool meshFailed = false;
    // 方案 T：贴板（补偿实体世界底面 zmin<=0）时仍收集高于底板的悬垂朝下簇；
    // 不得照搬方案 Q 的 allowPlateLevelPart=false 提前返回。
    // 底板簇：minZ<=0 跳过；实体底面靠近底板时，贴着该底面的簇亦跳过（见 appendSupportsFromDownwardMesh）。
    // 1205-108：仅第二遍此入口临时打印朝下簇；跳过条件与高度算法不变。
    const std::size_t added = appendSupportsFromDownwardMesh(
        /*allowPlateLevelPart=*/true, &meshFailed, "generateFromCompensationMesh");
    if (added == 0) {
        m_meshGenerateFailed = meshFailed;
        return 0;
    }
    m_meshDriven = true;
    m_meshGenerateFailed = false;
    return added;
}

std::size_t SupportPlan::generateEditableSupports() {
    if (!m_part.has_value()) {
        return 0;
    }
    if (hasPlacedFixtureShapeMm()) {
        return generateFromPlacedShape();
    }
    return generateFromWorldAabb();
}

std::size_t SupportPlan::supportCount() const noexcept {
    return m_supports.size();
}

const std::vector<SupportDefinition>& SupportPlan::supports() const noexcept {
    return m_supports;
}

std::vector<SupportDefinition> SupportPlan::exportableSupports() const {
    std::vector<SupportDefinition> out;
    out.reserve(m_supports.size());
    for (const SupportDefinition& support : m_supports) {
        if (!support.suppressed) {
            out.push_back(support);
        }
    }
    return out;
}

bool SupportPlan::suppress(const std::string& id) {
    for (SupportDefinition& support : m_supports) {
        if (support.id == id) {
            support.suppressed = true;
            return true;
        }
    }
    return false;
}

bool SupportPlan::unsuppress(const std::string& id) {
    for (SupportDefinition& support : m_supports) {
        if (support.id == id) {
            support.suppressed = false;
            return true;
        }
    }
    return false;
}

bool SupportPlan::adjust(const std::string& id, double offsetXMm, double offsetYMm, double sectionXMm,
                         double sectionYMm) {
    if (!(sectionXMm > 0.0) || !(sectionYMm > 0.0)) {
        return false;
    }
    for (SupportDefinition& support : m_supports) {
        if (support.id != id) {
            continue;
        }
        const double height = support.localBox.sizeZ();
        const layout::Vec3Mm oldLocalCenter = {
            0.5 * (support.localBox.min.x + support.localBox.max.x),
            0.5 * (support.localBox.min.y + support.localBox.max.y),
            support.localBox.max.z,
        };
        const layout::Vec3Mm oldWorldCenter = layout::transformLocalPointYaw(oldLocalCenter, support.pose);
        const double newCx = oldWorldCenter.x + offsetXMm;
        const double newCy = oldWorldCenter.y + offsetYMm;
        support.localBox = layout::makeBoxFromOrigin(sectionXMm, sectionYMm, height);
        const double c = std::cos(support.pose.yawRadians);
        const double s = std::sin(support.pose.yawRadians);
        const double lx = 0.5 * sectionXMm;
        const double ly = 0.5 * sectionYMm;
        support.pose.translation.x = newCx - c * lx + s * ly;
        support.pose.translation.y = newCy - s * lx - c * ly;
        return true;
    }
    return false;
}

bool SupportPlan::setGeometry(const std::string& id, layout::LocalAabbMm box, layout::RigidPoseMm pose) {
    if (!(box.sizeX() > 0.0) || !(box.sizeY() > 0.0) || !(box.sizeZ() > 0.0)) {
        return false;
    }
    for (SupportDefinition& support : m_supports) {
        if (support.id != id) {
            continue;
        }
        support.localBox = std::move(box);
        support.pose = std::move(pose);
        return true;
    }
    return false;
}

std::optional<SupportDefinition> SupportPlan::find(const std::string& id) const {
    for (const SupportDefinition& support : m_supports) {
        if (support.id == id) {
            return support;
        }
    }
    return std::nullopt;
}

SupportCheckResult SupportPlan::check() const {
    if (!m_part.has_value()) {
        SupportCheckResult result;
        result.status = SupportCheckStatus::MissingPart;
        result.message = "缺少已放置零件夹具";
        return result;
    }
    if (m_meshGenerateFailed) {
        SupportCheckResult result;
        result.status = SupportCheckStatus::FootprintFailed;
        result.message = "补偿实体网格化失败或无可用下表面三角面，拒绝回退规则棱柱;"
                         "not-real-compensation-mesh-support";
        return result;
    }
    if (m_firstPassMeshFailed) {
        SupportCheckResult result;
        result.status = SupportCheckStatus::FootprintFailed;
        result.message = "已摆放形体网格化失败或无可用朝下三角面，拒绝写成第一遍网格驱动;"
                         "not-real-first-pass-mesh-support";
        return result;
    }
    if (m_rejectedNonPlanarBottom) {
        SupportCheckResult result;
        result.status = SupportCheckStatus::NonPlanarBottom;
        result.message = "已摆放形体底部非近平面，拒绝静默退回 AABB 支撑";
        return result;
    }
    const TopoDS_Shape* fp = hasPlacedFixtureShapeMm() ? &m_placedShapeMm : nullptr;
    // 第一遍摆放形体网格与第二遍补偿网格共用悬垂顶面/贴合校核口径。
    return checkSupports(deviceId(), *m_part, m_supports, fp, m_meshDriven || m_firstPassMeshDriven);
}

std::vector<std::uint8_t> SupportPlan::serializeForSave() const {
    std::ostringstream out;
    out << "steplens-slm-support-v1\n";
    out << "device=" << deviceId() << "\n";
    out << "note=editable-rule-prisms;not-full-auto-regen;not-machine-ready;not-buildstar-role;"
           "not-real-mesh-two-pass;not-LOCK-ARCH-1-or-3-unconditional-close\n";
    if (hasPlacedFixtureShapeMm()) {
        out << "contact=placed-shape-face-contact;not-world-aabb-bottom-rectangle\n";
    } else {
        out << "contact=synthetic-world-aabb-prism\n";
    }
    if (m_meshDriven) {
        // 方案 Q：m_meshDriven 只表示第二遍补偿网格；不得被第一遍复用写出本标记。
        out << kRealCompensationMeshSupportMin << ";" << kCompensationSolidMeshDriven
            << ";not-calibrated;not-compensation-effect;"
               "not-LOCK-ARCH-1-or-3-unconditional-close;not-machine-ready\n";
    } else if (m_firstPassMeshDriven) {
        out << kRealFirstPassMeshSupportMin << ";" << kOpenedPlacedShapeMeshDriven
            << ";not-calibrated;not-compensation-effect;"
               "not-LOCK-ARCH-1-or-3-unconditional-close;not-machine-ready\n";
    } else if (m_loftBodyContact) {
        out << "loft-body-contact;" << kNotRealCompensationMeshSupport
            << ";contact-loft-outline-not-loft-world-aabb\n";
    } else if (m_meshGenerateFailed) {
        out << kNotRealCompensationMeshSupport << "\n";
    } else if (m_firstPassMeshAttempted || m_firstPassMeshFailed) {
        out << kNotRealFirstPassMeshSupport << "\n";
    } else if (hasPlacedFixtureShapeMm()) {
        out << kNotRealCompensationMeshSupport << "\n";
    }
    if (m_part.has_value()) {
        out << "fixture_part id=" << m_part->id << "\n";
    }
    const auto active = exportableSupports();
    out << "exportable_count=" << active.size() << "\n";
    for (const SupportDefinition& support : active) {
        const layout::WorldAabbMm world = worldAabbOf(support);
        out << "support id=" << support.id << " sx=" << support.localBox.sizeX()
            << " sy=" << support.localBox.sizeY() << " sz=" << support.localBox.sizeZ()
            << " tx=" << support.pose.translation.x << " ty=" << support.pose.translation.y
            << " tz=" << support.pose.translation.z << " yaw=" << support.pose.yawRadians << " world_min=("
            << world.min.x << "," << world.min.y << "," << world.min.z << ") world_max=(" << world.max.x
            << "," << world.max.y << "," << world.max.z << ")\n";
    }
    const std::string text = out.str();
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

SaveOutcome SupportPlan::saveCheckedResultAs(const TaskSession& session,
                                             const std::filesystem::path& target) const {
    const SupportCheckResult checked = check();
    if (!checked.mayExport()) {
        SaveOutcome outcome;
        outcome.reason = SaveRejectReason::IoFailure;
        return outcome;
    }
    return session.saveProcessResultAs(target, serializeForSave());
}

} // namespace steplens::slm::support
