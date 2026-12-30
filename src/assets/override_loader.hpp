// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace wof::assets {

struct OverrideScan {
    int screen_pngs = 0;
    int sprite_pngs = 0;
    int sound_wavs = 0;

    int total() const { return screen_pngs + sprite_pngs + sound_wavs; }
};

// Scans overrides/ for user-supplied PNG screens, PNG sprites, and WAV sound effects.
OverrideScan count_overrides(const std::filesystem::path& override_root);

// Checks overrides/ for custom PNG/WAV replacements matching an Amiga asset path
// (e.g. "shapes/wingstitle", "shapes/hellcat.shp", "sounds/boom").
// When found, patches or re-encodes file_bytes in place and returns true.
bool try_apply_override(
    const std::filesystem::path& asset_root,
    const std::filesystem::path& override_root,
    const std::string& amiga_rel_path,
    std::vector<uint8_t>& file_bytes,
    std::string* log_out = nullptr);

} // namespace wof::assets
