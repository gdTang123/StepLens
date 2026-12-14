#include "slm/ui/ProcessOverlayChannel.h"

#include "pipeline/SceneHost.h"

namespace steplens::slm::ui {

void ProcessOverlayChannel::attach(SceneHost* host, std::function<void()> requestRedraw) {
    m_host = host;
    m_requestRedraw = std::move(requestRedraw);
}

void ProcessOverlayChannel::detach() {
    clearProcessDisplayLayers();
    m_host = nullptr;
    m_requestRedraw = {};
}

bool ProcessOverlayChannel::attached() const noexcept {
    return m_host != nullptr;
}

void ProcessOverlayChannel::bindOriginalPath(std::filesystem::path path) {
    m_boundOriginalPath = std::move(path);
}

void ProcessOverlayChannel::clearBoundOriginalPath() {
    m_boundOriginalPath.clear();
}

const std::filesystem::path& ProcessOverlayChannel::boundOriginalPath() const noexcept {
    return m_boundOriginalPath;
}

void ProcessOverlayChannel::bindOpenedDocumentAabb(OpenedDocumentAabbResult summary) {
    m_openedAabb = std::move(summary);
}

void ProcessOverlayChannel::clearOpenedDocumentAabb() {
    m_openedAabb.reset();
    m_openedShapeMm.Nullify();
}

const std::optional<OpenedDocumentAabbResult>& ProcessOverlayChannel::openedDocumentAabb() const noexcept {
    return m_openedAabb;
}

void ProcessOverlayChannel::bindOpenedDocumentShape(OpenedDocumentShapeResult summary) {
    m_openedAabb = std::move(summary.aabb);
    m_openedShapeMm = std::move(summary.placedShapeMm);
}

void ProcessOverlayChannel::clearOpenedDocumentShape() {
    m_openedAabb.reset();
    m_openedShapeMm.Nullify();
}

bool ProcessOverlayChannel::hasOpenedDocumentShapeMm() const noexcept {
    return !m_openedShapeMm.IsNull();
}

const TopoDS_Shape& ProcessOverlayChannel::openedDocumentShapeMm() const noexcept {
    return m_openedShapeMm;
}

void ProcessOverlayChannel::setEnvelopeReferenceVisible(bool visible) {
    if (m_envelopeVisible == visible) {
        return;
    }
    m_envelopeVisible = visible;
    requestRedraw();
}

bool ProcessOverlayChannel::envelopeReferenceVisible() const noexcept {
    return m_envelopeVisible;
}

EnvelopeReferenceSpec ProcessOverlayChannel::envelopeReference() const noexcept {
    return EnvelopeReferenceSpec{};
}

void ProcessOverlayChannel::clearProcessDisplayLayers() {
    if (!m_envelopeVisible) {
        return;
    }
    m_envelopeVisible = false;
    requestRedraw();
}

std::uint32_t ProcessOverlayChannel::redrawRequestCount() const noexcept {
    return m_redrawRequests;
}

void ProcessOverlayChannel::requestRedraw() {
    ++m_redrawRequests;
    if (m_requestRedraw) {
        m_requestRedraw();
    }
    // 有意不调用 m_host->reset/clear/enqueue：SceneHost 当前只服务客户数模 MeshBatch，
    // 工艺参考层由本通道登记，避免误清已打开原件文档。
    static_cast<void>(m_host);
}

} // namespace steplens::slm::ui
