#include "slm/slice/SlicePreview.h"

#include "slm/common/ProcessWindow.h"
#include "slm/layout/LayoutTypes.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Section.hxx>
#include <BRepBndLib.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_HSequenceOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <cmath>
#include <sstream>

namespace steplens::slm::slice {
namespace {

SliceCheckResult failEnvelope(EnvelopeVerdict verdict, const char* message) {
    SliceCheckResult result;
    result.status = SliceCheckStatus::EnvelopeFailed;
    result.envelopeVerdict = verdict;
    result.message = message;
    return result;
}

bool contourClosed(const SliceContour& c) {
    if (!c.closed || c.points.size() < 3) {
        return false;
    }
    const Vec2Mm& a = c.points.front();
    const Vec2Mm& b = c.points.back();
    return std::abs(a.x - b.x) <= 1e-9 && std::abs(a.y - b.y) <= 1e-9;
}

layout::WorldAabbMm aabbFromShape(const TopoDS_Shape& shape) {
    layout::WorldAabbMm out{{0.0, 0.0, 0.0}, {0.0, 0.0, 0.0}};
    if (shape.IsNull()) {
        return out;
    }
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    if (box.IsVoid()) {
        return out;
    }
    const gp_Pnt lo = box.CornerMin();
    const gp_Pnt hi = box.CornerMax();
    out.min = {lo.X(), lo.Y(), lo.Z()};
    out.max = {hi.X(), hi.Y(), hi.Z()};
    return out;
}

SliceContour discretizeWire(const TopoDS_Wire& wire) {
    SliceContour contour;
    contour.closed = BRep_Tool::IsClosed(wire);
    for (TopExp_Explorer edgeIt(wire, TopAbs_EDGE); edgeIt.More(); edgeIt.Next()) {
        const TopoDS_Edge edge = TopoDS::Edge(edgeIt.Current());
        if (BRep_Tool::Degenerated(edge)) {
            continue;
        }
        BRepAdaptor_Curve curve(edge);
        GCPnts_QuasiUniformDeflection discretizer(curve, 0.05);
        if (!discretizer.IsDone() || discretizer.NbPoints() < 2) {
            const gp_Pnt p0 = curve.Value(curve.FirstParameter());
            const gp_Pnt p1 = curve.Value(curve.LastParameter());
            if (contour.points.empty()) {
                contour.points.push_back({p0.X(), p0.Y()});
            }
            contour.points.push_back({p1.X(), p1.Y()});
            continue;
        }
        const int begin = edge.Orientation() == TopAbs_REVERSED ? discretizer.NbPoints() : 1;
        const int end = edge.Orientation() == TopAbs_REVERSED ? 1 : discretizer.NbPoints();
        const int step = edge.Orientation() == TopAbs_REVERSED ? -1 : 1;
        for (int i = begin; step > 0 ? i <= end : i >= end; i += step) {
            const gp_Pnt p = discretizer.Value(i);
            if (!contour.points.empty()) {
                const Vec2Mm& last = contour.points.back();
                if (std::abs(last.x - p.X()) <= 1e-9 && std::abs(last.y - p.Y()) <= 1e-9) {
                    continue;
                }
            }
            contour.points.push_back({p.X(), p.Y()});
        }
    }
    if (contour.points.size() >= 3) {
        const Vec2Mm& a = contour.points.front();
        const Vec2Mm& b = contour.points.back();
        if (!(std::abs(a.x - b.x) <= 1e-7 && std::abs(a.y - b.y) <= 1e-7)) {
            if (contour.closed) {
                contour.points.push_back(a);
            }
        } else {
            contour.closed = true;
        }
    }
    if (contour.points.size() >= 3 && contourClosed(contour)) {
        contour.closed = true;
    } else if (contour.points.size() >= 3) {
        // 数值上接近闭合则强制闭合点。
        const Vec2Mm& a = contour.points.front();
        const Vec2Mm& b = contour.points.back();
        if (std::abs(a.x - b.x) <= 1e-4 && std::abs(a.y - b.y) <= 1e-4) {
            contour.points.back() = a;
            contour.closed = true;
        } else {
            contour.closed = false;
        }
    }
    return contour;
}

} // namespace

void SlicePreview::clear() {
    m_solids.clear();
    m_placedShapeMm.Nullify();
    m_layers.clear();
    m_forceBrokenLayer = -1;
    m_slicingCompensationSolid = false;
}

void SlicePreview::addSolidPrism(layout::WorldAabbMm worldBox) {
    m_placedShapeMm.Nullify();
    m_slicingCompensationSolid = false;
    m_solids.push_back(SolidPrismMm{std::move(worldBox)});
    m_layers.clear();
}

void SlicePreview::setPlacedShapeMm(TopoDS_Shape shapeMm) {
    m_solids.clear();
    m_placedShapeMm = std::move(shapeMm);
    m_slicingCompensationSolid = false;
    m_layers.clear();
}

void SlicePreview::clearPlacedShapeMm() {
    m_placedShapeMm.Nullify();
    m_slicingCompensationSolid = false;
    m_layers.clear();
}

bool SlicePreview::hasPlacedShapeMm() const noexcept {
    return !m_placedShapeMm.IsNull();
}

void SlicePreview::markSlicingCompensationSolid(bool enabled) {
    m_slicingCompensationSolid = enabled;
}

bool SlicePreview::slicingCompensationSolid() const noexcept {
    return m_slicingCompensationSolid;
}

void SlicePreview::setForceBrokenContourOnLayer(int layerIndex) {
    m_forceBrokenLayer = layerIndex;
    m_layers.clear();
}

void SlicePreview::clearForcedBrokenContour() {
    m_forceBrokenLayer = -1;
    m_layers.clear();
}

double SlicePreview::layerThicknessMm() const noexcept {
    return ProcessWindowRecord::layerThicknessMm();
}

std::size_t SlicePreview::layerCount() const noexcept {
    return m_layers.size();
}

const std::vector<SliceLayer>& SlicePreview::layers() const noexcept {
    return m_layers;
}

const SliceLayer* SlicePreview::layerAt(std::size_t index) const noexcept {
    if (index >= m_layers.size()) {
        return nullptr;
    }
    return &m_layers[index];
}

layout::WorldAabbMm SlicePreview::overallAabb() const {
    if (hasPlacedShapeMm()) {
        return aabbFromShape(m_placedShapeMm);
    }
    layout::WorldAabbMm out{};
    bool first = true;
    for (const SolidPrismMm& solid : m_solids) {
        if (first) {
            out = solid.box;
            first = false;
            continue;
        }
        out.min.x = std::min(out.min.x, solid.box.min.x);
        out.min.y = std::min(out.min.y, solid.box.min.y);
        out.min.z = std::min(out.min.z, solid.box.min.z);
        out.max.x = std::max(out.max.x, solid.box.max.x);
        out.max.y = std::max(out.max.y, solid.box.max.y);
        out.max.z = std::max(out.max.z, solid.box.max.z);
    }
    return out;
}

SliceContour SlicePreview::rectangleContour(const layout::WorldAabbMm& box) const {
    SliceContour c;
    c.closed = true;
    c.points = {
        {box.min.x, box.min.y}, {box.max.x, box.min.y}, {box.max.x, box.max.y},
        {box.min.x, box.max.y}, {box.min.x, box.min.y},
    };
    return c;
}

SliceContour SlicePreview::brokenContour(const layout::WorldAabbMm& box) const {
    SliceContour c;
    c.closed = false;
    c.points = {
        {box.min.x, box.min.y},
        {box.max.x, box.min.y},
        {box.max.x, box.max.y},
    };
    return c;
}

std::vector<SliceContour> SlicePreview::sectionContoursAtZ(double zMidMm) const {
    std::vector<SliceContour> contours;
    if (m_placedShapeMm.IsNull()) {
        return contours;
    }
    const gp_Pln plane(gp_Pnt(0.0, 0.0, zMidMm), gp_Dir(0.0, 0.0, 1.0));
    BRepAlgoAPI_Section section(m_placedShapeMm, plane, Standard_False);
    section.ComputePCurveOn1(Standard_True);
    section.Approximation(Standard_True);
    section.Build();
    if (!section.IsDone()) {
        return contours;
    }
    const TopoDS_Shape result = section.Shape();
    if (result.IsNull()) {
        return contours;
    }

    Handle(TopTools_HSequenceOfShape) edges = new TopTools_HSequenceOfShape();
    for (TopExp_Explorer edgeIt(result, TopAbs_EDGE); edgeIt.More(); edgeIt.Next()) {
        edges->Append(edgeIt.Current());
    }
    if (edges->Length() == 0) {
        return contours;
    }

    Handle(TopTools_HSequenceOfShape) wires;
    ShapeAnalysis_FreeBounds::ConnectEdgesToWires(edges, 1.0e-4, Standard_False, wires);
    if (wires.IsNull()) {
        return contours;
    }
    for (int i = 1; i <= wires->Length(); ++i) {
        const TopoDS_Shape& wireShape = wires->Value(i);
        if (wireShape.IsNull() || wireShape.ShapeType() != TopAbs_WIRE) {
            continue;
        }
        SliceContour c = discretizeWire(TopoDS::Wire(wireShape));
        if (!c.points.empty()) {
            contours.push_back(std::move(c));
        }
    }
    return contours;
}

void SlicePreview::rebuildLayersFromPrisms() {
    m_layers.clear();
    if (m_solids.empty()) {
        return;
    }

    const double t = layerThicknessMm();
    const layout::WorldAabbMm aabb = overallAabb();
    const double z0 = aabb.min.z;
    const double z1 = aabb.max.z;
    if (!(t > 0.0) || !(z1 > z0)) {
        return;
    }

    const int n = std::max(1, static_cast<int>(std::ceil((z1 - z0) / t - 1e-12)));
    m_layers.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        SliceLayer layer;
        layer.index = i;
        layer.zBottomMm = z0 + static_cast<double>(i) * t;
        layer.zTopMm = layer.zBottomMm + t;
        layer.zMidMm = 0.5 * (layer.zBottomMm + layer.zTopMm);
        if (layer.zMidMm >= z1) {
            continue;
        }

        for (const SolidPrismMm& solid : m_solids) {
            if (layer.zMidMm > solid.box.min.z + 1e-12 && layer.zMidMm < solid.box.max.z - 1e-12) {
                if (m_forceBrokenLayer == i) {
                    layer.contours.push_back(brokenContour(solid.box));
                } else {
                    layer.contours.push_back(rectangleContour(solid.box));
                }
            }
        }
        m_layers.push_back(std::move(layer));
    }
}

void SlicePreview::rebuildLayersFromPlacedShape() {
    m_layers.clear();
    if (m_placedShapeMm.IsNull()) {
        return;
    }

    const double t = layerThicknessMm();
    const layout::WorldAabbMm aabb = overallAabb();
    const double z0 = aabb.min.z;
    const double z1 = aabb.max.z;
    if (!(t > 0.0) || !(z1 > z0)) {
        return;
    }

    // 顶满 / 超包络件：不在包络失败前生成数千层。
    const EnvelopeVerdict extents = checkConservativeAabbExtentsMm(aabb.sizeX(), aabb.sizeY(), aabb.sizeZ());
    if (extents != EnvelopeVerdict::Accept || aabb.max.z >= BuildEnvelopeMm::kHeightZ || aabb.min.z < 0.0) {
        return;
    }

    const int n = std::max(1, static_cast<int>(std::ceil((z1 - z0) / t - 1e-12)));
    m_layers.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        SliceLayer layer;
        layer.index = i;
        layer.zBottomMm = z0 + static_cast<double>(i) * t;
        layer.zTopMm = layer.zBottomMm + t;
        layer.zMidMm = 0.5 * (layer.zBottomMm + layer.zTopMm);
        // 中面须落在开区间 (z0, z1) 内，与既有 rebuildLayers 棱柱规则一致。
        if (!(layer.zMidMm > z0 + 1e-12 && layer.zMidMm < z1 - 1e-12)) {
            continue;
        }
        if (m_forceBrokenLayer == i) {
            layer.contours.push_back(brokenContour(aabb));
        } else {
            layer.contours = sectionContoursAtZ(layer.zMidMm);
        }
        m_layers.push_back(std::move(layer));
    }
}

void SlicePreview::rebuildLayers() {
    if (hasPlacedShapeMm()) {
        rebuildLayersFromPlacedShape();
        return;
    }
    rebuildLayersFromPrisms();
}

SliceCheckResult SlicePreview::checkEnvelopeOnly() const {
    SliceCheckResult result;
    if (std::string(deviceId()) != ProcessWindowRecord::device()) {
        result.status = SliceCheckStatus::WrongDevice;
        result.message = "设备标识必须是 FS421M";
        return result;
    }
    if (!hasPlacedShapeMm() && m_solids.empty()) {
        result.status = SliceCheckStatus::EmptyPlan;
        result.message = "内部切片预览为空";
        return result;
    }

    const layout::WorldAabbMm aabb = overallAabb();
    const EnvelopeVerdict extents = checkConservativeAabbExtentsMm(aabb.sizeX(), aabb.sizeY(), aabb.sizeZ());
    if (extents != EnvelopeVerdict::Accept) {
        return failEnvelope(extents, "夹具包围盒尺寸未通过保守包络规则（含 Z 不顶满 / 拒绝 1 m）");
    }
    if (aabb.min.x < 0.0 || aabb.min.y < 0.0 || aabb.min.z < 0.0 || aabb.max.x > BuildEnvelopeMm::kWidthX ||
        aabb.max.y > BuildEnvelopeMm::kDepthY) {
        return failEnvelope(EnvelopeVerdict::RejectExceedsXY, "夹具超出成形缸 XY 范围");
    }
    if (aabb.max.z > BuildEnvelopeMm::kHeightZ) {
        return failEnvelope(EnvelopeVerdict::RejectExceedsZ, "夹具 Z 超过成形缸 420 mm");
    }
    if (aabb.max.z == BuildEnvelopeMm::kHeightZ || aabb.sizeZ() == BuildEnvelopeMm::kHeightZ) {
        return failEnvelope(EnvelopeVerdict::RejectZTopFull, "夹具顶满成形缸 Z=420 mm");
    }
    result.status = SliceCheckStatus::Pass;
    result.message = "包络预检通过";
    return result;
}

SliceCheckResult SlicePreview::check() const {
    SliceCheckResult result = checkEnvelopeOnly();
    if (!result.mayExport()) {
        return result;
    }

    if (m_layers.empty()) {
        result.status = SliceCheckStatus::EmptyPlan;
        result.message = "内部切片层序尚未生成";
        return result;
    }

    for (const SliceLayer& layer : m_layers) {
        bool hasClosed = false;
        bool hasOpen = false;
        for (const SliceContour& c : layer.contours) {
            if (contourClosed(c)) {
                hasClosed = true;
            } else if (!c.points.empty()) {
                hasOpen = true;
            }
        }
        // 一层至少一条闭合轮廓即非空层；全无闭合轮廓按空层或明显断开阻断。
        if (!hasClosed) {
            if (hasOpen) {
                result.status = SliceCheckStatus::Disconnection;
                result.message = "截面出现明显断开（轮廓未闭合）";
                return result;
            }
            result.status = SliceCheckStatus::EmptyLayer;
            result.message = "零件高度范围内出现空层";
            return result;
        }
        for (const SliceContour& c : layer.contours) {
            if (!c.points.empty() && !contourClosed(c)) {
                result.status = SliceCheckStatus::Disconnection;
                result.message = "截面出现明显断开（轮廓未闭合）";
                return result;
            }
        }
    }

    result.status = SliceCheckStatus::Pass;
    result.message = "内部切片预览校核通过（未验证；非上机层片；非 CLI/SLC；非 MakeStar 可执行文件；"
                     "opened-brep-section-or-synthetic-aabb）";
    return result;
}

std::vector<std::uint8_t> SlicePreview::serializePreviewRecord() const {
    std::ostringstream out;
    out << "steplens-slm-slice-v1\n";
    out << "status=unverified;not-machine-ready-slice;not-CLI;not-SLC;not-MakeStar-executable;"
           "not-real-mesh-two-pass;not-LOCK-ARCH-1-or-3-unconditional-close\n";
    if (hasPlacedShapeMm() && m_slicingCompensationSolid) {
        out << "source=compensation-solid-horizontal-section;slice-compensation-solid\n";
    } else if (hasPlacedShapeMm()) {
        out << "source=opened-brep-horizontal-section;slice-opens-part-not-compensation\n";
    } else {
        out << "source=synthetic-aabb-prism;not-opened-compensation-solid-slice\n";
    }
    out << "device=" << deviceId() << "\n";
    out << "material=" << ProcessWindowRecord::material() << "\n";
    out << "layer_thickness_mm=" << layerThicknessMm() << "\n";
    out << "layer_merge=none;note=no-compute-layer-merge;not-device-print-layer\n";
    out << "envelope=成形缸-FS421M-425x425x420mm\n";
    out << "layer_count=" << m_layers.size() << "\n";
    for (const SliceLayer& layer : m_layers) {
        out << "layer index=" << layer.index << " z_bottom=" << layer.zBottomMm << " z_mid=" << layer.zMidMm
            << " z_top=" << layer.zTopMm << " contours=" << layer.contours.size()
            << " empty=" << (layer.empty() ? 1 : 0) << "\n";
        for (const SliceContour& c : layer.contours) {
            out << "  contour closed=" << (c.closed ? 1 : 0) << " points=" << c.points.size();
            for (const Vec2Mm& p : c.points) {
                out << " (" << p.x << "," << p.y << ")";
            }
            out << "\n";
        }
    }
    const std::string text = out.str();
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

SaveOutcome SlicePreview::saveCheckedPreviewAs(const TaskSession& session,
                                               const std::filesystem::path& target) const {
    const SliceCheckResult checked = check();
    if (!checked.mayExport()) {
        SaveOutcome outcome;
        outcome.reason = SaveRejectReason::IoFailure;
        return outcome;
    }
    return session.saveProcessResultAs(target, serializePreviewRecord());
}

} // namespace steplens::slm::slice
