#include "slm/export/AsciiStlWriter.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace steplens::slm::export_ {
namespace {

void facet(std::ostringstream& out, double ax, double ay, double az, double bx, double by, double bz,
           double cx, double cy, double cz) {
    const double ux = bx - ax;
    const double uy = by - ay;
    const double uz = bz - az;
    const double vx = cx - ax;
    const double vy = cy - ay;
    const double vz = cz - az;
    double nx = uy * vz - uz * vy;
    double ny = uz * vx - ux * vz;
    double nz = ux * vy - uy * vx;
    const double len = std::sqrt(nx * nx + ny * ny + nz * nz);
    if (len > 0.0) {
        nx /= len;
        ny /= len;
        nz /= len;
    } else {
        nx = 0.0;
        ny = 0.0;
        nz = 0.0;
    }

    out << std::setprecision(17);
    out << "  facet normal " << nx << " " << ny << " " << nz << "\n";
    out << "    outer loop\n";
    out << "      vertex " << ax << " " << ay << " " << az << "\n";
    out << "      vertex " << bx << " " << by << " " << bz << "\n";
    out << "      vertex " << cx << " " << cy << " " << cz << "\n";
    out << "    endloop\n";
    out << "  endfacet\n";
}

void pushTri(std::vector<StlTriangle>& out, StlVec3Mm a, StlVec3Mm b, StlVec3Mm c) {
    out.push_back(StlTriangle{a, b, c});
}

} // namespace

std::vector<std::uint8_t> writeAsciiTriangleMeshStl(const std::string& solidName,
                                                    const std::vector<StlTriangle>& triangles) {
    std::ostringstream out;
    out << "solid " << solidName << "\n";
    for (const StlTriangle& t : triangles) {
        facet(out, t.a.x, t.a.y, t.a.z, t.b.x, t.b.y, t.b.z, t.c.x, t.c.y, t.c.z);
    }
    out << "endsolid " << solidName << "\n";
    const std::string text = out.str();
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

std::vector<std::uint8_t> writeAsciiBoxStl(const std::string& solidName, const layout::WorldAabbMm& box) {
    const double x0 = box.min.x;
    const double y0 = box.min.y;
    const double z0 = box.min.z;
    const double x1 = box.max.x;
    const double y1 = box.max.y;
    const double z1 = box.max.z;

    std::vector<StlTriangle> tris;
    tris.reserve(12);
    // -Z / +Z（外向）
    pushTri(tris, {x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0});
    pushTri(tris, {x0, y0, z0}, {x1, y1, z0}, {x1, y0, z0});
    pushTri(tris, {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1});
    pushTri(tris, {x0, y0, z1}, {x1, y1, z1}, {x0, y1, z1});
    // -Y / +Y
    pushTri(tris, {x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1});
    pushTri(tris, {x0, y0, z0}, {x1, y0, z1}, {x0, y0, z1});
    pushTri(tris, {x0, y1, z0}, {x0, y1, z1}, {x1, y1, z1});
    pushTri(tris, {x0, y1, z0}, {x1, y1, z1}, {x1, y1, z0});
    // -X / +X
    pushTri(tris, {x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1});
    pushTri(tris, {x0, y0, z0}, {x0, y1, z1}, {x0, y1, z0});
    pushTri(tris, {x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1});
    pushTri(tris, {x1, y0, z0}, {x1, y1, z1}, {x1, y0, z1});

    return writeAsciiTriangleMeshStl(solidName, tris);
}

std::vector<StlTriangle> loftTopCenterlinePrism(const std::vector<StlVec3Mm>& topCenterline, double widthMm) {
    std::vector<StlTriangle> tris;
    if (topCenterline.size() < 2 || !(widthMm > 0.0)) {
        return tris;
    }

    struct Station {
        StlVec3Mm b0;
        StlVec3Mm b1;
        StlVec3Mm t0;
        StlVec3Mm tc;
        StlVec3Mm t1;
    };

    const std::size_t n = topCenterline.size();
    std::vector<Station> stations;
    stations.reserve(n);
    for (const StlVec3Mm& p : topCenterline) {
        Station s;
        s.b0 = {p.x, 0.0, 0.0};
        s.b1 = {p.x, widthMm, 0.0};
        s.t0 = {p.x, 0.0, p.z};
        s.tc = p; // 补偿取反点必须作为顶点
        s.t1 = {p.x, widthMm, p.z};
        stations.push_back(s);
    }

    // −X 端面（外法向 −X）
    {
        const Station& s = stations.front();
        pushTri(tris, s.b0, s.t0, s.tc);
        pushTri(tris, s.b0, s.tc, s.t1);
        pushTri(tris, s.b0, s.t1, s.b1);
    }
    // +X 端面（外法向 +X）
    {
        const Station& s = stations.back();
        pushTri(tris, s.b0, s.b1, s.t1);
        pushTri(tris, s.b0, s.t1, s.tc);
        pushTri(tris, s.b0, s.tc, s.t0);
    }

    for (std::size_t i = 0; i + 1 < n; ++i) {
        const Station& a = stations[i];
        const Station& b = stations[i + 1];
        // 底面 −Z
        pushTri(tris, a.b0, a.b1, b.b1);
        pushTri(tris, a.b0, b.b1, b.b0);
        // 前侧面 −Y
        pushTri(tris, a.b0, b.t0, a.t0);
        pushTri(tris, a.b0, b.b0, b.t0);
        // 后侧面 +Y
        pushTri(tris, a.b1, a.t1, b.t1);
        pushTri(tris, a.b1, b.t1, b.b1);
        // 顶面 +Z（含中线补偿点）
        pushTri(tris, a.t0, b.t0, b.tc);
        pushTri(tris, a.t0, b.tc, a.tc);
        pushTri(tris, a.tc, b.tc, b.t1);
        pushTri(tris, a.tc, b.t1, a.t1);
    }

    return tris;
}

std::vector<StlTriangle> transformTrianglesByYawPose(const std::vector<StlTriangle>& triangles,
                                                     const layout::RigidPoseMm& pose) {
    std::vector<StlTriangle> out;
    out.reserve(triangles.size());
    const auto mapPoint = [&pose](const StlVec3Mm& p) {
        const layout::Vec3Mm w = layout::transformLocalPointYaw(layout::Vec3Mm{p.x, p.y, p.z}, pose);
        return StlVec3Mm{w.x, w.y, w.z};
    };
    for (const StlTriangle& t : triangles) {
        out.push_back(StlTriangle{mapPoint(t.a), mapPoint(t.b), mapPoint(t.c)});
    }
    return out;
}

layout::WorldAabbMm aabbOfTriangles(const std::vector<StlTriangle>& triangles) {
    layout::WorldAabbMm box;
    if (triangles.empty()) {
        return box;
    }
    box.min = {triangles.front().a.x, triangles.front().a.y, triangles.front().a.z};
    box.max = box.min;
    const auto expand = [&box](const StlVec3Mm& p) {
        box.min.x = std::min(box.min.x, p.x);
        box.min.y = std::min(box.min.y, p.y);
        box.min.z = std::min(box.min.z, p.z);
        box.max.x = std::max(box.max.x, p.x);
        box.max.y = std::max(box.max.y, p.y);
        box.max.z = std::max(box.max.z, p.z);
    };
    for (const StlTriangle& t : triangles) {
        expand(t.a);
        expand(t.b);
        expand(t.c);
    }
    return box;
}

} // namespace steplens::slm::export_
