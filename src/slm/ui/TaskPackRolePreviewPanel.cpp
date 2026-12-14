#include "slm/ui/TaskPackRolePreviewPanel.h"

#include "slm/ui/TaskPackRoleMeshCanvas.h"

#include <QFrame>
#include <QLabel>
#include <QScrollArea>
#include <QVBoxLayout>

#include <string>

namespace steplens::slm::ui {

TaskPackRolePreviewPanel::TaskPackRolePreviewPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("taskPackRolePreviewPanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 8, 0, 0);

    m_banner =
        new QLabel(QStringLiteral("工艺几何预览（任务包三角色）— STL 只作几何交换，不是上机文件；"
                                  "面板内二维俯视投影，不是视口三维叠加；未验证；非已校准；非产品验收"),
                   this);
    m_banner->setObjectName(QStringLiteral("taskPackRolePreviewBanner"));
    m_banner->setWordWrap(true);
    layout->addWidget(m_banner);

    m_legend =
        new QLabel(QStringLiteral("三角色分开只读显示网格投影：part-compensated（蓝实线，成形板系）、"
                                  "support（橙虚线，仅该次 support.stl）、"
                                  "compensation（绿实线，先经该次位姿 transformLocalPointYaw 正变换到板系）。"
                                  "只读；不含支撑抑制/恢复/调整；不做方案 F；不做位移场伪彩。"),
                   this);
    m_legend->setObjectName(QStringLiteral("taskPackRolePreviewLegend"));
    m_legend->setWordWrap(true);
    layout->addWidget(m_legend);

    m_overallStatus = new QLabel(QStringLiteral("尚未接到 opened 成功并已保存的任务包三角色几何。"), this);
    m_overallStatus->setObjectName(QStringLiteral("taskPackRolePreviewOverallStatus"));
    m_overallStatus->setWordWrap(true);
    layout->addWidget(m_overallStatus);

    auto* scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("taskPackRolePreviewScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* body = new QWidget(scroll);
    body->setObjectName(QStringLiteral("taskPackRolePreviewBody"));
    auto* bodyLayout = new QVBoxLayout(body);

    m_partTitle = new QLabel(QStringLiteral("角色：part-compensated（成形板系）"), body);
    m_partTitle->setObjectName(QStringLiteral("taskPackRolePartTitle"));
    bodyLayout->addWidget(m_partTitle);
    m_partStatus = new QLabel(QStringLiteral("未加载。"), body);
    m_partStatus->setObjectName(QStringLiteral("taskPackRolePartStatus"));
    m_partStatus->setWordWrap(true);
    bodyLayout->addWidget(m_partStatus);
    m_partCanvas = new TaskPackRoleMeshCanvas(body);
    m_partCanvas->setObjectName(QStringLiteral("taskPackRolePartCanvas"));
    bodyLayout->addWidget(m_partCanvas);

    m_supportTitle = new QLabel(QStringLiteral("角色：support（成形板系；仅该次 support.stl）"), body);
    m_supportTitle->setObjectName(QStringLiteral("taskPackRoleSupportTitle"));
    bodyLayout->addWidget(m_supportTitle);
    m_supportStatus = new QLabel(QStringLiteral("未加载。"), body);
    m_supportStatus->setObjectName(QStringLiteral("taskPackRoleSupportStatus"));
    m_supportStatus->setWordWrap(true);
    bodyLayout->addWidget(m_supportStatus);
    m_supportCanvas = new TaskPackRoleMeshCanvas(body);
    m_supportCanvas->setObjectName(QStringLiteral("taskPackRoleSupportCanvas"));
    bodyLayout->addWidget(m_supportCanvas);

    m_compensationTitle =
        new QLabel(QStringLiteral("角色：compensation（变形局部系 → 板系正变换后显示）"), body);
    m_compensationTitle->setObjectName(QStringLiteral("taskPackRoleCompensationTitle"));
    bodyLayout->addWidget(m_compensationTitle);
    m_compensationStatus = new QLabel(QStringLiteral("未加载。"), body);
    m_compensationStatus->setObjectName(QStringLiteral("taskPackRoleCompensationStatus"));
    m_compensationStatus->setWordWrap(true);
    bodyLayout->addWidget(m_compensationStatus);
    m_compensationCanvas = new TaskPackRoleMeshCanvas(body);
    m_compensationCanvas->setObjectName(QStringLiteral("taskPackRoleCompensationCanvas"));
    bodyLayout->addWidget(m_compensationCanvas);

    bodyLayout->addStretch(1);
    scroll->setWidget(body);
    layout->addWidget(scroll, 1);
}

void TaskPackRolePreviewPanel::setTaskPackDirectory(const std::filesystem::path& taskPackDirectory) {
    applyGeometry(loadTaskPackRoleGeometry(taskPackDirectory));
}

void TaskPackRolePreviewPanel::clearPreview() {
    m_geometry.reset();
    if (m_partCanvas != nullptr) {
        m_partCanvas->clearMesh();
    }
    if (m_supportCanvas != nullptr) {
        m_supportCanvas->clearMesh();
    }
    if (m_compensationCanvas != nullptr) {
        m_compensationCanvas->clearMesh();
    }
    if (m_partStatus != nullptr) {
        m_partStatus->setText(QStringLiteral("已清空；打开新文件后不得继续显示上一份任务包几何。"));
    }
    if (m_supportStatus != nullptr) {
        m_supportStatus->setText(QStringLiteral("已清空。"));
    }
    if (m_compensationStatus != nullptr) {
        m_compensationStatus->setText(QStringLiteral("已清空。"));
    }
    setOverallStatus(QStringLiteral("已清空上一份任务包三角色预览（只读；非上机）。"));
}

bool TaskPackRolePreviewPanel::hasPreview() const noexcept {
    return m_geometry.has_value() && m_geometry->hasAnyShownMesh();
}

const std::optional<TaskPackRoleGeometrySet>& TaskPackRolePreviewPanel::geometrySet() const noexcept {
    return m_geometry;
}

void TaskPackRolePreviewPanel::applyGeometry(TaskPackRoleGeometrySet geometry) {
    m_geometry = std::move(geometry);
    const TaskPackRoleGeometrySet& g = *m_geometry;

    if (m_partStatus != nullptr) {
        m_partStatus->setText(QString::fromStdString(g.partCompensated.detail));
    }
    if (m_supportStatus != nullptr) {
        m_supportStatus->setText(QString::fromStdString(g.support.detail));
    }
    if (m_compensationStatus != nullptr) {
        m_compensationStatus->setText(QString::fromStdString(g.compensation.detail));
    }
    if (m_partCanvas != nullptr) {
        m_partCanvas->setRoleMesh(g.partCompensated);
    }
    if (m_supportCanvas != nullptr) {
        m_supportCanvas->setRoleMesh(g.support);
    }
    if (m_compensationCanvas != nullptr) {
        m_compensationCanvas->setRoleMesh(g.compensation);
    }

    if (g.taskPackDirectory.empty()) {
        setOverallStatus(QStringLiteral("尚未接到 opened 成功并已保存的任务包目录。"));
        return;
    }

    const std::u8string dirUtf8 = g.taskPackDirectory.u8string();
    const QString dir = QString::fromUtf8(reinterpret_cast<const char*>(dirUtf8.data()),
                                          static_cast<qsizetype>(dirUtf8.size()));
    if (!g.hasAnyShownMesh()) {
        setOverallStatus(QStringLiteral("已接到目录，但三角色网格均未能按板系显示：%1。"
                                        "位姿不全时不得把局部 compensation 当板系叠画。")
                             .arg(dir));
        return;
    }
    setOverallStatus(QStringLiteral("已显示该次任务包三角色网格投影（只读）。目录：%1。"
                                    "compensation 位姿字段齐全=%2。工艺几何预览；不是上机文件；"
                                    "不是视口三维叠加。")
                         .arg(dir)
                         .arg(g.poseFieldsComplete ? QStringLiteral("是") : QStringLiteral("否")));
}

void TaskPackRolePreviewPanel::setOverallStatus(const QString& text) {
    if (m_overallStatus != nullptr) {
        m_overallStatus->setText(text);
    }
}

} // namespace steplens::slm::ui
