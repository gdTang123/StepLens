#pragma once

#include "slm/ui/OpenedSlicePreviewRecord.h"

#include <QWidget>

#include <optional>

namespace steplens::slm::ui {

// 面板内二维截面：用 QPainter 画当前层闭合轮廓。不改 ViewerWidget，不链 occt_vis / TKOpenGl。
class SlicePreviewSectionCanvas final : public QWidget {
    Q_OBJECT

public:
    explicit SlicePreviewSectionCanvas(QWidget* parent = nullptr);

    void setLayer(const OpenedSlicePreviewLayer* layer);
    void clearLayer();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::optional<OpenedSlicePreviewLayer> m_layer;
};

} // namespace steplens::slm::ui
