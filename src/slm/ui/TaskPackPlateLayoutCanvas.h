#pragma once

#include "slm/ui/TaskPackRoleGeometry.h"

#include <QWidget>

#include <optional>

namespace steplens::slm::ui {

// 成形缸内排版位置只读俯视（方案 X）：Qt Widgets 自绘。
// 三套角色叠在同一俯视；外框固定成形缸 XY；不改 ViewerWidget，不链 occt_vis / TKOpenGl。
class TaskPackPlateLayoutCanvas final : public QWidget {
    Q_OBJECT

public:
    // 外框四周固定边距（像素），越界网格按同一比例画进边距；不得改外框毫米映射。
    static constexpr int kFixedMarginPx = 28;

    explicit TaskPackPlateLayoutCanvas(QWidget* parent = nullptr);

    // 复用方案 W 已加载的板系角色网格；不得另造网格、不得重切打开件。
    void setGeometrySet(const TaskPackRoleGeometrySet& geometry);
    void clearGeometry();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::optional<TaskPackRoleGeometrySet> m_geometry;
};

} // namespace steplens::slm::ui
