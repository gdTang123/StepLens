#pragma once

#include "slm/ui/TaskPackRoleGeometry.h"

#include <QWidget>

#include <filesystem>
#include <optional>

class QLabel;

namespace steplens::slm::ui {

class TaskPackRoleMeshCanvas;

// opened 任务包三角色几何的面板只读预览（方案 W）。
// 面板内二维俯视网格投影；不是视口三维 AIS 叠加；不做方案 F；不改 ViewerWidget。
class TaskPackRolePreviewPanel final : public QWidget {
    Q_OBJECT

public:
    explicit TaskPackRolePreviewPanel(QWidget* parent = nullptr);

    // 把该次 opened 成功并已保存的任务包目录交给显示；读三份 STL 与 first-pass-source-aabb.txt。
    void setTaskPackDirectory(const std::filesystem::path& taskPackDirectory);

    void clearPreview();

    [[nodiscard]] bool hasPreview() const noexcept;
    [[nodiscard]] const std::optional<TaskPackRoleGeometrySet>& geometrySet() const noexcept;

private:
    void applyGeometry(TaskPackRoleGeometrySet geometry);
    void setOverallStatus(const QString& text);

    QLabel* m_banner = nullptr;
    QLabel* m_legend = nullptr;
    QLabel* m_overallStatus = nullptr;
    QLabel* m_partTitle = nullptr;
    QLabel* m_partStatus = nullptr;
    QLabel* m_supportTitle = nullptr;
    QLabel* m_supportStatus = nullptr;
    QLabel* m_compensationTitle = nullptr;
    QLabel* m_compensationStatus = nullptr;
    TaskPackRoleMeshCanvas* m_partCanvas = nullptr;
    TaskPackRoleMeshCanvas* m_supportCanvas = nullptr;
    TaskPackRoleMeshCanvas* m_compensationCanvas = nullptr;
    std::optional<TaskPackRoleGeometrySet> m_geometry;
};

} // namespace steplens::slm::ui
