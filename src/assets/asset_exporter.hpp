// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "assets/ilbm_decoder.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace wof::assets {

struct BankPaletteInfo {
    std::string palette_source; // e.g. "wingspalette", "iff-dash", "nightdash", "selectrank"
    uint8_t num_planes = 5;
};

// Returns which palette file & bitplane depth belong to a given .shp bank stem (lowercase).
BankPaletteInfo bank_palette_info(std::string_view bank_stem_lower);

// Loads the RGB8 palette for a .shp bank from an extracted Wings_of_Fury asset directory.
std::vector<Rgb8> load_bank_palette_from_dir(const std::filesystem::path& asset_root, std::string_view bank_stem_lower);

struct ExportSummary {
    bool ok = false;
    std::string error;
    int screens_exported = 0;
    int banks_exported = 0;
    int sprites_exported = 0;
    int sounds_exported = 0;
};

// Exports all IFF screens, all 1,049 PPkc sprites, all 8 Paula SFX (.wav), and manifest.json
// from either an original Amiga ADF/Disk.1 image OR an extracted Wings_of_Fury directory.
ExportSummary export_assets_to_png(const std::filesystem::path& source_adf_or_dir,
                                   const std::filesystem::path& out_dir);

} // namespace wof::assets
