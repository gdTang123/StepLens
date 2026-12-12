#pragma once

#include "slm/ui/OpenedSlicePreviewRecord.h"

#include <QWidget>

#include <filesystem>
#include <optional>

class QLabel;
class QSlider;

namespace steplens::slm::ui {

class SlicePreviewSectionCanvas;

// opened 内部切片预览的最小截面显示：层滑杆 + 面板内二维截面。
// 标明内部预览，不是上机层片。不做方案 F 可视化编辑。
class SlicePreviewSectionPanel final : public QWidget {
    Q_OBJECT

public:
    explicit SlicePreviewSectionPanel(QWidget* parent = nullptr);

    // 把该次任务包目录交给显示；读取 slice-preview-opened-brep.txt。
    void setTaskPackDirectory(const std::filesystem::path& taskPackDirectory);

    // 销毁前交出的同一份层轮廓（与 serializePreviewRecord 所依据层一致）。
    void setHandedRecord(OpenedSlicePreviewRecord record);

    void clearPreview();

    [[nodiscard]] std::size_t layerCount() const noexcept;
    [[nodiscard]] int currentLayerIndex() const noexcept;
    [[nodiscard]] bool hasPreview() const noexcept;

public slots:
    void onLayerSliderChanged(int value);

private:
    void applyRecord(OpenedSlicePreviewRecord record);
    void refreshLayerView();
    void setStatus(const QString& text);

    SlicePreviewSectionCanvas* m_canvas = nullptr;
    QSlider* m_layerSlider = nullptr;
    QLabel* m_banner = nullptr;
    QLabel* m_status = nullptr;
    QLabel* m_legend = nullptr;
    std::optional<OpenedSlicePreviewRecord> m_record;
};

} // namespace steplens::slm::ui
