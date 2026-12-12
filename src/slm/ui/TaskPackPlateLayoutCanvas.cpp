#include "slm/ui/TaskPackPlateLayoutCanvas.h"

#include "slm/ui/TaskPackPlateLayoutMap.h"

#include <QPaintEvent>
#include <QPainter>
#include <QPen>
#include <QSizePolicy>

namespace steplens::slm::ui {
namespace {

[[nodiscard]] QPen penForOverlayRole(TaskPackRoleKind kind) {
    // 只画边、半透明，避免后画角色把先画角色完全盖住而无法区分。
    switch (kind) {
    case TaskPackRoleKind::PartCompensated:
        return QPen(QColor(30, 90, 160, 210), 1.6, Qt::SolidLine);
    case TaskPackRoleKind::Support:
        return QPen(QColor(180, 90, 40, 200), 1.5, Qt::DashLine);
    case TaskPackRoleKind::Compensation:
        return QPen(QColor(30, 130, 70, 190), 1.4, Qt::DotLine);
    }
    return QPen(QColor(90, 96, 110, 180), 1.0, Qt::SolidLine);
}

void drawRoleEdges(QPainter& painter, const TaskPackRoleMesh& mesh, const PlateLayoutViewTransform& xform) {
    if (mesh.status != TaskPackRoleLoadStatus::ShownPlateFrame || mesh.triangles.empty()) {
        return;
    }
    painter.setPen(penForOverlayRole(mesh.kind));
    for (const TaskPackRoleTriangle& tri : mesh.triangles) {
        const PlateLayoutPixelPoint a = xform.mapPlateXy(tri.a.x, tri.a.y);
        const PlateLayoutPixelPoint b = xform.mapPlateXy(tri.b.x, tri.b.y);
        const PlateLayoutPixelPoint c = xform.mapPlateXy(tri.c.x, tri.c.y);
        const QPointF pa(a.x, a.y);
        const QPointF pb(b.x, b.y);
        const QPointF pc(c.x, c.y);
        painter.drawLine(pa, pb);
        painter.drawLine(pb, pc);
        painter.drawLine(pc, pa);
    }
}

} // namespace

TaskPackPlateLayoutCanvas::TaskPackPlateLayoutCanvas(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("taskPackPlateLayoutCanvas"));
    setMinimumHeight(220);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void TaskPackPlateLayoutCanvas::setGeometrySet(const TaskPackRoleGeometrySet& geometry) {
    m_geometry = geometry;
    update();
}

void TaskPackPlateLayoutCanvas::clearGeometry() {
    m_geometry.reset();
    update();
}

void TaskPackPlateLayoutCanvas::paintEvent(QPaintEvent* event) {
    QWidget::paintEvent(event);
    QPainter painter(this);
    painter.fillRect(rect(), QColor(245, 247, 250));
    painter.setRenderHint(QPainter::Antialiasing, true);

    const PlateLayoutViewTransform xform = computePlateLayoutViewTransform(width(), height(), kFixedMarginPx);
    if (xform.frameSizePx <= 1.0) {
        return;
    }

    const QRectF frameRect(xform.frameLeftPx, xform.frameTopPx, xform.frameSizePx, xform.frameSizePx);

    // 成形缸 XY 外框：固定 [0,425]×[0,425]，画面上正方形；不按角色范围改比例。
    painter.setPen(QPen(QColor(40, 48, 60), 2.0, Qt::SolidLine));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(frameRect);

    painter.setPen(QColor(70, 78, 92));
    painter.drawText(frameRect.adjusted(4, 4, -4, -4), Qt::AlignTop | Qt::AlignLeft,
                     QStringLiteral("成形缸 XY [0,%1]×[0,%2] mm（板系；Y 向上）")
                         .arg(plateLayoutEnvelopeWidthMm(), 0, 'f', 0)
                         .arg(plateLayoutEnvelopeDepthMm(), 0, 'f', 0));

    if (!m_geometry.has_value()) {
        painter.setPen(QColor(90, 96, 110));
        painter.drawText(rect().adjusted(8, 8, -8, -8), Qt::AlignCenter,
                         QStringLiteral("尚无 opened 任务包板系几何可排版俯视"));
        return;
    }

    const TaskPackRoleGeometrySet& g = *m_geometry;
    if (!g.hasAnyShownMesh()) {
        painter.setPen(QColor(90, 96, 110));
        painter.drawText(rect().adjusted(8, 8, -8, -8), Qt::AlignCenter | Qt::TextWordWrap,
                         QStringLiteral("该次任务包尚无已按板系显示的角色网格；"
                                        "位姿不全时不把局部 compensation 放入本俯视"));
        return;
    }

    // 先画 compensation，再 support，再 part；仅描边 + 不同线型/半透明，避免完全遮盖。
    drawRoleEdges(painter, g.compensation, xform);
    drawRoleEdges(painter, g.support, xform);
    drawRoleEdges(painter, g.partCompensated, xform);

    // 重描外框，保证越界网格不会把外框“画没”。
    painter.setPen(QPen(QColor(40, 48, 60), 2.0, Qt::SolidLine));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(frameRect);
}

} // namespace steplens::slm::ui
