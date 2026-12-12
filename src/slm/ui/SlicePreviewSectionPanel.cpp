#include "slm/ui/SlicePreviewSectionPanel.h"

#include "slm/ui/SlicePreviewSectionCanvas.h"

#include <QLabel>
#include <QSlider>
#include <QVBoxLayout>

namespace steplens::slm::ui {

SlicePreviewSectionPanel::SlicePreviewSectionPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("slicePreviewSectionPanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 8, 0, 0);

    m_banner = new QLabel(
        QStringLiteral("内部切片预览（截面）— 不是上机层片；非 CLI/SLC；非 MakeStar 可执行文件；未验证"),
        this);
    m_banner->setObjectName(QStringLiteral("slicePreviewSectionBanner"));
    m_banner->setWordWrap(true);
    layout->addWidget(m_banner);

    m_legend =
        new QLabel(QStringLiteral("实线：role=part（补偿实体/零件）。虚线：role=support（未抑制支撑）。"
                                  "被抑制支撑不出现；没有未抑制支撑时不凭空画支撑轮廓。"),
                   this);
    m_legend->setObjectName(QStringLiteral("slicePreviewSectionLegend"));
    m_legend->setWordWrap(true);
    layout->addWidget(m_legend);

    m_layerSlider = new QSlider(Qt::Horizontal, this);
    m_layerSlider->setObjectName(QStringLiteral("slicePreviewLayerSlider"));
    m_layerSlider->setEnabled(false);
    m_layerSlider->setMinimum(0);
    m_layerSlider->setMaximum(0);
    m_layerSlider->setPageStep(1);
    m_layerSlider->setSingleStep(1);
    connect(m_layerSlider, &QSlider::valueChanged, this, &SlicePreviewSectionPanel::onLayerSliderChanged);
    layout->addWidget(m_layerSlider);

    m_status = new QLabel(QStringLiteral("尚未接到 opened 成功并已保存的内部切片预览。"), this);
    m_status->setObjectName(QStringLiteral("slicePreviewSectionStatus"));
    m_status->setWordWrap(true);
    layout->addWidget(m_status);

    m_canvas = new SlicePreviewSectionCanvas(this);
    layout->addWidget(m_canvas, 1);
}

void SlicePreviewSectionPanel::setTaskPackDirectory(const std::filesystem::path& taskPackDirectory) {
    auto loaded = OpenedSlicePreviewRecord::loadFromTaskPackDirectory(taskPackDirectory);
    if (!loaded.has_value()) {
        clearPreview();
        setStatus(
            QStringLiteral("未能读取该次任务包下的 slice-preview-opened-brep.txt（内部预览，非上机）。"));
        return;
    }
    applyRecord(std::move(*loaded));
}

void SlicePreviewSectionPanel::setHandedRecord(OpenedSlicePreviewRecord record) {
    if (record.empty()) {
        clearPreview();
        setStatus(QStringLiteral("交出的层轮廓为空，不显示凭空支撑。"));
        return;
    }
    applyRecord(std::move(record));
}

void SlicePreviewSectionPanel::clearPreview() {
    m_record.reset();
    m_layerSlider->blockSignals(true);
    m_layerSlider->setEnabled(false);
    m_layerSlider->setMinimum(0);
    m_layerSlider->setMaximum(0);
    m_layerSlider->setValue(0);
    m_layerSlider->blockSignals(false);
    if (m_canvas != nullptr) {
        m_canvas->clearLayer();
    }
}

void SlicePreviewSectionPanel::onLayerSliderChanged(int value) {
    Q_UNUSED(value);
    refreshLayerView();
}

std::size_t SlicePreviewSectionPanel::layerCount() const noexcept {
    return m_record.has_value() ? m_record->layerCount() : 0;
}

int SlicePreviewSectionPanel::currentLayerIndex() const noexcept {
    return m_layerSlider != nullptr ? m_layerSlider->value() : 0;
}

bool SlicePreviewSectionPanel::hasPreview() const noexcept {
    return m_record.has_value() && !m_record->empty();
}

void SlicePreviewSectionPanel::applyRecord(OpenedSlicePreviewRecord record) {
    m_record = std::move(record);
    const int last = m_record->layerCount() == 0 ? 0 : static_cast<int>(m_record->layerCount() - 1);
    m_layerSlider->blockSignals(true);
    m_layerSlider->setEnabled(m_record->layerCount() > 0);
    m_layerSlider->setMinimum(0);
    m_layerSlider->setMaximum(last);
    m_layerSlider->setValue(0);
    m_layerSlider->blockSignals(false);
    refreshLayerView();
}

void SlicePreviewSectionPanel::refreshLayerView() {
    if (!m_record.has_value() || m_record->empty()) {
        setStatus(QStringLiteral("无内部切片预览可显示。"));
        if (m_canvas != nullptr) {
            m_canvas->clearLayer();
        }
        return;
    }
    const int index = m_layerSlider->value();
    const OpenedSlicePreviewLayer* layer = m_record->layerAt(static_cast<std::size_t>(index));
    if (layer == nullptr) {
        setStatus(QStringLiteral("层索引无效。"));
        if (m_canvas != nullptr) {
            m_canvas->clearLayer();
        }
        return;
    }

    std::size_t partCount = 0;
    std::size_t supportCount = 0;
    for (const OpenedSlicePreviewContour& c : layer->contours) {
        if (c.role == OpenedSlicePreviewContourRole::Support) {
            ++supportCount;
        } else {
            ++partCount;
        }
    }

    const QString source = m_record->loadedFromSavedFile()
                               ? QStringLiteral("已读该次保存的 slice-preview-opened-brep.txt")
                               : QStringLiteral("已用销毁前交出的同一份层轮廓");
    setStatus(QStringLiteral("%1。层 %2 / %3（index=%4，z_mid=%5 mm）。"
                             "part 轮廓 %6 条，support 轮廓 %7 条。内部预览，不是上机层片。")
                  .arg(source)
                  .arg(index + 1)
                  .arg(m_record->layerCount())
                  .arg(layer->index)
                  .arg(layer->zMidMm, 0, 'g', 12)
                  .arg(partCount)
                  .arg(supportCount));
    if (m_canvas != nullptr) {
        m_canvas->setLayer(layer);
    }
}

void SlicePreviewSectionPanel::setStatus(const QString& text) {
    if (m_status != nullptr) {
        m_status->setText(text);
    }
}

} // namespace steplens::slm::ui
