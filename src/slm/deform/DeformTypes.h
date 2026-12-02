#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace steplens::slm::deform {

// 第一闸软件门用点与位移（毫米）。成果未验证，不是已校准精度。
struct Vec3Mm {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

struct ProbeDisplacement {
    Vec3Mm position;
    Vec3Mm displacement;
};

enum class SolvePhase : std::uint8_t {
    None = 0,
    Build = 1,
    Released = 2,
};

// 各向异性等效残应变（固有应变）试验张量。仅服务任务 A 软件门，不是 FS421M+TC4 已校准参数。
struct InherentStrain {
    double exx = 0.0; // 建造平面内（X）
    double eyy = 0.0; // 建造平面内（Y）
    double ezz = 0.0; // 建造方向（+Z）
};

// 设备层厚 0.06 mm；计算层可由若干设备层合并，合并不得写成设备将按合并层打印。
struct LayerSchedule {
    double deviceLayerMm = 0.06;
    int mergeDeviceLayers = 1; // >=1
    int computeLayerCount = 0;
    double computeLayerMm = 0.06;

    [[nodiscard]] std::string mergeRuleNote() const;
};

struct DisplacementField {
    SolvePhase phase = SolvePhase::None;
    std::vector<ProbeDisplacement> probes;

    [[nodiscard]] const ProbeDisplacement* findNearest(double x, double y, double z) const;
    [[nodiscard]] double maxAbsDisplacement() const;
};

// 均匀三轴缩放对照基线（sx=sy=sz）。仅作对照，不是交付方法，不得代替等效残应变法。
struct UniformScaleBaseline {
    double scale = 1.0;
    std::vector<ProbeDisplacement> probes;
};

struct CompensationBody {
    std::vector<Vec3Mm> points; // 名义点 - 释放后位移（取反）
};

} // namespace steplens::slm::deform
