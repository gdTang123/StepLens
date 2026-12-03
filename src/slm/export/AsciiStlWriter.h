#pragma once

#include "slm/layout/LayoutTypes.h"

#include <cstdint>
#include <string>
#include <vector>

namespace steplens::slm::export_ {

struct StlVec3Mm {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

struct StlTriangle {
    StlVec3Mm a;
    StlVec3Mm b;
    StlVec3Mm c;
};

// ASCII STL：由三角面列表写出。法向为 normalize((b-a)×(c-a))；退化三角写 0 0 0。
// 调用方负责外向绕组。单位在任务说明中声明；STL 本身不带单位。
[[nodiscard]] std::vector<std::uint8_t> writeAsciiTriangleMeshStl(const std::string& solidName,
                                                                  const std::vector<StlTriangle>& triangles);

// ASCII STL 写出轴对齐盒体（12 三角形，外向绕组 + 单位外法向）。
[[nodiscard]] std::vector<std::uint8_t> writeAsciiBoxStl(const std::string& solidName,
                                                         const layout::WorldAabbMm& box);

// 以顶面中线站点放样矩形截面棱柱（未验证补偿效果）。每个站点点必须作为顶面中线顶点出现。
// 截面：y∈[0, widthMm]，底面 z=0，顶面 z=station.z；站点 y 应为 widthMm/2。
[[nodiscard]] std::vector<StlTriangle> loftTopCenterlinePrism(const std::vector<StlVec3Mm>& topCenterline,
                                                              double widthMm);

// 顶点按 RigidPoseMm（绕 Z 偏航 + 平移）变到成形板系；数学与 layout::transformLocalPointYaw 一致。
[[nodiscard]] std::vector<StlTriangle> transformTrianglesByYawPose(const std::vector<StlTriangle>& triangles,
                                                                   const layout::RigidPoseMm& pose);

[[nodiscard]] layout::WorldAabbMm aabbOfTriangles(const std::vector<StlTriangle>& triangles);

} // namespace steplens::slm::export_
