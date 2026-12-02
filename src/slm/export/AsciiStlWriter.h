#pragma once

#include "slm/layout/LayoutTypes.h"

#include <cstdint>
#include <string>
#include <vector>

namespace steplens::slm::export_ {

// ASCII STL 写出合成盒体（12 三角形）。单位在任务说明中声明；STL 本身不带单位。
[[nodiscard]] std::vector<std::uint8_t> writeAsciiBoxStl(const std::string& solidName,
                                                         const layout::WorldAabbMm& box);

} // namespace steplens::slm::export_
