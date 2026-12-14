#include "slm/deform/DeformTypes.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>

namespace steplens::slm::deform {

std::string LayerSchedule::mergeRuleNote() const {
    std::ostringstream out;
    out << "device_layer_mm=" << deviceLayerMm << "; merge_device_layers=" << mergeDeviceLayers
        << "; compute_layer_mm=" << computeLayerMm << "; compute_layer_count=" << computeLayerCount
        << "; note=layer-merge-for-computation-only;not-device-print-layer";
    return out.str();
}

const ProbeDisplacement* DisplacementField::findNearest(double x, double y, double z) const {
    const ProbeDisplacement* best = nullptr;
    double bestD2 = std::numeric_limits<double>::infinity();
    for (const ProbeDisplacement& p : probes) {
        const double dx = p.position.x - x;
        const double dy = p.position.y - y;
        const double dz = p.position.z - z;
        const double d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < bestD2) {
            bestD2 = d2;
            best = &p;
        }
    }
    return best;
}

double DisplacementField::maxAbsDisplacement() const {
    double m = 0.0;
    for (const ProbeDisplacement& p : probes) {
        const double ax = std::abs(p.displacement.x);
        const double ay = std::abs(p.displacement.y);
        const double az = std::abs(p.displacement.z);
        m = std::max(m, std::max(ax, std::max(ay, az)));
        const double mag =
            std::sqrt(p.displacement.x * p.displacement.x + p.displacement.y * p.displacement.y +
                      p.displacement.z * p.displacement.z);
        m = std::max(m, mag);
    }
    return m;
}

} // namespace steplens::slm::deform
