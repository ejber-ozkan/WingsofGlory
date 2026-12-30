// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace wof::assets {

struct PngImage {
    bool ok = false;
    std::string error;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba; // width * height * 4 RGBA8888
};

// Reads a PNG (or BMP/TGA/JPG supported by stb_image) into RGBA8888.
PngImage read_png_rgba(const std::filesystem::path& path);

// Writes an RGBA8888 pixel buffer to a PNG file (creating parent directories if needed).
bool write_png_rgba(const std::filesystem::path& path, int width, int height, std::span<const uint8_t> rgba);

} // namespace wof::assets
