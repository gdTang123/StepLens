#include "slm/support/SupportPlan.h"

#include <BRepAlgoAPI_Section.hxx>
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_HSequenceOfShape.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>

#include <cmath>
#include <sstream>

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

} // namespace

void SupportPlan::clear() {
    m_part.reset();
    m_placedShapeMm.Nullify();
    m_loftBodyContact = false;
    m_rejectedNonPlanarBottom = false;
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
}

void SupportPlan::clearPlacedFixtureShapeMm() {
    m_placedShapeMm.Nullify();
    m_loftBodyContact = false;
    m_rejectedNonPlanarBottom = false;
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

std::size_t SupportPlan::generateFromWorldAabb() {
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

std::size_t SupportPlan::generateFromPlacedShape() {
    m_rejectedNonPlanarBottom = false;
    Bnd_Box box;
    BRepBndLib::Add(m_placedShapeMm, box);
    box.SetGap(0.0);
    if (box.IsVoid()) {
        m_rejectedNonPlanarBottom = true;
        return 0;
    }
    const double zmin = box.CornerMin().Z();
    if (!(zmin > 0.0)) {
        return 0;
    }
    const double extentZ = box.CornerMax().Z() - zmin;
    const double zSample = zmin + std::min(0.2, std::max(0.05, 0.02 * extentZ));
    if (!shapeHasNearPlanarBottomContour(m_placedShapeMm, zSample)) {
        m_rejectedNonPlanarBottom = true;
        return 0;
    }

    // 规则棱柱：局部足迹 40%（相对夹具 localBox；opened 第二遍由 workflow 传入近底缩盒，
    // 包络/干涉另用完整实体盒，解耦方案 S 与包络闸）。
    const double sectionX = std::max(1.0, 0.4 * m_part->localBox.sizeX());
    const double sectionY = std::max(1.0, 0.4 * m_part->localBox.sizeY());
    const double height = zmin;

    const layout::Vec3Mm localCenter = {
        0.5 * (m_part->localBox.min.x + m_part->localBox.max.x),
        0.5 * (m_part->localBox.min.y + m_part->localBox.max.y),
        m_part->localBox.min.z,
    };
    const layout::Vec3Mm worldCenter = layout::transformLocalPointYaw(localCenter, m_part->pose);

    // 支撑局部盒原点在角点；偏航跟随零件，使顶面中心落在零件底面中心下方。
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
    if (m_rejectedNonPlanarBottom) {
        SupportCheckResult result;
        result.status = SupportCheckStatus::NonPlanarBottom;
        result.message = "已摆放形体底部非近平面，拒绝静默退回 AABB 支撑";
        return result;
    }
    const TopoDS_Shape* fp = hasPlacedFixtureShapeMm() ? &m_placedShapeMm : nullptr;
    return checkSupports(deviceId(), *m_part, m_supports, fp);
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
    if (m_loftBodyContact) {
        out << "loft-body-contact;not-real-compensation-mesh-support;"
               "contact-loft-outline-not-loft-world-aabb\n";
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
