#include "slm/export/AsciiStlWriter.h"

#include <sstream>

namespace steplens::slm::export_ {
namespace {

void facet(std::ostringstream& out, double ax, double ay, double az, double bx, double by, double bz,
           double cx, double cy, double cz) {
    out << "  facet normal 0 0 0\n";
    out << "    outer loop\n";
    out << "      vertex " << ax << " " << ay << " " << az << "\n";
    out << "      vertex " << bx << " " << by << " " << bz << "\n";
    out << "      vertex " << cx << " " << cy << " " << cz << "\n";
    out << "    endloop\n";
    out << "  endfacet\n";
}

} // namespace

std::vector<std::uint8_t> writeAsciiBoxStl(const std::string& solidName, const layout::WorldAabbMm& box) {
    const double x0 = box.min.x;
    const double y0 = box.min.y;
    const double z0 = box.min.z;
    const double x1 = box.max.x;
    const double y1 = box.max.y;
    const double z1 = box.max.z;

    std::ostringstream out;
    out << "solid " << solidName << "\n";
    // -Z / +Z
    facet(out, x0, y0, z0, x1, y0, z0, x1, y1, z0);
    facet(out, x0, y0, z0, x1, y1, z0, x0, y1, z0);
    facet(out, x0, y0, z1, x1, y1, z1, x1, y0, z1);
    facet(out, x0, y0, z1, x0, y1, z1, x1, y1, z1);
    // -Y / +Y
    facet(out, x0, y0, z0, x1, y0, z1, x1, y0, z0);
    facet(out, x0, y0, z0, x0, y0, z1, x1, y0, z1);
    facet(out, x0, y1, z0, x1, y1, z0, x1, y1, z1);
    facet(out, x0, y1, z0, x1, y1, z1, x0, y1, z1);
    // -X / +X
    facet(out, x0, y0, z0, x0, y1, z0, x0, y1, z1);
    facet(out, x0, y0, z0, x0, y1, z1, x0, y0, z1);
    facet(out, x1, y0, z0, x1, y0, z1, x1, y1, z1);
    facet(out, x1, y0, z0, x1, y1, z1, x1, y1, z0);
    out << "endsolid " << solidName << "\n";

    const std::string text = out.str();
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

} // namespace steplens::slm::export_
