#include "slm/geom/BuildEnvelope.h"

#include <gtest/gtest.h>

TEST(SlmBuildEnvelope, PublicConstants) {
    EXPECT_DOUBLE_EQ(steplens::slm::BuildEnvelopeMm::kWidthX, 425.0);
    EXPECT_DOUBLE_EQ(steplens::slm::BuildEnvelopeMm::kDepthY, 425.0);
    EXPECT_DOUBLE_EQ(steplens::slm::BuildEnvelopeMm::kHeightZ, 420.0);
    EXPECT_DOUBLE_EQ(steplens::slm::BuildEnvelopeMm::kForbiddenOneMeter, 1000.0);
}

TEST(SlmBuildEnvelope, RejectsOneMeterAndTopFullHeight) {
    using steplens::slm::checkConservativeAabbExtentsMm;
    using steplens::slm::EnvelopeVerdict;

    EXPECT_EQ(checkConservativeAabbExtentsMm(100.0, 100.0, 1000.0), EnvelopeVerdict::RejectExceedsZ);
    EXPECT_EQ(checkConservativeAabbExtentsMm(100.0, 100.0, 420.0), EnvelopeVerdict::RejectZTopFull);
    EXPECT_EQ(checkConservativeAabbExtentsMm(100.0, 100.0, 420.1), EnvelopeVerdict::RejectExceedsZ);
}

TEST(SlmBuildEnvelope, AcceptsConservativeHeightBelow420) {
    using steplens::slm::checkConservativeAabbExtentsMm;
    using steplens::slm::EnvelopeVerdict;

    EXPECT_EQ(checkConservativeAabbExtentsMm(425.0, 425.0, 419.9), EnvelopeVerdict::Accept);
    EXPECT_EQ(checkConservativeAabbExtentsMm(10.0, 10.0, 1.0), EnvelopeVerdict::Accept);
    EXPECT_EQ(checkConservativeAabbExtentsMm(426.0, 10.0, 10.0), EnvelopeVerdict::RejectExceedsXY);
    EXPECT_EQ(checkConservativeAabbExtentsMm(0.0, 10.0, 10.0), EnvelopeVerdict::RejectNonPositive);
}
