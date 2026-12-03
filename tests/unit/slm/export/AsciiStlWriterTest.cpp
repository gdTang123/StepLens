#include "slm/export/AsciiStlWriter.h"
#include "slm/layout/LayoutTypes.h"

#include <cmath>
#include <gtest/gtest.h>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct Facet {
    double nx = 0.0;
    double ny = 0.0;
    double nz = 0.0;
    double ax = 0.0;
    double ay = 0.0;
    double az = 0.0;
    double bx = 0.0;
    double by = 0.0;
    double bz = 0.0;
    double cx = 0.0;
    double cy = 0.0;
    double cz = 0.0;
};

std::vector<Facet> parseFacets(const std::string& text) {
    std::vector<Facet> facets;
    std::istringstream in(text);
    std::string token;
    while (in >> token) {
        if (token != "facet") {
            continue;
        }
        Facet f;
        in >> token; // normal
        in >> f.nx >> f.ny >> f.nz;
        in >> token >> token; // outer loop
        in >> token >> f.ax >> f.ay >> f.az;
        in >> token >> f.bx >> f.by >> f.bz;
        in >> token >> f.cx >> f.cy >> f.cz;
        in >> token; // endloop
        in >> token; // endfacet
        facets.push_back(f);
    }
    return facets;
}

double expectedOutwardDot(const Facet& f, const steplens::slm::layout::WorldAabbMm& box) {
    const double mx = (f.ax + f.bx + f.cx) / 3.0;
    const double my = (f.ay + f.by + f.cy) / 3.0;
    const double mz = (f.az + f.bz + f.cz) / 3.0;
    const double eps = 1e-9;
    double ox = 0.0;
    double oy = 0.0;
    double oz = 0.0;
    if (std::abs(mz - box.min.z) < eps) {
        oz = -1.0;
    } else if (std::abs(mz - box.max.z) < eps) {
        oz = 1.0;
    } else if (std::abs(my - box.min.y) < eps) {
        oy = -1.0;
    } else if (std::abs(my - box.max.y) < eps) {
        oy = 1.0;
    } else if (std::abs(mx - box.min.x) < eps) {
        ox = -1.0;
    } else if (std::abs(mx - box.max.x) < eps) {
        ox = 1.0;
    }
    return f.nx * ox + f.ny * oy + f.nz * oz;
}

} // namespace

TEST(SlmAsciiStlWriter, UnitBoxHasTwelveOutwardUnitNormals) {
    const steplens::slm::layout::WorldAabbMm box{{0.0, 0.0, 0.0}, {1.0, 1.0, 1.0}};
    const auto bytes = steplens::slm::export_::writeAsciiBoxStl("unit-box", box);
    const std::string text(bytes.begin(), bytes.end());
    EXPECT_EQ(text.find("facet normal 0 0 0"), std::string::npos);

    const auto facets = parseFacets(text);
    ASSERT_EQ(facets.size(), 12u);
    for (const Facet& f : facets) {
        const double len = std::sqrt(f.nx * f.nx + f.ny * f.ny + f.nz * f.nz);
        EXPECT_NEAR(len, 1.0, 1e-12);
        EXPECT_NEAR(expectedOutwardDot(f, box), 1.0, 1e-12);
    }
}

TEST(SlmAsciiStlWriter, ArbitraryAabbBoxHasTwelveOutwardUnitNormals) {
    const steplens::slm::layout::WorldAabbMm box{{2.0, -1.0, 3.0}, {5.0, 4.0, 7.0}};
    const auto bytes = steplens::slm::export_::writeAsciiBoxStl("arb-box", box);
    const std::string text(bytes.begin(), bytes.end());
    EXPECT_EQ(text.find("facet normal 0 0 0"), std::string::npos);

    const auto facets = parseFacets(text);
    ASSERT_EQ(facets.size(), 12u);
    for (const Facet& f : facets) {
        const double len = std::sqrt(f.nx * f.nx + f.ny * f.ny + f.nz * f.nz);
        EXPECT_NEAR(len, 1.0, 1e-12);
        EXPECT_NEAR(expectedOutwardDot(f, box), 1.0, 1e-12);
    }
}

TEST(SlmAsciiStlWriter, TransformTrianglesByYawPoseMatchesLayoutPointMap) {
    const std::vector<steplens::slm::export_::StlTriangle> local = {
        steplens::slm::export_::StlTriangle{{0.0, 0.0, 0.0}, {2.0, 0.0, 0.0}, {0.0, 3.0, 4.0}},
    };
    steplens::slm::layout::RigidPoseMm pose;
    pose.translation = {10.0, 10.0, 5.0};
    pose.yawRadians = 0.0;
    const auto world = steplens::slm::export_::transformTrianglesByYawPose(local, pose);
    ASSERT_EQ(world.size(), 1u);
    EXPECT_NEAR(world[0].a.x, 10.0, 1e-12);
    EXPECT_NEAR(world[0].a.y, 10.0, 1e-12);
    EXPECT_NEAR(world[0].a.z, 5.0, 1e-12);
    EXPECT_NEAR(world[0].b.x, 12.0, 1e-12);
    EXPECT_NEAR(world[0].c.y, 13.0, 1e-12);
    EXPECT_NEAR(world[0].c.z, 9.0, 1e-12);

    const auto mapped = steplens::slm::layout::transformLocalPointYaw({2.0, 0.0, 0.0}, pose);
    EXPECT_NEAR(world[0].b.x, mapped.x, 1e-12);
    EXPECT_NEAR(world[0].b.y, mapped.y, 1e-12);
    EXPECT_NEAR(world[0].b.z, mapped.z, 1e-12);
}

TEST(SlmAsciiStlWriter, LoftPrismIncludesCenterlineVertices) {
    const std::vector<steplens::slm::export_::StlVec3Mm> line = {
        {0.0, 2.0, 4.0},
        {10.0, 2.0, 3.9},
        {20.0, 2.0, 3.5},
    };
    const auto tris = steplens::slm::export_::loftTopCenterlinePrism(line, 4.0);
    ASSERT_FALSE(tris.empty());
    for (const auto& p : line) {
        bool found = false;
        for (const auto& t : tris) {
            for (const auto* v : {&t.a, &t.b, &t.c}) {
                if (std::abs(v->x - p.x) < 1e-12 && std::abs(v->y - p.y) < 1e-12 &&
                    std::abs(v->z - p.z) < 1e-12) {
                    found = true;
                }
            }
        }
        EXPECT_TRUE(found);
    }
    const auto bytes = steplens::slm::export_::writeAsciiTriangleMeshStl("loft", tris);
    const std::string text(bytes.begin(), bytes.end());
    EXPECT_EQ(text.find("facet normal 0 0 0"), std::string::npos);
    const auto facets = parseFacets(text);
    ASSERT_FALSE(facets.empty());
    for (const Facet& f : facets) {
        const double len = std::sqrt(f.nx * f.nx + f.ny * f.ny + f.nz * f.nz);
        EXPECT_NEAR(len, 1.0, 1e-12);
    }
}
