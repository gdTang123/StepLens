#pragma once

#include "slm/common/TaskSession.h"
#include "slm/geom/BuildEnvelope.h"
#include "slm/slice/SliceTypes.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace steplens::slm::slice {

// 第一期内部切片预览与校核。未验证；非上机层片；非 CLI/SLC；非 MakeStar 可执行文件。
// 不做层合并；层厚取自 ProcessWindowRecord::layerThicknessMm()（0.06 mm）。
class SlicePreview {
public:
    [[nodiscard]] static constexpr const char* deviceId() noexcept {
        return ProcessWindowRecord::device();
    }

    void clear();

    // 加入合成实心棱柱（固定位姿夹具）。可叠加多段以构造 Z 向间隙（空层）。
    void addSolidPrism(layout::WorldAabbMm worldBox);

    // 测试夹具：强制某一层截面为明显断开（未闭合轮廓）。
    void setForceBrokenContourOnLayer(int layerIndex);
    void clearForcedBrokenContour();

    // 按锁定层厚切片。不做层合并。
    void rebuildLayers();

    [[nodiscard]] double layerThicknessMm() const noexcept;
    [[nodiscard]] std::size_t layerCount() const noexcept;
    [[nodiscard]] const std::vector<SliceLayer>& layers() const noexcept;
    [[nodiscard]] const SliceLayer* layerAt(std::size_t index) const noexcept;

    [[nodiscard]] SliceCheckResult check() const;

    [[nodiscard]] std::vector<std::uint8_t> serializePreviewRecord() const;

    // 经任务会话另存；检查失败或原件保护失败时不得写出目标。
    [[nodiscard]] SaveOutcome saveCheckedPreviewAs(const TaskSession& session,
                                                   const std::filesystem::path& target) const;

private:
    [[nodiscard]] layout::WorldAabbMm overallAabb() const;
    [[nodiscard]] SliceContour rectangleContour(const layout::WorldAabbMm& box) const;
    [[nodiscard]] SliceContour brokenContour(const layout::WorldAabbMm& box) const;

    std::vector<SolidPrismMm> m_solids;
    std::vector<SliceLayer> m_layers;
    int m_forceBrokenLayer = -1;
};

} // namespace steplens::slm::slice
