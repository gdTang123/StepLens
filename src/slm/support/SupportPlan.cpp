#include "slm/support/SupportPlan.h"

#include <sstream>

namespace steplens::slm::support {

void SupportPlan::clear() {
    m_part.reset();
    m_supports.clear();
    m_nextId = 1;
}

void SupportPlan::setFixturePart(layout::PlacedPart part) {
    m_part = std::move(part);
}

const std::optional<layout::PlacedPart>& SupportPlan::fixturePart() const noexcept {
    return m_part;
}

std::size_t SupportPlan::generateEditableSupports() {
    if (!m_part.has_value()) {
        return 0;
    }
    const layout::WorldAabbMm partWorld = layout::worldAabbFromLocalYaw(m_part->localBox, m_part->pose);
    // 夹具零件底面须离开成形板（z>0），才生成从 z=0 到零件底面的规则支撑棱柱。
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
        const double oldCx = support.pose.translation.x + 0.5 * support.localBox.sizeX();
        const double oldCy = support.pose.translation.y + 0.5 * support.localBox.sizeY();
        support.localBox = layout::makeBoxFromOrigin(sectionXMm, sectionYMm, height);
        support.pose.translation.x = oldCx + offsetXMm - 0.5 * sectionXMm;
        support.pose.translation.y = oldCy + offsetYMm - 0.5 * sectionYMm;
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
    return checkSupports(deviceId(), *m_part, m_supports);
}

std::vector<std::uint8_t> SupportPlan::serializeForSave() const {
    std::ostringstream out;
    out << "steplens-slm-support-v1\n";
    out << "device=" << deviceId() << "\n";
    out << "note=editable-rule-prisms;not-full-auto-regen;not-machine-ready;not-buildstar-role\n";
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
            << " tz=" << support.pose.translation.z << " world_min=(" << world.min.x << "," << world.min.y
            << "," << world.min.z << ") world_max=(" << world.max.x << "," << world.max.y << ","
            << world.max.z << ")\n";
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
