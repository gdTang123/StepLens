#pragma once

#include "slm/common/TaskSession.h"
#include "slm/export/TaskPackTypes.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace steplens::slm::export_ {

// 面向 BuildStar 的工艺几何任务包骨架。未验证；STL 仅工艺几何交换，非上机、非建造包。
// 不写 .FAR / CLI / SLC / 未公开规范建造包。
class TaskPack {
public:
    void clear();

    void setRoleBox(TaskPackRole role, layout::WorldAabbMm worldBox);
    // 为角色挂已生成的 ASCII STL 字节；envelopeAabb 仅用于包络/干涉检查。
    void setRoleMeshStl(TaskPackRole role, layout::WorldAabbMm envelopeAabb,
                        std::vector<std::uint8_t> asciiStlBytes);
    [[nodiscard]] const RoleMeshBox* role(TaskPackRole role) const noexcept;

    [[nodiscard]] TaskPackCheckResult check() const;

    [[nodiscard]] std::vector<std::uint8_t> serializeManifest(const TaskSession& session) const;

    // 另存任务包目录：三分文件 STL + 说明。检查失败或原件保护失败时不得写出目标文件。
    [[nodiscard]] SaveOutcome saveCheckedPackDirectory(const TaskSession& session,
                                                       const std::filesystem::path& directory) const;

private:
    [[nodiscard]] RoleMeshBox& mutableRole(TaskPackRole role);
    [[nodiscard]] bool allRolesPresent() const noexcept;

    RoleMeshBox m_part;
    RoleMeshBox m_support;
    RoleMeshBox m_compensation;
};

} // namespace steplens::slm::export_
