// SPDX-License-Identifier: GPL-3.0-or-later
#include "assets/adf_reader.hpp"
#include "assets/checksums.hpp"
#include "assets/hunk_parser.hpp"
#include "lifter.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

bool read_file(const fs::path& p, std::vector<uint8_t>& out) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto sz = in.tellg();
    if (sz < 0) return false;
    out.resize(static_cast<std::size_t>(sz));
    in.seekg(0);
    return static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), sz));
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 5) {
        std::cout
            << "Wings of Fury MC68000 -> C++20 Static Lifter (GPL-3.0)\n"
            << "Usage:\n"
            << "  m68k_recomp --adf  <Disk.1_or_adf> --out <out.cpp> [--module wings]\n"
            << "  m68k_recomp --hunk <wings_binary>  --out <out.cpp> [--module wings]\n";
        return 1;
    }

    std::string mode = argv[1];
    fs::path input_path = argv[2];
    fs::path out_path;
    std::string module_name = "wings";
    uint32_t code_base = 0x00100000u;
    uint32_t data_base = 0x00200000u;

    for (int i = 3; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--out" && i + 1 < argc) out_path = argv[++i];
        else if (arg == "--module" && i + 1 < argc) module_name = argv[++i];
        else if (arg == "--code-base" && i + 1 < argc) code_base = std::stoul(argv[++i], nullptr, 0);
        else if (arg == "--data-base" && i + 1 < argc) data_base = std::stoul(argv[++i], nullptr, 0);
    }

    if (out_path.empty()) {
        std::cerr << "Error: --out <file.cpp> is required.\n";
        return 1;
    }

    std::vector<uint8_t> raw;
    if (!read_file(input_path, raw)) {
        std::cerr << "Error: cannot read " << input_path << "\n";
        return 1;
    }

    std::vector<uint8_t> hunk_bytes;
    if (mode == "--adf") {
        auto ver = wof::assets::verify_buffer(raw);
        std::cout << "Input checksum: " << (ver.matched ? "VERIFIED" : "UNVERIFIED")
                  << " (" << ver.actual_sha256.substr(0, 16) << "...)\n";
        auto adf = wof::assets::parse_adf(raw);
        if (!adf.ok) {
            std::cerr << "ADF error: " << adf.error << "\n";
            return 1;
        }
        const std::string target = (module_name == "songplay") ? "Wings_of_Fury/songplay"
                                 : (module_name == "wofsongs") ? "Wings_of_Fury/wofsongs"
                                 : "Wings_of_Fury/wings";
        auto f = adf.image.find_case_insensitive(target);
        if (!f) {
            std::cerr << "Error: could not find " << target << " inside ADF.\n";
            return 1;
        }
        hunk_bytes.assign(f->begin(), f->end());
    } else if (mode == "--hunk") {
        hunk_bytes = std::move(raw);
    } else {
        std::cerr << "Unknown mode: " << mode << "\n";
        return 1;
    }

    auto exe = wof::assets::parse_amiga_hunk(hunk_bytes);
    if (!exe.ok) {
        std::cerr << "Hunk parse error: " << exe.error << "\n";
        return 1;
    }

    auto stats = wof::recomp::lift_hunk_to_cpp(exe, out_path, module_name, code_base, data_base);
    if (!stats.ok) {
        std::cerr << "Lift error: " << stats.error << "\n";
        return 1;
    }

    std::cout << "Lifted '" << module_name << "' -> " << out_path.string() << "\n"
              << "  Entry/Seed points:   " << stats.functions_discovered << "\n"
              << "  Instructions lifted: " << stats.instructions_lifted << "\n"
              << "  Unknown opcodes:     " << stats.unknown_opcodes << "\n";
    return 0;
}
