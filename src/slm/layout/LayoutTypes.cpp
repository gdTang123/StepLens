#include "slm/layout/LayoutTypes.h"

#include <algorithm>
#include <array>

namespace steplens::slm::layout {

Vec3Mm transformLocalPointYaw(const Vec3Mm& local, const RigidPoseMm& pose) {
    const double c = std::cos(pose.yawRadians);
    const double s = std::sin(pose.yawRadians);
    return {c * local.x - s * local.y + pose.translation.x, s * local.x + c * local.y + pose.translation.y,
            local.z + pose.translation.z};
}

WorldAabbMm worldAabbFromLocalYaw(const LocalAabbMm& local, const RigidPoseMm& pose) {
    const std::array<Vec3Mm, 8> corners = {{
        {local.min.x, local.min.y, local.min.z},
        {local.max.x, local.min.y, local.min.z},
        {local.min.x, local.max.y, local.min.z},
        {local.max.x, local.max.y, local.min.z},
        {local.min.x, local.min.y, local.max.z},
        {local.max.x, local.min.y, local.max.z},
        {local.min.x, local.max.y, local.max.z},
        {local.max.x, local.max.y, local.max.z},
    }};

    WorldAabbMm world;
    bool first = true;
    for (const Vec3Mm& p : corners) {
        const Vec3Mm w = transformLocalPointYaw(p, pose);
        if (first) {
            world.min = w;
            world.max = w;
            first = false;
            continue;
        }
        world.min.x = std::min(world.min.x, w.x);
        world.min.y = std::min(world.min.y, w.y);
        world.min.z = std::min(world.min.z, w.z);
        world.max.x = std::max(world.max.x, w.x);
        world.max.y = std::max(world.max.y, w.y);
        world.max.z = std::max(world.max.z, w.z);
    }
    return world;
}

} // namespace steplens::slm::layout
