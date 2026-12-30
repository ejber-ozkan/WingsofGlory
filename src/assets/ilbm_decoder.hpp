// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace wof::assets {

struct Rgb8 {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
};

struct IlbmImage {
    bool ok = false;
    std::string error;
    uint16_t width = 0;
    uint16_t height = 0;
    uint8_t num_planes = 0;
    uint8_t masking = 0;
    uint8_t compression = 0;
    std::vector<Rgb8> palette;
    std::vector<uint8_t> indices; // width * height palette indices
    std::vector<uint8_t> rgba32;  // width * height * 4 RGBA8888
};

// Decodes a standard Amiga IFF FORM/ILBM image (or Rpck-wrapped FORM/ILBM).
IlbmImage decode_ilbm(std::span<const uint8_t> input);

// Decodes a raw 104-byte "CMAP" palette file (e.g., wingspalette, night.p).
std::vector<Rgb8> decode_raw_cmap(std::span<const uint8_t> input);

// Maps an RGBA8888 buffer (resizing nearest-neighbor if src != dst) to nearest palette indices.
// If index0_transparent is true, pixels with alpha < 128 map to 0 and opaque pixels match [1..N-1].
std::vector<uint8_t> quantize_rgba_to_palette(
    std::span<const uint8_t> rgba,
    int src_w,
    int src_h,
    int dst_w,
    int dst_h,
    std::span<const Rgb8> palette,
    bool index0_transparent);

// Encodes palette indices + CMAP into a standard Amiga IFF FORM/ILBM (ByteRun1 compressed).
std::vector<uint8_t> encode_ilbm(
    uint16_t width,
    uint16_t height,
    uint8_t num_planes,
    uint8_t masking,
    std::span<const Rgb8> palette,
    std::span<const uint8_t> indices,
    bool byte_run1 = true);

} // namespace wof::assets
