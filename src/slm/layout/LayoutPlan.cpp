#include "slm/layout/LayoutPlan.h"

#include <sstream>

namespace steplens::slm::layout {

void LayoutPlan::clear() {
    m_parts.clear();
}

std::size_t LayoutPlan::partCount() const noexcept {
    return m_parts.size();
}

const std::vector<PlacedPart>& LayoutPlan::parts() const noexcept {
    return m_parts;
}

void LayoutPlan::placePart(PlacedPart part) {
    m_parts.push_back(std::move(part));
}

LayoutCheckResult LayoutPlan::check() const {
    return checkLayout(deviceId(), m_parts);
}

std::vector<std::uint8_t> LayoutPlan::serializeForSave() const {
    std::ostringstream out;
    out << "steplens-slm-layout-v1\n";
    out << "device=" << deviceId() << "\n";
    out << "note=manual-placement-check-only;not-auto-nesting;not-machine-ready\n";
    out << "part_count=" << m_parts.size() << "\n";
    for (const PlacedPart& part : m_parts) {
        const WorldAabbMm world = worldAabbFromLocalYaw(part.localBox, part.pose);
        out << "part id=" << part.id << " yaw=" << part.pose.yawRadians << " tx=" << part.pose.translation.x
            << " ty=" << part.pose.translation.y << " tz=" << part.pose.translation.z << " world_min=("
            << world.min.x << "," << world.min.y << "," << world.min.z << ") world_max=(" << world.max.x
            << "," << world.max.y << "," << world.max.z << ")\n";
    }
    const std::string text = out.str();
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

SaveOutcome LayoutPlan::saveCheckedResultAs(const TaskSession& session,
                                            const std::filesystem::path& target) const {
    const LayoutCheckResult checked = check();
    if (!checked.mayExport()) {
        SaveOutcome outcome;
        outcome.reason = SaveRejectReason::IoFailure;
        return outcome;
    }
    return session.saveProcessResultAs(target, serializeForSave());
}

} // namespace steplens::slm::layout
