#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace steplens::slm::ui {

// 内部切片预览记录的显示侧拷贝。只读解析已保存文本或接收销毁前交出的同份层轮廓。
// 未验证；非上机层片；非 CLI/SLC；非 MakeStar 可执行文件。不重切打开件、不合成 AABB。
enum class OpenedSlicePreviewContourRole : std::uint8_t {
    Part = 0,
    Support = 1,
};

struct OpenedSlicePreviewPoint2Mm {
    double x = 0.0;
    double y = 0.0;
};

struct OpenedSlicePreviewContour {
    std::vector<OpenedSlicePreviewPoint2Mm> points;
    bool closed = true;
    OpenedSlicePreviewContourRole role = OpenedSlicePreviewContourRole::Part;
};

struct OpenedSlicePreviewLayer {
    int index = 0;
    double zBottomMm = 0.0;
    double zMidMm = 0.0;
    double zTopMm = 0.0;
    std::vector<OpenedSlicePreviewContour> contours;
};

class OpenedSlicePreviewRecord {
public:
    // 从该次 opened 成功写出的任务包目录读取 slice-preview-opened-brep.txt。
    [[nodiscard]] static std::optional<OpenedSlicePreviewRecord>
    loadFromTaskPackDirectory(const std::filesystem::path& taskPackDirectory);

    // 解析 serializePreviewRecord() 写出的文本；画出的点与文件中的点一致即可。
    [[nodiscard]] static std::optional<OpenedSlicePreviewRecord> parseText(std::string_view text);

    // 销毁前交出的同一份层轮廓（与同一次 serializePreviewRecord 所依据的层一致）。
    [[nodiscard]] static OpenedSlicePreviewRecord
    fromHandedLayers(std::vector<OpenedSlicePreviewLayer> layers);

    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] std::size_t layerCount() const noexcept;
    [[nodiscard]] const std::vector<OpenedSlicePreviewLayer>& layers() const noexcept;
    [[nodiscard]] const OpenedSlicePreviewLayer* layerAt(std::size_t index) const noexcept;
    [[nodiscard]] const std::filesystem::path& sourceTaskPackDirectory() const noexcept;
    [[nodiscard]] bool loadedFromSavedFile() const noexcept;

    void clear();

private:
    std::vector<OpenedSlicePreviewLayer> m_layers;
    std::filesystem::path m_taskPackDirectory;
    bool m_loadedFromSavedFile = false;
};

[[nodiscard]] inline const char*
openedSlicePreviewContourRoleLabel(OpenedSlicePreviewContourRole role) noexcept {
    switch (role) {
    case OpenedSlicePreviewContourRole::Part:
        return "part";
    case OpenedSlicePreviewContourRole::Support:
        return "support";
    }
    return "part";
}

} // namespace steplens::slm::ui
