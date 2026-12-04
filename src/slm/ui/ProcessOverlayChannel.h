#pragma once

#include "slm/geom/BuildEnvelope.h"
#include "slm/ui/OpenedDocumentAabb.h"
#include "slm/ui/OpenedDocumentShape.h"

#include <TopoDS_Shape.hxx>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace steplens {
class SceneHost;
}

namespace steplens::slm::ui {

// 成形缸公开尺寸参考（毫米）。数值只读自已锁定常数，本通道不发明余量。
struct EnvelopeReferenceSpec {
    double widthXMm = BuildEnvelopeMm::kWidthX;
    double depthYMm = BuildEnvelopeMm::kDepthY;
    double publicHeightZMm = BuildEnvelopeMm::kHeightZ;
    // 确认含基板争议前：Z 不得顶满 publicHeightZMm，也不得使用 1 m。
    bool rejectsTopFullZ = true;
    bool rejectsOneMeter = true;
};

// 只读工艺显示叠加通道（框架）。
// 优先持有 ViewerWidget::sceneHost() 与 redraw() 的窄引用；本包不调用 SceneHost::reset/clear/enqueue，
// 不改写客户 DocumentModel，也不向原件路径写盘。3D AIS 线框留给后续显示包。
class ProcessOverlayChannel {
public:
    ProcessOverlayChannel() = default;

    void attach(SceneHost* host, std::function<void()> requestRedraw);
    void detach();
    [[nodiscard]] bool attached() const noexcept;

    // 仅记录原件路径用于保护旁证；通道从不向该路径写出。
    void bindOriginalPath(std::filesystem::path path);
    void clearBoundOriginalPath();
    [[nodiscard]] const std::filesystem::path& boundOriginalPath() const noexcept;

    // 薄接线：缓存已打开文档 AABB 摘要；不跑主路径、不写盘、不改 SceneHost。
    void bindOpenedDocumentAabb(OpenedDocumentAabbResult summary);
    void clearOpenedDocumentAabb();
    [[nodiscard]] const std::optional<OpenedDocumentAabbResult>& openedDocumentAabb() const noexcept;

    // 薄接线：缓存成形板系毫米形体拷贝（工艺自有，非活文档 TShape）。
    void bindOpenedDocumentShape(OpenedDocumentShapeResult summary);
    void clearOpenedDocumentShape();
    [[nodiscard]] bool hasOpenedDocumentShapeMm() const noexcept;
    [[nodiscard]] const TopoDS_Shape& openedDocumentShapeMm() const noexcept;

    void setEnvelopeReferenceVisible(bool visible);
    [[nodiscard]] bool envelopeReferenceVisible() const noexcept;
    [[nodiscard]] EnvelopeReferenceSpec envelopeReference() const noexcept;

    // 清除本通道登记的工艺显示层请求；不触碰磁盘、不调用 SceneHost::reset/clear。
    void clearProcessDisplayLayers();

    [[nodiscard]] std::uint32_t redrawRequestCount() const noexcept;
    [[nodiscard]] bool hostMutatingCallsForbidden() const noexcept {
        return true;
    }

private:
    void requestRedraw();

    SceneHost* m_host = nullptr;
    std::function<void()> m_requestRedraw;
    std::filesystem::path m_boundOriginalPath;
    std::optional<OpenedDocumentAabbResult> m_openedAabb;
    TopoDS_Shape m_openedShapeMm;
    bool m_envelopeVisible = false;
    std::uint32_t m_redrawRequests = 0;
};

} // namespace steplens::slm::ui
