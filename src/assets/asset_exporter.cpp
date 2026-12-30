// SPDX-License-Identifier: GPL-3.0-or-later
#include "assets/asset_exporter.hpp"
#include "assets/adf_reader.hpp"
#include "assets/png_codec.hpp"
#include "assets/rpck_ppkc.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

namespace fs = std::filesystem;

namespace wof::assets {

namespace {

std::string to_lower_str(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool read_bytes(const fs::path& p, std::vector<uint8_t>& out) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto sz = in.tellg();
    if (sz < 0) return false;
    out.resize(static_cast<std::size_t>(sz));
    in.seekg(0);
    return static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), sz));
}

bool write_wav_s8_as_u8(const fs::path& dst, std::span<const uint8_t> signed_pcm, uint32_t sample_rate = 11025u) {
    std::error_code ec;
    if (dst.has_parent_path()) fs::create_directories(dst.parent_path(), ec);
    std::ofstream out(dst, std::ios::binary);
    if (!out) return false;

    const uint32_t data_size = static_cast<uint32_t>(signed_pcm.size());
    const uint32_t riff_size = 36u + data_size;
    auto put16 = [&](uint16_t v) {
        const uint8_t b[2] = {static_cast<uint8_t>(v & 0xffu), static_cast<uint8_t>(v >> 8)};
        out.write(reinterpret_cast<const char*>(b), 2);
    };
    auto put32 = [&](uint32_t v) {
        const uint8_t b[4] = {
            static_cast<uint8_t>(v & 0xffu),
            static_cast<uint8_t>((v >> 8) & 0xffu),
            static_cast<uint8_t>((v >> 16) & 0xffu),
            static_cast<uint8_t>(v >> 24),
        };
        out.write(reinterpret_cast<const char*>(b), 4);
    };

    out.write("RIFF", 4);
    put32(riff_size);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    put32(16u);
    put16(1u); // PCM
    put16(1u); // mono
    put32(sample_rate);
    put32(sample_rate);
    put16(1u); // block align
    put16(8u); // 8-bit unsigned PCM
    out.write("data", 4);
    put32(data_size);

    std::vector<uint8_t> u8(signed_pcm.size());
    for (std::size_t i = 0; i < signed_pcm.size(); ++i) {
        const int s = static_cast<int>(static_cast<int8_t>(signed_pcm[i]));
        u8[i] = static_cast<uint8_t>(s + 128);
    }
    out.write(reinterpret_cast<const char*>(u8.data()), static_cast<std::streamsize>(u8.size()));
    return static_cast<bool>(out);
}

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(c);
        } else if (static_cast<unsigned char>(c) >= 0x20u) {
            out.push_back(c);
        }
    }
    return out;
}

std::vector<Rgb8> palette_from_file_bytes(std::span<const uint8_t> bytes) {
    if (bytes.size() >= 4 && std::memcmp(bytes.data(), "CMAP", 4) == 0) {
        return decode_raw_cmap(bytes);
    }
    auto img = decode_ilbm(bytes);
    if (img.ok && !img.palette.empty()) return img.palette;
    return {};
}

} // namespace

BankPaletteInfo bank_palette_info(std::string_view bank_stem_lower) {
    if (bank_stem_lower == "dash")       return {"iff-dash", 4};
    if (bank_stem_lower == "nightdash")  return {"nightdash", 4};
    if (bank_stem_lower == "selectrank") return {"selectrank", 5};
    return {"wingspalette", 5};
}

std::vector<Rgb8> load_bank_palette_from_dir(const fs::path& asset_root, std::string_view bank_stem_lower) {
    const auto info = bank_palette_info(bank_stem_lower);
    const fs::path shapes_dir = asset_root / "shapes";
    std::error_code ec;
    if (fs::is_directory(shapes_dir, ec)) {
        for (const auto& entry : fs::directory_iterator(shapes_dir, ec)) {
            if (to_lower_str(entry.path().filename().string()) == info.palette_source) {
                std::vector<uint8_t> raw;
                if (read_bytes(entry.path(), raw)) {
                    auto pal = palette_from_file_bytes(raw);
                    if (!pal.empty()) return pal;
                }
            }
        }
    }
    // Fallback grayscale palette if missing
    std::vector<Rgb8> fallback(std::size_t{1} << info.num_planes);
    for (std::size_t i = 0; i < fallback.size(); ++i) {
        const uint8_t v = static_cast<uint8_t>((i * 255u) / std::max<std::size_t>(1u, fallback.size() - 1u));
        fallback[i] = {v, v, v};
    }
    return fallback;
}

ExportSummary export_assets_to_png(const fs::path& source_adf_or_dir, const fs::path& out_dir) {
    ExportSummary summary;

    // Collect shapes/* and sounds/* into an in-memory map (works identically for ADF or extracted dir)
    std::map<std::string, std::vector<uint8_t>> shape_files; // lowercase filename -> bytes
    std::map<std::string, std::vector<uint8_t>> sound_files; // lowercase filename -> bytes

    std::error_code ec;
    if (fs::is_directory(source_adf_or_dir, ec)) {
        fs::path root = source_adf_or_dir;
        if (fs::is_directory(root / "Wings_of_Fury", ec)) {
            root /= "Wings_of_Fury";
        }
        const fs::path shapes_dir = root / "shapes";
        if (!fs::is_directory(shapes_dir, ec)) {
            summary.error = "Cannot find shapes/ directory inside " + source_adf_or_dir.string();
            return summary;
        }
        for (const auto& entry : fs::directory_iterator(shapes_dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            std::vector<uint8_t> buf;
            if (read_bytes(entry.path(), buf)) {
                shape_files[to_lower_str(entry.path().filename().string())] = std::move(buf);
            }
        }
        const fs::path sounds_dir = root / "sounds";
        if (fs::is_directory(sounds_dir, ec)) {
            for (const auto& entry : fs::directory_iterator(sounds_dir, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                std::vector<uint8_t> buf;
                if (read_bytes(entry.path(), buf)) {
                    sound_files[to_lower_str(entry.path().filename().string())] = std::move(buf);
                }
            }
        }
    } else {
        std::vector<uint8_t> adf_raw;
        if (!read_bytes(source_adf_or_dir, adf_raw)) {
            summary.error = "Cannot read source file: " + source_adf_or_dir.string();
            return summary;
        }
        const auto adf = parse_adf(adf_raw);
        if (!adf.ok) {
            summary.error = "ADF parse failed: " + adf.error;
            return summary;
        }
        for (const auto& [rel, bytes] : adf.image.files) {
            const std::string low = to_lower_str(rel);
            const auto pos_sh = low.find("shapes/");
            if (pos_sh != std::string::npos) {
                const std::string fname = low.substr(pos_sh + 7u);
                if (!fname.empty() && fname.find('/') == std::string::npos) {
                    shape_files[fname] = bytes;
                }
            }
            const auto pos_sn = low.find("sounds/");
            if (pos_sn != std::string::npos) {
                const std::string fname = low.substr(pos_sn + 7u);
                if (!fname.empty() && fname.find('/') == std::string::npos) {
                    sound_files[fname] = bytes;
                }
            }
        }
    }

    if (shape_files.empty()) {
        summary.error = "No shape files found in source.";
        return summary;
    }

    fs::create_directories(out_dir / "screens", ec);
    fs::create_directories(out_dir / "shapes", ec);
    fs::create_directories(out_dir / "sounds", ec);

    // Preload palettes referenced by .shp banks
    std::map<std::string, std::vector<Rgb8>> palettes;
    for (const char* pname : {"wingspalette", "iff-dash", "nightdash", "selectrank"}) {
        auto it = shape_files.find(pname);
        if (it != shape_files.end()) {
            palettes[pname] = palette_from_file_bytes(it->second);
        }
    }

    std::ostringstream manifest;
    manifest << "{\n  \"format\": \"WingsOfFuryRecomp-AssetDump-v1\",\n  \"screens\": [\n";
    bool first_screen = true;

    // 1. Export all IFF ILBM screens (skip palette-only files with no BODY)
    for (const auto& [fname, bytes] : shape_files) {
        if (bytes.size() < 4) continue;
        if (fname.size() >= 4 && fname.substr(fname.size() - 4) == ".shp") continue;
        const bool is_form = (std::memcmp(bytes.data(), "FORM", 4) == 0);
        const bool is_rpck = (std::memcmp(bytes.data(), "Rpck", 4) == 0);
        if (!is_form && !is_rpck) continue;

        auto img = decode_ilbm(bytes);
        if (!img.ok || img.rgba32.empty()) continue;

        const fs::path png_path = out_dir / "screens" / (fname + ".png");
        if (!write_png_rgba(png_path, img.width, img.height, img.rgba32)) {
            summary.error = "Failed writing screen PNG: " + png_path.string();
            return summary;
        }
        ++summary.screens_exported;

        if (!first_screen) manifest << ",\n";
        first_screen = false;
        manifest << "    {\"asset\": \"" << json_escape(fname)
                 << "\", \"file\": \"screens/" << json_escape(fname) << ".png\""
                 << ", \"width\": " << img.width
                 << ", \"height\": " << img.height
                 << ", \"planes\": " << static_cast<int>(img.num_planes)
                 << ", \"colors\": " << img.palette.size() << "}";
    }

    manifest << "\n  ],\n  \"shape_banks\": [\n";
    bool first_bank = true;

    // 2. Export all PPkc sprite banks (all 1,049 named sprites)
    for (const auto& [fname, bytes] : shape_files) {
        if (fname.size() < 4 || fname.substr(fname.size() - 4) != ".shp") continue;
        const std::string bank_stem = fname.substr(0, fname.size() - 4);
        auto bank = parse_ppkc_bank(bytes);
        if (!bank.ok) continue;

        const auto pinfo = bank_palette_info(bank_stem);
        const auto pal_it = palettes.find(pinfo.palette_source);
        const std::vector<Rgb8> empty_pal;
        const auto& pal = (pal_it != palettes.end()) ? pal_it->second : empty_pal;

        const fs::path bank_dir = out_dir / "shapes" / bank_stem;
        fs::create_directories(bank_dir, ec);

        if (!first_bank) manifest << ",\n";
        first_bank = false;
        manifest << "    {\n      \"bank\": \"" << json_escape(fname)
                 << "\", \"palette\": \"" << json_escape(pinfo.palette_source)
                 << "\", \"planes\": " << static_cast<int>(pinfo.num_planes)
                 << ", \"sprites\": [\n";

        bool first_sp = true;
        for (std::size_t i = 0; i < bank.shapes.size(); ++i) {
            const auto& sh = bank.shapes[i];
            const int w = static_cast<int>(sh.byte_width) * 8;
            const int h = static_cast<int>(sh.height);
            const auto rgba = decode_ppkc_shape_rgba(sh, pal);
            if (rgba.empty()) continue;

            const std::string safe_name = sanitize_shape_filename(sh.name, i);
            const fs::path png_path = bank_dir / (safe_name + ".png");
            if (!write_png_rgba(png_path, w, h, rgba)) {
                summary.error = "Failed writing sprite PNG: " + png_path.string();
                return summary;
            }
            ++summary.sprites_exported;

            if (!first_sp) manifest << ",\n";
            first_sp = false;
            manifest << "        {\"index\": " << i
                     << ", \"id\": \"" << json_escape(sh.name)
                     << "\", \"file\": \"shapes/" << json_escape(bank_stem) << "/" << json_escape(safe_name) << ".png\""
                     << ", \"width\": " << w
                     << ", \"height\": " << h
                     << ", \"hotspot_x\": " << sh.hotspot_x
                     << ", \"hotspot_y\": " << sh.hotspot_y << "}";
        }
        manifest << "\n      ]\n    }";
        ++summary.banks_exported;
    }

    manifest << "\n  ],\n  \"sounds\": [\n";
    bool first_snd = true;

    // 3. Export all Paula sound effects as editable 8-bit PCM WAV files
    for (const auto& [fname, bytes] : sound_files) {
        if (bytes.empty()) continue;
        const fs::path wav_path = out_dir / "sounds" / (fname + ".wav");
        if (write_wav_s8_as_u8(wav_path, bytes, 11025u)) {
            ++summary.sounds_exported;
            if (!first_snd) manifest << ",\n";
            first_snd = false;
            manifest << "    {\"asset\": \"" << json_escape(fname)
                     << "\", \"file\": \"sounds/" << json_escape(fname) << ".wav\""
                     << ", \"bytes\": " << bytes.size() << "}";
        }
    }

    manifest << "\n  ]\n}\n";

    std::ofstream mf(out_dir / "manifest.json", std::ios::binary);
    if (!mf) {
        summary.error = "Failed writing manifest.json";
        return summary;
    }
    const std::string mstr = manifest.str();
    mf.write(mstr.data(), static_cast<std::streamsize>(mstr.size()));

    summary.ok = true;
    return summary;
}

} // namespace wof::assets
