#pragma once

#include "slm/layout/LayoutTypes.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace steplens::slm::ui {

// 任务包三角色网格（只读显示用）。单位毫米；投影在面板内自绘。
struct TaskPackRoleTriangle {
    layout::Vec3Mm a;
    layout::Vec3Mm b;
    layout::Vec3Mm c;
};

enum class TaskPackRoleKind {
    PartCompensated, // 成形板系，文件中坐标直接显示
    Support,         // 成形板系；只来自该次 support.stl
    Compensation,    // 写出在变形局部系；须先做 transformLocalPointYaw 正变换
};

enum class TaskPackRoleLoadStatus {
    Empty,                       // 尚未加载或已清空
    ShownPlateFrame,             // 已按成形板系显示网格投影
    MissingFile,                 // 该次目录下无对应 STL
    UnreadableFile,              // 文件存在但无法解析为三角网格
    CompensationPoseUnavailable, // 位姿缺失/无法解析/字段不全：不得把局部补偿体当板系显示
};

struct TaskPackRoleMesh {
    TaskPackRoleKind kind = TaskPackRoleKind::PartCompensated;
    TaskPackRoleLoadStatus status = TaskPackRoleLoadStatus::Empty;
    std::vector<TaskPackRoleTriangle> triangles; // 仅 ShownPlateFrame 时非空；已在成形板系
    std::string detail;                          // 给人看的状态说明（简体中文）
};

// 从该次 opened 成功并已保存的任务包目录加载三角色只读几何。
// part-compensated / support：按文件成形板系坐标。
// compensation：用同目录 first-pass-source-aabb.txt 的 pose_* 做 transformLocalPointYaw 正变换后再给出。
// 产品成功路径上该第一遍位姿等于写出 compensation.stl 时的第二遍位姿；本加载不启用测例注入。
struct TaskPackRoleGeometrySet {
    TaskPackRoleMesh partCompensated;
    TaskPackRoleMesh support;
    TaskPackRoleMesh compensation;
    std::filesystem::path taskPackDirectory;
    bool poseFieldsComplete = false;
    layout::RigidPoseMm compensationPose; // 仅 poseFieldsComplete 时有效

    [[nodiscard]] bool hasAnyShownMesh() const noexcept;
};

[[nodiscard]] std::optional<layout::RigidPoseMm>
parseFirstPassSourcePose(const std::filesystem::path& firstPassSourceAabbPath);

[[nodiscard]] std::optional<std::vector<TaskPackRoleTriangle>>
readAsciiStlTriangles(const std::filesystem::path& stlPath);

[[nodiscard]] TaskPackRoleGeometrySet
loadTaskPackRoleGeometry(const std::filesystem::path& taskPackDirectory);

} // namespace steplens::slm::ui
