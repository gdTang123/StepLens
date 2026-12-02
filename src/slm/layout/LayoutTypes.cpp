#include "slm/layout/LayoutTypes.h"

#include <algorithm>
#include <array>

namespace steplens::slm::layout {

WorldAabbMm worldAabbFromLocalYaw(const LocalAabbMm& local, const RigidPoseMm& pose) {
    const double c = std::cos(pose.yawRadians);
    const double s = std::sin(pose.yawRadians);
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
        const double x = c * p.x - s * p.y + pose.translation.x;
        const double y = s * p.x + c * p.y + pose.translation.y;
        const double z = p.z + pose.translation.z;
        if (first) {
            world.min = {x, y, z};
            world.max = {x, y, z};
            first = false;
            continue;
        }
        world.min.x = std::min(world.min.x, x);
        world.min.y = std::min(world.min.y, y);
        world.min.z = std::min(world.min.z, z);
        world.max.x = std::max(world.max.x, x);
        world.max.y = std::max(world.max.y, y);
        world.max.z = std::max(world.max.z, z);
    }
    return world;
}

} // namespace steplens::slm::layout
