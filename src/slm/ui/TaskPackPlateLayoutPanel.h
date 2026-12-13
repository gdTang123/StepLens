#pragma once

#include "slm/ui/TaskPackRoleGeometry.h"

#include <QWidget>

#include <optional>

class QLabel;

namespace steplens::slm::ui {

class TaskPackPlateLayoutCanvas;

// opened 任务包在成形缸内的排版位置只读俯视（方案 X）。
// 复用方案 W 已加载的板系角色网格；面板内 Qt 自绘；不是视口三维 AIS 叠加；不做排版编辑。
class TaskPackPlateLayoutPanel final : public QWidget {
    Q_OBJECT

public:
    explicit TaskPackPlateLayoutPanel(QWidget* parent = nullptr);

    // 同一份已加载几何交给本俯视；不得另造网格。
    void setGeometrySet(const TaskPackRoleGeometrySet& geometry);
    void clearPreview();

    [[nodiscard]] bool hasPreview() const noexcept;

private:
    void setStatus(const QString& text);

    QLabel* m_banner = nullptr;
    QLabel* m_legend = nullptr;
    QLabel* m_status = nullptr;
    TaskPackPlateLayoutCanvas* m_canvas = nullptr;
    std::optional<TaskPackRoleGeometrySet> m_geometry;
};

} // namespace steplens::slm::ui
