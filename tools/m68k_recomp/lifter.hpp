// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "assets/hunk_parser.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace wof::recomp {

struct LiftStats {
    bool ok = false;
    std::string error;
    uint32_t code_base = 0x00100000u;
    uint32_t data_base = 0x00200000u;
    std::size_t functions_discovered = 0;
    std::size_t instructions_lifted = 0;
    std::size_t unknown_opcodes = 0;
};

// Statically lifts an Amiga Hunk executable into a C++20 source file.
LiftStats lift_hunk_to_cpp(const wof::assets::HunkExecutable& exe,
                           const std::filesystem::path& out_cpp_path,
                           std::string_view module_name,
                           uint32_t code_base = 0x00100000u,
                           uint32_t data_base = 0x00200000u);

} // namespace wof::recomp
