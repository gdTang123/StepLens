#include "slm/ui/OpenedSlicePreviewRecord.h"

#include <cctype>
#include <charconv>
#include <fstream>
#include <sstream>
#include <system_error>

namespace steplens::slm::ui {
namespace {

constexpr const char* kPreviewFileName = "slice-preview-opened-brep.txt";
constexpr std::string_view kMagic = "steplens-slm-slice-v1";

[[nodiscard]] std::string_view trimView(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())) != 0) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())) != 0) {
        s.remove_suffix(1);
    }
    return s;
}

[[nodiscard]] bool parseDouble(std::string_view token, double* out) noexcept {
    if (out == nullptr || token.empty()) {
        return false;
    }
    const char* begin = token.data();
    const char* end = begin + token.size();
    double value = 0.0;
    const auto result = std::from_chars(begin, end, value);
    if (result.ec != std::errc{} || result.ptr != end) {
        return false;
    }
    *out = value;
    return true;
}

[[nodiscard]] bool parseInt(std::string_view token, int* out) noexcept {
    if (out == nullptr || token.empty()) {
        return false;
    }
    const char* begin = token.data();
    const char* end = begin + token.size();
    int value = 0;
    const auto result = std::from_chars(begin, end, value);
    if (result.ec != std::errc{} || result.ptr != end) {
        return false;
    }
    *out = value;
    return true;
}

[[nodiscard]] bool parseSize(std::string_view token, std::size_t* out) noexcept {
    if (out == nullptr || token.empty()) {
        return false;
    }
    const char* begin = token.data();
    const char* end = begin + token.size();
    unsigned long long value = 0;
    const auto result = std::from_chars(begin, end, value);
    if (result.ec != std::errc{} || result.ptr != end) {
        return false;
    }
    *out = static_cast<std::size_t>(value);
    return true;
}

[[nodiscard]] std::optional<std::string_view> fieldValue(std::string_view line,
                                                         std::string_view key) noexcept {
    const std::string needle = std::string(key) + "=";
    const auto pos = line.find(needle);
    if (pos == std::string_view::npos) {
        return std::nullopt;
    }
    std::string_view rest = line.substr(pos + needle.size());
    const auto end = rest.find_first_of(" \t\r\n");
    if (end != std::string_view::npos) {
        rest = rest.substr(0, end);
    }
    return rest;
}

[[nodiscard]] bool parseLayerHeader(std::string_view line, OpenedSlicePreviewLayer* layer,
                                    std::size_t* contourCount) {
    if (layer == nullptr || contourCount == nullptr) {
        return false;
    }
    if (!line.starts_with("layer ")) {
        return false;
    }
    const auto index = fieldValue(line, "index");
    const auto zBottom = fieldValue(line, "z_bottom");
    const auto zMid = fieldValue(line, "z_mid");
    const auto zTop = fieldValue(line, "z_top");
    const auto contours = fieldValue(line, "contours");
    if (!index || !zBottom || !zMid || !zTop || !contours) {
        return false;
    }
    if (!parseInt(*index, &layer->index) || !parseDouble(*zBottom, &layer->zBottomMm) ||
        !parseDouble(*zMid, &layer->zMidMm) || !parseDouble(*zTop, &layer->zTopMm) ||
        !parseSize(*contours, contourCount)) {
        return false;
    }
    layer->contours.clear();
    layer->contours.reserve(*contourCount);
    return true;
}

[[nodiscard]] bool parseContourLine(std::string_view line, OpenedSlicePreviewContour* contour) {
    if (contour == nullptr) {
        return false;
    }
    line = trimView(line);
    if (!line.starts_with("contour ")) {
        return false;
    }
    const auto role = fieldValue(line, "role");
    const auto closed = fieldValue(line, "closed");
    const auto points = fieldValue(line, "points");
    if (!role || !closed || !points) {
        return false;
    }
    if (*role == "part") {
        contour->role = OpenedSlicePreviewContourRole::Part;
    } else if (*role == "support") {
        contour->role = OpenedSlicePreviewContourRole::Support;
    } else {
        return false;
    }
    int closedFlag = 0;
    std::size_t pointCount = 0;
    if (!parseInt(*closed, &closedFlag) || !parseSize(*points, &pointCount)) {
        return false;
    }
    contour->closed = closedFlag != 0;
    contour->points.clear();
    contour->points.reserve(pointCount);

    // 点写在 points=N 之后，形如 (x,y) (x,y)…
    const auto pointsKey = line.find("points=");
    if (pointsKey == std::string_view::npos) {
        return false;
    }
    std::string_view rest = line.substr(pointsKey);
    const auto afterCount = rest.find(' ');
    if (afterCount == std::string_view::npos) {
        return pointCount == 0;
    }
    rest = trimView(rest.substr(afterCount));
    while (!rest.empty()) {
        if (rest.front() != '(') {
            return false;
        }
        const auto close = rest.find(')');
        if (close == std::string_view::npos) {
            return false;
        }
        std::string_view pair = rest.substr(1, close - 1);
        const auto comma = pair.find(',');
        if (comma == std::string_view::npos) {
            return false;
        }
        OpenedSlicePreviewPoint2Mm pt;
        if (!parseDouble(trimView(pair.substr(0, comma)), &pt.x) ||
            !parseDouble(trimView(pair.substr(comma + 1)), &pt.y)) {
            return false;
        }
        contour->points.push_back(pt);
        rest = trimView(rest.substr(close + 1));
    }
    return contour->points.size() == pointCount;
}

} // namespace

std::optional<OpenedSlicePreviewRecord>
OpenedSlicePreviewRecord::loadFromTaskPackDirectory(const std::filesystem::path& taskPackDirectory) {
    if (taskPackDirectory.empty()) {
        return std::nullopt;
    }
    const std::filesystem::path path = taskPackDirectory / kPreviewFileName;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    auto parsed = parseText(buffer.str());
    if (!parsed.has_value()) {
        return std::nullopt;
    }
    parsed->m_taskPackDirectory = taskPackDirectory;
    parsed->m_loadedFromSavedFile = true;
    return parsed;
}

std::optional<OpenedSlicePreviewRecord> OpenedSlicePreviewRecord::parseText(std::string_view text) {
    if (text.empty()) {
        return std::nullopt;
    }
    std::istringstream stream{std::string(text)};
    std::string line;
    if (!std::getline(stream, line)) {
        return std::nullopt;
    }
    if (trimView(line) != kMagic) {
        return std::nullopt;
    }

    OpenedSlicePreviewRecord record;
    OpenedSlicePreviewLayer* current = nullptr;

    while (std::getline(stream, line)) {
        const std::string_view view = trimView(line);
        if (view.empty()) {
            continue;
        }
        if (view.starts_with("layer ")) {
            OpenedSlicePreviewLayer layer;
            std::size_t expectedContours = 0;
            if (!parseLayerHeader(view, &layer, &expectedContours)) {
                return std::nullopt;
            }
            layer.contours.reserve(expectedContours);
            record.m_layers.push_back(std::move(layer));
            current = &record.m_layers.back();
            continue;
        }
        if (view.starts_with("contour ")) {
            if (current == nullptr) {
                return std::nullopt;
            }
            OpenedSlicePreviewContour contour;
            if (!parseContourLine(view, &contour)) {
                return std::nullopt;
            }
            // 只保留记录里写出的轮廓：被抑制支撑本就不在文本中，不得凭空补画。
            current->contours.push_back(std::move(contour));
            continue;
        }
        // 其余头字段仅旁证，显示不依赖。
    }

    if (record.m_layers.empty()) {
        return std::nullopt;
    }
    return record;
}

OpenedSlicePreviewRecord
OpenedSlicePreviewRecord::fromHandedLayers(std::vector<OpenedSlicePreviewLayer> layers) {
    OpenedSlicePreviewRecord record;
    record.m_layers = std::move(layers);
    record.m_loadedFromSavedFile = false;
    return record;
}

bool OpenedSlicePreviewRecord::empty() const noexcept {
    return m_layers.empty();
}

std::size_t OpenedSlicePreviewRecord::layerCount() const noexcept {
    return m_layers.size();
}

const std::vector<OpenedSlicePreviewLayer>& OpenedSlicePreviewRecord::layers() const noexcept {
    return m_layers;
}

const OpenedSlicePreviewLayer* OpenedSlicePreviewRecord::layerAt(std::size_t index) const noexcept {
    if (index >= m_layers.size()) {
        return nullptr;
    }
    return &m_layers[index];
}

const std::filesystem::path& OpenedSlicePreviewRecord::sourceTaskPackDirectory() const noexcept {
    return m_taskPackDirectory;
}

bool OpenedSlicePreviewRecord::loadedFromSavedFile() const noexcept {
    return m_loadedFromSavedFile;
}

void OpenedSlicePreviewRecord::clear() {
    m_layers.clear();
    m_taskPackDirectory.clear();
    m_loadedFromSavedFile = false;
}

} // namespace steplens::slm::ui
