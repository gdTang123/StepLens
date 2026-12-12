#pragma once

#include "slm/ui/TaskPackRoleGeometry.h"

#include <QWidget>

#include <optional>

namespace steplens::slm::ui {

// 面板内二维俯视投影：用 QPainter 画三角网格边。不改 ViewerWidget，不链 occt_vis / TKOpenGl。
class TaskPackRoleMeshCanvas final : public QWidget {
    Q_OBJECT

public:
    explicit TaskPackRoleMeshCanvas(QWidget* parent = nullptr);

    void setRoleMesh(const TaskPackRoleMesh& mesh);
    void clearMesh();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::optional<TaskPackRoleMesh> m_mesh;
};

} // namespace steplens::slm::ui
