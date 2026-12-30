// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "assets/ilbm_decoder.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wof::assets {

struct RpckResult {
    bool ok = false;
    std::string error;
    uint32_t expected_size = 0;
    std::vector<uint8_t> data;
};

// Decompresses an Amiga Wings of Fury "Rpck" (inverted-sign PackBits) buffer.
RpckResult decompress_rpck(std::span<const uint8_t> input);

// Compresses a raw byte buffer into Amiga Wings of Fury "Rpck" format.
std::vector<uint8_t> compress_rpck(std::span<const uint8_t> raw);

struct ShapeEntry {
    std::string name; // 4-character ASCII ID (e.g., "hc01", "db1 ")
    uint16_t byte_width = 0;
    uint16_t height = 0;
    uint16_t pixel_width = 0;
    uint16_t field_06 = 0;
    uint16_t hotspot_x = 0;
    uint16_t hotspot_y = 0;
    uint8_t plane_flags[8] = {};
    std::vector<uint8_t> raw_record;
};

struct PpkcBank {
    bool ok = false;
    std::string error;
    bool was_rpck = false;
    std::vector<ShapeEntry> shapes;
};

// Parses an uncompressed "PPkc" named shape bank (or auto-decompresses "Rpck" -> "PPkc").
PpkcBank parse_ppkc_bank(std::span<const uint8_t> input);

// Serializes a vector of ShapeEntry records back into a valid "PPkc" bank buffer.
std::vector<uint8_t> build_ppkc_bank(std::span<const ShapeEntry> shapes);

// Returns a filesystem-safe lowercase stem for a 4-char PPkc sprite name.
std::string sanitize_shape_filename(std::string_view raw_name, std::size_t index);

// Decodes a PPkc sprite into RGBA8888 (dimensions: byte_width*8 x height; index 0 -> alpha 0).
std::vector<uint8_t> decode_ppkc_shape_rgba(const ShapeEntry& shape, std::span<const Rgb8> palette);

// Re-encodes an RGBA8888 image into a PPkc ShapeEntry preserving orig dimensions/hotspots.
ShapeEntry encode_ppkc_shape_from_rgba(
    const ShapeEntry& orig,
    std::span<const uint8_t> rgba,
    int width,
    int height,
    std::span<const Rgb8> palette,
    uint8_t num_planes);

} // namespace wof::assets
