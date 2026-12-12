#include "slm/ui/TaskPackRoleGeometry.h"

#include <cctype>
#include <charconv>
#include <fstream>
#include <sstream>
#include <string_view>
#include <system_error>

namespace steplens::slm::ui {
namespace {

[[nodiscard]] std::string_view trimView(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())) != 0) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())) != 0) {
        s.remove_suffix(1);
    }
    return s;
}

[[nodiscard]] bool parseDoubleToken(std::string_view token, double* out) noexcept {
    if (out == nullptr || token.empty()) {
        return false;
    }
    const char* begin = token.data();
    const char* end = begin + token.size();
    double value = 0.0;
    const auto result = std::from_chars(begin, end, value);
    if (result.ec != std::errc{} || result.ptr != end) {
        return false;
    }
    *out = value;
    return true;
}

[[nodiscard]] std::optional<std::string_view> fieldValue(std::string_view line,
                                                         std::string_view key) noexcept {
    const std::string needle = std::string(key) + "=";
    if (!line.starts_with(needle)) {
        return std::nullopt;
    }
    return trimView(line.substr(needle.size()));
}

[[nodiscard]] TaskPackRoleTriangle transformTriangle(const TaskPackRoleTriangle& local,
                                                     const layout::RigidPoseMm& pose) {
    return TaskPackRoleTriangle{layout::transformLocalPointYaw(local.a, pose),
                                layout::transformLocalPointYaw(local.b, pose),
                                layout::transformLocalPointYaw(local.c, pose)};
}

[[nodiscard]] TaskPackRoleMesh loadPlateFrameRole(TaskPackRoleKind kind, const std::filesystem::path& path,
                                                  const char* roleLabel) {
    TaskPackRoleMesh mesh;
    mesh.kind = kind;
    if (!std::filesystem::is_regular_file(path)) {
        mesh.status = TaskPackRoleLoadStatus::MissingFile;
        mesh.detail = std::string("未找到该次 ") + roleLabel + "（只读工艺几何预览；STL 不是上机文件）。";
        return mesh;
    }
    auto tris = readAsciiStlTriangles(path);
    if (!tris.has_value() || tris->empty()) {
        mesh.status = TaskPackRoleLoadStatus::UnreadableFile;
        mesh.detail = std::string("无法解析该次 ") + roleLabel + " 为三角网格，不显示凭空几何。";
        return mesh;
    }
    mesh.triangles = std::move(*tris);
    mesh.status = TaskPackRoleLoadStatus::ShownPlateFrame;
    mesh.detail = std::string("已按成形板系显示该次 ") + roleLabel + " 网格投影（俯视 XY）。三角面 " +
                  std::to_string(mesh.triangles.size()) + "。工艺几何预览；STL 只作几何交换，不是上机文件。";
    return mesh;
}

} // namespace

bool TaskPackRoleGeometrySet::hasAnyShownMesh() const noexcept {
    return partCompensated.status == TaskPackRoleLoadStatus::ShownPlateFrame ||
           support.status == TaskPackRoleLoadStatus::ShownPlateFrame ||
           compensation.status == TaskPackRoleLoadStatus::ShownPlateFrame;
}

std::optional<layout::RigidPoseMm>
parseFirstPassSourcePose(const std::filesystem::path& firstPassSourceAabbPath) {
    if (!std::filesystem::is_regular_file(firstPassSourceAabbPath)) {
        return std::nullopt;
    }
    std::ifstream in(firstPassSourceAabbPath);
    if (!in) {
        return std::nullopt;
    }

    bool hasTx = false;
    bool hasTy = false;
    bool hasTz = false;
    bool hasYaw = false;
    layout::RigidPoseMm pose;
    std::string line;
    while (std::getline(in, line)) {
        const std::string_view view = trimView(line);
        if (view.empty()) {
            continue;
        }
        if (const auto tx = fieldValue(view, "pose_tx")) {
            if (!parseDoubleToken(*tx, &pose.translation.x)) {
                return std::nullopt;
            }
            hasTx = true;
            continue;
        }
        if (const auto ty = fieldValue(view, "pose_ty")) {
            if (!parseDoubleToken(*ty, &pose.translation.y)) {
                return std::nullopt;
            }
            hasTy = true;
            continue;
        }
        if (const auto tz = fieldValue(view, "pose_tz")) {
            if (!parseDoubleToken(*tz, &pose.translation.z)) {
                return std::nullopt;
            }
            hasTz = true;
            continue;
        }
        if (const auto yaw = fieldValue(view, "pose_yaw")) {
            if (!parseDoubleToken(*yaw, &pose.yawRadians)) {
                return std::nullopt;
            }
            hasYaw = true;
            continue;
        }
    }
    if (!hasTx || !hasTy || !hasTz || !hasYaw) {
        return std::nullopt;
    }
    return pose;
}

std::optional<std::vector<TaskPackRoleTriangle>> readAsciiStlTriangles(const std::filesystem::path& stlPath) {
    std::ifstream in(stlPath);
    if (!in) {
        return std::nullopt;
    }
    std::vector<TaskPackRoleTriangle> triangles;
    std::string token;
    layout::Vec3Mm verts[3];
    int vertCount = 0;
    while (in >> token) {
        if (token != "vertex") {
            continue;
        }
        layout::Vec3Mm v;
        if (!(in >> v.x >> v.y >> v.z)) {
            return std::nullopt;
        }
        verts[vertCount++] = v;
        if (vertCount == 3) {
            triangles.push_back(TaskPackRoleTriangle{verts[0], verts[1], verts[2]});
            vertCount = 0;
        }
    }
    if (vertCount != 0) {
        return std::nullopt;
    }
    return triangles;
}

TaskPackRoleGeometrySet loadTaskPackRoleGeometry(const std::filesystem::path& taskPackDirectory) {
    TaskPackRoleGeometrySet set;
    set.taskPackDirectory = taskPackDirectory;
    set.partCompensated.kind = TaskPackRoleKind::PartCompensated;
    set.support.kind = TaskPackRoleKind::Support;
    set.compensation.kind = TaskPackRoleKind::Compensation;

    if (taskPackDirectory.empty()) {
        set.partCompensated.status = TaskPackRoleLoadStatus::Empty;
        set.partCompensated.detail = "尚未接到 opened 成功并已保存的任务包目录。";
        set.support.status = TaskPackRoleLoadStatus::Empty;
        set.support.detail = set.partCompensated.detail;
        set.compensation.status = TaskPackRoleLoadStatus::Empty;
        set.compensation.detail = set.partCompensated.detail;
        return set;
    }

    set.partCompensated =
        loadPlateFrameRole(TaskPackRoleKind::PartCompensated, taskPackDirectory / "part-compensated.stl",
                           "part-compensated.stl");
    set.support =
        loadPlateFrameRole(TaskPackRoleKind::Support, taskPackDirectory / "support.stl", "support.stl");

    const auto pose = parseFirstPassSourcePose(taskPackDirectory / "first-pass-source-aabb.txt");
    const auto compensationPath = taskPackDirectory / "compensation.stl";
    set.compensation.kind = TaskPackRoleKind::Compensation;

    if (!pose.has_value()) {
        set.poseFieldsComplete = false;
        set.compensation.status = TaskPackRoleLoadStatus::CompensationPoseUnavailable;
        set.compensation.triangles.clear();
        set.compensation.detail =
            "first-pass-source-aabb.txt 缺失、无法解析或 pose_tx/pose_ty/pose_tz/pose_yaw "
            "四个字段不全：不得把局部坐标的 compensation.stl 当作板系几何显示，本对照不显示。";
        return set;
    }

    set.poseFieldsComplete = true;
    set.compensationPose = *pose;

    if (!std::filesystem::is_regular_file(compensationPath)) {
        set.compensation.status = TaskPackRoleLoadStatus::MissingFile;
        set.compensation.detail = "未找到该次 compensation.stl。位姿已读到，但仍无法显示补偿体对照。";
        return set;
    }

    auto localTris = readAsciiStlTriangles(compensationPath);
    if (!localTris.has_value() || localTris->empty()) {
        set.compensation.status = TaskPackRoleLoadStatus::UnreadableFile;
        set.compensation.detail = "无法解析该次 compensation.stl，不把局部坐标体当板系叠画。";
        return set;
    }

    set.compensation.triangles.clear();
    set.compensation.triangles.reserve(localTris->size());
    for (const TaskPackRoleTriangle& local : *localTris) {
        set.compensation.triangles.push_back(transformTriangle(local, *pose));
    }
    set.compensation.status = TaskPackRoleLoadStatus::ShownPlateFrame;
    set.compensation.detail =
        "已用该次 first-pass-source-aabb.txt 的 pose_* 经 transformLocalPointYaw 正变换到成形板系后显示。"
        "产品成功路径上该第一遍位姿等于写出 compensation.stl 时的第二遍位姿。"
        "三角面 " +
        std::to_string(set.compensation.triangles.size()) +
        "。工艺几何预览；STL 只作几何交换，不是上机文件。";
    return set;
}

} // namespace steplens::slm::ui
