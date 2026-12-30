// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace wof::assets {

enum class HunkMemType : uint8_t {
    Any = 0,
    Chip = 1,
    Fast = 2,
    Ext = 3,
};

enum class HunkKind : uint8_t {
    Code,
    Data,
    Bss,
};

struct HunkReloc {
    uint32_t target_hunk = 0;
    uint32_t offset = 0;
};

struct HunkSymbol {
    std::string name;
    uint32_t value = 0;
};

struct HunkSegment {
    uint32_t index = 0;
    HunkKind kind = HunkKind::Code;
    HunkMemType mem_type = HunkMemType::Any;
    uint32_t alloc_size = 0;
    std::vector<uint8_t> bytes;
    std::vector<HunkReloc> relocs;
    std::vector<HunkSymbol> symbols;
};

struct HunkExecutable {
    bool ok = false;
    std::string error;
    std::vector<HunkSegment> segments;
};

HunkExecutable parse_amiga_hunk(std::span<const uint8_t> data);

} // namespace wof::assets
