#pragma once

#include <QWidget>

#include <memory>

class QCheckBox;
class QLabel;

namespace steplens::slm::ui {

class ProcessOverlayChannel;

// SLM 停靠面板框架：参考显示入口，不是排版/支撑/切片/上机工作台。
class SlmWorkbenchPanel final : public QWidget {
    Q_OBJECT

public:
    explicit SlmWorkbenchPanel(ProcessOverlayChannel* channel, QWidget* parent = nullptr);
    ~SlmWorkbenchPanel() override;

    SlmWorkbenchPanel(const SlmWorkbenchPanel&) = delete;
    SlmWorkbenchPanel& operator=(const SlmWorkbenchPanel&) = delete;

    [[nodiscard]] ProcessOverlayChannel* channel() const noexcept;
    [[nodiscard]] static QString frameworkTitle();

public slots:
    void setEnvelopeReferenceChecked(bool checked);
    void shutdownSessionUi();

private:
    void rebuildEnvelopeLabels();

    ProcessOverlayChannel* m_channel = nullptr;
    QLabel* m_banner = nullptr;
    QLabel* m_envelopeLabel = nullptr;
    QCheckBox* m_envelopeToggle = nullptr;
};

} // namespace steplens::slm::ui
