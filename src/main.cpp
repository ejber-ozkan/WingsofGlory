// SPDX-License-Identifier: GPL-3.0-or-later
#include "assets/hunk_parser.hpp"
#include "runtime/amiga_hal.hpp"
#include "runtime/m68k_cpu.hpp"

#ifdef WOF_HAS_SDL3
#include "platform/sdl_shell.hpp"
#endif

#include <algorithm>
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

} // namespace

int main(int argc, char** argv) {
    std::filesystem::path asset_dir = "extracted/Wings_of_Fury";
    std::filesystem::path override_dir = "overrides";
    std::filesystem::path dump_frame_path;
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
        int takeoff_target_dir = -1; // -1 = LEFT, +1 = RIGHT
        int takeoff_stage_frames = 0;
        int handover_banner_frames = 0;
        int elevator_arrived_grace = 0;
        int16_t prev_plane_state = -1;
        int16_t prev_elev_state = -1;
        int boot_frame_idx = 0;
        int gameplay_render_vbl = 0;
        float pace_scale = 1.0f;
        std::vector<int16_t> audio_buf(wof::runtime::AmigaAudio::kSampleRate / 50 * 2, 0);

        while (!cpu.halted) {
            const auto inp = shell.poll_input();
            if (inp.quit) break;
            ++boot_frame_idx;

            const auto& cfg = shell.settings();
            hal.audio.master_volume = cfg.master_volume;
            hal.audio.muted = cfg.audio_muted;
            if (hal.enable_overrides != cfg.custom_image_overrides || shell.consume_override_rescan_request()) {
                hal.enable_overrides = cfg.custom_image_overrides;
                hal.clear_override_cache();
            }

            bool fly_up = inp.up, fly_down = inp.down, fly_left = inp.left, fly_right = inp.right;

            // Optional Skip Intro on Launch: brief fire pulse during intro screens only
            bool skip_intro_fire = false;
            if (cfg.skip_intro && boot_frame_idx >= 15 && boot_frame_idx <= 45) {
                skip_intro_fire = ((boot_frame_idx % 6) < 2);
            }

            // Read live Hellcat telemetry from wings's HUNK_DATA (A4 = 0x00207FFE)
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

            // Auto-engage takeoff after loadout selection when elevator finishes rising onto deck,
            // OR when manually triggered via T / Gamepad Y while parked on the carrier deck.
            if (prev_elev_state == 2 && elev_state == 0) {
                elevator_arrived_grace = 30;
            }
            const bool elevator_just_arrived =
                plane_valid && deck_valid && plane_state == 1 && plane_speed == 0 &&
                (elevator_arrived_grace > 0 ||
                 (prev_plane_state != 1 && prev_plane_state != 0 && prev_plane_state != -1 && elev_state == 0));
            if (elevator_arrived_grace > 0) --elevator_arrived_grace;

            if (cfg.assist_auto_takeoff && plane_valid && deck_valid &&
                (elevator_just_arrived || (inp.trigger_auto_takeoff && plane_state == 1))) {
                takeoff_stage = AutoTakeoffStage::TaxiAft;
                takeoff_target_dir = detect_mission_direction(cpu, carrier_bow, carrier_stern);
                takeoff_stage_frames = 0;
                handover_banner_frames = 0;
                elevator_arrived_grace = 0;
            }
            prev_plane_state = plane_state;
            prev_elev_state = elev_state;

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
                                    ap_right = true; // Brake & spin around toward stern
                                } else if (plane_speed < 260) {
                                    ap_right = true; // Gentle taxi toward stern (never rolls off stern)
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
                                ap_left = true; // Spin to face bow (-1) & full throttle
                                // Keep UP released while passing arresting wires so tail lifts cleanly (-21858=1),
                                // then pull UP right at the bow edge to climb smoothly without stalling!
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
            } else if (handover_banner_frames > 0) {
                --handover_banner_frames;
                shell.set_hud_banner("AIRBORNE ON MISSION HEADING - YOU HAVE CONTROL!");
            } else {
                shell.set_hud_banner("");
            }

            // Intuitive Up/Down Flight (QoL):
            // In original 1990 Amiga Wings of Fury, pressing UP alone triggers a carrier landing
            // flare/descent (smoothed_pitch = -800) rather than climbing (which requires UP+Forward),
            // and releasing DOWN leaves negative dive pitch locked until you pull UP+Forward.
            const bool eff_up   = game_inv_y ? fly_down : fly_up;
            const bool eff_down = game_inv_y ? fly_up   : fly_down;
            const bool intuitive_flight_active =
                cfg.assist_intuitive_pitch && takeoff_stage == AutoTakeoffStage::Off &&
                plane_valid && deck_valid && plane_state == 0;
            if (intuitive_flight_active && eff_up && !fly_left && !fly_right && turn_phase == 0) {
                // Keep authentic carrier landing flare when low & level right behind the carrier deck
                const bool in_carrier_flare_zone =
                    (plane_facing < 0) && (plane_pitch >= 0) && (plane_y < 95) &&
                    (plane_x >= carrier_bow - 60) && (plane_x <= carrier_stern + 240);
                if (!in_carrier_flare_zone) {
                    if (plane_facing < 0) fly_left = true;
                    else                  fly_right = true;
                }
            }

            // Auto-Slowdown Near Enemy Islands (QoL):
            // Smoothly trims speed down to safe non-stalling cruise (1015) and eases approach pace
            // while keeping 100% control over turning, climbing, diving, guns, and ordnance.
            const bool island_slowdown_active =
                cfg.assist_island_slowdown && takeoff_stage == AutoTakeoffStage::Off &&
                plane_valid && deck_valid && plane_state == 0 &&
                is_near_enemy_island(cpu, plane_x, plane_facing);

            if (island_slowdown_active && handover_banner_frames == 0) {
                shell.set_hud_banner("ISLAND APPROACH: SLOWDOWN ACTIVE (Turn & Fire freely)");
            }

            // Modern Assisted mode: dedicated Ordnance button generates crisp rapid-tap pulse
            bool effective_fire = inp.fire || skip_intro_fire;
            if (cfg.controls == wof::platform::ControlMode::ModernAssisted) {
                if (inp.ordnance && ordnance_pulse == 0) {
                    ordnance_pulse = 6; // tap-release-tap pattern for instant bomb/rocket/torpedo
                }
                if (ordnance_pulse > 0) {
                    effective_fire = (ordnance_pulse == 6 || ordnance_pulse == 5 || ordnance_pulse == 2 || ordnance_pulse == 1);
                    --ordnance_pulse;
                }
            }

            hal.joy1dat = wof::platform::SdlShell::encode_amiga_joydat(fly_up, fly_down, fly_left, fly_right);
            uint8_t pra = 0xffu;
            if (effective_fire) pra &= static_cast<uint8_t>(~0x80u); // Port 2 fire (bit 7 active-low)
            if (inp.mouse_left) pra &= static_cast<uint8_t>(~0x40u); // Port 1 fire (bit 6 active-low)
            hal.ciaa_pra = pra;

            // Feed keyboard, mouse, and gamepad menu events into Amiga input.device handler
            dispatch_input_events(cpu, hal, inp.events);

            hal.wait_tof_hit = false;
            cpu.yield_frame = false;
            bool ran_game_cpu = false;

            // On a real 7 MHz Amiga 500, wings's gameplay renderer (0x00100228) takes ~4 VBlanks
            // per frame, matching the 4-VBlank physics/joystick tick rate (0x00101780). Because
            // our native C++ CPU finishes 0x00100228 instantly, letting it wake every single VBlank
            // runs render-loop animations (carrier crewman, flag, radar, soldiers, smoke) 4x too fast.
            // Gate ONLY the gameplay render wait (return addr 0x0010022C) to 1 render per 4 VBlanks
            // while keeping intro scroll, menus, VBlank ticker, and Paula audio at full 50/60 Hz.
            const bool waiting_gameplay_render =
                (cpu.pc == 0x0010aa44u || cpu.pc == 0x0010aa48u) &&
                (cpu.read32(cpu.a[7]) == 0x0010022cu);

            if (hal.delay_ticks > 0) {
                --hal.delay_ticks;
                gameplay_render_vbl = 0;
            } else if (waiting_gameplay_render && ++gameplay_render_vbl < 4) {
                // Keep 0x00100228 parked until the 4th VBlank (1:1 lockstep with 0x00101386 physics)
            } else {
                if (waiting_gameplay_render) gameplay_render_vbl = 0;
                ran_game_cpu = true;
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
            }
            cpu.yield_frame = false;
            if (cpu.halted) break;

            // Intuitive Up/Down Flight post-step: when DOWN is released (and plane isn't stalling),
            // smoothly auto-level negative dive pitch back to 0 deg — matching how wings already
            // auto-levels positive climb pitch back to 0 deg when UP is released.
            if (ran_game_cpu && intuitive_flight_active && !eff_down && !eff_up) {
                const int16_t cur_speed = static_cast<int16_t>(cpu.read16(kA4 - 23530u));
                const int16_t cur_pitch = static_cast<int16_t>(cpu.read16(kA4 - 23548u));
                if (cur_speed >= 1000 && cur_pitch < 0) {
                    int16_t rate = static_cast<int16_t>(cpu.read16(kA4 - 20712u));
                    if (rate <= 0 || rate > 800) rate = 200;
                    const int16_t next_pitch = static_cast<int16_t>(std::min<int>(0, static_cast<int>(cur_pitch) + rate));
                    cpu.write16(kA4 - 23548u, static_cast<uint16_t>(next_pitch));
                    cpu.write16(kA4 - 21844u, 0u); // ensure landing flare flag is clear
                }
            }

            // Smoothly trim excess airspeed above non-stalling cruise (1015) while near an enemy island
            if (ran_game_cpu && island_slowdown_active) {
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

            fire_vblank(cpu, hal);
            fire_audio_interrupts(cpu, hal); // Service DMA-start INTREQ raised during VBlank SFX start

            // Smoothly ease tactical approach pace near enemy islands (keeps Paula audio pitch normal)
            const int base_fps = std::max(cfg.target_fps, 50);
            const float target_pace = island_slowdown_active ? std::clamp(cfg.island_slowdown_pace, 0.50f, 1.0f) : 1.0f;
            pace_scale += (target_pace - pace_scale) * 0.12f;
            const int effective_fps = std::max(25, static_cast<int>(std::round(static_cast<float>(base_fps) * pace_scale)));

            // Mix one frame of Paula 4-channel stereo audio and service audio completion interrupts
            const int audio_frames = wof::runtime::AmigaAudio::kSampleRate / effective_fps;
            audio_buf.resize(static_cast<std::size_t>(audio_frames) * 2u);
            hal.audio.mix_stereo(cpu, audio_buf.data(), audio_frames);
            fire_audio_interrupts(cpu, hal);
            shell.push_audio_stereo(audio_buf.data(), audio_frames);

            hal.video.render_frame(cpu);
            shell.present_rgba32(hal.video.framebuffer,
                                 wof::runtime::AmigaVideo::kWidth,
                                 wof::runtime::AmigaVideo::kHeight);
            shell.pace_frame(effective_fps);
        }
        return 0;
    }
#endif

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
