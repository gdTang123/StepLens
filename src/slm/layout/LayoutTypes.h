#pragma once

#include <cmath>
#include <string>

namespace steplens::slm::layout {

struct Vec3Mm {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

// 成形板坐标系下的刚体位姿：平移 + 绕 Z 的偏航（人工定向，非自动密排）。
struct RigidPoseMm {
    Vec3Mm translation;
    double yawRadians = 0.0;
};

// 零件局部轴对齐包围盒（毫米）。第一期用合成盒体，不冒称真实 STEP 网格。
struct LocalAabbMm {
    Vec3Mm min;
    Vec3Mm max;

    [[nodiscard]] double sizeX() const noexcept {
        return max.x - min.x;
    }
    [[nodiscard]] double sizeY() const noexcept {
        return max.y - min.y;
    }
    [[nodiscard]] double sizeZ() const noexcept {
        return max.z - min.z;
    }
};

struct WorldAabbMm {
    Vec3Mm min;
    Vec3Mm max;

    [[nodiscard]] double sizeX() const noexcept {
        return max.x - min.x;
    }
    [[nodiscard]] double sizeY() const noexcept {
        return max.y - min.y;
    }
    [[nodiscard]] double sizeZ() const noexcept {
        return max.z - min.z;
    }
};

struct PlacedPart {
    std::string id;
    LocalAabbMm localBox;
    RigidPoseMm pose;
};

// 局部点按 RigidPoseMm（绕 Z 偏航 + 平移）变到成形板系。与 worldAabbFromLocalYaw 数学一致。
[[nodiscard]] Vec3Mm transformLocalPointYaw(const Vec3Mm& local, const RigidPoseMm& pose);

// 绕 Z 定向后的世界包围盒（毫米）。仅支持绕 Z 的人工定向。
[[nodiscard]] WorldAabbMm worldAabbFromLocalYaw(const LocalAabbMm& local, const RigidPoseMm& pose);

[[nodiscard]] inline LocalAabbMm makeBoxFromOrigin(double sizeX, double sizeY, double sizeZ) {
    return LocalAabbMm{{0.0, 0.0, 0.0}, {sizeX, sizeY, sizeZ}};
}

} // namespace steplens::slm::layout
