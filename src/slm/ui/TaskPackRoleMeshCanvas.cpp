#include "slm/ui/TaskPackRoleMeshCanvas.h"

#include <QPaintEvent>
#include <QPainter>
#include <QPen>
#include <QSizePolicy>

#include <algorithm>
#include <cmath>
#include <limits>

namespace steplens::slm::ui {
namespace {

struct Bounds2 {
    double minX = 0.0;
    double minY = 0.0;
    double maxX = 0.0;
    double maxY = 0.0;

    [[nodiscard]] bool valid() const noexcept {
        return maxX >= minX && maxY >= minY;
    }
};

[[nodiscard]] Bounds2 meshBoundsXy(const TaskPackRoleMesh& mesh) {
    Bounds2 b{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(),
              -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    bool any = false;
    for (const TaskPackRoleTriangle& t : mesh.triangles) {
        const layout::Vec3Mm points[3] = {t.a, t.b, t.c};
        for (const layout::Vec3Mm& p : points) {
            b.minX = std::min(b.minX, p.x);
            b.minY = std::min(b.minY, p.y);
            b.maxX = std::max(b.maxX, p.x);
            b.maxY = std::max(b.maxY, p.y);
            any = true;
        }
    }
    if (!any) {
        return Bounds2{0.0, 0.0, 1.0, 1.0};
    }
    if (b.maxX - b.minX < 1e-9) {
        b.minX -= 0.5;
        b.maxX += 0.5;
    }
    if (b.maxY - b.minY < 1e-9) {
        b.minY -= 0.5;
        b.maxY += 0.5;
    }
    return b;
}

[[nodiscard]] QPen penForRole(TaskPackRoleKind kind) {
    switch (kind) {
    case TaskPackRoleKind::PartCompensated:
        return QPen(QColor(30, 90, 160), 1.4, Qt::SolidLine);
    case TaskPackRoleKind::Support:
        return QPen(QColor(180, 90, 40), 1.4, Qt::DashLine);
    case TaskPackRoleKind::Compensation:
        return QPen(QColor(30, 130, 70), 1.4, Qt::SolidLine);
    }
    return QPen(QColor(90, 96, 110), 1.0, Qt::SolidLine);
}

[[nodiscard]] QString emptyMessage(const TaskPackRoleMesh& mesh) {
    switch (mesh.status) {
    case TaskPackRoleLoadStatus::Empty:
        return QStringLiteral("尚无该角色网格可显示");
    case TaskPackRoleLoadStatus::MissingFile:
        return QStringLiteral("缺少该次 STL，不显示凭空网格");
    case TaskPackRoleLoadStatus::UnreadableFile:
        return QStringLiteral("无法解析该次 STL 网格");
    case TaskPackRoleLoadStatus::CompensationPoseUnavailable:
        return QStringLiteral("位姿不全：不显示局部补偿体板系对照");
    case TaskPackRoleLoadStatus::ShownPlateFrame:
        return QStringLiteral("网格为空");
    }
    return QStringLiteral("不显示");
}

} // namespace

TaskPackRoleMeshCanvas::TaskPackRoleMeshCanvas(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("taskPackRoleMeshCanvas"));
    setMinimumHeight(140);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void TaskPackRoleMeshCanvas::setRoleMesh(const TaskPackRoleMesh& mesh) {
    m_mesh = mesh;
    update();
}

void TaskPackRoleMeshCanvas::clearMesh() {
    m_mesh.reset();
    update();
}

void TaskPackRoleMeshCanvas::paintEvent(QPaintEvent* event) {
    QWidget::paintEvent(event);
    QPainter painter(this);
    painter.fillRect(rect(), QColor(245, 247, 250));
    painter.setRenderHint(QPainter::Antialiasing, true);

    if (!m_mesh.has_value()) {
        painter.setPen(QColor(90, 96, 110));
        painter.drawText(rect().adjusted(8, 8, -8, -8), Qt::AlignCenter,
                         QStringLiteral("尚无工艺几何角色网格可显示"));
        return;
    }

    const TaskPackRoleMesh& mesh = *m_mesh;
    if (mesh.status != TaskPackRoleLoadStatus::ShownPlateFrame || mesh.triangles.empty()) {
        painter.setPen(QColor(90, 96, 110));
        painter.drawText(rect().adjusted(8, 8, -8, -8), Qt::AlignCenter | Qt::TextWordWrap,
                         emptyMessage(mesh));
        return;
    }

    const Bounds2 bounds = meshBoundsXy(mesh);
    const int margin = 10;
    const QRect area = rect().adjusted(margin, margin, -margin, -margin);
    if (area.width() <= 1 || area.height() <= 1 || !bounds.valid()) {
        return;
    }

    const double worldW = bounds.maxX - bounds.minX;
    const double worldH = bounds.maxY - bounds.minY;
    const double scale =
        std::min(static_cast<double>(area.width()) / worldW, static_cast<double>(area.height()) / worldH);
    const double usedW = worldW * scale;
    const double usedH = worldH * scale;
    const double originX = area.left() + (area.width() - usedW) * 0.5;
    const double originY = area.top() + (area.height() - usedH) * 0.5;

    auto mapPoint = [&](const layout::Vec3Mm& p) -> QPointF {
        const double x = originX + (p.x - bounds.minX) * scale;
        // 屏幕 Y 向下；成形板系 Y 向上。俯视投影忽略 Z。
        const double y = originY + usedH - (p.y - bounds.minY) * scale;
        return QPointF(x, y);
    };

    painter.setPen(penForRole(mesh.kind));
    for (const TaskPackRoleTriangle& t : mesh.triangles) {
        const QPointF a = mapPoint(t.a);
        const QPointF b = mapPoint(t.b);
        const QPointF c = mapPoint(t.c);
        painter.drawLine(a, b);
        painter.drawLine(b, c);
        painter.drawLine(c, a);
    }
}

} // namespace steplens::slm::ui
