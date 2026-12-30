// SPDX-License-Identifier: GPL-3.0-or-later
#include "assets/png_codec.hpp"

#include <cstring>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include <stb_image.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <fstream>

namespace wof::assets {

PngImage read_png_rgba(const std::filesystem::path& path) {
    PngImage out;
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        out.error = "Cannot open PNG file: " + path.string();
        return out;
    }
    const auto sz = in.tellg();
    if (sz <= 0) {
        out.error = "Empty PNG file: " + path.string();
        return out;
    }
    std::vector<uint8_t> bytes(static_cast<std::size_t>(sz));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(bytes.data()), sz)) {
        out.error = "Failed reading PNG file: " + path.string();
        return out;
    }

    int w = 0, h = 0, comp = 0;
    unsigned char* pixels = stbi_load_from_memory(
        bytes.data(), static_cast<int>(bytes.size()), &w, &h, &comp, 4);
    if (!pixels || w <= 0 || h <= 0) {
        out.error = std::string("PNG decode failed: ") + (stbi_failure_reason() ? stbi_failure_reason() : "unknown");
        if (pixels) stbi_image_free(pixels);
        return out;
    }

    out.width = w;
    out.height = h;
    out.rgba.assign(pixels, pixels + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
    stbi_image_free(pixels);
    out.ok = true;
    return out;
}

bool write_png_rgba(const std::filesystem::path& path, int width, int height, std::span<const uint8_t> rgba) {
    if (width <= 0 || height <= 0) return false;
    const std::size_t needed = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    if (rgba.size() < needed) return false;

    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    const std::string path_str = path.string();
    return stbi_write_png(path_str.c_str(), width, height, 4, rgba.data(), width * 4) != 0;
}

} // namespace wof::assets
