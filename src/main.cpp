// SPDX-License-Identifier: GPL-3.0-or-later
#include "assets/hunk_parser.hpp"
#include "runtime/amiga_hal.hpp"
#include "runtime/m68k_cpu.hpp"

#ifdef WOF_HAS_SDL3
#include "platform/sdl_shell.hpp"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

namespace wof::recomp_gen {
void run_wings(wof::runtime::M68kCpu& cpu, uint64_t max_steps);
#ifdef WOF_HAS_AUDIO_MODULES
void run_songplay(wof::runtime::M68kCpu& cpu, uint64_t max_steps);
void run_wofsongs(wof::runtime::M68kCpu& cpu, uint64_t max_steps);
#endif
}

namespace {

void run_all_modules(wof::runtime::M68kCpu& cpu, uint64_t max_steps) {
    const uint64_t limit = (max_steps == 0) ? ~0ull : (cpu.instr_count + max_steps);
    while (!cpu.halted && !cpu.yield_frame && cpu.instr_count < limit) {
        if (cpu.pc >= 0x00EF0000u && cpu.pc < 0x00F80000u && cpu.hal) {
            const uint32_t lib_base = (cpu.pc + 0x1000u) & 0xFFFF0000u;
            const int16_t lvo = static_cast<int16_t>(static_cast<int32_t>(cpu.pc) - static_cast<int32_t>(lib_base));
            cpu.hal->call_lvo(cpu, lib_base, lvo);
            cpu.pc = cpu.pop32();
            if (cpu.pc == 0u) { cpu.halted = true; return; }
            continue;
        }
        if (cpu.pc >= 0x00200000u && cpu.pc < 0x00210000u && cpu.read16(cpu.pc) == 0x4EF9u) {
            cpu.pc = cpu.read32(cpu.pc + 2u);
            continue;
        }
        const uint64_t before_count = cpu.instr_count;
        const uint64_t rem = limit - cpu.instr_count;
        if (cpu.pc >= 0x00100000u && cpu.pc < 0x00200000u) {
            wof::recomp_gen::run_wings(cpu, rem);
#ifdef WOF_HAS_AUDIO_MODULES
        } else if (cpu.pc >= 0x00280000u && cpu.pc < 0x00290000u) {
            wof::recomp_gen::run_songplay(cpu, rem);
        } else if (cpu.pc >= 0x002a0000u && cpu.pc < 0x002b0000u) {
            wof::recomp_gen::run_wofsongs(cpu, rem);
#endif
        } else {
            cpu.halted = true;
            return;
        }
        if (cpu.instr_count == before_count && !cpu.halted) {
            cpu.halted = true;
            return;
        }
    }
}

uint32_t read_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

void write_be32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xffu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xffu);
    p[3] = static_cast<uint8_t>(v & 0xffu);
}

#ifdef WOF_HAS_SDL3
void dispatch_input_events(wof::runtime::M68kCpu& cpu, wof::runtime::AmigaHal& hal,
                           const std::vector<wof::platform::AmigaKeyEvent>& events) {
    if (hal.input_handlers.empty() || events.empty()) return;
    // Place temporary 22-byte Amiga InputEvent struct at 0x00001400 in low RAM
    constexpr uint32_t kEventAddr = 0x00001400u;
    for (const auto& ev : events) {
        cpu.write32(kEventAddr + 0u, 0u); // ie_NextEvent = NULL
        cpu.write8 (kEventAddr + 4u, ev.ie_class);
        cpu.write8 (kEventAddr + 5u, 0u);
        cpu.write16(kEventAddr + 6u, ev.ie_code);
        cpu.write16(kEventAddr + 8u, 0u); // ie_Qualifier
        cpu.write16(kEventAddr + 10u, static_cast<uint16_t>(ev.ie_x));
        cpu.write16(kEventAddr + 12u, static_cast<uint16_t>(ev.ie_y));
        cpu.write32(kEventAddr + 14u, 0u);
        cpu.write32(kEventAddr + 18u, 0u);

        for (const auto& h : hal.input_handlers) {
            if (h.is_code == 0) continue;
            const auto saved_d = cpu.d;
            const auto saved_a = cpu.a;
            const uint32_t saved_pc = cpu.pc;
            const uint16_t saved_sr = cpu.sr;

            cpu.a[0] = kEventAddr;
            cpu.a[1] = h.is_data;
            cpu.a[6] = wof::runtime::kExecBaseAddr;
            cpu.push32(0u);
            cpu.pc = h.is_code;
            run_all_modules(cpu, 10000);

            cpu.d = saved_d;
            cpu.a = saved_a;
            cpu.pc = saved_pc;
            cpu.sr = saved_sr;
            cpu.halted = false;
        }
    }
}
#endif

void fire_audio_interrupts(wof::runtime::M68kCpu& cpu, wof::runtime::AmigaHal& hal) {
    const uint16_t req = hal.audio.read_intreq();
    if ((req & 0x0780u) == 0) return;

    // 1. Dispatch 68000 Level-4 Audio Autovector ($00000070) — installed directly by both
    //    songplay (SongIntHandler @ 0x00280858) and wings's gameplay SFX driver (@ 0x0010EBAA).
    const uint32_t level4 = cpu.read32(0x00000070u);
    if (level4 != 0 && (hal.intena & 0x4000u) != 0 && (req & hal.intena & 0x0780u) != 0) {
        const auto saved_d = cpu.d;
        const auto saved_a = cpu.a;
        const uint32_t saved_pc = cpu.pc;
        const uint16_t saved_sr = cpu.sr;
        const bool saved_yield = cpu.yield_frame;

        // 68000 interrupt exception stack frame: 32-bit return PC (0 -> stop on RTE), then 16-bit SR
        cpu.push32(0u);
        cpu.push16(cpu.sr);
        cpu.pc = level4;
        cpu.yield_frame = false;
        run_all_modules(cpu, 20000);

        cpu.d = saved_d;
        cpu.a = saved_a;
        cpu.pc = saved_pc;
        cpu.sr = saved_sr;
        cpu.yield_frame = saved_yield;
        cpu.halted = false;
        return;
    }

    // 2. Fallback: Exec SetIntVector(7..10) per-channel audio handlers
    for (int ch = 0; ch < 4; ++ch) {
        const uint16_t bit = static_cast<uint16_t>(1u << (7 + ch));
        if ((req & bit) == 0) continue;
        const auto& vec = hal.audio_vectors[static_cast<std::size_t>(ch)];
        if (vec.is_code != 0) {
            const auto saved_d = cpu.d;
            const auto saved_a = cpu.a;
            const uint32_t saved_pc = cpu.pc;
            const uint16_t saved_sr = cpu.sr;
            const bool saved_yield = cpu.yield_frame;

            cpu.d[0] = 0x00000000u;
            cpu.d[1] = req;
            cpu.a[0] = 0x00dff000u;
            cpu.a[1] = vec.is_data;
            cpu.a[5] = vec.is_code;
            cpu.a[6] = wof::runtime::kExecBaseAddr;
            cpu.push32(0u);
            cpu.pc = vec.is_code;
            cpu.yield_frame = false;
            run_all_modules(cpu, 20000);

            cpu.d = saved_d;
            cpu.a = saved_a;
            cpu.pc = saved_pc;
            cpu.sr = saved_sr;
            cpu.yield_frame = saved_yield;
            cpu.halted = false;
            hal.audio.write_intreq(bit);
        }
    }
}

void fire_vblank(wof::runtime::M68kCpu& cpu, wof::runtime::AmigaHal& hal) {
    for (const auto& srv : hal.vblank_servers) {
        if (srv.is_code == 0) continue;
        const auto saved_d = cpu.d;
        const auto saved_a = cpu.a;
        const uint32_t saved_pc = cpu.pc;
        const uint16_t saved_sr = cpu.sr;

        cpu.a[1] = srv.is_data;
        cpu.a[5] = srv.is_code;
        cpu.a[6] = wof::runtime::kExecBaseAddr;
        cpu.push32(0u);
        cpu.pc = srv.is_code;
        run_all_modules(cpu, 20000);

        cpu.d = saved_d;
        cpu.a = saved_a;
        cpu.pc = saved_pc;
        cpu.sr = saved_sr;
        cpu.halted = false;
    }
}

#ifdef WOF_HAS_SDL3
// Determine whether the nearest active mission target (island bunker/turret or enemy ship)
// is to the LEFT (-1) or RIGHT (+1) of the USS Wasp carrier.
int detect_mission_direction(wof::runtime::M68kCpu& cpu, int16_t carrier_bow_x, int16_t carrier_stern_x) {
    constexpr uint32_t kA4 = 0x00207ffeu;
    const int carrier_mid_x = (static_cast<int>(carrier_bow_x) + static_cast<int>(carrier_stern_x)) / 2;
    int best_dist = 1 << 30;
    int best_dir = 0;

    // 1. Check the 3 enemy ship structs (A4 - 23454, -23394, -23364): offset +4 != 0 means active
    const int32_t ship_offs[3] = {-23454, -23394, -23364};
    for (int32_t off : ship_offs) {
        const uint32_t addr = static_cast<uint32_t>(static_cast<int32_t>(kA4) + off);
        const uint16_t alive = cpu.read16(addr + 4u);
        if (alive != 0) {
            const int ship_x = static_cast<int>(static_cast<int16_t>(cpu.read16(addr + 0u))) << 2;
            const int dist = std::abs(ship_x - carrier_mid_x);
            if (dist > 220 && dist < best_dist) {
                best_dist = dist;
                best_dir = (ship_x < carrier_mid_x) ? -1 : 1;
            }
        }
    }

    // 2. Scan active enemy structures in the loaded map buffer (A4 - 27094 .. A4 - 27090)
    const uint32_t map_start = cpu.read32(kA4 - 27094u);
    const uint32_t map_end   = cpu.read32(kA4 - 27090u);
    if (map_start >= 0x00100000u && map_end > map_start && map_end <= cpu.ram.size() && (map_end - map_start) <= 16384u) {
        for (uint32_t p = map_start; p + 2u <= map_end; p += 2u) {
            const uint16_t w = cpu.read16(p);
            if ((w & 0x8000u) == 0) continue; // Only active/populated structure cells
            const uint16_t tok = (w >> 2) & 0x3fu;
            if (tok == 0x01u || tok == 0x02u || tok == 0x03u || tok == 0x0fu) {
                const int world_x = static_cast<int>(p - map_start) << 2;
                const int dist = std::abs(world_x - carrier_mid_x);
                if (dist > 220 && dist < best_dist) {
                    best_dist = dist;
                    best_dir = (world_x < carrier_mid_x) ? -1 : 1;
                }
            }
        }
        if (best_dir == 0) {
            const int map_mid_x = static_cast<int>(map_end - map_start) << 1;
            best_dir = (carrier_mid_x >= map_mid_x) ? -1 : 1;
        }
    }

    return (best_dir != 0) ? best_dir : -1; // Default LEFT (bow direction)
}

// Detect whether the airborne Hellcat is approaching or flying over an active enemy island.
// Uses wings's live 5-slot island table at A4-23204 (start/end map offsets, active flag, enemy count)
// and the loaded map buffer (A4-27094..A4-27090; bits 0..1 == 1 = island land, bit 15 = intact structure).
bool is_near_enemy_island(wof::runtime::M68kCpu& cpu, int16_t plane_x, int16_t plane_facing) {
    constexpr uint32_t kA4 = 0x00207ffeu;
    const uint32_t map_start = cpu.read32(kA4 - 27094u);
    const uint32_t map_end   = cpu.read32(kA4 - 27090u);
    const bool map_valid = (map_start >= 0x00100000u && map_end > map_start &&
                            map_end <= cpu.ram.size() && (map_end - map_start) <= 16384u);

    constexpr int kApproachDist = 360; // ~1.1 screen widths ahead of island shoreline
    constexpr int kOverMargin   = 80;  // slight buffer past shoreline while flying over island

    for (uint32_t i = 0; i < 5u; ++i) {
        const uint32_t isl = cpu.read32(kA4 - 23204u + i * 4u);
        if (isl < 0x00100000u || isl + 28u > cpu.ram.size()) continue;
        const uint16_t active    = cpu.read16(isl + 4u);
        const int16_t  start_off = static_cast<int16_t>(cpu.read16(isl + 0u));
        const int16_t  end_off   = static_cast<int16_t>(cpu.read16(isl + 2u));
        if (active == 0 || end_off <= start_off) continue;

        const int left_x  = static_cast<int>(start_off) * 4;
        const int right_x = static_cast<int>(end_off) * 4;
        const bool over_island = (plane_x >= left_x - kOverMargin && plane_x <= right_x + kOverMargin);
        const bool approaching = (plane_facing < 0 && plane_x > right_x && plane_x <= right_x + kApproachDist) ||
                                 (plane_facing > 0 && plane_x < left_x  && plane_x >= left_x - kApproachDist);
        if (!over_island && !approaching) continue;

        // Only slow down if the island still has active enemies or intact structures
        const int16_t enemy_cnt = static_cast<int16_t>(cpu.read16(isl + 12u));
        if (enemy_cnt > 0) return true;
        if (map_valid) {
            const uint32_t p0 = map_start + static_cast<uint32_t>(std::max<int>(0, start_off));
            const uint32_t p1 = std::min(map_end, map_start + static_cast<uint32_t>(end_off) + 2u);
            for (uint32_t p = p0; p + 2u <= p1; p += 2u) {
                const uint16_t w = cpu.read16(p);
                if ((w & 0x0003u) == 1u && (w & 0x8000u) != 0u) return true;
            }
        }
    }
    return false;
}
#endif

// ---------------------------------------------------------------------------
// Smooth Motion Sub-Tick Interpolation Engine (50 / 60 / 120 FPS)
//
// Original 1990 Amiga Wings of Fury runs physics at 1 tick per 4 VBlanks
// (12.5 Hz PAL / 15 Hz NTSC) and takes ~4 VBlanks to blit each frame.
// Because 0x00100228 clears & redraws the entire back buffer from 1-pixel
// world coordinates (snapshotted in 0x00100F88), we can render true
// interpolated sub-frames at full display rate (50, 60, or 120 FPS) while
// preserving 100% authentic 1990 physics, hitboxes, and animation timing.
// ---------------------------------------------------------------------------
struct InterpSnapshot {
    bool valid = false;
    int16_t plane_x = 0;        // A4 - 24452
    int16_t plane_y = 0;        // A4 - 24454
    int16_t elev_y  = 0;        // A4 - 23632
    int16_t plane_state = -1;   // plane_ptr + 12

    // 15 + 1 projectiles (bombs, rockets, torpedoes, flak, parachutes)
    int32_t  proj_x[16] = {};   // obj + 0 (16.16 fixed-point)
    int32_t  proj_y[16] = {};   // obj + 4 (16.16 fixed-point)
    uint16_t proj_act[16] = {}; // obj + 32

    // 4 enemy aircraft (A4 - 24020, stride 52)
    uint16_t enemy_act[4] = {}; // obj + 0
    int16_t  enemy_x[4] = {};   // obj + 32
    int16_t  enemy_y[4] = {};   // obj + 38

    // 4 enemy ships/boats (A4 - 23812, stride 20)
    int16_t  boat_x0[4] = {};   // obj + 0
    int16_t  boat_x1[4] = {};   // obj + 2

    // 5 island soldier groups (A4 - 24424, stride 64, up to 7 soldiers x 8B at +8)
    uint16_t sol_act[5][7] = {};
    int16_t  sol_x[5][7] = {};
    int16_t  sol_y[5][7] = {};
};

InterpSnapshot capture_interp_snapshot(wof::runtime::M68kCpu& cpu) {
    constexpr uint32_t kA4 = 0x00207ffeu;
    InterpSnapshot s;
    const uint32_t plane_ptr = cpu.read32(kA4 - 12818u);
    if (plane_ptr < 0x00200000u || plane_ptr + 32u > 0x00210000u) {
        return s;
    }
    s.valid       = true;
    s.plane_y     = static_cast<int16_t>(cpu.read16(kA4 - 24454u));
    s.plane_x     = static_cast<int16_t>(cpu.read16(kA4 - 24452u));
    s.elev_y      = static_cast<int16_t>(cpu.read16(kA4 - 23632u));
    s.plane_state = static_cast<int16_t>(cpu.read16(plane_ptr + 12u));

    for (uint32_t i = 0; i < 16u; ++i) {
        const uint32_t base = (i < 15u) ? (kA4 - 25424u + i * 42u) : (kA4 - 23146u);
        s.proj_x[i]   = static_cast<int32_t>(cpu.read32(base + 0u));
        s.proj_y[i]   = static_cast<int32_t>(cpu.read32(base + 4u));
        s.proj_act[i] = cpu.read16(base + 32u);
    }
    for (uint32_t i = 0; i < 4u; ++i) {
        const uint32_t base = kA4 - 24020u + i * 52u;
        s.enemy_act[i] = cpu.read16(base + 0u);
        s.enemy_x[i]   = static_cast<int16_t>(cpu.read16(base + 32u));
        s.enemy_y[i]   = static_cast<int16_t>(cpu.read16(base + 38u));
    }
    for (uint32_t i = 0; i < 4u; ++i) {
        const uint32_t base = kA4 - 23812u + i * 20u;
        s.boat_x0[i] = static_cast<int16_t>(cpu.read16(base + 0u));
        s.boat_x1[i] = static_cast<int16_t>(cpu.read16(base + 2u));
    }
    for (uint32_t g = 0; g < 5u; ++g) {
        const uint32_t grp = kA4 - 24424u + g * 64u;
        for (uint32_t k = 0; k < 7u; ++k) {
            const uint32_t sol = grp + 8u + k * 8u;
            s.sol_act[g][k] = cpu.read16(sol + 0u);
            s.sol_x[g][k]   = static_cast<int16_t>(cpu.read16(sol + 2u));
            s.sol_y[g][k]   = static_cast<int16_t>(cpu.read16(sol + 4u));
        }
    }
    return s;
}

int16_t lerp_i16_guarded(int16_t a, int16_t b, float alpha, int max_delta) {
    const int d = static_cast<int>(b) - static_cast<int>(a);
    if (d == 0 || std::abs(d) > max_delta) return b;
    return static_cast<int16_t>(std::lround(static_cast<double>(a) + static_cast<double>(d) * static_cast<double>(alpha)));
}

int32_t lerp_i32_guarded(int32_t a, int32_t b, float alpha, int64_t max_delta) {
    const int64_t d = static_cast<int64_t>(b) - static_cast<int64_t>(a);
    if (d == 0 || std::llabs(d) > max_delta) return b;
    return static_cast<int32_t>(std::llround(static_cast<double>(a) + static_cast<double>(d) * static_cast<double>(alpha)));
}

// Render one sub-frame at fraction alpha in (0, 1) between prev and curr using
// wings's authentic Blitter/Copper renderer (0x0010022C..0x00100342), then
// restore all CPU/RAM/video state so zero physics or animation timers advance.
bool render_interpolated_subframe(wof::runtime::M68kCpu& cpu,
                                  wof::runtime::AmigaHal& hal,
                                  const InterpSnapshot& prev,
                                  const InterpSnapshot& curr,
                                  float alpha,
                                  int16_t* out_cam_x = nullptr,
                                  int16_t* out_cam_y = nullptr,
                                  int16_t* out_zoom_shift = nullptr) {
    constexpr uint32_t kA4 = 0x00207ffeu;
    if (!prev.valid || !curr.valid) return false;
    if (cpu.pc != 0x0010aa44u && cpu.pc != 0x0010aa48u) return false;
    if (cpu.a[7] < 4096u || cpu.a[7] + 64u > cpu.ram.size()) return false;
    if (cpu.read32(cpu.a[7]) != 0x0010022cu) return false;
    if (cpu.read8(kA4 - 24794u) != 0u) return false; // skip mission-init reset frame

    // Guard against abrupt teleports (e.g. respawn/mission transition)
    if (std::abs(static_cast<int>(curr.plane_x) - static_cast<int>(prev.plane_x)) > 160 ||
        std::abs(static_cast<int>(curr.plane_y) - static_cast<int>(prev.plane_y)) > 120) {
        return false;
    }

    // 1. Save CPU registers, HUNK_DATA (32 KB), HUNK_BSS (16 B), stack slice,
    //    3 tiny heap particle buffers, 5 island structs, and video chip state.
    const auto saved_d = cpu.d;
    const auto saved_a = cpu.a;
    const uint32_t saved_pc = cpu.pc;
    const uint16_t saved_sr = cpu.sr;
    const bool saved_halted = cpu.halted;
    const bool saved_yield = cpu.yield_frame;
    const uint64_t saved_instr = cpu.instr_count;

    constexpr uint32_t kDataBase = 0x00200000u;
    constexpr uint32_t kDataLen  = 0x00008000u;
    constexpr uint32_t kBssBase  = 0x00220000u;
    constexpr uint32_t kBssLen   = 0x00000010u;
    static std::array<uint8_t, kDataLen> saved_data;
    static std::array<uint8_t, kBssLen>  saved_bss;
    std::memcpy(saved_data.data(), cpu.ram.data() + kDataBase, kDataLen);
    std::memcpy(saved_bss.data(),  cpu.ram.data() + kBssBase,  kBssLen);

    const uint32_t sp_base = cpu.a[7] - 2048u;
    constexpr uint32_t kStackLen = 2048u + 64u;
    static std::array<uint8_t, kStackLen> saved_stack;
    std::memcpy(saved_stack.data(), cpu.ram.data() + sp_base, kStackLen);

    const uint32_t p16590 = cpu.read32(kA4 - 16590u);
    const uint32_t p16550 = cpu.read32(kA4 - 16550u);
    const uint32_t p16536 = cpu.read32(kA4 - 16536u);
    const bool ok_16590 = (p16590 >= 0x00010000u && p16590 + 80u  <= cpu.ram.size());
    const bool ok_16550 = (p16550 >= 0x00010000u && p16550 + 800u <= cpu.ram.size());
    const bool ok_16536 = (p16536 >= 0x00010000u && p16536 + 360u <= cpu.ram.size());
    std::array<uint8_t, 80>  saved_16590{};
    std::array<uint8_t, 800> saved_16550{};
    std::array<uint8_t, 360> saved_16536{};
    if (ok_16590) std::memcpy(saved_16590.data(), cpu.ram.data() + p16590, 80u);
    if (ok_16550) std::memcpy(saved_16550.data(), cpu.ram.data() + p16550, 800u);
    if (ok_16536) std::memcpy(saved_16536.data(), cpu.ram.data() + p16536, 360u);

    uint32_t isl_ptrs[5] = {};
    std::array<std::array<uint8_t, 32>, 5> saved_isls{};
    for (uint32_t i = 0; i < 5u; ++i) {
        const uint32_t p = cpu.read32(kA4 - 23204u + i * 4u);
        if (p >= 0x00010000u && p + 32u <= cpu.ram.size()) {
            isl_ptrs[i] = p;
            std::memcpy(saved_isls[i].data(), cpu.ram.data() + p, 32u);
        }
    }

    const uint32_t saved_cop1lc = hal.video.cop1lc;
    const auto saved_vregs = hal.video.regs;
    const bool saved_wait_tof = hal.wait_tof_hit;

    // 2. Inject interpolated world coordinates for this sub-frame
    cpu.write16(kA4 - 24452u, static_cast<uint16_t>(lerp_i16_guarded(prev.plane_x, curr.plane_x, alpha, 160)));
    cpu.write16(kA4 - 24454u, static_cast<uint16_t>(lerp_i16_guarded(prev.plane_y, curr.plane_y, alpha, 120)));
    cpu.write16(kA4 - 23632u, static_cast<uint16_t>(lerp_i16_guarded(prev.elev_y,  curr.elev_y,  alpha, 40)));

    constexpr int64_t kMaxProjDeltaFx = static_cast<int64_t>(120) << 16;
    for (uint32_t i = 0; i < 16u; ++i) {
        if ((prev.proj_act[i] & 0xff00u) != 0 && (curr.proj_act[i] & 0xff00u) != 0) {
            const uint32_t base = (i < 15u) ? (kA4 - 25424u + i * 42u) : (kA4 - 23146u);
            cpu.write32(base + 0u, static_cast<uint32_t>(lerp_i32_guarded(prev.proj_x[i], curr.proj_x[i], alpha, kMaxProjDeltaFx)));
            cpu.write32(base + 4u, static_cast<uint32_t>(lerp_i32_guarded(prev.proj_y[i], curr.proj_y[i], alpha, kMaxProjDeltaFx)));
        }
    }
    for (uint32_t i = 0; i < 4u; ++i) {
        if (prev.enemy_act[i] != 0 && curr.enemy_act[i] != 0) {
            const uint32_t base = kA4 - 24020u + i * 52u;
            cpu.write16(base + 32u, static_cast<uint16_t>(lerp_i16_guarded(prev.enemy_x[i], curr.enemy_x[i], alpha, 120)));
            cpu.write16(base + 38u, static_cast<uint16_t>(lerp_i16_guarded(prev.enemy_y[i], curr.enemy_y[i], alpha, 120)));
        }
    }
    for (uint32_t i = 0; i < 4u; ++i) {
        if (prev.boat_x1[i] != 0 && curr.boat_x1[i] != 0) {
            const uint32_t base = kA4 - 23812u + i * 20u;
            cpu.write16(base + 0u, static_cast<uint16_t>(lerp_i16_guarded(prev.boat_x0[i], curr.boat_x0[i], alpha, 40)));
            cpu.write16(base + 2u, static_cast<uint16_t>(lerp_i16_guarded(prev.boat_x1[i], curr.boat_x1[i], alpha, 40)));
        }
    }
    for (uint32_t g = 0; g < 5u; ++g) {
        const uint32_t grp = kA4 - 24424u + g * 64u;
        for (uint32_t k = 0; k < 7u; ++k) {
            if (prev.sol_act[g][k] != 0 && curr.sol_act[g][k] != 0) {
                const uint32_t sol = grp + 8u + k * 8u;
                cpu.write16(sol + 2u, static_cast<uint16_t>(lerp_i16_guarded(prev.sol_x[g][k], curr.sol_x[g][k], alpha, 32)));
                cpu.write16(sol + 4u, static_cast<uint16_t>(lerp_i16_guarded(prev.sol_y[g][k], curr.sol_y[g][k], alpha, 32)));
            }
        }
    }
    // Interpolate 40 smoke/explosion particles back from next-tick position along their velocity vector
    if (ok_16550) {
        const double back = 1.0 - static_cast<double>(alpha);
        for (uint32_t i = 0; i < 40u; ++i) {
            const uint32_t p = p16550 + i * 20u;
            if (cpu.read16(p + 16u) == 0u) continue;
            const int32_t px = static_cast<int32_t>(cpu.read32(p + 0u));
            const int32_t py = static_cast<int32_t>(cpu.read32(p + 4u));
            const int32_t vx = static_cast<int32_t>(cpu.read32(p + 8u));
            const int32_t vy = static_cast<int32_t>(cpu.read32(p + 12u));
            if (std::llabs(static_cast<int64_t>(vx)) < (int64_t{64} << 16) &&
                std::llabs(static_cast<int64_t>(vy)) < (int64_t{64} << 16)) {
                cpu.write32(p + 0u, static_cast<uint32_t>(px - static_cast<int32_t>(std::llround(static_cast<double>(vx) * back))));
                cpu.write32(p + 4u, static_cast<uint32_t>(py - static_cast<int32_t>(std::llround(static_cast<double>(vy) * back))));
            }
        }
    }

    // 3. Execute ONLY the render body (0x0010022C .. 0x00100342 RTS) using sentinel return 0u
    cpu.pc = cpu.pop32(); // 0x0010022Cu
    cpu.a[0] = 0x00dff000u;
    cpu.write32(cpu.a[7], 0u); // sentinel so 0x00100342 RTS stops immediately!
    cpu.halted = false;
    cpu.yield_frame = false;
    run_all_modules(cpu, 400000);

    const bool rendered_ok = (cpu.pc == 0u);
    if (rendered_ok) {
        if (out_cam_x)      *out_cam_x      = static_cast<int16_t>(cpu.read16(kA4 - 24782u));
        if (out_cam_y)      *out_cam_y      = static_cast<int16_t>(cpu.read16(kA4 - 24780u));
        if (out_zoom_shift) *out_zoom_shift = static_cast<int16_t>(cpu.read16(kA4 - 24778u));
        hal.video.render_frame(cpu);
    }

    // 4. Restore EVERY byte of saved game, stack, heap, and chip state
    std::memcpy(cpu.ram.data() + kDataBase, saved_data.data(), kDataLen);
    std::memcpy(cpu.ram.data() + kBssBase,  saved_bss.data(),  kBssLen);
    std::memcpy(cpu.ram.data() + sp_base,   saved_stack.data(), kStackLen);
    if (ok_16590) std::memcpy(cpu.ram.data() + p16590, saved_16590.data(), 80u);
    if (ok_16550) std::memcpy(cpu.ram.data() + p16550, saved_16550.data(), 800u);
    if (ok_16536) std::memcpy(cpu.ram.data() + p16536, saved_16536.data(), 360u);
    for (uint32_t i = 0; i < 5u; ++i) {
        if (isl_ptrs[i] != 0u) std::memcpy(cpu.ram.data() + isl_ptrs[i], saved_isls[i].data(), 32u);
    }
    hal.video.cop1lc = saved_cop1lc;
    hal.video.regs = saved_vregs;
    hal.wait_tof_hit = saved_wait_tof;

    cpu.d = saved_d;
    cpu.a = saved_a;
    cpu.pc = saved_pc;
    cpu.sr = saved_sr;
    cpu.halted = saved_halted;
    cpu.yield_frame = saved_yield;
    cpu.instr_count = saved_instr;
    return rendered_ok;
}

enum class AutoLandingStage { Off = 0, FlyToApproach, AlignStern, FinalFlare, DeckBrake };

struct AutoLandCmd {
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    bool fire = false;
    bool trim_speed = false;
    std::string banner;
    bool completed = false;
};

// Closed-loop USS Wasp Carrier Auto-Landing controller.
// Operates in logical (un-inverted) flight coordinates; caller flips up/down if game_inv_y is set.
AutoLandCmd step_auto_landing(wof::runtime::M68kCpu& cpu,
                              AutoLandingStage& stage,
                              int& stage_frames,
                              int16_t plane_x, int16_t plane_y,
                              int16_t plane_state, int16_t plane_facing,
                              int16_t plane_speed, int16_t plane_pitch,
                              int16_t turn_phase, int16_t elev_state,
                              int16_t carrier_bow, int16_t carrier_stern) {
    constexpr uint32_t kA4 = 0x00207ffeu;
    AutoLandCmd out;

    const bool carrier_alive = (cpu.read16(kA4 - 23330u) != 0u);
    if (!carrier_alive) {
        stage = AutoLandingStage::Off;
        out.banner = "AUTO-LANDING CANCELLED: CARRIER LOST!";
        return out;
    }

    // Completed once elevator begins descending or reaches hangar
    if (stage == AutoLandingStage::DeckBrake &&
        (elev_state == 3 || elev_state == 1 || plane_state == 11)) {
        stage = AutoLandingStage::Off;
        out.completed = true;
        out.banner = "LANDED ON USS WASP - REFUELING & REARMING!";
        return out;
    }

    if (plane_state != 0 && plane_state != 1 && plane_state != 7) {
        stage = AutoLandingStage::Off;
        return out;
    }

    ++stage_frames;

    auto hold_altitude = [&](int target_y, int dir) {
        out.left  = (dir < 0);
        out.right = (dir > 0);
        const int err = static_cast<int>(plane_y) - target_y; // + = too high, - = too low
        if (err < -6 || plane_pitch < -1500) {
            out.up = true;
        } else if (err > 6) {
            const int desired_pitch = std::clamp(-err * 30, -1200, -250);
            if (plane_pitch > desired_pitch) {
                out.down = true;
            } else if (plane_pitch < desired_pitch - 150) {
                out.up = true;
            }
        } else if (plane_pitch < -40) {
            // Pull gently out of residual negative dive pitch back to level 0 deg
            out.up = true;
        }
    };

    switch (stage) {
        case AutoLandingStage::FlyToApproach: {
            if (plane_state == 1) {
                stage = AutoLandingStage::DeckBrake;
                stage_frames = 0;
                break;
            }
            // Already lined up behind the stern facing LEFT with plenty of room? Go straight to AlignStern!
            if (plane_facing < 0 && turn_phase == 0 &&
                plane_x >= carrier_stern + 320 && plane_x <= carrier_stern + 1200 &&
                plane_y >= 55 && plane_y <= 175) {
                stage = AutoLandingStage::AlignStern;
                stage_frames = 0;
                break;
            }
            const int gate_min = carrier_stern + 720;
            const int gate_max = carrier_stern + 1040;
            const int desired_dir = (plane_x < gate_min) ? 1 : -1;
            const int cruise_y = (plane_x > carrier_stern + 220) ? 78
                               : ((plane_x >= carrier_bow - 140) ? 120 : 95);

            if (plane_x >= gate_min && plane_x <= gate_max && plane_y >= 58 && turn_phase == 0) {
                stage = AutoLandingStage::AlignStern;
                stage_frames = 0;
                out.left = true;
            } else if (plane_facing != desired_dir) {
                if (plane_y < 95 && turn_phase == 0) {
                    // Climb to safe turn altitude before turning around
                    out.left  = (plane_facing < 0);
                    out.right = (plane_facing > 0);
                    out.up = true;
                } else {
                    out.left  = (desired_dir < 0);
                    out.right = (desired_dir > 0);
                    if (plane_y < 80 || plane_pitch < -100) out.up = true;
                }
            } else {
                hold_altitude(cruise_y, desired_dir);
            }
            out.banner = "AUTO-LANDING [1/4]: RETURNING TO USS WASP APPROACH... (Move stick/arrows to cancel)";
            break;
        }

        case AutoLandingStage::AlignStern: {
            if (plane_state == 1) {
                stage = AutoLandingStage::DeckBrake;
                stage_frames = 0;
                break;
            }
            if (plane_facing != -1 || turn_phase != 0) {
                out.left = true;
                if (plane_y < 72 || plane_pitch < -100) out.up = true;
                out.banner = "AUTO-LANDING [2/4]: TURNING ONTO FINAL APPROACH... (Move stick/arrows to cancel)";
                break;
            }
            if (plane_x < carrier_stern + 70) {
                // Past flare entry without being aligned -> safe go-around
                stage = AutoLandingStage::FlyToApproach;
                stage_frames = 0;
                out.left = true;
                out.up = true;
                break;
            }
            out.trim_speed = true;
            const int dist_to_flare = std::max(0, static_cast<int>(plane_x) - (static_cast<int>(carrier_stern) + 200));
            const int target_y = std::clamp(58 + dist_to_flare / 16, 56, 92);
            hold_altitude(target_y, -1);

            if (plane_x <= carrier_stern + 210) {
                if (plane_y >= 44 && plane_y <= 92 && plane_pitch >= -1500) {
                    stage = AutoLandingStage::FinalFlare;
                    stage_frames = 0;
                } else {
                    // Too high or steep -> automatic go-around
                    stage = AutoLandingStage::FlyToApproach;
                    stage_frames = 0;
                    out.left = true;
                    out.up = true;
                }
            }
            out.banner = "AUTO-LANDING [2/4]: LINING UP ON GLIDE SLOPE... (Move stick/arrows to cancel)";
            break;
        }

        case AutoLandingStage::FinalFlare: {
            if (plane_state == 1) {
                stage = AutoLandingStage::DeckBrake;
                stage_frames = 0;
                out.up = true; // Keep tailhook down on touchdown!
                break;
            }
            // Overshot carrier bow while still airborne -> safe go-around!
            if (plane_x < carrier_bow + 25 || plane_facing != -1) {
                stage = AutoLandingStage::FlyToApproach;
                stage_frames = 0;
                out.left = (plane_facing < 0);
                out.right = (plane_facing > 0);
                out.up = true;
                break;
            }
            out.trim_speed = true;
            // Pure UP engages wings's authentic tailhook landing flare (A4-21844 = 1, pitch = +600, gentle sink).
            // Before crossing the stern, keep a minimum floor (y >= 48) so we never clip the stern.
            out.up = true;
            if (plane_x > carrier_stern + 12 && plane_y < 48) {
                out.left = true;
            }
            out.banner = "AUTO-LANDING [3/4]: TAILHOOK FLARE - TOUCHING DOWN!";
            break;
        }

        case AutoLandingStage::DeckBrake: {
            if (plane_state == 7) {
                // Arresting wire caught! Let the wire smoothly halt the Hellcat on deck.
                out.up = true;
                out.banner = "AUTO-LANDING [4/4]: ARRESTING WIRE CAUGHT - STOPPING!";
                break;
            }
            if (plane_state == 0) {
                // Bounced off deck -> safe go-around!
                stage = AutoLandingStage::FlyToApproach;
                stage_frames = 0;
                out.left = (plane_facing < 0);
                out.right = (plane_facing > 0);
                out.up = true;
                break;
            }
            const uint32_t elev_ptr = cpu.read32(kA4 - 12810u);
            const int16_t elev_x = (elev_ptr >= 0x00200000u && elev_ptr + 4u <= 0x00210000u)
                ? static_cast<int16_t>(cpu.read16(elev_ptr))
                : static_cast<int16_t>(carrier_bow + 424);

            const int dx = static_cast<int>(plane_x) - static_cast<int>(elev_x);
            if (plane_speed > 260) {
                // Keep UP held so tail stays down (A4-21858=0) and tailhook catches the arresting wires!
                out.up = true;
                out.right = (plane_facing < 0);
                out.left  = (plane_facing > 0);
            } else if (dx > 20) {
                // Taxi gently left toward elevator pad
                if (plane_facing > 0 || plane_speed < 130) out.left = true;
            } else if (dx < -14) {
                // Taxi gently right toward elevator pad
                if (plane_facing < 0 || plane_speed < 130) out.right = true;
            } else if (plane_speed > 0) {
                // Over the elevator pad: brake to complete stop
                out.right = (plane_facing < 0);
                out.left  = (plane_facing > 0);
            } else {
                // Parked on elevator pad at speed 0 -> press Fire to lower into hangar!
                out.fire = ((stage_frames % 12) < 4);
            }
            out.banner = "AUTO-LANDING [4/4]: BRAKING & TAXIING TO ELEVATOR...";
            break;
        }

        case AutoLandingStage::Off:
            break;
    }
    return out;
}

} // namespace

int main(int argc, char** argv) {
    std::filesystem::path asset_dir = "extracted/Wings_of_Fury";
    std::filesystem::path override_dir = "overrides";
    std::filesystem::path dump_frame_path;
    std::filesystem::path test_smooth_dir;
    std::filesystem::path test_vfx_dir;
    bool test_autoland = false;
    uint64_t max_steps = 0; // 0 = run interactively in SDL3 window
    int sim_frames = 0;
    bool trace = false;
    bool headless = false;
    bool cli_enable_overrides = false;

    bool custom_asset_dir = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--assets" && i + 1 < argc) { asset_dir = argv[++i]; custom_asset_dir = true; }
        else if (arg == "--overrides" && i + 1 < argc) { override_dir = argv[++i]; cli_enable_overrides = true; }
        else if (arg == "--steps" && i + 1 < argc) { max_steps = std::stoull(argv[++i]); headless = true; }
        else if (arg == "--sim-frames" && i + 1 < argc) { sim_frames = std::stoi(argv[++i]); headless = true; }
        else if (arg == "--dump-frame" && i + 1 < argc) { dump_frame_path = argv[++i]; headless = true; }
        else if (arg == "--test-smooth" && i + 1 < argc) { test_smooth_dir = argv[++i]; headless = true; }
        else if (arg == "--test-vfx" && i + 1 < argc) { test_vfx_dir = argv[++i]; headless = true; }
        else if (arg == "--test-autoland") { test_autoland = true; headless = true; }
        else if (arg == "--trace") trace = true;
        else if (arg == "--headless") headless = true;
    }

    // If launched directly (e.g. double-clicking wings_recomp.exe or via shortcut) from a different CWD,
    // locate the main folder next to the executable so extracted/, overrides/, and shaders/ resolve cleanly.
    if (!custom_asset_dir && !std::filesystem::exists(asset_dir) && argc > 0 && argv[0] && argv[0][0] != '\0') {
        std::error_code ec;
        std::filesystem::path exe_dir = std::filesystem::weakly_canonical(argv[0], ec).parent_path();
        for (int depth = 0; depth < 3 && !exe_dir.empty(); ++depth) {
            if (std::filesystem::exists(exe_dir / "extracted", ec) ||
                std::filesystem::exists(exe_dir / "shaders", ec)) {
                std::filesystem::current_path(exe_dir, ec);
                break;
            }
            exe_dir = exe_dir.parent_path();
        }
    }

    auto resolve_wings_binary = [](const std::filesystem::path& dir) -> std::filesystem::path {
        std::error_code ec;
        if (std::filesystem::is_regular_file(dir / "wings", ec)) return dir / "wings";
        if (std::filesystem::is_regular_file(dir / "Wings", ec)) return dir / "Wings";
        return dir / "wings";
    };

    auto wings_path = resolve_wings_binary(asset_dir);
#ifdef WOF_HAS_SDL3
    if (!headless && !std::filesystem::exists(wings_path)) {
        const auto extract_root = asset_dir.has_parent_path() ? asset_dir.parent_path() : std::filesystem::path("extracted");
        if (!wof::platform::SdlShell::run_disk_drop_screen(extract_root)) {
            return 0;
        }
        wings_path = resolve_wings_binary(asset_dir);
    }
#endif
    std::ifstream in(wings_path, std::ios::binary | std::ios::ate);
    if (!in) {
        std::cerr << "Error: cannot find extracted game binary at " << wings_path << "\n"
                  << "Run Launch_WingsOfFury.bat / Launch_WingsOfFury.sh (or scripts/setup.ps1 / scripts/setup.sh) first.\n";
        return 1;
    }
    const auto sz = in.tellg();
    std::vector<uint8_t> raw(static_cast<std::size_t>(sz));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(raw.data()), sz);

    const auto exe = wof::assets::parse_amiga_hunk(raw);
    if (!exe.ok) {
        std::cerr << "Hunk error: " << exe.error << "\n";
        return 1;
    }

    wof::runtime::M68kCpu cpu;
    wof::runtime::AmigaHal hal;
    hal.asset_root = asset_dir;
    hal.override_root = override_dir;
    hal.enable_overrides = cli_enable_overrides;
    hal.trace_calls = trace;
    cpu.hal = &hal;
    hal.init_exec_sysbase(cpu);

    constexpr uint32_t kCodeBase = 0x00100000u;
    constexpr uint32_t kDataBase = 0x00200000u;
    const uint32_t bases[3] = {kCodeBase, kDataBase, kDataBase + 0x00020000u};

    for (std::size_t i = 0; i < exe.segments.size() && i < 3; ++i) {
        const auto& seg = exe.segments[i];
        if (!seg.bytes.empty()) {
            std::memcpy(cpu.ram.data() + bases[i], seg.bytes.data(), seg.bytes.size());
        }
        for (const auto& rel : seg.relocs) {
            if (rel.target_hunk < 3 && bases[i] + rel.offset + 4 <= cpu.ram.size()) {
                uint8_t* ptr = cpu.ram.data() + bases[i] + rel.offset;
                write_be32(ptr, read_be32(ptr) + bases[rel.target_hunk]);
            }
        }
    }

    cpu.a[7] = 0x0007fff0u;
    cpu.a[4] = kDataBase + 0x7ffeu;
    cpu.a[0] = 0x00001260u;
    cpu.d[0] = 1u;
    cpu.pc = kCodeBase;

    constexpr uint64_t kStepsPerFrame = 50000;

#ifdef WOF_HAS_SDL3
    if (!headless) {
        wof::platform::SdlShell shell;
        if (!shell.init(wof::runtime::AmigaVideo::kWidth, wof::runtime::AmigaVideo::kHeight)) {
            std::cerr << "Error: failed to initialize SDL3 window.\n";
            return 1;
        }
        shell.set_asset_paths(asset_dir, override_dir);
        if (cli_enable_overrides) shell.settings().custom_image_overrides = true;
        hal.enable_overrides = shell.settings().custom_image_overrides;
        int ordnance_pulse = 0;
        enum class AutoTakeoffStage { Off = 0, TaxiAft, TurnAndRun, Climb, TurnToMission, LevelOut };
        AutoTakeoffStage takeoff_stage = AutoTakeoffStage::Off;
        AutoLandingStage landing_stage = AutoLandingStage::Off;
        int takeoff_target_dir = -1; // -1 = LEFT, +1 = RIGHT
        int takeoff_stage_frames = 0;
        int landing_stage_frames = 0;
        int handover_banner_frames = 0;
        std::string handover_banner_text;
        int elevator_arrived_grace = 0;
        int16_t prev_plane_state = -1;
        int16_t prev_elev_state = -1;
        bool prev_cheat_indestructible = false;
        bool prev_cheat_infinite_ammo = false;
        bool prev_cheat_unlock_colin = false;
        int boot_frame_idx = 0;
        int gameplay_render_vbl = 0;
        int sub_slot = 0;
        int interp_vbl_step = 0;
        InterpSnapshot prev_snap;
        InterpSnapshot curr_snap;
        std::array<uint16_t, 40> prev_blast_active{};
        bool vfx_firing_gun = false;
        float pace_scale = 1.0f;
        std::vector<int16_t> audio_buf(wof::runtime::AmigaAudio::kSampleRate / 50 * 2, 0);

        while (!cpu.halted) {
            const auto inp = shell.poll_input();
            if (inp.quit) break;

            const auto& cfg = shell.settings();
            const int target_fps = (cfg.target_fps >= 100) ? 120 : ((cfg.target_fps >= 55) ? 60 : 50);
            const int base_vbl_hz = (target_fps == 50) ? 50 : 60;
            const int sub_per_vbl = (target_fps == 120) ? 2 : 1;
            if (sub_slot >= sub_per_vbl) sub_slot = 0;

            hal.audio.master_volume = cfg.master_volume;
            hal.audio.muted = cfg.audio_muted;
            if (hal.enable_overrides != cfg.custom_image_overrides || shell.consume_override_rescan_request()) {
                hal.enable_overrides = cfg.custom_image_overrides;
                hal.clear_override_cache();
            }

            constexpr uint32_t kA4 = 0x00207ffeu;
            const uint32_t plane_ptr = cpu.read32(kA4 - 12818u);
            const bool plane_valid = (plane_ptr >= 0x00200000u && plane_ptr + 32u <= 0x00210000u);
            const int16_t plane_y       = plane_valid ? static_cast<int16_t>(cpu.read16(plane_ptr + 0u))  : 0;
            const int16_t plane_x       = plane_valid ? static_cast<int16_t>(cpu.read16(plane_ptr + 2u))  : 0;
            const int16_t plane_state   = plane_valid ? static_cast<int16_t>(cpu.read16(plane_ptr + 12u)) : -1;
            const int16_t plane_facing  = plane_valid ? static_cast<int16_t>(cpu.read16(plane_ptr + 20u)) : -1;
            const int16_t carrier_bow   = static_cast<int16_t>(cpu.read16(kA4 - 23554u));
            const int16_t carrier_stern = static_cast<int16_t>(cpu.read16(kA4 - 23552u));
            const int16_t plane_speed   = static_cast<int16_t>(cpu.read16(kA4 - 23530u));
            const int16_t plane_pitch   = static_cast<int16_t>(cpu.read16(kA4 - 23548u));
            const int16_t turn_phase    = static_cast<int16_t>(cpu.read16(kA4 - 23536u));
            const int16_t elev_state    = static_cast<int16_t>(cpu.read16(kA4 - 23658u));
            const bool    game_inv_y    = (cpu.read8(kA4 - 23304u) != 0);
            const bool    deck_valid    = (carrier_stern > carrier_bow + 200);

            bool fly_up = inp.up, fly_down = inp.down, fly_left = inp.left, fly_right = inp.right;
            const bool eff_up   = game_inv_y ? fly_down : fly_up;
            const bool eff_down = game_inv_y ? fly_up   : fly_down;
            const bool intuitive_flight_active =
                cfg.assist_intuitive_pitch &&
                takeoff_stage == AutoTakeoffStage::Off &&
                landing_stage == AutoLandingStage::Off &&
                plane_valid && deck_valid && plane_state == 0;
            const bool island_slowdown_active =
                cfg.assist_island_slowdown &&
                takeoff_stage == AutoTakeoffStage::Off &&
                landing_stage == AutoLandingStage::Off &&
                plane_valid && deck_valid && plane_state == 0 &&
                is_near_enemy_island(cpu, plane_x, plane_facing);

            bool landing_trim_speed = false;

            auto apply_post_physics_assists = [&]() {
                if (intuitive_flight_active && !eff_down && !eff_up) {
                    const int16_t cur_speed = static_cast<int16_t>(cpu.read16(kA4 - 23530u));
                    const int16_t cur_pitch = static_cast<int16_t>(cpu.read16(kA4 - 23548u));
                    if (cur_speed >= 1000 && cur_pitch < 0) {
                        int16_t rate = static_cast<int16_t>(cpu.read16(kA4 - 20712u));
                        if (rate <= 0 || rate > 800) rate = 200;
                        const int16_t next_pitch = static_cast<int16_t>(std::min<int>(0, static_cast<int>(cur_pitch) + rate));
                        cpu.write16(kA4 - 23548u, static_cast<uint16_t>(next_pitch));
                        cpu.write16(kA4 - 21844u, 0u);
                    }
                }
                if (island_slowdown_active || landing_trim_speed) {
                    const int16_t cur_speed = static_cast<int16_t>(cpu.read16(kA4 - 23530u));
                    if (cur_speed > 1015) {
                        const int16_t next_speed = static_cast<int16_t>(std::max<int>(1015, static_cast<int>(cur_speed) - 36));
                        cpu.write16(kA4 - 23530u, static_cast<uint16_t>(next_speed));
                    }
                    const int16_t cur_accel = static_cast<int16_t>(cpu.read16(kA4 - 12820u));
                    if (cur_accel > 4) {
                        cpu.write16(kA4 - 12820u, static_cast<uint16_t>(4));
                    }
                }
            };

            auto run_until_wait = [&]() {
                constexpr uint64_t kMaxFrameSteps = 2000000;
                constexpr uint64_t kStepChunk = 4096;
                uint64_t ran = 0;
                while (!cpu.halted && !cpu.yield_frame && ran < kMaxFrameSteps && hal.delay_ticks == 0) {
                    run_all_modules(cpu, kStepChunk);
                    ran += kStepChunk;
                    if (cpu.pc == 0x0010aa44u || cpu.pc == 0x0010aa48u ||
                        cpu.pc == 0x0010aa36u || cpu.pc == 0x0010aa3au) {
                        break;
                    }
                }
                cpu.yield_frame = false;
            };

            bool real_frame_rendered = false;

            if (sub_slot == 0) {
                ++boot_frame_idx;

                // Optional Skip Intro on Launch: brief fire pulse during intro screens only
                bool skip_intro_fire = false;
                if (cfg.skip_intro && boot_frame_idx >= 15 && boot_frame_idx <= 45) {
                    skip_intro_fire = ((boot_frame_idx % 6) < 2);
                }

                // Apply built-in 1990 Wings of Fury cheats when enabled in the Recomp Menu
                if (plane_valid && deck_valid) {
                    // 1. Indestructible from enemy fire (A4-16524 = 0xFFFF; ground/water crashes still apply!)
                    if (cfg.cheat_indestructible) {
                        cpu.write16(kA4 - 16524u, 0xffffu);
                        if (cpu.read16(kA4 - 24436u) < 0x0080u) {
                            cpu.write16(kA4 - 24436u, 0x0080u); // keep oil intact
                        }
                    } else if (prev_cheat_indestructible) {
                        cpu.write16(kA4 - 16524u, 0x0000u);
                    }
                    prev_cheat_indestructible = cfg.cheat_indestructible;

                    // 2. Infinite Ordnance (A4-23697 = 0xFF built-in sentinel; works for Bombs/Rockets/Torpedoes)
                    if (cfg.cheat_infinite_ammo) {
                        cpu.write8(kA4 - 23697u, 0xffu);
                    } else if (prev_cheat_infinite_ammo) {
                        if (cpu.read8(kA4 - 23697u) == 0xffu) {
                            uint16_t wt = cpu.read16(kA4 - 23642u);
                            if (wt > 2u) wt = 0u;
                            cpu.write8(kA4 - 23697u, cpu.read8(kA4 - 25605u + wt));
                        }
                    }
                    prev_cheat_infinite_ammo = cfg.cheat_infinite_ammo;

                    // 3. Infinite Fuel (A4-24440 = 0x80)
                    if (cfg.cheat_infinite_fuel) {
                        cpu.write16(kA4 - 24440u, 0x0080u);
                    }

                    // 4. Infinite Lives (A4-23714 >= 3)
                    if (cfg.cheat_infinite_lives && cpu.read8(kA4 - 23714u) < 3u) {
                        cpu.write8(kA4 - 23714u, 3u);
                    }

                    // 5. Classic 1990 COLIN keyboard cheats (A4-20710 = 5)
                    if (cfg.cheat_unlock_colin) {
                        cpu.write16(kA4 - 20710u, 5u);
                    } else if (prev_cheat_unlock_colin) {
                        cpu.write16(kA4 - 20710u, 0u);
                    }
                    prev_cheat_unlock_colin = cfg.cheat_unlock_colin;

                    // 6. One-shot cheat menu actions
                    const int sw = shell.consume_cheat_switch_weapon();
                    if (sw >= 0 && sw <= 2) {
                        cpu.write16(kA4 - 23642u, static_cast<uint16_t>(sw));
                        if (!cfg.cheat_infinite_ammo) {
                            cpu.write8(kA4 - 23697u, cpu.read8(kA4 - 25605u + static_cast<uint32_t>(sw)));
                        }
                    }
                    if (shell.consume_cheat_refuel_repair()) {
                        cpu.write16(kA4 - 24440u, 0x0080u);
                        cpu.write16(kA4 - 24436u, 0x0080u);
                    }
                    if (shell.consume_cheat_add_life()) {
                        const uint8_t cur_l = cpu.read8(kA4 - 23714u);
                        if (cur_l < 99u) cpu.write8(kA4 - 23714u, static_cast<uint8_t>(cur_l + 1u));
                    }
                } else {
                    (void)shell.consume_cheat_switch_weapon();
                    (void)shell.consume_cheat_refuel_repair();
                    (void)shell.consume_cheat_add_life();
                }

                // Auto-engage takeoff after loadout selection when elevator finishes rising onto deck,
                // OR when manually triggered via T / Gamepad Y while parked on the carrier deck.
                if (prev_elev_state == 2 && elev_state == 0) {
                    elevator_arrived_grace = 30;
                }
                const bool elevator_just_arrived =
                    plane_valid && deck_valid && plane_state == 1 && plane_speed == 0 &&
                    landing_stage == AutoLandingStage::Off &&
                    (elevator_arrived_grace > 0 ||
                     (prev_plane_state != 1 && prev_plane_state != 0 && prev_plane_state != -1 && elev_state == 0));
                if (elevator_arrived_grace > 0) --elevator_arrived_grace;

                if (cfg.assist_auto_takeoff && landing_stage == AutoLandingStage::Off && plane_valid && deck_valid &&
                    (elevator_just_arrived || (inp.trigger_auto_takeoff && plane_state == 1))) {
                    takeoff_stage = AutoTakeoffStage::TaxiAft;
                    takeoff_target_dir = detect_mission_direction(cpu, carrier_bow, carrier_stern);
                    takeoff_stage_frames = 0;
                    handover_banner_frames = 0;
                    elevator_arrived_grace = 0;
                }

                // Trigger Carrier Auto-Landing when pressing L or Gamepad RB/R1 while airborne
                if (cfg.assist_auto_landing && inp.trigger_auto_landing &&
                    plane_valid && deck_valid && plane_state == 0) {
                    takeoff_stage = AutoTakeoffStage::Off;
                    landing_stage = AutoLandingStage::FlyToApproach;
                    landing_stage_frames = 0;
                    handover_banner_frames = 0;
                }

                prev_plane_state = plane_state;
                prev_elev_state = elev_state;

                bool landing_fire_pulse = false;

                // Closed-loop Carrier Auto-Takeoff & Turn Toward Mission
                if (takeoff_stage != AutoTakeoffStage::Off) {
                    const bool user_override = inp.up || inp.down || inp.left || inp.right;
                    const bool plane_lost = !plane_valid || (plane_state != 0 && plane_state != 1);
                    if (user_override || plane_lost || !cfg.assist_auto_takeoff) {
                        takeoff_stage = AutoTakeoffStage::Off;
                        shell.set_hud_banner("");
                    } else {
                        ++takeoff_stage_frames;
                        bool ap_up = false, ap_down = false, ap_left = false, ap_right = false;

                        switch (takeoff_stage) {
                            case AutoTakeoffStage::TaxiAft:
                                if (plane_state == 0) {
                                    takeoff_stage = AutoTakeoffStage::Climb;
                                    takeoff_stage_frames = 0;
                                } else if (plane_x >= carrier_stern - 110 || takeoff_stage_frames > 180) {
                                    takeoff_stage = AutoTakeoffStage::TurnAndRun;
                                    takeoff_stage_frames = 0;
                                } else {
                                    if (plane_facing < 0) {
                                        ap_right = true;
                                    } else if (plane_speed < 260) {
                                        ap_right = true;
                                    }
                                    shell.set_hud_banner("AUTO-TAKEOFF [1/4]: TAXIING TO STERN... (Move stick/arrows to cancel)");
                                }
                                break;

                            case AutoTakeoffStage::TurnAndRun:
                                if (plane_state == 0) {
                                    takeoff_stage = AutoTakeoffStage::Climb;
                                    takeoff_stage_frames = 0;
                                    ap_left = true;
                                    ap_up = true;
                                } else {
                                    ap_left = true;
                                    if (plane_facing < 0 && plane_x <= carrier_bow + 48) {
                                        ap_up = true;
                                    }
                                    shell.set_hud_banner("AUTO-TAKEOFF [2/4]: FULL THROTTLE LAUNCH! (Move stick/arrows to cancel)");
                                }
                                break;

                            case AutoTakeoffStage::Climb: {
                                const int target_y = (plane_facing == takeoff_target_dir) ? 95 : 135;
                                ap_left  = (plane_facing < 0);
                                ap_right = (plane_facing > 0);
                                if (plane_pitch < 950) ap_up = true;
                                if (plane_y >= target_y && plane_speed >= 1050) {
                                    takeoff_stage = (plane_facing != takeoff_target_dir)
                                        ? AutoTakeoffStage::TurnToMission
                                        : AutoTakeoffStage::LevelOut;
                                    takeoff_stage_frames = 0;
                                }
                                shell.set_hud_banner(takeoff_target_dir == plane_facing
                                    ? "AUTO-TAKEOFF [3/4]: CLIMBING TO CRUISE ALTITUDE..."
                                    : "AUTO-TAKEOFF [3/4]: CLIMBING TO SAFE TURN HEIGHT...");
                                break;
                            }

                            case AutoTakeoffStage::TurnToMission:
                                if (plane_facing == takeoff_target_dir && turn_phase == 0) {
                                    takeoff_stage = AutoTakeoffStage::LevelOut;
                                    takeoff_stage_frames = 0;
                                } else {
                                    ap_left  = (takeoff_target_dir < 0);
                                    ap_right = (takeoff_target_dir > 0);
                                    if (plane_pitch < 180 || plane_y < 115) ap_up = true;
                                    shell.set_hud_banner("AUTO-TAKEOFF [4/4]: TURNING TOWARD MISSION...");
                                }
                                break;

                            case AutoTakeoffStage::LevelOut:
                                ap_left  = (takeoff_target_dir < 0);
                                ap_right = (takeoff_target_dir > 0);
                                if (plane_y < 85 || plane_pitch < -140)      ap_up = true;
                                else if (plane_pitch > 320 && plane_y > 105) ap_down = true;
                                if ((std::abs(plane_pitch) <= 220 && plane_speed >= 1050 && plane_y >= 80) ||
                                    takeoff_stage_frames >= 60) {
                                    takeoff_stage = AutoTakeoffStage::Off;
                                    handover_banner_text = "AIRBORNE ON MISSION HEADING - YOU HAVE CONTROL!";
                                    handover_banner_frames = 120;
                                }
                                shell.set_hud_banner("AUTO-TAKEOFF: LEVELING OUT...");
                                break;

                            case AutoTakeoffStage::Off:
                                break;
                        }

                        if (game_inv_y) std::swap(ap_up, ap_down);
                        fly_up = ap_up; fly_down = ap_down; fly_left = ap_left; fly_right = ap_right;
                    }
                } else if (landing_stage != AutoLandingStage::Off) {
                    const bool user_override = inp.up || inp.down || inp.left || inp.right;
                    if (user_override || !plane_valid || !deck_valid || !cfg.assist_auto_landing) {
                        landing_stage = AutoLandingStage::Off;
                        shell.set_hud_banner("");
                    } else {
                        AutoLandCmd lc = step_auto_landing(
                            cpu, landing_stage, landing_stage_frames,
                            plane_x, plane_y, plane_state, plane_facing,
                            plane_speed, plane_pitch, turn_phase, elev_state,
                            carrier_bow, carrier_stern);
                        landing_trim_speed = lc.trim_speed;
                        landing_fire_pulse = lc.fire;
                        if (lc.completed) {
                            handover_banner_text = lc.banner;
                            handover_banner_frames = 140;
                            shell.set_hud_banner(lc.banner);
                        } else {
                            shell.set_hud_banner(lc.banner);
                        }
                        bool ap_up = lc.up, ap_down = lc.down;
                        if (game_inv_y) std::swap(ap_up, ap_down);
                        fly_up = ap_up; fly_down = ap_down; fly_left = lc.left; fly_right = lc.right;
                    }
                } else if (handover_banner_frames > 0) {
                    --handover_banner_frames;
                    shell.set_hud_banner(handover_banner_text.empty()
                        ? "AIRBORNE ON MISSION HEADING - YOU HAVE CONTROL!"
                        : handover_banner_text);
                } else if (island_slowdown_active) {
                    shell.set_hud_banner("ISLAND APPROACH: SLOWDOWN ACTIVE (Turn & Fire freely)");
                } else {
                    shell.set_hud_banner("");
                }

                // Intuitive Up/Down Flight (QoL)
                if (intuitive_flight_active && eff_up && !fly_left && !fly_right && turn_phase == 0) {
                    const bool in_carrier_flare_zone =
                        (plane_facing < 0) && (plane_pitch >= 0) && (plane_y < 95) &&
                        (plane_x >= carrier_bow - 60) && (plane_x <= carrier_stern + 240);
                    if (!in_carrier_flare_zone) {
                        if (plane_facing < 0) fly_left = true;
                        else                  fly_right = true;
                    }
                }

                // Modern Assisted mode: dedicated Ordnance button generates crisp rapid-tap pulse
                bool effective_fire = inp.fire || skip_intro_fire || landing_fire_pulse;
                if (cfg.controls == wof::platform::ControlMode::ModernAssisted) {
                    if (inp.ordnance && ordnance_pulse == 0) {
                        ordnance_pulse = 6;
                    }
                    if (ordnance_pulse > 0) {
                        effective_fire = (ordnance_pulse == 6 || ordnance_pulse == 5 || ordnance_pulse == 2 || ordnance_pulse == 1);
                        --ordnance_pulse;
                    }
                }

                hal.joy1dat = wof::platform::SdlShell::encode_amiga_joydat(fly_up, fly_down, fly_left, fly_right);
                uint8_t pra = 0xffu;
                if (effective_fire) pra &= static_cast<uint8_t>(~0x80u);
                if (inp.mouse_left) pra &= static_cast<uint8_t>(~0x40u);
                hal.ciaa_pra = pra;
                vfx_firing_gun = effective_fire && (ordnance_pulse == 0);

                dispatch_input_events(cpu, hal, inp.events);

                hal.wait_tof_hit = false;
                cpu.yield_frame = false;

                // Phase-lock gameplay rendering (0x00100228, return addr 0x0010022C) to wings's
                // native 4-VBlank physics clock (pending_ticks at A4-15530).
                // On release, wings executes BOTH 0x0010022C..0x00100342 (rendering S[T]) AND
                // 0x001014D8 (advancing physics S[T] -> S[T+1]) before parking back at 0x0010aa44.
                // That gives us exact (prev_snap = S[T], curr_snap = S[T+1]) endpoints immediately
                // for true 50/60/120 FPS sub-tick interpolation with zero extra latency!
                const bool waiting_gameplay_render =
                    (cpu.pc == 0x0010aa44u || cpu.pc == 0x0010aa48u) &&
                    (cpu.read32(cpu.a[7]) == 0x0010022cu);
                const int16_t pending_ticks = static_cast<int16_t>(cpu.read16(kA4 - 15530u));

                if (hal.delay_ticks > 0) {
                    --hal.delay_ticks;
                    gameplay_render_vbl = 0;
                    prev_snap.valid = false;
                    curr_snap.valid = false;
                } else if (waiting_gameplay_render && pending_ticks == 0 && ++gameplay_render_vbl < 4) {
                    // Parked at 0x0010aa44 between physics ticks; advance interpolation phase (1, 2, 3)
                    if (interp_vbl_step < 3) ++interp_vbl_step;
                } else {
                    const InterpSnapshot before_step = waiting_gameplay_render
                        ? capture_interp_snapshot(cpu) : InterpSnapshot{};
                    if (waiting_gameplay_render) gameplay_render_vbl = 0;

                    run_until_wait();
                    if (cpu.halted) break;

                    const bool now_waiting_render =
                        (cpu.pc == 0x0010aa44u || cpu.pc == 0x0010aa48u) &&
                        (cpu.read32(cpu.a[7]) == 0x0010022cu);

                    if (waiting_gameplay_render && now_waiting_render) {
                        // Just rendered S[T] and stepped physics S[T] -> S[T+1]
                        apply_post_physics_assists();
                        prev_snap = before_step;
                        curr_snap = capture_interp_snapshot(cpu);
                        interp_vbl_step = 0;
                        real_frame_rendered = true;
                    } else if (now_waiting_render) {
                        // Entered gameplay loop for the first time
                        apply_post_physics_assists();
                        prev_snap = capture_interp_snapshot(cpu);
                        curr_snap = prev_snap;
                        interp_vbl_step = 0;
                        real_frame_rendered = true;
                    } else {
                        // Intro / menus / non-gameplay screen
                        prev_snap.valid = false;
                        curr_snap.valid = false;
                    }
                }

                fire_vblank(cpu, hal);
                fire_audio_interrupts(cpu, hal);

                // Smoothly ease tactical approach pace near enemy islands (keeps Paula audio pitch normal)
                const float target_pace = island_slowdown_active ? std::clamp(cfg.island_slowdown_pace, 0.50f, 1.0f) : 1.0f;
                pace_scale += (target_pace - pace_scale) * 0.12f;
                const int effective_vbl_hz = std::max(25, static_cast<int>(std::round(static_cast<float>(base_vbl_hz) * pace_scale)));

                // Mix one VBlank of Paula 4-channel stereo audio and service audio completion interrupts
                const int audio_frames = wof::runtime::AmigaAudio::kSampleRate / effective_vbl_hz;
                audio_buf.resize(static_cast<std::size_t>(audio_frames) * 2u);
                hal.audio.mix_stereo(cpu, audio_buf.data(), audio_frames);
                fire_audio_interrupts(cpu, hal);
                shell.push_audio_stereo(audio_buf.data(), audio_frames);
            } else {
                // 120 Hz mid-VBlank slot (sub_slot == 1): forward menu/key events only;
                // prev_snap (S[T]) and curr_snap (S[T+1]) are already ready for sub-frame rendering!
                dispatch_input_events(cpu, hal, inp.events);
            }

            // Render either the authentic real frame or an interpolated sub-frame (50/60/120 FPS)
            const int total_subs = 4 * sub_per_vbl;
            const int cur_sub = interp_vbl_step * sub_per_vbl + sub_slot;
            bool did_subframe = false;
            float sub_alpha = 1.0f;
            int16_t vfx_cam_x = static_cast<int16_t>(cpu.read16(kA4 - 24782u));
            int16_t vfx_cam_y = static_cast<int16_t>(cpu.read16(kA4 - 24780u));
            int16_t vfx_zoom  = static_cast<int16_t>(cpu.read16(kA4 - 24778u));
            if (cfg.smooth_motion && !real_frame_rendered && prev_snap.valid && curr_snap.valid &&
                cur_sub > 0 && cur_sub < total_subs) {
                sub_alpha = static_cast<float>(cur_sub) / static_cast<float>(total_subs);
                did_subframe = render_interpolated_subframe(
                    cpu, hal, prev_snap, curr_snap, sub_alpha, &vfx_cam_x, &vfx_cam_y, &vfx_zoom);
            }
            if (!did_subframe) {
                hal.video.render_frame(cpu);
                vfx_cam_x = static_cast<int16_t>(cpu.read16(kA4 - 24782u));
                vfx_cam_y = static_cast<int16_t>(cpu.read16(kA4 - 24780u));
                vfx_zoom  = static_cast<int16_t>(cpu.read16(kA4 - 24778u));
            }

            const int effective_present_fps = std::max(25, static_cast<int>(std::round(
                static_cast<float>(base_vbl_hz * sub_per_vbl) * pace_scale)));

            // Populate real-time VFX telemetry (locked to interpolated camera & aircraft when Smooth Motion is ON)
            wof::platform::VfxTelemetry vfx_t;
            const bool in_gameplay = plane_valid && deck_valid &&
                                     (plane_state == 0 || plane_state == 1 || plane_state == 4 || plane_state == 7);
            vfx_t.in_gameplay = in_gameplay;
            if (in_gameplay) {
                vfx_t.cam_x = vfx_cam_x;
                vfx_t.cam_y = vfx_cam_y;
                vfx_t.zoom_shift = vfx_zoom;
                if (did_subframe) {
                    vfx_t.plane_x = lerp_i16_guarded(prev_snap.plane_x, curr_snap.plane_x, sub_alpha, 160);
                    vfx_t.plane_y = lerp_i16_guarded(prev_snap.plane_y, curr_snap.plane_y, sub_alpha, 120);
                } else {
                    vfx_t.plane_x = static_cast<int16_t>(cpu.read16(kA4 - 24452u));
                    vfx_t.plane_y = static_cast<int16_t>(cpu.read16(kA4 - 24454u));
                }
                vfx_t.plane_facing = plane_facing;
                vfx_t.plane_speed  = static_cast<int16_t>(cpu.read16(kA4 - 23530u));
                vfx_t.plane_pitch  = static_cast<int16_t>(cpu.read16(kA4 - 23548u));
                vfx_t.plane_state  = plane_state;
                vfx_t.oil          = static_cast<int16_t>(cpu.read16(kA4 - 24436u));
                vfx_t.firing_gun   = vfx_firing_gun && (plane_state == 0);

                // 15 + 1 active projectiles (bombs=0, rockets=1, torpedoes=2)
                for (uint32_t i = 0; i < 16u; ++i) {
                    const uint32_t base = (i < 15u) ? (kA4 - 25424u + i * 42u) : (kA4 - 23146u);
                    const bool act = (cpu.read8(base + 12u) != 0u);
                    vfx_t.projectiles[i].active = act;
                    if (act) {
                        int32_t px_fx = static_cast<int32_t>(cpu.read32(base + 0u));
                        int32_t py_fx = static_cast<int32_t>(cpu.read32(base + 4u));
                        if (did_subframe && (prev_snap.proj_act[i] & 0xff00u) != 0 && (curr_snap.proj_act[i] & 0xff00u) != 0) {
                            constexpr int64_t kMaxD = static_cast<int64_t>(120) << 16;
                            px_fx = lerp_i32_guarded(prev_snap.proj_x[i], curr_snap.proj_x[i], sub_alpha, kMaxD);
                            py_fx = lerp_i32_guarded(prev_snap.proj_y[i], curr_snap.proj_y[i], sub_alpha, kMaxD);
                        }
                        vfx_t.projectiles[i].x    = static_cast<int16_t>(px_fx >> 16);
                        vfx_t.projectiles[i].y    = static_cast<int16_t>(py_fx >> 16);
                        vfx_t.projectiles[i].type = cpu.read16(base + 34u);
                    }
                }

                // Detect newly spawned game explosions from wings's 40-slot heap blast pool (A4 - 16550)
                if (sub_slot == 0) {
                    const uint32_t blast_pool = cpu.read32(kA4 - 16550u);
                    if (blast_pool >= 0x00010000u && blast_pool + 800u <= cpu.ram.size()) {
                        for (uint32_t i = 0; i < 40u; ++i) {
                            const uint32_t p = blast_pool + i * 20u;
                            const uint16_t act = cpu.read16(p + 16u);
                            if (act != 0u && prev_blast_active[i] == 0u && vfx_t.new_blast_count < 8) {
                                vfx_t.new_blast_x[vfx_t.new_blast_count] = static_cast<int16_t>(cpu.read16(p + 0u));
                                vfx_t.new_blast_y[vfx_t.new_blast_count] = static_cast<int16_t>(cpu.read16(p + 4u));
                                ++vfx_t.new_blast_count;
                            }
                            prev_blast_active[i] = act;
                        }
                    }
                }
            } else {
                prev_blast_active.fill(0u);
            }

            shell.update_vfx(vfx_t, 1.0f / static_cast<float>(effective_present_fps));
            shell.present_rgba32(hal.video.framebuffer,
                                 wof::runtime::AmigaVideo::kWidth,
                                 wof::runtime::AmigaVideo::kHeight);

            shell.pace_frame(effective_present_fps);
            sub_slot = (sub_slot + 1) % sub_per_vbl;
        }
        return 0;
    }
#endif

    if (!test_vfx_dir.empty()) {
#ifdef WOF_HAS_SDL3
        std::filesystem::create_directories(test_vfx_dir);
        constexpr uint32_t kA4 = 0x00207ffeu;
        int g_vbl = 0;
        bool reached_deck = false;
        for (int f = 0; f < 1600 && !cpu.halted && !reached_deck; ++f) {
            const uint32_t p_ptr = cpu.read32(kA4 - 12818u);
            const bool p_ok = (p_ptr >= 0x00200000u && p_ptr + 32u <= 0x00210000u);
            const int16_t p_st = p_ok ? static_cast<int16_t>(cpu.read16(p_ptr + 12u)) : -1;
            const int16_t bow  = static_cast<int16_t>(cpu.read16(kA4 - 23554u));
            const int16_t elev = static_cast<int16_t>(cpu.read16(kA4 - 23658u));
            bool fire = !(p_ok && bow > 100 && elev == 0) && (elev != 2) && ((f % 16) < 3);
            bool up = (bow > 100 && elev == 1 && (f % 12) < 6);
            hal.ciaa_pra = fire ? 0x3fu : 0xffu;
            hal.joy1dat = wof::platform::SdlShell::encode_amiga_joydat(up, false, false, false);

            const bool wait_r = (cpu.pc == 0x0010aa44u || cpu.pc == 0x0010aa48u) && (cpu.read32(cpu.a[7]) == 0x0010022cu);
            const int16_t pend = static_cast<int16_t>(cpu.read16(kA4 - 15530u));
            if (hal.delay_ticks > 0) --hal.delay_ticks;
            else if (wait_r && pend == 0 && ++g_vbl < 4) {}
            else {
                if (wait_r) g_vbl = 0;
                uint64_t ran = 0;
                while (!cpu.halted && !cpu.yield_frame && ran < 2000000 && hal.delay_ticks == 0) {
                    run_all_modules(cpu, 4096);
                    ran += 4096;
                    if (cpu.pc == 0x0010aa44u || cpu.pc == 0x0010aa48u ||
                        cpu.pc == 0x0010aa36u || cpu.pc == 0x0010aa3au) break;
                }
                cpu.yield_frame = false;
            }
            fire_vblank(cpu, hal);
            fire_audio_interrupts(cpu, hal);
            if (p_ok && bow > 100 && elev == 0 && p_st == 1) reached_deck = true;
        }
        hal.video.render_frame(cpu);

        wof::platform::SdlShell shell;
        if (!shell.init(wof::runtime::AmigaVideo::kWidth, wof::runtime::AmigaVideo::kHeight)) {
            std::cerr << "VFX_TEST_INIT_FAIL\n";
            return 1;
        }
        shell.set_menu_open(false);
        const auto orig_settings = shell.settings();
        const int16_t cam_x = static_cast<int16_t>(cpu.read16(kA4 - 24782u));
        const int16_t cam_y = static_cast<int16_t>(cpu.read16(kA4 - 24780u));
        const int16_t px    = static_cast<int16_t>(cpu.read16(kA4 - 24452u));
        const int16_t py    = static_cast<int16_t>(cpu.read16(kA4 - 24454u));

        // 1. Authentic 1990 (all VFX OFF, sharp pixels)
        auto& s = shell.settings();
        s.aspect = wof::platform::AspectMode::Original4x3;
        s.shader = wof::platform::CrtShaderMode::None;
        s.custom_shader_file.clear();
        s.vfx_atmosphere = false;
        s.vfx_dynamic_lighting = false;
        s.vfx_enhanced_explosions = false;
        s.vfx_screen_shake = false;
        wof::platform::VfxTelemetry t;
        t.in_gameplay = true;
        t.cam_x = cam_x; t.cam_y = cam_y; t.zoom_shift = 0;
        t.plane_x = px; t.plane_y = py; t.plane_facing = -1;
        t.plane_speed = 1220; t.plane_state = 0; t.oil = 0x80;
        shell.update_vfx(t, 1.0f / 60.0f);
        shell.present_rgba32(hal.video.framebuffer, wof::runtime::AmigaVideo::kWidth, wof::runtime::AmigaVideo::kHeight);
        shell.save_viewport_ppm(test_vfx_dir / "vfx_1_authentic.ppm");

        // 2. Modern VFX: Atmospheric Sky & Ocean Shimmer on Carrier
        s.vfx_atmosphere = true;
        s.vfx_dynamic_lighting = true;
        s.vfx_enhanced_explosions = true;
        s.vfx_screen_shake = false; // keep frame crisp for visual inspection
        s.vfx_intensity = 1.0f;
        shell.update_vfx(t, 1.0f / 60.0f);
        shell.present_rgba32(hal.video.framebuffer, wof::runtime::AmigaVideo::kWidth, wof::runtime::AmigaVideo::kHeight);
        shell.save_viewport_ppm(test_vfx_dir / "vfx_2_atmosphere.ppm");

        // 3. Modern VFX: Full Combat Action (Explosion + Shockwave + Embers + Water Geyser + Rocket Trail + Muzzle Flash + Ocean Firelight)
        t.firing_gun = true;
        t.oil = 0x40;
        t.new_blast_count = 2;
        t.new_blast_x[0] = static_cast<int16_t>(cam_x + 235);
        t.new_blast_y[0] = static_cast<int16_t>(cam_y - 115); // mid-air / deck fireball
        t.new_blast_x[1] = static_cast<int16_t>(cam_x + 95);
        t.new_blast_y[1] = 8;                                 // ocean splash geyser
        t.projectiles[0] = {true, static_cast<int16_t>(cam_x + 195), static_cast<int16_t>(cam_y - 72), 1};
        shell.update_vfx(t, 1.0f / 60.0f);
        t.new_blast_count = 0;
        for (int k = 0; k < 6; ++k) {
            t.projectiles[0].x = static_cast<int16_t>(t.projectiles[0].x + 5);
            shell.update_vfx(t, 1.0f / 60.0f);
        }
        shell.present_rgba32(hal.video.framebuffer, wof::runtime::AmigaVideo::kWidth, wof::runtime::AmigaVideo::kHeight);
        shell.save_viewport_ppm(test_vfx_dir / "vfx_3_combat.ppm");

        shell.settings() = orig_settings;
        std::cout << "VFX_TEST_OK reached_deck=" << reached_deck << " cam=(" << cam_x << "," << cam_y << ")\n";
        return 0;
#endif
    }

    if (test_autoland) {
        constexpr uint32_t kA4 = 0x00207ffeu;
        AutoLandingStage l_stage = AutoLandingStage::Off;
        int l_frames = 0;
        int g_vbl = 0;
        bool launched = false;
        bool engaged_landing = false;
        bool touched_down = false;
        bool entered_hangar = false;
        int takeoff_phase = 0;
        int takeoff_f = 0;
        bool cheat_ammo_ok = false;
        bool cheat_invinc_ok = false;

        for (int f = 0; f < 9000 && !cpu.halted && !entered_hangar; ++f) {
            const uint32_t p_ptr = cpu.read32(kA4 - 12818u);
            const bool p_ok = (p_ptr >= 0x00200000u && p_ptr + 32u <= 0x00210000u);
            const int16_t p_y   = p_ok ? static_cast<int16_t>(cpu.read16(p_ptr + 0u))  : 0;
            const int16_t p_x   = p_ok ? static_cast<int16_t>(cpu.read16(p_ptr + 2u))  : 0;
            const int16_t p_st  = p_ok ? static_cast<int16_t>(cpu.read16(p_ptr + 12u)) : -1;
            const int16_t p_fac = p_ok ? static_cast<int16_t>(cpu.read16(p_ptr + 20u)) : -1;
            const int16_t bow   = static_cast<int16_t>(cpu.read16(kA4 - 23554u));
            const int16_t stern = static_cast<int16_t>(cpu.read16(kA4 - 23552u));
            const int16_t spd   = static_cast<int16_t>(cpu.read16(kA4 - 23530u));
            const int16_t pitch = static_cast<int16_t>(cpu.read16(kA4 - 23548u));
            const int16_t tph   = static_cast<int16_t>(cpu.read16(kA4 - 23536u));
            const int16_t elev  = static_cast<int16_t>(cpu.read16(kA4 - 23658u));
            const bool deck_ok  = (stern > bow + 200);

            bool up = false, down = false, left = false, right = false, fire = false;
            bool trim_spd = false;

            if (p_ok && deck_ok) {
                // Verify cheats: set built-in indestructible + infinite ordnance flags
                cpu.write16(kA4 - 16524u, 0xffffu);
                cpu.write8(kA4 - 23697u, 0xffu);
                cpu.write16(kA4 - 24440u, 0x0080u);
                cheat_invinc_ok = (cpu.read16(kA4 - 16524u) == 0xffffu);
                cheat_ammo_ok = (cpu.read8(kA4 - 23697u) == 0xffu);
            }

            if (!p_ok || !deck_ok || elev == 1) {
                fire = ((f % 16) < 3);
            } else if (!launched && elev == 0) {
                // Taxi aft -> launch -> fly out 600px left of carrier
                ++takeoff_f;
                if (p_st == 1 && takeoff_phase == 0) {
                    if (p_x >= stern - 110 || takeoff_f > 180) takeoff_phase = 1;
                    else if (p_fac < 0 || spd < 260) right = true;
                } else if (p_st == 1) {
                    left = true;
                    if (p_fac < 0 && p_x <= bow + 48) up = true;
                } else if (p_st == 0) {
                    left = true;
                    if (p_y < 110) up = true;
                    if (p_x < bow - 500 && p_y >= 95) {
                        launched = true;
                        engaged_landing = true;
                        l_stage = AutoLandingStage::FlyToApproach;
                        l_frames = 0;
                        std::cout << "AUTOLAND_ENGAGED frame=" << f << " x=" << p_x << " y=" << p_y
                                  << " bow=" << bow << " stern=" << stern << std::endl;
                    }
                }
            } else if (engaged_landing && l_stage != AutoLandingStage::Off) {
                const AutoLandingStage before_st = l_stage;
                AutoLandCmd lc = step_auto_landing(
                    cpu, l_stage, l_frames,
                    p_x, p_y, p_st, p_fac, spd, pitch, tph, elev, bow, stern);
                if (l_stage != before_st) {
                    std::cout << "AUTOLAND_STAGE " << static_cast<int>(before_st) << "->" << static_cast<int>(l_stage)
                              << " frame=" << f << " x=" << p_x << " y=" << p_y << " fac=" << p_fac
                              << " spd=" << spd << " pitch=" << pitch << " st=" << p_st << std::endl;
                }
                up = lc.up; down = lc.down; left = lc.left; right = lc.right; fire = lc.fire;
                trim_spd = lc.trim_speed;
                if (p_st == 1 && !touched_down) {
                    touched_down = true;
                    std::cout << "AUTOLAND_TOUCHDOWN frame=" << f << " x=" << p_x << " y=" << p_y
                              << " spd=" << spd << " bow=" << bow << " stern=" << stern << std::endl;
                }
                if (lc.completed) {
                    entered_hangar = true;
                    std::cout << "AUTOLAND_COMPLETE frame=" << f << " elev=" << elev
                              << " state=" << p_st << " ammo_inf=" << cheat_ammo_ok
                              << " invinc=" << cheat_invinc_ok << " halted=" << cpu.halted << std::endl;
                }
            }

            hal.ciaa_pra = fire ? 0x3fu : 0xffu;
#ifdef WOF_HAS_SDL3
            hal.joy1dat = wof::platform::SdlShell::encode_amiga_joydat(up, down, left, right);
#else
            hal.joy1dat = 0;
#endif
            const bool wait_r = (cpu.pc == 0x0010aa44u || cpu.pc == 0x0010aa48u) && (cpu.read32(cpu.a[7]) == 0x0010022cu);
            const int16_t pend = static_cast<int16_t>(cpu.read16(kA4 - 15530u));
            if (hal.delay_ticks > 0) {
                --hal.delay_ticks;
            } else if (wait_r && pend == 0 && ++g_vbl < 4) {
                // parked
            } else {
                if (wait_r) g_vbl = 0;
                uint64_t ran = 0;
                while (!cpu.halted && !cpu.yield_frame && ran < 2000000 && hal.delay_ticks == 0) {
                    run_all_modules(cpu, 4096);
                    ran += 4096;
                    if (cpu.pc == 0x0010aa44u || cpu.pc == 0x0010aa48u ||
                        cpu.pc == 0x0010aa36u || cpu.pc == 0x0010aa3au) break;
                }
                cpu.yield_frame = false;
                if (trim_spd) {
                    const int16_t cs = static_cast<int16_t>(cpu.read16(kA4 - 23530u));
                    if (cs > 1015) cpu.write16(kA4 - 23530u, static_cast<uint16_t>(std::max<int>(1015, cs - 36)));
                }
            }
            fire_vblank(cpu, hal);
            fire_audio_interrupts(cpu, hal);
        }
        if (!entered_hangar) {
            const uint32_t p_ptr = cpu.read32(kA4 - 12818u);
            std::cout << "AUTOLAND_INCOMPLETE launched=" << launched << " engaged=" << engaged_landing
                      << " touched=" << touched_down << " stage=" << static_cast<int>(l_stage)
                      << " x=" << (p_ptr ? static_cast<int16_t>(cpu.read16(p_ptr + 2u)) : 0)
                      << " y=" << (p_ptr ? static_cast<int16_t>(cpu.read16(p_ptr + 0u)) : 0)
                      << " st=" << (p_ptr ? static_cast<int16_t>(cpu.read16(p_ptr + 12u)) : -1)
                      << " spd=" << static_cast<int16_t>(cpu.read16(kA4 - 23530u))
                      << " pitch=" << static_cast<int16_t>(cpu.read16(kA4 - 23548u))
                      << " elev=" << static_cast<int16_t>(cpu.read16(kA4 - 23658u))
                      << " halted=" << cpu.halted << std::endl;
        }
        return (entered_hangar && cheat_ammo_ok && cheat_invinc_ok && !cpu.halted) ? 0 : 1;
    }

    if (!test_smooth_dir.empty()) {
        std::filesystem::create_directories(test_smooth_dir);
        constexpr uint32_t kA4 = 0x00207ffeu;
        auto write_ppm = [&](const std::filesystem::path& p, const std::vector<uint32_t>& fb) {
            std::ofstream ppm(p, std::ios::binary);
            ppm << "P6\n" << wof::runtime::AmigaVideo::kWidth << " " << wof::runtime::AmigaVideo::kHeight << "\n255\n";
            for (uint32_t px : fb) {
                const char rgb[3] = {
                    static_cast<char>(px & 0xffu),
                    static_cast<char>((px >> 8) & 0xffu),
                    static_cast<char>((px >> 16) & 0xffu)
                };
                ppm.write(rgb, 3);
            }
        };
        auto diff_pixels = [](const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) -> int {
            int d = 0;
            for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
                if (a[i] != b[i]) ++d;
            }
            return d;
        };

        InterpSnapshot prev_s, curr_s;
        int g_vbl = 0;
        bool tested = false;
        for (int f = 0; f < 3600 && !cpu.halted && !tested; ++f) {
            // Skip intro & select default rank/mission/bombs, then launch & fly left!
            const uint32_t p_ptr = cpu.read32(kA4 - 12818u);
            const bool p_ok = (p_ptr >= 0x00200000u && p_ptr + 32u <= 0x00210000u);
            const int16_t p_st = p_ok ? static_cast<int16_t>(cpu.read16(p_ptr + 12u)) : -1;
            const int16_t p_x  = p_ok ? static_cast<int16_t>(cpu.read16(p_ptr + 2u))  : 0;
            const int16_t bow  = static_cast<int16_t>(cpu.read16(kA4 - 23554u));

            const int16_t elev_s = static_cast<int16_t>(cpu.read16(kA4 - 23658u));
            const int16_t facing = p_ok ? static_cast<int16_t>(cpu.read16(p_ptr + 20u)) : -1;
            const int16_t stern  = static_cast<int16_t>(cpu.read16(kA4 - 23552u));
            const bool on_carrier_or_air = p_ok && (bow > 100) && (elev_s == 0) && (p_st == 0 || p_st == 1);
            bool fire = (!on_carrier_or_air) && (elev_s != 2) && ((f % 16) < 3);
            bool left = false, right = false, up = false;
            if (bow > 100 && elev_s == 1) {
                up = ((f % 12) < 6); // Raise elevator with chosen ordnance
            } else if (on_carrier_or_air) {
                if (p_st == 1 && p_x < stern - 110 && f < 900) {
                    right = true; // Taxi toward stern first
                } else {
                    left = true;
                    if (p_st == 1 && p_x <= bow + 48 && facing < 0) up = true;
                    if (p_st == 0) up = true;
                }
            }
            hal.ciaa_pra = fire ? 0x3fu : 0xffu;
#ifdef WOF_HAS_SDL3
            hal.joy1dat = wof::platform::SdlShell::encode_amiga_joydat(up, false, left, right);
#else
            hal.joy1dat = 0;
#endif

            const bool wait_r = (cpu.pc == 0x0010aa44u || cpu.pc == 0x0010aa48u) && (cpu.read32(cpu.a[7]) == 0x0010022cu);
            const int16_t pend = static_cast<int16_t>(cpu.read16(kA4 - 15530u));

            if (hal.delay_ticks > 0) {
                --hal.delay_ticks;
            } else if (wait_r && pend == 0 && ++g_vbl < 4) {
                // parked
            } else {
                const InterpSnapshot before_s = wait_r ? capture_interp_snapshot(cpu) : InterpSnapshot{};
                if (wait_r) g_vbl = 0;
                uint64_t ran = 0;
                while (!cpu.halted && !cpu.yield_frame && ran < 2000000 && hal.delay_ticks == 0) {
                    run_all_modules(cpu, 4096);
                    ran += 4096;
                    if (cpu.pc == 0x0010aa44u || cpu.pc == 0x0010aa48u ||
                        cpu.pc == 0x0010aa36u || cpu.pc == 0x0010aa3au) break;
                }
                cpu.yield_frame = false;
                const bool now_r = (cpu.pc == 0x0010aa44u || cpu.pc == 0x0010aa48u) && (cpu.read32(cpu.a[7]) == 0x0010022cu);
                if (wait_r && now_r) {
                    prev_s = before_s;
                    curr_s = capture_interp_snapshot(cpu);
                    const int dx = std::abs(static_cast<int>(curr_s.plane_x) - static_cast<int>(prev_s.plane_x));
                    if (prev_s.valid && curr_s.valid && dx >= 6 && dx < 120) {
                        std::vector<uint32_t> fbs[5];
                        hal.video.render_frame(cpu);
                        fbs[0] = hal.video.framebuffer;
                        write_ppm(test_smooth_dir / "smooth_00.ppm", fbs[0]);
                        bool ok1 = render_interpolated_subframe(cpu, hal, prev_s, curr_s, 0.25f); fbs[1] = hal.video.framebuffer;
                        bool ok2 = render_interpolated_subframe(cpu, hal, prev_s, curr_s, 0.50f); fbs[2] = hal.video.framebuffer;
                        bool ok3 = render_interpolated_subframe(cpu, hal, prev_s, curr_s, 0.75f); fbs[3] = hal.video.framebuffer;
                        bool ok4 = render_interpolated_subframe(cpu, hal, prev_s, curr_s, 1.00f); fbs[4] = hal.video.framebuffer;
                        write_ppm(test_smooth_dir / "smooth_25.ppm", fbs[1]);
                        write_ppm(test_smooth_dir / "smooth_50.ppm", fbs[2]);
                        write_ppm(test_smooth_dir / "smooth_75.ppm", fbs[3]);
                        write_ppm(test_smooth_dir / "smooth_100.ppm", fbs[4]);
                        std::cout << "SMOOTH_TEST frame=" << f << " plane_x=" << prev_s.plane_x << "->" << curr_s.plane_x
                                  << " plane_y=" << prev_s.plane_y << "->" << curr_s.plane_y
                                  << " ok=" << ok1 << ok2 << ok3 << ok4
                                  << " diff(0->25)=" << diff_pixels(fbs[0], fbs[1])
                                  << " diff(25->50)=" << diff_pixels(fbs[1], fbs[2])
                                  << " diff(50->75)=" << diff_pixels(fbs[2], fbs[3])
                                  << " diff(75->100)=" << diff_pixels(fbs[3], fbs[4])
                                  << " halted=" << cpu.halted << std::endl;
                        tested = true;
                    }
                }
            }
            fire_vblank(cpu, hal);
            fire_audio_interrupts(cpu, hal);
        }
        if (!tested) {
            std::cout << "SMOOTH_TEST NOT_TRIGGERED pc=0x" << std::hex << cpu.pc
                      << " halted=" << std::dec << cpu.halted
                      << " prev_valid=" << prev_s.valid << " prev_x=" << prev_s.plane_x
                      << " curr_valid=" << curr_s.valid << " curr_x=" << curr_s.plane_x
                      << " bow=" << static_cast<int16_t>(cpu.read16(kA4 - 23554u))
                      << " elev=" << static_cast<int16_t>(cpu.read16(kA4 - 23658u))
                      << " spd=" << static_cast<int16_t>(cpu.read16(kA4 - 23530u)) << std::endl;
        }
        return tested ? 0 : 1;
    }

    if (sim_frames > 0) {
        std::vector<int16_t> audio_buf(wof::runtime::AmigaAudio::kSampleRate / 50 * 2, 0);
        for (int f = 0; f < sim_frames && !cpu.halted; ++f) {
            cpu.yield_frame = false;
            if (hal.delay_ticks > 0) {
                --hal.delay_ticks;
            } else {
                constexpr uint64_t kMaxFrameSteps = 2000000;
                constexpr uint64_t kStepChunk = 4096;
                uint64_t ran = 0;
                while (!cpu.halted && !cpu.yield_frame && ran < kMaxFrameSteps && hal.delay_ticks == 0) {
                    run_all_modules(cpu, kStepChunk);
                    ran += kStepChunk;
                    if (cpu.pc == 0x0010aa44u || cpu.pc == 0x0010aa48u ||
                        cpu.pc == 0x0010aa36u || cpu.pc == 0x0010aa3au) break;
                }
            }
            cpu.yield_frame = false;
            if (cpu.halted) break;
            fire_vblank(cpu, hal);
            fire_audio_interrupts(cpu, hal);
            hal.audio.mix_stereo(cpu, audio_buf.data(), static_cast<int>(audio_buf.size() / 2));
            fire_audio_interrupts(cpu, hal);
            hal.video.render_frame(cpu);
        }
        std::cout << "Simulated " << sim_frames << " full frames (" << cpu.instr_count
                  << " instrs, halted=" << cpu.halted
                  << ", pc=0x" << std::hex << cpu.pc
                  << ", heap_cursor=0x" << hal.heap_cursor
                  << ", cop1lc=0x" << hal.video.cop1lc
                  << ", dmacon=0x" << hal.audio.dmacon
                  << ", level4=0x" << cpu.read32(0x00000070u)
                  << ", intena=0x" << hal.intena
                  << ", intreq=0x" << hal.audio.read_intreq() << std::dec << ")" << std::endl;
        if (!dump_frame_path.empty()) {
            std::ofstream ppm(dump_frame_path, std::ios::binary);
            ppm << "P6\n" << wof::runtime::AmigaVideo::kWidth << " " << wof::runtime::AmigaVideo::kHeight << "\n255\n";
            int non_black = 0;
            for (uint32_t px : hal.video.framebuffer) {
                const uint8_t r = static_cast<uint8_t>(px & 0xffu);
                const uint8_t g = static_cast<uint8_t>((px >> 8) & 0xffu);
                const uint8_t b = static_cast<uint8_t>((px >> 16) & 0xffu);
                if (r | g | b) ++non_black;
                const char rgb[3] = {static_cast<char>(r), static_cast<char>(g), static_cast<char>(b)};
                ppm.write(rgb, 3);
            }
            std::cout << "Rendered frame -> " << dump_frame_path.string()
                      << " (non-black pixels: " << non_black << "/" << hal.video.framebuffer.size() << ")" << std::endl;
        }
        return cpu.halted ? 1 : 0;
    }

    if (max_steps == 0) max_steps = 50000;
    std::cout << "Starting statically recompiled Wings of Fury (headless, max_steps=" << max_steps << ")..." << std::endl;
    while (!cpu.halted && cpu.instr_count < max_steps) {
        const uint64_t slice = std::min(kStepsPerFrame, max_steps - cpu.instr_count);
        run_all_modules(cpu, slice);
        if (cpu.halted) break;
        fire_vblank(cpu, hal);
    }

    std::cout << "Stopped after " << cpu.instr_count << " instructions at PC=0x"
              << std::hex << cpu.pc << " (halted=" << std::dec << cpu.halted
              << ", cop1lc=0x" << std::hex << hal.video.cop1lc
              << ", dmacon=0x" << hal.audio.dmacon << std::dec << ")" << std::endl;

    if (!dump_frame_path.empty()) {
        hal.video.render_frame(cpu);
        const uint32_t cop = hal.video.cop1lc & 0x00fffffeu;
        std::cout << "Copper COLOR00..07 @ 0x" << std::hex << cop << ": ";
        for (uint32_t i = 0; i < 100; ++i) {
            const uint16_t w1 = cpu.read16(cop + i * 4);
            const uint16_t w2 = cpu.read16(cop + i * 4 + 2);
            if (w1 >= 0x180u && w1 <= 0x18eu) std::cout << w1 << "=" << w2 << " ";
            if (w1 == 0xe0u) std::cout << "\n  BPL1PTH=" << w2;
            if (w1 == 0xe2u) std::cout << " BPL1PTL=" << w2 << " ";
            if (w1 == 0xffffu && w2 == 0xfffeu) break;
        }
        std::cout << std::dec << "\n";
        std::ofstream ppm(dump_frame_path, std::ios::binary);
        ppm << "P6\n" << wof::runtime::AmigaVideo::kWidth << " " << wof::runtime::AmigaVideo::kHeight << "\n255\n";
        int non_black = 0;
        for (uint32_t px : hal.video.framebuffer) {
            const uint8_t r = static_cast<uint8_t>(px & 0xffu);
            const uint8_t g = static_cast<uint8_t>((px >> 8) & 0xffu);
            const uint8_t b = static_cast<uint8_t>((px >> 16) & 0xffu);
            if (r | g | b) ++non_black;
            const char rgb[3] = {static_cast<char>(r), static_cast<char>(g), static_cast<char>(b)};
            ppm.write(rgb, 3);
        }
        std::cout << "Rendered frame -> " << dump_frame_path.string()
                  << " (non-black pixels: " << non_black << "/" << hal.video.framebuffer.size() << ")" << std::endl;
    }
    return 0;
}
