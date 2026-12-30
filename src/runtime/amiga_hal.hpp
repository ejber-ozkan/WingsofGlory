// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "runtime/amiga_audio.hpp"
#include "runtime/amiga_video.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace wof::runtime {

struct M68kCpu;

// Synthetic AmigaOS library base addresses (placed above 2 MiB RAM so JSR -LVO(A6) traps cleanly)
constexpr uint32_t kExecBaseAddr      = 0x00F00000u;
constexpr uint32_t kDosBaseAddr       = 0x00F10000u;
constexpr uint32_t kGraphicsBaseAddr  = 0x00F20000u;
constexpr uint32_t kIntuitionBaseAddr = 0x00F30000u;
constexpr uint32_t kDiskfontBaseAddr  = 0x00F40000u;
constexpr uint32_t kIconBaseAddr      = 0x00F50000u;
constexpr uint32_t kMathFfpBaseAddr   = 0x00F60000u;
constexpr uint32_t kCiaaBaseAddr      = 0x00F70000u;

struct OpenFileHandle {
    std::vector<uint8_t> data;
    std::size_t pos = 0;
    std::string name;
    std::filesystem::path host_path;
    bool writable = false;
};

struct FreeBlock {
    uint32_t addr = 0;
    uint32_t size = 0;
};

struct IntServer {
    uint32_t node_addr = 0;
    uint32_t is_data = 0;
    uint32_t is_code = 0;
};

struct AmigaHal {
    std::filesystem::path asset_root;
    std::filesystem::path override_root = "overrides";
    bool enable_overrides = false;
    std::unordered_map<std::string, std::vector<uint8_t>> override_cache;
    int overrides_applied_count = 0;
    // Place dynamic heap at 0x00300000..0x007FFFFF (5 MiB) so it NEVER overlaps
    // wings (0x100000/0x200000) or songplay/wofsongs (0x280000..0x2BFFFF).
    uint32_t heap_cursor = 0x00300000u;
    std::vector<FreeBlock> free_list;
    uint32_t next_fh = 1;
    uint32_t next_lock = 0x100u;
    std::unordered_map<uint32_t, OpenFileHandle> open_files;
    struct LockEntry {
        std::filesystem::path host_path;
        std::string rel_name;
    };
    std::unordered_map<uint32_t, LockEntry> locks;
    std::unordered_map<uint32_t, uint32_t> alloc_sizes;
    std::vector<IntServer> vblank_servers;
    std::vector<IntServer> input_handlers;
    std::array<IntServer, 4> audio_vectors{}; // Exec SetIntVector(7..10) Paula audio channel handlers

    // Chipset state
    AmigaVideo video;
    AmigaAudio audio;
    uint16_t vhposr = 0;
    uint16_t joy1dat = 0;
    uint8_t  ciaa_pra = 0xffu; // Active-low fire button (bit 7 = port 2 fire)
    uint16_t intena = 0x4000u; // Kickstart boots with master INTEN (bit 14) enabled

    // Trace diagnostics & timing
    bool trace_calls = false;
    bool wait_tof_hit = false;
    uint32_t delay_ticks = 0; // Remaining 50Hz ticks requested by dos.library Delay()

    void init_exec_sysbase(M68kCpu& cpu);
    void clear_override_cache() { override_cache.clear(); }

    // AmigaOS LVO trap handler: called whenever JSR -LVO(A6) targets a synthetic library base
    void call_lvo(M68kCpu& cpu, uint32_t lib_base, int16_t lvo);

    // Hardware MMIO handlers ($DFF000..$DFF1FF, $BFE000..$BFFFFF)
    uint8_t  mmio_read8(uint32_t addr);
    uint16_t mmio_read16(uint32_t addr);
    void     mmio_write8(uint32_t addr, uint8_t val);
    void     mmio_write16(M68kCpu& cpu, uint32_t addr, uint16_t val);

private:
    void call_exec(M68kCpu& cpu, int16_t lvo);
    void call_dos(M68kCpu& cpu, int16_t lvo);
    void call_graphics(M68kCpu& cpu, int16_t lvo);
    void call_intuition(M68kCpu& cpu, int16_t lvo);
    void call_mathffp(M68kCpu& cpu, int16_t lvo);
    void call_ciaa(M68kCpu& cpu, int16_t lvo);

    std::string read_cstr(M68kCpu& cpu, uint32_t addr);
    uint32_t alloc_mem(uint32_t size, uint32_t reqs, M68kCpu& cpu);
    bool load_asset_bytes(const std::string& rel, const std::filesystem::path& full, std::vector<uint8_t>& out);
};

} // namespace wof::runtime
