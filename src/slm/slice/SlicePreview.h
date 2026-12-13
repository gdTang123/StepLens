#pragma once

#include "slm/common/TaskSession.h"
#include "slm/geom/BuildEnvelope.h"
#include "slm/slice/SliceTypes.h"

#include <TopoDS_Shape.hxx>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace steplens::slm::slice {

// 第一期内部切片预览与校核。未验证；非上机层片；非 CLI/SLC；非 MakeStar 可执行文件。
// 不做层合并；层厚取自 ProcessWindowRecord::layerThicknessMm()（0.06 mm）。
// opened 路径可持有成形板系毫米形体拷贝并做 B-Rep 水平截面；合成对照仍用 AABB 棱柱。
class SlicePreview {
public:
    [[nodiscard]] static constexpr const char* deviceId() noexcept {
        return ProcessWindowRecord::device();
    }

    void clear();

    // 加入合成实心棱柱（固定位姿夹具）。可叠加多段以构造 Z 向间隙（空层）。
    void addSolidPrism(layout::WorldAabbMm worldBox);

    // opened 路径：设置已摆放毫米形体拷贝。与合成 AABB 棱柱互斥；验收路径不得静默退回矩形。
    // 默认视为打开件截面源（单元对照）；工作流切补偿 Solid 时须再标 markSlicingCompensationSolid。
    // 可与第二遍未抑制支撑棱柱并存（支撑截面单独写入，不并入零件轮廓）。
    void setPlacedShapeMm(TopoDS_Shape shapeMm);
    void clearPlacedShapeMm();
    [[nodiscard]] bool hasPlacedShapeMm() const noexcept;

    // 最小扩展：标明当前已摆放形体是第二遍补偿 Solid（成功字样用），不改截面算法。
    void markSlicingCompensationSolid(bool enabled = true);
    [[nodiscard]] bool slicingCompensationSolid() const noexcept;

    // 写入第二遍未抑制支撑棱柱（localBox+pose）。仅放置形体路径叠加；合成 AABB 路径会清空。
    // 调用方须已排除 suppressed（例如 SupportPlan::exportableSupports()）。
    void setSupportPrisms(std::vector<SupportPrismMm> prisms);
    void clearSupportPrisms();
    [[nodiscard]] const std::vector<SupportPrismMm>& supportPrisms() const noexcept;

    // 测试夹具：强制某一层截面为明显断开（未闭合轮廓）。
    void setForceBrokenContourOnLayer(int layerIndex);
    void clearForcedBrokenContour();

    // 按锁定层厚切片。不做层合并。
    void rebuildLayers();

    [[nodiscard]] double layerThicknessMm() const noexcept;
    [[nodiscard]] std::size_t layerCount() const noexcept;
    [[nodiscard]] const std::vector<SliceLayer>& layers() const noexcept;
    [[nodiscard]] const SliceLayer* layerAt(std::size_t index) const noexcept;

    // 当前切片几何的世界 AABB（棱柱并集或形体包围盒；有放置形体时不含支撑）。
    [[nodiscard]] layout::WorldAabbMm overallAabb() const;

    // 仅包络尺寸/范围校核（可不依赖层序），用于避免顶满件先生成数千层。
    [[nodiscard]] SliceCheckResult checkEnvelopeOnly() const;

    [[nodiscard]] SliceCheckResult check() const;

    [[nodiscard]] std::vector<std::uint8_t> serializePreviewRecord() const;

    // 经任务会话另存；检查失败或原件保护失败时不得写出目标。
    [[nodiscard]] SaveOutcome saveCheckedPreviewAs(const TaskSession& session,
                                                   const std::filesystem::path& target) const;

private:
    [[nodiscard]] SliceContour rectangleContour(const layout::WorldAabbMm& box) const;
    [[nodiscard]] SliceContour brokenContour(const layout::WorldAabbMm& box) const;
    [[nodiscard]] SliceContour supportPrismContour(const SupportPrismMm& prism) const;
    void rebuildLayersFromPrisms();
    void rebuildLayersFromPlacedShape();
    [[nodiscard]] std::vector<SliceContour> sectionContoursAtZ(double zMidMm) const;
    void appendSupportContoursAtZ(double zMidMm, std::vector<SliceContour>& contours) const;
    [[nodiscard]] layout::WorldAabbMm placedShapeAabb() const;
    [[nodiscard]] double layerRangeZ0Mm() const;
    [[nodiscard]] double layerRangeZ1Mm() const;

    std::vector<SolidPrismMm> m_solids;
    std::vector<SupportPrismMm> m_supportPrisms;
    TopoDS_Shape m_placedShapeMm;
    std::vector<SliceLayer> m_layers;
    int m_forceBrokenLayer = -1;
    bool m_slicingCompensationSolid = false;
};

} // namespace steplens::slm::slice
