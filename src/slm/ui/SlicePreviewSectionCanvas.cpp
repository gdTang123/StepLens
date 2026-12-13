#include "slm/ui/SlicePreviewSectionCanvas.h"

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

[[nodiscard]] Bounds2 layerBounds(const OpenedSlicePreviewLayer& layer) {
    Bounds2 b{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(),
              -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    bool any = false;
    for (const OpenedSlicePreviewContour& c : layer.contours) {
        for (const OpenedSlicePreviewPoint2Mm& p : c.points) {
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

} // namespace

SlicePreviewSectionCanvas::SlicePreviewSectionCanvas(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("slicePreviewSectionCanvas"));
    setMinimumHeight(180);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void SlicePreviewSectionCanvas::setLayer(const OpenedSlicePreviewLayer* layer) {
    if (layer == nullptr) {
        m_layer.reset();
    } else {
        m_layer = *layer;
    }
    update();
}

void SlicePreviewSectionCanvas::clearLayer() {
    m_layer.reset();
    update();
}

void SlicePreviewSectionCanvas::paintEvent(QPaintEvent* event) {
    QWidget::paintEvent(event);
    QPainter painter(this);
    painter.fillRect(rect(), QColor(245, 247, 250));
    painter.setRenderHint(QPainter::Antialiasing, true);

    if (!m_layer.has_value()) {
        painter.setPen(QColor(90, 96, 110));
        painter.drawText(rect().adjusted(8, 8, -8, -8), Qt::AlignCenter,
                         QStringLiteral("尚无内部切片预览层可显示"));
        return;
    }

    const OpenedSlicePreviewLayer& layer = *m_layer;
    if (layer.contours.empty()) {
        painter.setPen(QColor(90, 96, 110));
        painter.drawText(rect().adjusted(8, 8, -8, -8), Qt::AlignCenter,
                         QStringLiteral("本层无轮廓（空层）"));
        return;
    }

    const Bounds2 bounds = layerBounds(layer);
    const int margin = 12;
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

    auto mapPoint = [&](const OpenedSlicePreviewPoint2Mm& p) -> QPointF {
        const double x = originX + (p.x - bounds.minX) * scale;
        // 屏幕 Y 向下；世界 Y 向上。
        const double y = originY + usedH - (p.y - bounds.minY) * scale;
        return QPointF(x, y);
    };

    for (const OpenedSlicePreviewContour& contour : layer.contours) {
        if (contour.points.size() < 2) {
            continue;
        }
        QPen pen;
        if (contour.role == OpenedSlicePreviewContourRole::Support) {
            // 支撑：虚线，与补偿实体分开辨认；不并成一条。
            pen = QPen(QColor(180, 90, 40), 1.5, Qt::DashLine);
        } else {
            pen = QPen(QColor(30, 90, 160), 2.0, Qt::SolidLine);
        }
        painter.setPen(pen);
        QPolygonF poly;
        poly.reserve(static_cast<int>(contour.points.size()));
        for (const OpenedSlicePreviewPoint2Mm& p : contour.points) {
            poly << mapPoint(p);
        }
        if (contour.closed && poly.size() >= 2 && poly.first() != poly.last()) {
            poly << poly.first();
        }
        painter.drawPolyline(poly);
    }
}

} // namespace steplens::slm::ui
