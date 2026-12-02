#include "slm/slice/SlicePreview.h"

#include "slm/common/ProcessWindow.h"
#include "slm/layout/LayoutTypes.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace steplens::slm::slice {
namespace {

SliceCheckResult failEnvelope(EnvelopeVerdict verdict, const char* message) {
    SliceCheckResult result;
    result.status = SliceCheckStatus::EnvelopeFailed;
    result.envelopeVerdict = verdict;
    result.message = message;
    return result;
}

bool contourClosed(const SliceContour& c) {
    if (!c.closed || c.points.size() < 3) {
        return false;
    }
    const Vec2Mm& a = c.points.front();
    const Vec2Mm& b = c.points.back();
    return std::abs(a.x - b.x) <= 1e-9 && std::abs(a.y - b.y) <= 1e-9;
}

} // namespace

void SlicePreview::clear() {
    m_solids.clear();
    m_layers.clear();
    m_forceBrokenLayer = -1;
}

void SlicePreview::addSolidPrism(layout::WorldAabbMm worldBox) {
    m_solids.push_back(SolidPrismMm{std::move(worldBox)});
    m_layers.clear();
}

void SlicePreview::setForceBrokenContourOnLayer(int layerIndex) {
    m_forceBrokenLayer = layerIndex;
    m_layers.clear();
}

void SlicePreview::clearForcedBrokenContour() {
    m_forceBrokenLayer = -1;
    m_layers.clear();
}

double SlicePreview::layerThicknessMm() const noexcept {
    return ProcessWindowRecord::layerThicknessMm();
}

std::size_t SlicePreview::layerCount() const noexcept {
    return m_layers.size();
}

const std::vector<SliceLayer>& SlicePreview::layers() const noexcept {
    return m_layers;
}

const SliceLayer* SlicePreview::layerAt(std::size_t index) const noexcept {
    if (index >= m_layers.size()) {
        return nullptr;
    }
    return &m_layers[index];
}

layout::WorldAabbMm SlicePreview::overallAabb() const {
    layout::WorldAabbMm out{};
    bool first = true;
    for (const SolidPrismMm& solid : m_solids) {
        if (first) {
            out = solid.box;
            first = false;
            continue;
        }
        out.min.x = std::min(out.min.x, solid.box.min.x);
        out.min.y = std::min(out.min.y, solid.box.min.y);
        out.min.z = std::min(out.min.z, solid.box.min.z);
        out.max.x = std::max(out.max.x, solid.box.max.x);
        out.max.y = std::max(out.max.y, solid.box.max.y);
        out.max.z = std::max(out.max.z, solid.box.max.z);
    }
    return out;
}

SliceContour SlicePreview::rectangleContour(const layout::WorldAabbMm& box) const {
    SliceContour c;
    c.closed = true;
    c.points = {
        {box.min.x, box.min.y}, {box.max.x, box.min.y}, {box.max.x, box.max.y},
        {box.min.x, box.max.y}, {box.min.x, box.min.y},
    };
    return c;
}

SliceContour SlicePreview::brokenContour(const layout::WorldAabbMm& box) const {
    // 明显断开：未闭合折线，缺一边。
    SliceContour c;
    c.closed = false;
    c.points = {
        {box.min.x, box.min.y},
        {box.max.x, box.min.y},
        {box.max.x, box.max.y},
    };
    return c;
}

void SlicePreview::rebuildLayers() {
    m_layers.clear();
    if (m_solids.empty()) {
        return;
    }

    const double t = layerThicknessMm();
    const layout::WorldAabbMm aabb = overallAabb();
    const double z0 = aabb.min.z;
    const double z1 = aabb.max.z;
    if (!(t > 0.0) || !(z1 > z0)) {
        return;
    }

    const int n = std::max(1, static_cast<int>(std::ceil((z1 - z0) / t - 1e-12)));
    m_layers.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        SliceLayer layer;
        layer.index = i;
        layer.zBottomMm = z0 + static_cast<double>(i) * t;
        layer.zTopMm = layer.zBottomMm + t;
        layer.zMidMm = 0.5 * (layer.zBottomMm + layer.zTopMm);
        // 层中面须落在零件高度范围内才计入截面；仍保留层序供空层检测。
        if (layer.zMidMm >= z1) {
            continue;
        }

        for (const SolidPrismMm& solid : m_solids) {
            if (layer.zMidMm > solid.box.min.z + 1e-12 && layer.zMidMm < solid.box.max.z - 1e-12) {
                if (m_forceBrokenLayer == i) {
                    layer.contours.push_back(brokenContour(solid.box));
                } else {
                    layer.contours.push_back(rectangleContour(solid.box));
                }
            }
        }
        m_layers.push_back(std::move(layer));
    }
}

SliceCheckResult SlicePreview::check() const {
    SliceCheckResult result;
    if (std::string(deviceId()) != ProcessWindowRecord::device()) {
        result.status = SliceCheckStatus::WrongDevice;
        result.message = "设备标识必须是 FS421M";
        return result;
    }
    if (m_solids.empty()) {
        result.status = SliceCheckStatus::EmptyPlan;
        result.message = "内部切片预览为空";
        return result;
    }

    const layout::WorldAabbMm aabb = overallAabb();
    const EnvelopeVerdict extents = checkConservativeAabbExtentsMm(aabb.sizeX(), aabb.sizeY(), aabb.sizeZ());
    if (extents != EnvelopeVerdict::Accept) {
        return failEnvelope(extents, "夹具包围盒尺寸未通过保守包络规则（含 Z 不顶满 / 拒绝 1 m）");
    }
    if (aabb.min.x < 0.0 || aabb.min.y < 0.0 || aabb.min.z < 0.0 || aabb.max.x > BuildEnvelopeMm::kWidthX ||
        aabb.max.y > BuildEnvelopeMm::kDepthY) {
        return failEnvelope(EnvelopeVerdict::RejectExceedsXY, "夹具超出成形缸 XY 范围");
    }
    if (aabb.max.z > BuildEnvelopeMm::kHeightZ) {
        return failEnvelope(EnvelopeVerdict::RejectExceedsZ, "夹具 Z 超过成形缸 420 mm");
    }
    if (aabb.max.z == BuildEnvelopeMm::kHeightZ || aabb.sizeZ() == BuildEnvelopeMm::kHeightZ) {
        return failEnvelope(EnvelopeVerdict::RejectZTopFull, "夹具顶满成形缸 Z=420 mm");
    }

    if (m_layers.empty()) {
        result.status = SliceCheckStatus::EmptyPlan;
        result.message = "内部切片层序尚未生成";
        return result;
    }

    for (const SliceLayer& layer : m_layers) {
        if (layer.empty()) {
            result.status = SliceCheckStatus::EmptyLayer;
            result.message = "零件高度范围内出现空层";
            return result;
        }
        for (const SliceContour& c : layer.contours) {
            if (!contourClosed(c)) {
                result.status = SliceCheckStatus::Disconnection;
                result.message = "截面出现明显断开（轮廓未闭合）";
                return result;
            }
        }
    }

    result.status = SliceCheckStatus::Pass;
    result.message = "内部切片预览校核通过（未验证；非上机层片；非 CLI/SLC；非 MakeStar 可执行文件）";
    return result;
}

std::vector<std::uint8_t> SlicePreview::serializePreviewRecord() const {
    std::ostringstream out;
    out << "steplens-slm-slice-v1\n";
    out << "status=unverified;not-machine-ready-slice;not-CLI;not-SLC;not-MakeStar-executable\n";
    out << "device=" << deviceId() << "\n";
    out << "material=" << ProcessWindowRecord::material() << "\n";
    out << "layer_thickness_mm=" << layerThicknessMm() << "\n";
    out << "layer_merge=none;note=no-compute-layer-merge;not-device-print-layer\n";
    out << "envelope=成形缸-FS421M-425x425x420mm\n";
    out << "layer_count=" << m_layers.size() << "\n";
    for (const SliceLayer& layer : m_layers) {
        out << "layer index=" << layer.index << " z_bottom=" << layer.zBottomMm << " z_mid=" << layer.zMidMm
            << " z_top=" << layer.zTopMm << " contours=" << layer.contours.size()
            << " empty=" << (layer.empty() ? 1 : 0) << "\n";
        for (const SliceContour& c : layer.contours) {
            out << "  contour closed=" << (c.closed ? 1 : 0) << " points=" << c.points.size();
            for (const Vec2Mm& p : c.points) {
                out << " (" << p.x << "," << p.y << ")";
            }
            out << "\n";
        }
    }
    const std::string text = out.str();
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

SaveOutcome SlicePreview::saveCheckedPreviewAs(const TaskSession& session,
                                               const std::filesystem::path& target) const {
    const SliceCheckResult checked = check();
    if (!checked.mayExport()) {
        SaveOutcome outcome;
        outcome.reason = SaveRejectReason::IoFailure;
        return outcome;
    }
    return session.saveProcessResultAs(target, serializePreviewRecord());
}

} // namespace steplens::slm::slice
