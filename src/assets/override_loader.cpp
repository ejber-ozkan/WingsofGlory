// SPDX-License-Identifier: GPL-3.0-or-later
#include "assets/override_loader.hpp"
#include "assets/asset_exporter.hpp"
#include "assets/ilbm_decoder.hpp"
#include "assets/png_codec.hpp"
#include "assets/rpck_ppkc.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace wof::assets {

namespace {

std::string to_lower_ov(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

fs::path find_ci_child(const fs::path& dir, std::string_view target_lower) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return {};
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (to_lower_ov(entry.path().filename().string()) == target_lower) {
            return entry.path();
        }
    }
    return {};
}

uint16_t read_le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t read_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

// Decodes a standard RIFF/WAVE PCM file (8-bit unsigned or 16-bit signed, mono/stereo)
// into Amiga Paula signed 8-bit mono PCM (even byte count, capped at 131070 bytes).
bool decode_wav_to_paula_s8(const fs::path& wav_path, std::vector<uint8_t>& out_pcm) {
    std::ifstream in(wav_path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto sz = in.tellg();
    if (sz < 44) return false;
    std::vector<uint8_t> raw(static_cast<std::size_t>(sz));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(raw.data()), sz)) return false;

    if (std::memcmp(raw.data(), "RIFF", 4) != 0 || std::memcmp(raw.data() + 8, "WAVE", 4) != 0) {
        return false;
    }

    uint16_t audio_fmt = 0, channels = 0, bits_per_sample = 0;
    std::size_t data_off = 0, data_len = 0;

    std::size_t pos = 12;
    while (pos + 8 <= raw.size()) {
        const uint32_t csize = read_le32(raw.data() + pos + 4);
        if (pos + 8 + csize > raw.size()) break;
        if (std::memcmp(raw.data() + pos, "fmt ", 4) == 0 && csize >= 16) {
            audio_fmt       = read_le16(raw.data() + pos + 8);
            channels        = read_le16(raw.data() + pos + 10);
            bits_per_sample = read_le16(raw.data() + pos + 22);
        } else if (std::memcmp(raw.data() + pos, "data", 4) == 0) {
            data_off = pos + 8;
            data_len = csize;
        }
        pos += 8 + csize + (csize & 1u);
    }

    if (audio_fmt != 1u || (channels != 1u && channels != 2u) ||
        (bits_per_sample != 8u && bits_per_sample != 16u) || data_len == 0) {
        return false;
    }

    const std::size_t bytes_per_sample = bits_per_sample / 8u;
    const std::size_t frame_bytes = bytes_per_sample * channels;
    const std::size_t num_frames = std::min<std::size_t>(data_len / frame_bytes, 131070u);
    out_pcm.clear();
    out_pcm.reserve(num_frames + 1u);

    for (std::size_t i = 0; i < num_frames; ++i) {
        const uint8_t* f = raw.data() + data_off + i * frame_bytes;
        int sum = 0;
        for (uint16_t ch = 0; ch < channels; ++ch) {
            if (bits_per_sample == 8u) {
                sum += static_cast<int>(f[ch]) - 128;
            } else {
                const int16_t s16 = static_cast<int16_t>(read_le16(f + ch * 2u));
                sum += static_cast<int>(s16 >> 8);
            }
        }
        const int avg = std::clamp(sum / static_cast<int>(channels), -128, 127);
        out_pcm.push_back(static_cast<uint8_t>(static_cast<int8_t>(avg)));
    }
    if (out_pcm.size() & 1u) out_pcm.push_back(0u);
    return !out_pcm.empty();
}

// Builds an adaptive palette (up to max_colors) for standalone splash screens if the user's PNG
// uses custom colors outside the original CMAP.
std::vector<Rgb8> build_custom_palette_if_needed(
    std::span<const uint8_t> rgba,
    int w,
    int h,
    std::size_t max_colors,
    std::span<const Rgb8> original_pal)
{
    if (max_colors == 0) return {original_pal.begin(), original_pal.end()};
    // Quantize to Amiga 12-bit OCS RGB (4 bits per channel) and count frequencies
    std::unordered_map<uint16_t, uint32_t> hist;
    const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    for (std::size_t i = 0; i < n; ++i) {
        const uint16_t r4 = static_cast<uint16_t>(rgba[i * 4 + 0] >> 4);
        const uint16_t g4 = static_cast<uint16_t>(rgba[i * 4 + 1] >> 4);
        const uint16_t b4 = static_cast<uint16_t>(rgba[i * 4 + 2] >> 4);
        const uint16_t key = static_cast<uint16_t>((r4 << 8) | (g4 << 4) | b4);
        ++hist[key];
    }

    // If PNG already fits within max_colors distinct 12-bit Amiga colors, use them directly!
    if (hist.size() <= max_colors) {
        std::vector<std::pair<uint32_t, uint16_t>> sorted;
        sorted.reserve(hist.size());
        for (const auto& [k, cnt] : hist) sorted.push_back({cnt, k});
        std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first > b.first; });

        std::vector<Rgb8> pal;
        pal.reserve(max_colors);
        // Keep black/background at index 0 if present, matching Amiga border convention
        if (hist.count(0u)) pal.push_back({0, 0, 0});
        for (const auto& [cnt, k] : sorted) {
            (void)cnt;
            if (k == 0u && !pal.empty()) continue;
            const uint8_t r = static_cast<uint8_t>(((k >> 8) & 0xfu) * 17u);
            const uint8_t g = static_cast<uint8_t>(((k >> 4) & 0xfu) * 17u);
            const uint8_t b = static_cast<uint8_t>((k & 0xfu) * 17u);
            pal.push_back({r, g, b});
        }
        while (pal.size() < max_colors) pal.push_back({0, 0, 0});
        return pal;
    }

    // Otherwise select top well-separated Amiga 12-bit colors by popularity
    std::vector<std::pair<uint32_t, uint16_t>> sorted;
    sorted.reserve(hist.size());
    for (const auto& [k, cnt] : hist) sorted.push_back({cnt, k});
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first > b.first; });

    std::vector<Rgb8> pal;
    pal.reserve(max_colors);
    pal.push_back({0, 0, 0}); // Index 0 = black border
    for (int min_dist : {36, 18, 8, 1}) {
        for (const auto& [cnt, k] : sorted) {
            (void)cnt;
            if (pal.size() >= max_colors) break;
            const uint8_t r = static_cast<uint8_t>(((k >> 8) & 0xfu) * 17u);
            const uint8_t g = static_cast<uint8_t>(((k >> 4) & 0xfu) * 17u);
            const uint8_t b = static_cast<uint8_t>((k & 0xfu) * 17u);
            bool too_close = false;
            for (const auto& e : pal) {
                const int dr = static_cast<int>(r) - static_cast<int>(e.r);
                const int dg = static_cast<int>(g) - static_cast<int>(e.g);
                const int db = static_cast<int>(b) - static_cast<int>(e.b);
                if (dr * dr + dg * dg + db * db < min_dist * min_dist) {
                    too_close = true;
                    break;
                }
            }
            if (!too_close) pal.push_back({r, g, b});
        }
        if (pal.size() >= max_colors) break;
    }
    while (pal.size() < max_colors) pal.push_back({0, 0, 0});
    return pal;
}

} // namespace

OverrideScan count_overrides(const fs::path& override_root) {
    OverrideScan sc;
    std::error_code ec;
    if (!fs::is_directory(override_root, ec)) return sc;

    const fs::path screens = override_root / "screens";
    if (fs::is_directory(screens, ec)) {
        for (const auto& e : fs::directory_iterator(screens, ec)) {
            if (e.is_regular_file(ec) && to_lower_ov(e.path().extension().string()) == ".png") {
                ++sc.screen_pngs;
            }
        }
    }

    const fs::path shapes = override_root / "shapes";
    if (fs::is_directory(shapes, ec)) {
        for (const auto& e : fs::recursive_directory_iterator(shapes, ec)) {
            if (e.is_regular_file(ec) && to_lower_ov(e.path().extension().string()) == ".png") {
                ++sc.sprite_pngs;
            }
        }
    }

    const fs::path sounds = override_root / "sounds";
    if (fs::is_directory(sounds, ec)) {
        for (const auto& e : fs::directory_iterator(sounds, ec)) {
            if (e.is_regular_file(ec) && to_lower_ov(e.path().extension().string()) == ".wav") {
                ++sc.sound_wavs;
            }
        }
    }
    return sc;
}

bool try_apply_override(
    const fs::path& asset_root,
    const fs::path& override_root,
    const std::string& amiga_rel_path,
    std::vector<uint8_t>& file_bytes,
    std::string* log_out)
{
    std::error_code ec;
    if (override_root.empty() || !fs::is_directory(override_root, ec)) return false;

    std::string norm = to_lower_ov(amiga_rel_path);
    std::replace(norm.begin(), norm.end(), '\\', '/');
    while (!norm.empty() && norm[0] == '/') norm.erase(norm.begin());

    // 1. Sound effect override: sounds/<name> -> overrides/sounds/<name>.wav
    if (norm.rfind("sounds/", 0) == 0) {
        const std::string snd_name = norm.substr(7u);
        const fs::path wav_path = find_ci_child(override_root / "sounds", snd_name + ".wav");
        if (!wav_path.empty()) {
            std::vector<uint8_t> pcm;
            if (decode_wav_to_paula_s8(wav_path, pcm)) {
                file_bytes = std::move(pcm);
                if (log_out) *log_out = "WAV override applied: " + wav_path.string();
                return true;
            }
        }
        return false;
    }

    if (norm.rfind("shapes/", 0) != 0) return false;
    const std::string shp_name = norm.substr(7u);

    // 2. PPkc sprite bank override: shapes/<bank>.shp -> overrides/shapes/<bank>/<sprite>.png
    if (shp_name.size() > 4 && shp_name.substr(shp_name.size() - 4) == ".shp") {
        const std::string bank_stem = shp_name.substr(0, shp_name.size() - 4);
        const fs::path bank_dir = find_ci_child(override_root / "shapes", bank_stem);
        if (bank_dir.empty() || !fs::is_directory(bank_dir, ec)) return false;

        // Index available PNG files in overrides/shapes/<bank>/
        std::unordered_map<std::string, fs::path> png_map;
        for (const auto& e : fs::directory_iterator(bank_dir, ec)) {
            if (!e.is_regular_file(ec)) continue;
            if (to_lower_ov(e.path().extension().string()) != ".png") continue;
            png_map[to_lower_ov(e.path().stem().string())] = e.path();
        }
        if (png_map.empty()) return false;

        auto bank = parse_ppkc_bank(file_bytes);
        if (!bank.ok) return false;

        const auto pinfo = bank_palette_info(bank_stem);
        const auto pal = load_bank_palette_from_dir(asset_root, bank_stem);
        int patched = 0;

        for (std::size_t i = 0; i < bank.shapes.size(); ++i) {
            const std::string key = sanitize_shape_filename(bank.shapes[i].name, i);
            auto it = png_map.find(key);
            if (it == png_map.end()) continue;

            auto png = read_png_rgba(it->second);
            if (!png.ok) continue;

            bank.shapes[i] = encode_ppkc_shape_from_rgba(
                bank.shapes[i], png.rgba, png.width, png.height, pal, pinfo.num_planes);
            ++patched;
        }

        if (patched == 0) return false;

        auto rebuilt = build_ppkc_bank(bank.shapes);
        file_bytes = bank.was_rpck ? compress_rpck(rebuilt) : std::move(rebuilt);
        if (log_out) {
            *log_out = "PPkc override applied: " + shp_name + " (" + std::to_string(patched) + " sprite(s))";
        }
        return true;
    }

    // 3. IFF ILBM screen override: shapes/<name> -> overrides/screens/<name>.png
    const fs::path scr_png = find_ci_child(override_root / "screens", shp_name + ".png");
    if (scr_png.empty()) return false;

    const bool was_rpck = (file_bytes.size() >= 4 && std::memcmp(file_bytes.data(), "Rpck", 4) == 0);
    auto orig = decode_ilbm(file_bytes);
    if (!orig.ok || orig.width == 0 || orig.height == 0 || orig.rgba32.empty()) return false;

    auto png = read_png_rgba(scr_png);
    if (!png.ok) return false;

    // Standalone full-screen splash artwork can adopt a custom palette from the user's PNG;
    // UI/HUD screens preserve their original CMAP so dynamically blitted sprites/gauges match.
    const bool allow_custom_pal =
        (shp_name == "wingstitle" || shp_name == "broderbund" || shp_name == "creditscreen");
    const std::size_t max_colors = std::size_t{1} << orig.num_planes;
    const std::vector<Rgb8> target_pal = allow_custom_pal
        ? build_custom_palette_if_needed(png.rgba, png.width, png.height, max_colors, orig.palette)
        : orig.palette;

    const auto indices = quantize_rgba_to_palette(
        png.rgba, png.width, png.height, orig.width, orig.height, target_pal, false);

    auto ilbm = encode_ilbm(orig.width, orig.height, orig.num_planes, orig.masking, target_pal, indices, true);
    file_bytes = was_rpck ? compress_rpck(ilbm) : std::move(ilbm);
    if (log_out) {
        *log_out = "ILBM screen override applied: " + scr_png.string();
    }
    return true;
}

} // namespace wof::assets
