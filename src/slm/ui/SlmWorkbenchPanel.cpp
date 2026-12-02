#include "slm/ui/SlmWorkbenchPanel.h"

#include "slm/ui/ProcessOverlayChannel.h"

#include <QCheckBox>
#include <QLabel>
#include <QVBoxLayout>

namespace steplens::slm::ui {

QString SlmWorkbenchPanel::frameworkTitle() {
    return QStringLiteral("SLM 参考显示（框架）— 非排版/非上机");
}

SlmWorkbenchPanel::SlmWorkbenchPanel(ProcessOverlayChannel* channel, QWidget* parent)
    : QWidget(parent), m_channel(channel) {
    setObjectName(QStringLiteral("slmWorkbenchPanel"));
    auto* layout = new QVBoxLayout(this);
    m_banner = new QLabel(frameworkTitle(), this);
    m_banner->setObjectName(QStringLiteral("slmWorkbenchBanner"));
    m_banner->setWordWrap(true);
    layout->addWidget(m_banner);

    auto* note = new QLabel(
        QStringLiteral("本面板仅为工作台参考框架：显示已锁定成形缸公开尺寸与保守高度规则。"
                       "不含排版、自动支撑、切片或可上机导出。关闭本面板不会改写磁盘上的客户原件。"),
        this);
    note->setObjectName(QStringLiteral("slmWorkbenchNote"));
    note->setWordWrap(true);
    layout->addWidget(note);

    m_envelopeLabel = new QLabel(this);
    m_envelopeLabel->setObjectName(QStringLiteral("slmEnvelopeReferenceLabel"));
    m_envelopeLabel->setWordWrap(true);
    layout->addWidget(m_envelopeLabel);

    m_envelopeToggle = new QCheckBox(QStringLiteral("显示成形缸参考（通道登记，框架）"), this);
    m_envelopeToggle->setObjectName(QStringLiteral("slmEnvelopeReferenceToggle"));
    connect(m_envelopeToggle, &QCheckBox::toggled, this, &SlmWorkbenchPanel::setEnvelopeReferenceChecked);
    layout->addWidget(m_envelopeToggle);
    layout->addStretch(1);

    rebuildEnvelopeLabels();
    if (m_channel != nullptr) {
        m_envelopeToggle->setChecked(m_channel->envelopeReferenceVisible());
    }
}

SlmWorkbenchPanel::~SlmWorkbenchPanel() {
    shutdownSessionUi();
}

ProcessOverlayChannel* SlmWorkbenchPanel::channel() const noexcept {
    return m_channel;
}

void SlmWorkbenchPanel::setEnvelopeReferenceChecked(bool checked) {
    if (m_channel == nullptr) {
        return;
    }
    m_channel->setEnvelopeReferenceVisible(checked);
    rebuildEnvelopeLabels();
}

void SlmWorkbenchPanel::shutdownSessionUi() {
    if (m_channel == nullptr) {
        return;
    }
    m_channel->clearProcessDisplayLayers();
    m_channel->detach();
    // 关闭任务会话/面板：不改磁盘上的客户原件（通道无写盘 API）。
}

void SlmWorkbenchPanel::rebuildEnvelopeLabels() {
    const EnvelopeReferenceSpec spec =
        m_channel != nullptr ? m_channel->envelopeReference() : EnvelopeReferenceSpec{};
    m_envelopeLabel->setText(
        QStringLiteral("成形缸公开尺寸（参考）：%1 × %2 × %3 mm\n"
                       "保守规则：Z 不得超过 %3 mm，且不得按满幅 %3 mm 顶满；不得使用 1 m。\n"
                       "参考层登记：%4")
            .arg(spec.widthXMm, 0, 'f', 0)
            .arg(spec.depthYMm, 0, 'f', 0)
            .arg(spec.publicHeightZMm, 0, 'f', 0)
            .arg(m_channel != nullptr && m_channel->envelopeReferenceVisible()
                     ? QStringLiteral("已开启（框架通道）")
                     : QStringLiteral("未开启")));
}

} // namespace steplens::slm::ui
