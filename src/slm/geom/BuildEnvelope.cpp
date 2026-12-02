#include "slm/geom/BuildEnvelope.h"

#include <cmath>

namespace steplens::slm {

EnvelopeVerdict checkConservativeAabbExtentsMm(double sizeX, double sizeY, double sizeZ) {
    if (!(sizeX > 0.0) || !(sizeY > 0.0) || !(sizeZ > 0.0) || !std::isfinite(sizeX) ||
        !std::isfinite(sizeY) || !std::isfinite(sizeZ)) {
        return EnvelopeVerdict::RejectNonPositive;
    }
    if (sizeX > BuildEnvelopeMm::kWidthX || sizeY > BuildEnvelopeMm::kDepthY) {
        return EnvelopeVerdict::RejectExceedsXY;
    }
    if (sizeZ > BuildEnvelopeMm::kHeightZ) {
        return EnvelopeVerdict::RejectExceedsZ;
    }
    if (sizeZ == BuildEnvelopeMm::kHeightZ) {
        return EnvelopeVerdict::RejectZTopFull;
    }
    return EnvelopeVerdict::Accept;
}

} // namespace steplens::slm
