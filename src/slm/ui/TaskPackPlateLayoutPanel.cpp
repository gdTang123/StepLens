#include "slm/ui/TaskPackPlateLayoutPanel.h"

#include "slm/ui/TaskPackPlateLayoutCanvas.h"
#include "slm/ui/TaskPackPlateLayoutMap.h"

#include <QLabel>
#include <QVBoxLayout>

#include <string>

namespace steplens::slm::ui {

TaskPackPlateLayoutPanel::TaskPackPlateLayoutPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("taskPackPlateLayoutPanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 8, 0, 0);

    m_banner =
        new QLabel(QStringLiteral("工艺几何的排版位置预览（成形缸俯视）— STL 只作几何交换，不是上机文件；"
                                  "不是视口三维叠加已经完成；未验证；非已校准；非产品验收"),
                   this);
    m_banner->setObjectName(QStringLiteral("taskPackPlateLayoutBanner"));
    m_banner->setWordWrap(true);
    layout->addWidget(m_banner);

    m_legend =
        new QLabel(QStringLiteral("同一俯视叠画（板系坐标；外框固定 %1×%2 mm 正方形映射）："
                                  "part-compensated（蓝实线）、support（橙虚线，含伸出零件包围盒部分）、"
                                  "compensation（绿点线，仅位姿齐全且已 transformLocalPointYaw 到板系时）。"
                                  "只读；不做方案 F；不做排版/支撑编辑；不做位移场伪彩。")
                       .arg(plateLayoutEnvelopeWidthMm(), 0, 'f', 0)
                       .arg(plateLayoutEnvelopeDepthMm(), 0, 'f', 0),
                   this);
    m_legend->setObjectName(QStringLiteral("taskPackPlateLayoutLegend"));
    m_legend->setWordWrap(true);
    layout->addWidget(m_legend);

    m_status = new QLabel(QStringLiteral("尚未接到方案 W 已加载的板系角色网格。"), this);
    m_status->setObjectName(QStringLiteral("taskPackPlateLayoutStatus"));
    m_status->setWordWrap(true);
    layout->addWidget(m_status);

    m_canvas = new TaskPackPlateLayoutCanvas(this);
    layout->addWidget(m_canvas, 1);
}

void TaskPackPlateLayoutPanel::setGeometrySet(const TaskPackRoleGeometrySet& geometry) {
    m_geometry = geometry;
    if (m_canvas != nullptr) {
        m_canvas->setGeometrySet(geometry);
    }

    if (geometry.taskPackDirectory.empty()) {
        setStatus(QStringLiteral("尚未接到 opened 成功并已保存的任务包目录。"));
        return;
    }

    const std::u8string dirUtf8 = geometry.taskPackDirectory.u8string();
    const QString dir = QString::fromUtf8(reinterpret_cast<const char*>(dirUtf8.data()),
                                          static_cast<qsizetype>(dirUtf8.size()));

    const bool partOk = geometry.partCompensated.status == TaskPackRoleLoadStatus::ShownPlateFrame;
    const bool supportOk = geometry.support.status == TaskPackRoleLoadStatus::ShownPlateFrame;
    const bool compOk = geometry.compensation.status == TaskPackRoleLoadStatus::ShownPlateFrame;

    if (!geometry.hasAnyShownMesh()) {
        setStatus(QStringLiteral("已接到目录，但尚无板系网格可放入成形缸俯视：%1。"
                                 "位姿缺失/无法解析/四字段不全时不把局部 compensation 放入本俯视。")
                      .arg(dir));
        return;
    }

    setStatus(QStringLiteral("已叠画该次排版位置俯视（只读）。目录：%1。"
                             "part=%2；support=%3；compensation=%4（位姿字段齐全=%5）。"
                             "工艺几何预览；STL 不是上机文件；不是视口三维叠加。")
                  .arg(dir)
                  .arg(partOk ? QStringLiteral("已画") : QStringLiteral("未画"))
                  .arg(supportOk ? QStringLiteral("已画") : QStringLiteral("未画"))
                  .arg(compOk ? QStringLiteral("已画") : QStringLiteral("未画"))
                  .arg(geometry.poseFieldsComplete ? QStringLiteral("是") : QStringLiteral("否")));
}

void TaskPackPlateLayoutPanel::clearPreview() {
    m_geometry.reset();
    if (m_canvas != nullptr) {
        m_canvas->clearGeometry();
    }
    setStatus(QStringLiteral("已清空成形缸排版俯视（与方案 W 三角色预览一并清空；只读；非上机）。"));
}

bool TaskPackPlateLayoutPanel::hasPreview() const noexcept {
    return m_geometry.has_value() && m_geometry->hasAnyShownMesh();
}

void TaskPackPlateLayoutPanel::setStatus(const QString& text) {
    if (m_status != nullptr) {
        m_status->setText(text);
    }
}

} // namespace steplens::slm::ui
