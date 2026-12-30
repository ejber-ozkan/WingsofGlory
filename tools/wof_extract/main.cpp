// SPDX-License-Identifier: GPL-3.0-or-later
#include "assets/adf_reader.hpp"
#include "assets/asset_exporter.hpp"
#include "assets/checksums.hpp"
#include "assets/hunk_parser.hpp"
#include "assets/ilbm_decoder.hpp"
#include "assets/rpck_ppkc.hpp"
#include "assets/sha256.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

bool read_file_bytes(const fs::path& p, std::vector<uint8_t>& out) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto sz = in.tellg();
    if (sz < 0) return false;
    out.resize(static_cast<std::size_t>(sz));
    in.seekg(0);
    return static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), sz));
}

void print_usage() {
    std::cout
        << "Wings of Fury Recomp - Asset Validator, Extractor & PNG Exporter (GPL-3.0)\n"
        << "Usage:\n"
        << "  wof_extract --verify    <file>                     Verify checksum against CHECKSUMS.md\n"
        << "  wof_extract --inspect   <adf_or_Disk.1>            Inspect ADF, Hunks, PPkc banks, ILBM screens\n"
        << "  wof_extract --extract   <adf> <out_dir>            Extract AmigaDOS files to <out_dir>\n"
        << "  wof_extract --dump-pngs <adf_or_dir> <out_dir>     Export editable PNG screens, sprites, WAVs & manifest.json\n";
}

int cmd_verify(const fs::path& path) {
    std::vector<uint8_t> data;
    if (!read_file_bytes(path, data)) {
        std::cerr << "Error: cannot read " << path << "\n";
        return 1;
    }
    const auto res = wof::assets::verify_buffer(data);
    std::cout << "File:   " << path.string() << "\n"
              << "Size:   " << res.actual_size << " bytes\n"
              << "CRC32:  " << res.actual_crc32 << "\n"
              << "SHA256: " << res.actual_sha256 << "\n";
    if (res.matched && res.known) {
        std::cout << "Status: VERIFIED (" << res.known->label << ")\n";
        return 0;
    }
    std::cout << "Status: UNKNOWN (not in CHECKSUMS.md)\n";
    return 2;
}

int cmd_inspect(const fs::path& path) {
    std::vector<uint8_t> data;
    if (!read_file_bytes(path, data)) {
        std::cerr << "Error: cannot read " << path << "\n";
        return 1;
    }
    const auto ver = wof::assets::verify_buffer(data);
    std::cout << "Checksum: " << (ver.matched ? std::string("VERIFIED (") + std::string(ver.known->label) + ")" : "UNVERIFIED")
              << " [sha256=" << ver.actual_sha256.substr(0, 16) << "...]\n";

    const auto adf = wof::assets::parse_adf(data);
    if (!adf.ok) {
        std::cerr << "ADF Error: " << adf.error << "\n";
        return 1;
    }
    std::cout << "Volume: '" << adf.image.volume_name << "' (" << (adf.image.is_ffs ? "FFS" : "OFS")
              << "), " << adf.image.files.size() << " files\n\n";

    // Inspect Hunk executables
    std::cout << "=== Amiga Hunk Executables ===\n";
    for (const char* exe_path : {"Wings_of_Fury/wings", "Wings_of_Fury/songplay", "Wings_of_Fury/wofsongs"}) {
        auto f = adf.image.find_case_insensitive(exe_path);
        if (!f) continue;
        auto h = wof::assets::parse_amiga_hunk(*f);
        std::cout << "  " << exe_path << " (" << f->size() << " B): " << (h.ok ? "OK" : h.error) << "\n";
        for (const auto& seg : h.segments) {
            const char* kstr = (seg.kind == wof::assets::HunkKind::Code) ? "CODE"
                             : (seg.kind == wof::assets::HunkKind::Data) ? "DATA" : "BSS";
            std::cout << "    Hunk " << seg.index << " [" << kstr << "]: alloc=" << seg.alloc_size
                      << " bytes=" << seg.bytes.size()
                      << " relocs=" << seg.relocs.size()
                      << " symbols=" << seg.symbols.size() << "\n";
        }
    }

    // Verify all shapes/ files
    std::cout << "\n=== Shapes & Screens (Wings_of_Fury/shapes/) ===\n";
    int ppkc_ok = 0, ppkc_total = 0, shape_count = 0;
    int ilbm_ok = 0, ilbm_total = 0;
    for (const auto& [name, bytes] : adf.image.files) {
        if (name.rfind("Wings_of_Fury/shapes/", 0) != 0) continue;
        if (bytes.size() < 4) continue;
        const bool is_rpck = std::memcmp(bytes.data(), "Rpck", 4) == 0;
        const bool is_ppkc = std::memcmp(bytes.data(), "PPkc", 4) == 0;
        const bool is_form = std::memcmp(bytes.data(), "FORM", 4) == 0;

        if (is_ppkc || (is_rpck && name.find(".shp") != std::string::npos)) {
            ++ppkc_total;
            auto bank = wof::assets::parse_ppkc_bank(bytes);
            if (bank.ok) {
                ++ppkc_ok;
                shape_count += static_cast<int>(bank.shapes.size());
                std::cout << "  [PPkc] " << name << " -> " << bank.shapes.size() << " shapes\n";
            } else {
                std::cout << "  [FAIL] " << name << " -> " << bank.error << "\n";
            }
        } else if (is_form || is_rpck) {
            ++ilbm_total;
            auto img = wof::assets::decode_ilbm(bytes);
            if (img.ok) {
                ++ilbm_ok;
                std::cout << "  [ILBM] " << name << " -> " << img.width << "x" << img.height
                          << " (" << static_cast<int>(img.num_planes) << " bpp, "
                          << img.palette.size() << " colors)\n";
            } else {
                std::cout << "  [FAIL] " << name << " -> " << img.error << "\n";
            }
        }
    }
    std::cout << "\nSummary: " << ppkc_ok << "/" << ppkc_total << " shape banks (" << shape_count
              << " total named sprites), " << ilbm_ok << "/" << ilbm_total << " ILBM screens/palettes decoded.\n";
    return (ppkc_ok == ppkc_total && ilbm_ok == ilbm_total) ? 0 : 1;
}

int cmd_extract(const fs::path& adf_path, const fs::path& out_dir) {
    std::vector<uint8_t> data;
    if (!read_file_bytes(adf_path, data)) {
        std::cerr << "Error: cannot read " << adf_path << "\n";
        return 1;
    }
    const auto adf = wof::assets::parse_adf(data);
    if (!adf.ok) {
        std::cerr << "ADF Error: " << adf.error << "\n";
        return 1;
    }
    for (const auto& [rel, bytes] : adf.image.files) {
        const fs::path dst = out_dir / fs::path(rel);
        fs::create_directories(dst.parent_path());
        std::ofstream out(dst, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    std::cout << "Extracted " << adf.image.files.size() << " files to " << out_dir.string() << "\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        print_usage();
        return 1;
    }
    const std::string mode = argv[1];
    if (mode == "--verify") {
        return cmd_verify(argv[2]);
    }
    if (mode == "--inspect") {
        return cmd_inspect(argv[2]);
    }
    if (mode == "--extract" && argc >= 4) {
        return cmd_extract(argv[2], argv[3]);
    }
    if (mode == "--dump-pngs" && argc >= 4) {
        const auto res = wof::assets::export_assets_to_png(argv[2], argv[3]);
        if (!res.ok) {
            std::cerr << "Export error: " << res.error << "\n";
            return 1;
        }
        std::cout << "Exported " << res.screens_exported << " IFF screens, "
                  << res.sprites_exported << " sprites across " << res.banks_exported << " banks, and "
                  << res.sounds_exported << " WAV sound effects to " << argv[3] << "\n"
                  << "To customize any asset, copy edited files into overrides/ (preserving screens/, shapes/, sounds/) "
                  << "and enable Custom PNG/WAV Overrides in the Recomp Menu (F1).\n";
        return 0;
    }
    print_usage();
    return 1;
}
