#pragma once

#include <QWidget>

#include <filesystem>
#include <memory>

class QCheckBox;
class QLabel;

namespace steplens::slm::ui {

class ProcessOverlayChannel;
class SlicePreviewSectionPanel;
class TaskPackRolePreviewPanel;

// SLM 停靠面板：成形缸参考 + opened 内部切片预览 + 任务包三角色只读网格投影。
// 含内部切片预览与工艺几何预览（非上机）；不是排版/支撑编辑/上机工作台。
class SlmWorkbenchPanel final : public QWidget {
    Q_OBJECT

public:
    explicit SlmWorkbenchPanel(ProcessOverlayChannel* channel, QWidget* parent = nullptr);
    ~SlmWorkbenchPanel() override;

    SlmWorkbenchPanel(const SlmWorkbenchPanel&) = delete;
    SlmWorkbenchPanel& operator=(const SlmWorkbenchPanel&) = delete;

    [[nodiscard]] ProcessOverlayChannel* channel() const noexcept;
    [[nodiscard]] SlicePreviewSectionPanel* slicePreviewSectionPanel() const noexcept;
    [[nodiscard]] TaskPackRolePreviewPanel* taskPackRolePreviewPanel() const noexcept;
    [[nodiscard]] static QString frameworkTitle();

    // 把该次 opened 成功并已保存的任务包目录交给内部切片预览与三角色只读预览。
    void setOpenedSlicePreviewTaskPackDirectory(const std::filesystem::path& taskPackDirectory);
    void clearOpenedSlicePreview();

public slots:
    void setEnvelopeReferenceChecked(bool checked);
    void shutdownSessionUi();

private:
    void rebuildEnvelopeLabels();

    ProcessOverlayChannel* m_channel = nullptr;
    QLabel* m_banner = nullptr;
    QLabel* m_envelopeLabel = nullptr;
    QCheckBox* m_envelopeToggle = nullptr;
    SlicePreviewSectionPanel* m_slicePreviewPanel = nullptr;
    TaskPackRolePreviewPanel* m_taskPackRolePreviewPanel = nullptr;
};

} // namespace steplens::slm::ui
