// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime/amiga_hal.hpp"
#include "runtime/font8x8.hpp"
#include "runtime/m68k_cpu.hpp"
#include "assets/hunk_parser.hpp"
#include "assets/override_loader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>

namespace wof::runtime {

namespace {

float ffp_to_float(uint32_t ffp) {
    if (ffp == 0) return 0.0f;
    const uint32_t mant = ffp >> 8;
    const bool neg = (ffp & 0x80u) != 0;
    const int exp = static_cast<int>(ffp & 0x7fu) - 64;
    const float val = std::ldexp(static_cast<float>(mant) / 16777216.0f, exp);
    return neg ? -val : val;
}

uint32_t float_to_ffp(float v) {
    if (v == 0.0f) return 0;
    const bool neg = v < 0.0f;
    int exp = 0;
    float frac = std::frexp(std::fabs(v), &exp);
    int ffp_exp = exp + 64;
    if (ffp_exp <= 0) return 0;
    if (ffp_exp > 127) ffp_exp = 127;
    uint32_t mant = static_cast<uint32_t>(std::round(frac * 16777216.0f));
    if (mant >= 0x01000000u) {
        mant >>= 1;
        if (ffp_exp < 127) ++ffp_exp;
    }
    return (mant << 8) | (neg ? 0x80u : 0u) | static_cast<uint32_t>(ffp_exp & 0x7fu);
}

bool is_mmio(uint32_t addr) {
    const uint32_t a = addr & 0x00ffffffu;
    return (a >= 0x00dff000u && a <= 0x00dff1ffu) ||
           (a >= 0x00bfe000u && a <= 0x00bfffffu);
}

std::string to_lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// Resolve Amiga case-insensitive paths on case-sensitive filesystems (Linux/macOS)
std::filesystem::path resolve_amiga_path(const std::filesystem::path& root, const std::string& rel) {
    auto direct = root / rel;
    if (std::filesystem::exists(direct)) return direct;
    std::filesystem::path cur = root;
    std::filesystem::path p(rel);
    for (const auto& part : p) {
        const std::string target = to_lower(part.string());
        bool found = false;
        if (std::filesystem::is_directory(cur)) {
            for (const auto& entry : std::filesystem::directory_iterator(cur)) {
                if (to_lower(entry.path().filename().string()) == target) {
                    cur = entry.path();
                    found = true;
                    break;
                }
            }
        }
        if (!found) return direct;
    }
    return cur;
}

} // namespace

// --- M68kCpu memory accessors ---

uint8_t M68kCpu::read8(uint32_t addr) {
    const uint32_t a24 = addr & 0x00ffffffu;
    if (hal && is_mmio(a24)) return hal->mmio_read8(a24);
    if (a24 < ram.size()) return ram[a24];
    return 0;
}

uint16_t M68kCpu::read16(uint32_t addr) {
    const uint32_t a24 = addr & 0x00ffffffu;
    if (hal && is_mmio(a24)) return hal->mmio_read16(a24);
    if (a24 + 1 < ram.size()) {
        return static_cast<uint16_t>((static_cast<uint16_t>(ram[a24]) << 8) | ram[a24 + 1]);
    }
    return 0;
}

uint32_t M68kCpu::read32(uint32_t addr) {
    return (static_cast<uint32_t>(read16(addr)) << 16) | read16(addr + 2);
}

void M68kCpu::write8(uint32_t addr, uint8_t val) {
    const uint32_t a24 = addr & 0x00ffffffu;
    if (hal && is_mmio(a24)) {
        hal->mmio_write8(a24, val);
        return;
    }
    if (a24 < ram.size()) ram[a24] = val;
}

void M68kCpu::write16(uint32_t addr, uint16_t val) {
    const uint32_t a24 = addr & 0x00ffffffu;
    if (hal && is_mmio(a24)) {
        hal->mmio_write16(*this, a24, val);
        return;
    }
    if (a24 + 1 < ram.size()) {
        ram[a24]     = static_cast<uint8_t>(val >> 8);
        ram[a24 + 1] = static_cast<uint8_t>(val & 0xffu);
    }
}

void M68kCpu::write32(uint32_t addr, uint32_t val) {
    write16(addr, static_cast<uint16_t>(val >> 16));
    write16(addr + 2, static_cast<uint16_t>(val & 0xffffu));
}

// --- AmigaHal ---

void AmigaHal::init_exec_sysbase(M68kCpu& cpu) {
    cpu.write32(4u, kExecBaseAddr);

    constexpr uint32_t kProc = 0x00001000u;
    constexpr uint32_t kCli  = 0x00001200u;
    constexpr uint32_t kCmd  = 0x00001240u;
    constexpr uint32_t kArgs = 0x00001260u;

    cpu.write32(kProc + 0xacu, kCli >> 2);
    cpu.write32(kCli + 0x10u, kCmd >> 2);
    const char* cmd = "\x05wings";
    for (uint32_t i = 0; i < 6; ++i) cpu.write8(kCmd + i, static_cast<uint8_t>(cmd[i]));
    cpu.write8(kArgs, '\n');
    cpu.write8(kArgs + 1, 0);
}

std::string AmigaHal::read_cstr(M68kCpu& cpu, uint32_t addr) {
    std::string s;
    for (int i = 0; i < 256; ++i) {
        const uint8_t c = cpu.read8(addr + static_cast<uint32_t>(i));
        if (c == 0) break;
        s.push_back(static_cast<char>(c));
    }
    return s;
}

uint32_t AmigaHal::alloc_mem(uint32_t size, uint32_t reqs, M68kCpu& cpu) {
    if (size == 0) return 0;
    const uint32_t aligned = (size + 15u) & ~15u;
    uint32_t ptr = 0;

    // First-fit search in free_list so repeated screen/file allocations recycle RAM cleanly
    for (std::size_t i = 0; i < free_list.size(); ++i) {
        if (free_list[i].size >= aligned) {
            ptr = free_list[i].addr;
            if (free_list[i].size == aligned) {
                free_list.erase(free_list.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                free_list[i].addr += aligned;
                free_list[i].size -= aligned;
            }
            break;
        }
    }

    if (ptr == 0) {
        if (heap_cursor + aligned >= cpu.ram.size()) return 0;
        ptr = heap_cursor;
        heap_cursor += aligned;
    }

    alloc_sizes[ptr] = aligned;
    if (reqs & 0x10000u) { // MEMF_CLEAR
        std::memset(cpu.ram.data() + ptr, 0, aligned);
    }
    return ptr;
}

void AmigaHal::call_lvo(M68kCpu& cpu, uint32_t lib_base, int16_t lvo) {
    if (trace_calls) {
        const char* lib_name = (lib_base == kExecBaseAddr) ? "exec"
                             : (lib_base == kDosBaseAddr) ? "dos"
                             : (lib_base == kGraphicsBaseAddr) ? "graphics"
                             : (lib_base == kIntuitionBaseAddr) ? "intuition"
                             : (lib_base == kDiskfontBaseAddr) ? "diskfont"
                             : (lib_base == kIconBaseAddr) ? "icon"
                             : (lib_base == kMathFfpBaseAddr) ? "mathffp"
                             : (lib_base == kCiaaBaseAddr) ? "ciaa.resource" : "unknown";
        std::cout << "[LVO] " << lib_name << "(" << lvo << ") d0=0x" << std::hex << cpu.d[0]
                  << " d1=0x" << cpu.d[1] << " a0=0x" << cpu.a[0] << " a1=0x" << cpu.a[1] << std::dec << "\n";
    }
    switch (lib_base) {
        case kExecBaseAddr:      call_exec(cpu, lvo); break;
        case kDosBaseAddr:       call_dos(cpu, lvo); break;
        case kGraphicsBaseAddr:  call_graphics(cpu, lvo); break;
        case kIntuitionBaseAddr: call_intuition(cpu, lvo); break;
        case kMathFfpBaseAddr:   call_mathffp(cpu, lvo); break;
        case kCiaaBaseAddr:      call_ciaa(cpu, lvo); break;
        default:
            cpu.d[0] = 0;
            break;
    }
}

void AmigaHal::call_exec(M68kCpu& cpu, int16_t lvo) {
    switch (lvo) {
        case -120: // Disable
        case -126: // Enable
        case -132: // Forbid
        case -138: // Permit
        case -210: // FreeMem(a1=memoryBlock, d0=byteSize)
        {
            const uint32_t ptr = cpu.a[1];
            auto it = alloc_sizes.find(ptr);
            if (it != alloc_sizes.end()) {
                free_list.push_back({ptr, it->second});
                alloc_sizes.erase(it);
            }
            break;
        }
        case -414: // CloseLibrary
            break;
        case -162: // SetIntVector(d0=intNumber, a1=interrupt) -> returns old interrupt
        {
            const uint32_t int_num = cpu.d[0];
            if (int_num >= 7u && int_num <= 10u) {
                const std::size_t ch = int_num - 7u;
                const uint32_t old_node = audio_vectors[ch].node_addr;
                const uint32_t node = cpu.a[1];
                if (node != 0u) {
                    const uint32_t is_data = cpu.read32(node + 14u);
                    const uint32_t is_code = cpu.read32(node + 18u);
                    if (trace_calls) {
                        std::cout << "  -> SetIntVector(AUD" << ch << ", data=0x" << std::hex << is_data
                                  << ", code=0x" << is_code << std::dec << ")\n";
                    }
                    audio_vectors[ch] = {node, is_data, is_code};
                } else {
                    audio_vectors[ch] = {};
                }
                cpu.d[0] = old_node;
            } else {
                cpu.d[0] = 0;
            }
            break;
        }
        case -168: // AddIntServer(d0=intNum, a1=interrupt)
            if (cpu.d[0] == 5u) {
                const uint32_t node = cpu.a[1];
                const uint32_t is_data = cpu.read32(node + 14u);
                const uint32_t is_code = cpu.read32(node + 18u);
                if (trace_calls) {
                    std::cout << "  -> AddIntServer(VERTB, node=0x" << std::hex << node
                              << ", data=0x" << is_data << ", code=0x" << is_code << std::dec << ")\n";
                }
                vblank_servers.push_back({node, is_data, is_code});
            }
            break;
        case -174: // RemIntServer(d0=intNum, a1=interrupt)
            if (cpu.d[0] == 5u) {
                std::erase_if(vblank_servers, [&](const IntServer& s) { return s.node_addr == cpu.a[1]; });
            }
            break;
        case -198: // AllocMem(d0=byteSize, d1=requirements)
            cpu.d[0] = alloc_mem(cpu.d[0], cpu.d[1], cpu);
            break;
        case -294: // FindTask(a1=name)
            cpu.d[0] = 0x00001000u;
            break;
        case -330: // AllocSignal(d0=signalNum)
            cpu.d[0] = (cpu.d[0] == 0xffffffffu) ? 16u : cpu.d[0];
            break;
        case -336: // FreeSignal
        case -444: // OpenDevice -> 0 = success
        case -450: // CloseDevice
        case -456: // DoIO(a1=ioRequest)
        {
            const uint32_t ior = cpu.a[1];
            const uint16_t cmd = cpu.read16(ior + 28u); // io_Command
            const uint32_t data_ptr = cpu.read32(ior + 40u); // io_Data
            if (cmd == 9u && data_ptr != 0u) { // IND_ADDHANDLER
                const uint32_t is_data = cpu.read32(data_ptr + 14u);
                const uint32_t is_code = cpu.read32(data_ptr + 18u);
                if (trace_calls) {
                    std::cout << "  -> input.device IND_ADDHANDLER(data=0x" << std::hex << is_data
                              << ", code=0x" << is_code << std::dec << ")\n";
                }
                input_handlers.push_back({data_ptr, is_data, is_code});
            } else if (cmd == 10u && data_ptr != 0u) { // IND_REMHANDLER
                std::erase_if(input_handlers, [&](const IntServer& s) { return s.node_addr == data_ptr; });
            }
            cpu.d[0] = 0;
            break;
        }
        case -462: // SendIO
            cpu.d[0] = 0;
            break;
        case -498: // OpenResource(a1=resName)
        {
            const std::string name = read_cstr(cpu, cpu.a[1]);
            if (trace_calls) std::cout << "  -> OpenResource(\"" << name << "\")\n";
            if (name == "ciaa.resource" || name == "ciab.resource") cpu.d[0] = kCiaaBaseAddr;
            else cpu.d[0] = 0;
            break;
        }
        case -408: // OldOpenLibrary(a1=libName)
        case -552: // OpenLibrary(a1=libName, d0=version)
        {
            const std::string name = read_cstr(cpu, cpu.a[1]);
            if (trace_calls) std::cout << "  -> OpenLibrary(\"" << name << "\")\n";
            if (name == "dos.library")           cpu.d[0] = kDosBaseAddr;
            else if (name == "graphics.library") cpu.d[0] = kGraphicsBaseAddr;
            else if (name == "intuition.library")cpu.d[0] = kIntuitionBaseAddr;
            else if (name == "diskfont.library") cpu.d[0] = kDiskfontBaseAddr;
            else if (name == "icon.library")     cpu.d[0] = kIconBaseAddr;
            else if (name == "mathffp.library")  cpu.d[0] = kMathFfpBaseAddr;
            else                                 cpu.d[0] = 0;
            break;
        }
        default:
            cpu.d[0] = 0;
            break;
    }
}

bool AmigaHal::load_asset_bytes(const std::string& rel, const std::filesystem::path& full, std::vector<uint8_t>& out) {
    const std::string key = to_lower(rel);
    if (enable_overrides) {
        auto it = override_cache.find(key);
        if (it != override_cache.end()) {
            out = it->second;
            return true;
        }
    }
    std::ifstream in(full, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto sz = in.tellg();
    if (sz < 0) return false;
    out.resize(static_cast<std::size_t>(sz));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(out.data()), sz)) return false;

    if (enable_overrides) {
        std::string log_msg;
        if (wof::assets::try_apply_override(asset_root, override_root, rel, out, &log_msg)) {
            ++overrides_applied_count;
            if (trace_calls || !log_msg.empty()) {
                std::cout << "[Override] " << log_msg << " (" << out.size() << " B)\n";
            }
            override_cache[key] = out;
        }
    }
    return true;
}

void AmigaHal::call_dos(M68kCpu& cpu, int16_t lvo) {
    switch (lvo) {
        case -30: // Open(d1=name, d2=accessMode)
        {
            const std::string rel = read_cstr(cpu, cpu.d[1]);
            const auto full = resolve_amiga_path(asset_root, rel);
            const bool is_new = (cpu.d[2] == 1006u); // MODE_NEWFILE
            if (trace_calls) std::cout << "  -> DOS Open(\"" << rel << "\", mode=" << cpu.d[2] << ")\n";
            OpenFileHandle fh;
            fh.name = rel;
            fh.host_path = full;
            fh.writable = is_new;
            if (!is_new) {
                if (!load_asset_bytes(rel, full, fh.data)) {
                    cpu.d[0] = 0;
                    break;
                }
            }
            const uint32_t id = next_fh++;
            open_files.emplace(id, std::move(fh));
            cpu.d[0] = id;
            break;
        }
        case -36: // Close(d1=file)
        {
            auto it = open_files.find(cpu.d[1]);
            if (it != open_files.end()) {
                if (it->second.writable && !it->second.host_path.empty()) {
                    std::ofstream out(it->second.host_path, std::ios::binary);
                    if (out && !it->second.data.empty()) {
                        out.write(reinterpret_cast<const char*>(it->second.data.data()),
                                  static_cast<std::streamsize>(it->second.data.size()));
                    }
                }
                open_files.erase(it);
            }
            cpu.d[0] = 1;
            break;
        }
        case -42: // Read(d1=file, d2=buffer, d3=length)
        {
            auto it = open_files.find(cpu.d[1]);
            if (it == open_files.end()) {
                cpu.d[0] = static_cast<uint32_t>(-1);
                break;
            }
            auto& fh = it->second;
            const std::size_t avail = (fh.pos < fh.data.size()) ? (fh.data.size() - fh.pos) : 0;
            const std::size_t n = std::min<std::size_t>(avail, cpu.d[3]);
            for (std::size_t i = 0; i < n; ++i) {
                cpu.write8(cpu.d[2] + static_cast<uint32_t>(i), fh.data[fh.pos + i]);
            }
            fh.pos += n;
            cpu.d[0] = static_cast<uint32_t>(n);
            break;
        }
        case -48: // Write(d1=file, d2=buffer, d3=length)
        {
            auto it = open_files.find(cpu.d[1]);
            if (it == open_files.end()) {
                cpu.d[0] = static_cast<uint32_t>(-1);
                break;
            }
            auto& fh = it->second;
            const uint32_t len = cpu.d[3];
            if (fh.pos + len > fh.data.size()) fh.data.resize(fh.pos + len);
            for (uint32_t i = 0; i < len; ++i) {
                fh.data[fh.pos + i] = cpu.read8(cpu.d[2] + i);
            }
            fh.pos += len;
            fh.writable = true;
            cpu.d[0] = len;
            break;
        }
        case -66: // Seek(d1=file, d2=position, d3=mode)
        {
            auto it = open_files.find(cpu.d[1]);
            if (it == open_files.end()) {
                cpu.d[0] = static_cast<uint32_t>(-1);
                break;
            }
            auto& fh = it->second;
            const uint32_t old_pos = static_cast<uint32_t>(fh.pos);
            const int32_t offset = static_cast<int32_t>(cpu.d[2]);
            const int32_t mode = static_cast<int32_t>(cpu.d[3]);
            int64_t next = static_cast<int64_t>(fh.pos);
            if (mode == -1) next = offset;
            else if (mode == 0) next = static_cast<int64_t>(fh.pos) + offset;
            else if (mode == 1) next = static_cast<int64_t>(fh.data.size()) + offset;
            fh.pos = static_cast<std::size_t>(std::clamp<int64_t>(next, 0, static_cast<int64_t>(fh.data.size())));
            cpu.d[0] = old_pos;
            break;
        }
        case -84: // Lock(d1=name, d2=accessMode)
        {
            const std::string rel = read_cstr(cpu, cpu.d[1]);
            const auto full = resolve_amiga_path(asset_root, rel);
            if (trace_calls) std::cout << "  -> DOS Lock(\"" << rel << "\")\n";
            if (!std::filesystem::exists(full)) {
                cpu.d[0] = 0;
                break;
            }
            const uint32_t id = next_lock++;
            locks.emplace(id, LockEntry{full, rel});
            cpu.d[0] = id;
            break;
        }
        case -90: // UnLock(d1=lock)
            locks.erase(cpu.d[1]);
            cpu.d[0] = 1;
            break;
        case -102: // Examine(d1=lock, d2=fib)
        {
            auto it = locks.find(cpu.d[1]);
            if (it == locks.end()) {
                cpu.d[0] = 0;
                break;
            }
            const uint32_t fib = cpu.d[2];
            const bool is_dir = std::filesystem::is_directory(it->second.host_path);
            uint32_t fsize = 0u;
            if (!is_dir) {
                if (enable_overrides) {
                    std::vector<uint8_t> buf;
                    if (load_asset_bytes(it->second.rel_name, it->second.host_path, buf)) {
                        fsize = static_cast<uint32_t>(buf.size());
                    }
                } else {
                    fsize = static_cast<uint32_t>(std::filesystem::file_size(it->second.host_path));
                }
            }
            cpu.write32(fib + 4u, is_dir ? 2u : static_cast<uint32_t>(-3));
            cpu.write32(fib + 124u, fsize);
            cpu.d[0] = static_cast<uint32_t>(-1);
            break;
        }
        case -150: // LoadSeg(d1=name) -> BPTR to seglist
        {
            const std::string rel = read_cstr(cpu, cpu.d[1]);
            const auto full = resolve_amiga_path(asset_root, rel);
            if (trace_calls) std::cout << "  -> DOS LoadSeg(\"" << rel << "\")\n";
            std::ifstream in(full, std::ios::binary | std::ios::ate);
            if (!in) {
                cpu.d[0] = 0;
                break;
            }
            const auto sz = in.tellg();
            std::vector<uint8_t> raw(static_cast<std::size_t>(sz));
            in.seekg(0);
            in.read(reinterpret_cast<char*>(raw.data()), sz);

            const auto exe = wof::assets::parse_amiga_hunk(raw);
            if (!exe.ok) {
                cpu.d[0] = 0;
                break;
            }

            const std::string low = to_lower(rel);
            uint32_t cbase = 0x002c0000u;
            uint32_t dbase = 0x002d0000u;
            if (low.find("songplay") != std::string::npos) {
                cbase = 0x00280010u;
                dbase = 0x00290000u;
            } else if (low.find("wofsongs") != std::string::npos) {
                cbase = 0x002a0010u;
                dbase = 0x002b0000u;
            }
            const uint32_t bases[3] = {cbase, dbase, dbase + 0x00010000u};

            for (std::size_t i = 0; i < exe.segments.size() && i < 3; ++i) {
                const auto& seg = exe.segments[i];
                const uint32_t b = bases[i];
                // Write 8-byte AmigaDOS seglist header at [b-8]: size, [b-4]: BPTR next_seg
                cpu.write32(b - 8u, seg.alloc_size + 8u);
                const uint32_t next_bptr = (i + 1 < exe.segments.size() && i + 1 < 3) ? ((bases[i + 1] - 4u) >> 2) : 0u;
                cpu.write32(b - 4u, next_bptr);

                if (b + seg.alloc_size <= cpu.ram.size()) {
                    std::memset(cpu.ram.data() + b, 0, seg.alloc_size);
                }
                if (!seg.bytes.empty() && b + seg.bytes.size() <= cpu.ram.size()) {
                    std::memcpy(cpu.ram.data() + b, seg.bytes.data(), seg.bytes.size());
                }
                for (const auto& r : seg.relocs) {
                    if (r.target_hunk < 3 && b + r.offset + 4 <= cpu.ram.size()) {
                        const uint32_t v = cpu.read32(b + r.offset) + bases[r.target_hunk];
                        cpu.write32(b + r.offset, v);
                    }
                }
            }
            cpu.d[0] = (cbase - 4u) >> 2;
            break;
        }
        case -156: // UnLoadSeg(d1=seglist)
            cpu.d[0] = 1;
            break;
        case -198: // Delay(d1=ticks at 50Hz)
            delay_ticks += cpu.d[1];
            cpu.yield_frame = true;
            cpu.d[0] = 0;
            break;
        default:
            cpu.d[0] = 0;
            break;
    }
}

namespace {

void rp_plot_pixel(M68kCpu& cpu, uint32_t rp, int x, int y, uint8_t pen) {
    const uint32_t bm = cpu.read32(rp + 4u);
    if (bm == 0) return;
    const uint16_t bpr   = cpu.read16(bm + 0u);
    const uint8_t  depth = cpu.read8 (bm + 5u);
    // Wings of Fury uses a 210-row circular scroll buffer for the intro text where
    // BitMap->Planes[0] advances +80 bytes per scanline and lines 2..53 are drawn with
    // negative y (-14..-3) relative to the advanced plane pointer! Allow signed y offsets.
    if (bpr == 0 || x < 0 || x >= static_cast<int>(bpr) * 8 || y < -600 || y >= 600) return;
    const int32_t byte_off = y * static_cast<int32_t>(bpr) + (x >> 3);
    const uint8_t bit_mask = static_cast<uint8_t>(0x80u >> (x & 7));
    for (uint8_t pl = 0; pl < depth && pl < 6; ++pl) {
        const uint32_t plane_ptr = cpu.read32(bm + 8u + pl * 4u);
        const int64_t addr = static_cast<int64_t>(plane_ptr) + byte_off;
        if (plane_ptr == 0 || addr < 0x00001000 || addr >= static_cast<int64_t>(cpu.ram.size())) continue;
        const uint32_t uaddr = static_cast<uint32_t>(addr);
        uint8_t b = cpu.read8(uaddr);
        if (pen & (1u << pl)) b |= bit_mask;
        else                  b &= static_cast<uint8_t>(~bit_mask);
        cpu.write8(uaddr, b);
    }
}

} // namespace

void AmigaHal::call_graphics(M68kCpu& cpu, int16_t lvo) {
    switch (lvo) {
        case -30: // BltBitMap(a0=srcBM, d0=srcX, d1=srcY, a1=dstBM, d2=dstX, d3=dstY, d4=sizeX, d5=sizeY, d6=minterm, d7=mask)
        {
            const uint32_t src_bm = cpu.a[0];
            const uint32_t dst_bm = cpu.a[1];
            const int src_x = static_cast<int16_t>(cpu.d[0]);
            const int src_y = static_cast<int16_t>(cpu.d[1]);
            const int dst_x = static_cast<int16_t>(cpu.d[2]);
            const int dst_y = static_cast<int16_t>(cpu.d[3]);
            const int w     = static_cast<int16_t>(cpu.d[4]);
            const int h     = static_cast<int16_t>(cpu.d[5]);
            const uint8_t minterm = static_cast<uint8_t>(cpu.d[6] & 0xffu);
            const uint8_t pmask   = static_cast<uint8_t>(cpu.d[7] & 0xffu);

            if (src_bm == 0 || dst_bm == 0 || w <= 0 || h <= 0) { cpu.d[0] = 0; break; }
            const uint16_t src_bpr   = cpu.read16(src_bm + 0u);
            const uint16_t src_rows  = cpu.read16(src_bm + 2u);
            const uint8_t  src_depth = cpu.read8 (src_bm + 5u);
            const uint16_t dst_bpr   = cpu.read16(dst_bm + 0u);
            const uint16_t dst_rows  = cpu.read16(dst_bm + 2u);
            const uint8_t  dst_depth = cpu.read8 (dst_bm + 5u);
            const uint8_t  planes = std::min<uint8_t>(std::min(src_depth, dst_depth), 6u);

            for (uint8_t pl = 0; pl < planes; ++pl) {
                if ((pmask & (1u << pl)) == 0) continue;
                const uint32_t sp = cpu.read32(src_bm + 8u + pl * 4u);
                const uint32_t dp = cpu.read32(dst_bm + 8u + pl * 4u);
                if (sp == 0 || dp == 0) continue;

                // Handle overlapping blits cleanly by choosing row direction
                const bool rev_y = (sp == dp && dst_y > src_y);
                for (int ry = 0; ry < h; ++ry) {
                    const int yy = rev_y ? (h - 1 - ry) : ry;
                    const int sy = src_y + yy;
                    const int dy = dst_y + yy;
                    if (sy < 0 || dy < 0 || sy >= src_rows || dy >= dst_rows) continue;
                    for (int xx = 0; xx < w; ++xx) {
                        const int sx = src_x + xx;
                        const int dx = dst_x + xx;
                        if (sx < 0 || dx < 0 || sx >= src_bpr * 8 || dx >= dst_bpr * 8) continue;
                        const uint32_t soff = static_cast<uint32_t>(sy) * src_bpr + static_cast<uint32_t>(sx >> 3);
                        const uint32_t doff = static_cast<uint32_t>(dy) * dst_bpr + static_cast<uint32_t>(dx >> 3);
                        const bool sb = (cpu.read8(sp + soff) & (0x80u >> (sx & 7))) != 0;
                        const uint8_t dmask = static_cast<uint8_t>(0x80u >> (dx & 7));
                        uint8_t db_byte = cpu.read8(dp + doff);
                        const bool db = (db_byte & dmask) != 0;
                        bool out_bit = sb;
                        if (minterm == 0x00u)      out_bit = false;
                        else if (minterm == 0xffu) out_bit = true;
                        else if (minterm == 0xc0u) out_bit = sb;
                        else if (minterm == 0xe0u) out_bit = sb || db;
                        else if (minterm == 0x60u) out_bit = sb ^ db;
                        else if (minterm == 0x30u) out_bit = !sb;
                        if (out_bit) db_byte |= dmask;
                        else         db_byte &= static_cast<uint8_t>(~dmask);
                        cpu.write8(dp + doff, db_byte);
                    }
                }
            }
            cpu.d[0] = planes;
            break;
        }
        case -36: // BltTemplate(a0=source, d0=srcX, d1=srcMod, a1=rp, d2=destX, d3=destY, d4=sizeX, d5=sizeY)
        {
            const uint32_t src_ptr = cpu.a[0];
            const int src_x   = static_cast<int16_t>(cpu.d[0]);
            const int src_mod = static_cast<int16_t>(cpu.d[1]);
            const uint32_t rp = cpu.a[1];
            const int dst_x   = static_cast<int16_t>(cpu.d[2]);
            const int dst_y   = static_cast<int16_t>(cpu.d[3]);
            const int w       = static_cast<int16_t>(cpu.d[4]);
            const int h       = static_cast<int16_t>(cpu.d[5]);
            const uint8_t pen = cpu.read8(rp + 25u);
            const uint8_t bg  = cpu.read8(rp + 26u);
            const uint8_t drmd = cpu.read8(rp + 28u); // 0=JAM1 (transparent bg), 1=JAM2 (solid bg)
            if (trace_calls) {
                std::cout << "  -> BltTemplate(dst=" << dst_x << "," << dst_y
                          << " sz=" << w << "x" << h << " pen=" << static_cast<int>(pen) << ")\n";
            }

            if (src_ptr == 0 || rp == 0 || w <= 0 || h <= 0) break;
            for (int ry = 0; ry < h; ++ry) {
                const uint32_t row_addr = static_cast<uint32_t>(static_cast<int32_t>(src_ptr) + ry * src_mod);
                for (int rx = 0; rx < w; ++rx) {
                    const int bit_pos = src_x + rx;
                    const uint8_t byte_val = cpu.read8(row_addr + static_cast<uint32_t>(bit_pos >> 3));
                    const bool set = (byte_val & (0x80u >> (bit_pos & 7))) != 0;
                    if (set) {
                        rp_plot_pixel(cpu, rp, dst_x + rx, dst_y + ry, pen);
                    } else if (drmd == 1u) {
                        rp_plot_pixel(cpu, rp, dst_x + rx, dst_y + ry, bg);
                    }
                }
            }
            break;
        }
        case -60: // Text(a1=rp, a0=string, d0=count)
        {
            const uint32_t rp = cpu.a[1];
            const uint32_t str = cpu.a[0];
            const uint16_t count = static_cast<uint16_t>(cpu.d[0] & 0xffffu);
            int16_t cx = static_cast<int16_t>(cpu.read16(rp + 36u));
            const int16_t cy = static_cast<int16_t>(cpu.read16(rp + 38u));
            const uint8_t pen = cpu.read8(rp + 25u);
            for (uint16_t i = 0; i < count; ++i) {
                const uint8_t ch = cpu.read8(str + i);
                const uint8_t* glyph = get_font8x8_glyph(ch);
                for (int gy = 0; gy < 8; ++gy) {
                    const uint8_t row_bits = glyph[gy];
                    for (int gx = 0; gx < 8; ++gx) {
                        if (row_bits & (1u << gx)) {
                            rp_plot_pixel(cpu, rp, cx + gx, cy - 6 + gy, pen);
                        }
                    }
                }
                cx = static_cast<int16_t>(cx + 8);
            }
            cpu.write16(rp + 36u, static_cast<uint16_t>(cx));
            break;
        }
        case -198: // InitRastPort(a1=rp)
        {
            const uint32_t rp = cpu.a[1] & 0x00ffffffu;
            if (rp + 100u <= cpu.ram.size()) {
                std::memset(cpu.ram.data() + rp, 0, 100u);
            }
            cpu.write8(rp + 25u, 1u); // Default FgPen = 1
            break;
        }
        case -240: // Move(a1=rp, d0=x, d1=y)
        {
            const uint32_t rp = cpu.a[1];
            cpu.write16(rp + 36u, static_cast<uint16_t>(cpu.d[0]));
            cpu.write16(rp + 38u, static_cast<uint16_t>(cpu.d[1]));
            break;
        }
        case -246: // Draw(a1=rp, d0=x, d1=y)
        {
            const uint32_t rp = cpu.a[1];
            int x0 = static_cast<int16_t>(cpu.read16(rp + 36u));
            int y0 = static_cast<int16_t>(cpu.read16(rp + 38u));
            const int x1 = static_cast<int16_t>(cpu.d[0]);
            const int y1 = static_cast<int16_t>(cpu.d[1]);
            const uint8_t pen = cpu.read8(rp + 25u);

            int dx = std::abs(x1 - x0), sx = (x0 < x1) ? 1 : -1;
            int dy = -std::abs(y1 - y0), sy = (y0 < y1) ? 1 : -1;
            int err = dx + dy;
            for (int guard = 0; guard < 1024; ++guard) {
                rp_plot_pixel(cpu, rp, x0, y0, pen);
                if (x0 == x1 && y0 == y1) break;
                const int e2 = 2 * err;
                if (e2 >= dy) { err += dy; x0 += sx; }
                if (e2 <= dx) { err += dx; y0 += sy; }
            }
            cpu.write16(rp + 36u, static_cast<uint16_t>(x1));
            cpu.write16(rp + 38u, static_cast<uint16_t>(y1));
            break;
        }
        case -270: // WaitTOF() -> immediately yield until next 50Hz VBlank
            wait_tof_hit = true;
            cpu.yield_frame = true;
            break;
        case -300: // BltClear(a1=memBlock, d0=byteCount, d1=flags)
        {
            const uint32_t addr = cpu.a[1] & 0x00ffffffu;
            const uint32_t count = (cpu.d[1] & 2u)
                ? (static_cast<uint32_t>(cpu.d[0] >> 16) * (cpu.d[0] & 0xffffu))
                : cpu.d[0];
            if (addr < cpu.ram.size()) {
                const uint32_t n = std::min<uint32_t>(count, static_cast<uint32_t>(cpu.ram.size() - addr));
                std::memset(cpu.ram.data() + addr, 0, n);
            }
            break;
        }
        case -306: // RectFill(a1=rp, d0=xMin, d1=yMin, d2=xMax, d3=yMax)
        {
            const uint32_t rp = cpu.a[1];
            const int x0 = static_cast<int16_t>(cpu.d[0]);
            const int y0 = static_cast<int16_t>(cpu.d[1]);
            const int x1 = static_cast<int16_t>(cpu.d[2]);
            const int y1 = static_cast<int16_t>(cpu.d[3]);
            const uint8_t pen = cpu.read8(rp + 25u);
            for (int yy = y0; yy <= y1; ++yy) {
                for (int xx = x0; xx <= x1; ++xx) {
                    rp_plot_pixel(cpu, rp, xx, yy, pen);
                }
            }
            break;
        }
        case -342: // SetAPen(a1=rp, d0=pen)
            cpu.write8(cpu.a[1] + 25u, static_cast<uint8_t>(cpu.d[0] & 0xffu));
            break;
        case -390: // InitBitMap(a0=bm, d0=depth, d1=width, d2=height)
        {
            const uint32_t bm = cpu.a[0];
            const uint16_t bpr = static_cast<uint16_t>(((cpu.d[1] + 15u) >> 4) << 1);
            cpu.write16(bm + 0u, bpr);
            cpu.write16(bm + 2u, static_cast<uint16_t>(cpu.d[2]));
            cpu.write8(bm + 4u, 0);
            cpu.write8(bm + 5u, static_cast<uint8_t>(cpu.d[0]));
            cpu.write16(bm + 6u, 0);
            break;
        }
        default:
            cpu.d[0] = 0;
            break;
    }
}

void AmigaHal::call_intuition(M68kCpu& cpu, int16_t /*lvo*/) {
    cpu.d[0] = 0;
}

void AmigaHal::call_ciaa(M68kCpu& cpu, int16_t lvo) {
    switch (lvo) {
        case -6: // AddICRVector(a6=cia, d0=iCRBit, a1=interrupt) -> 0 on success!
        {
            const uint32_t node = cpu.a[1];
            const uint32_t is_data = cpu.read32(node + 14u);
            const uint32_t is_code = cpu.read32(node + 18u);
            if (trace_calls) {
                std::cout << "  -> AddICRVector(bit=" << cpu.d[0] << ", data=0x" << std::hex << is_data
                          << ", code=0x" << is_code << std::dec << ")\n";
            }
            vblank_servers.push_back({node, is_data, is_code});
            cpu.d[0] = 0; // NULL = success (not already owned)
            break;
        }
        case -12: // RemICRVector(a6=cia, d0=iCRBit, a1=interrupt)
            std::erase_if(vblank_servers, [&](const IntServer& s) { return s.node_addr == cpu.a[1]; });
            cpu.d[0] = 0;
            break;
        case -18: // AbleICR
        case -24: // SetICR
            cpu.d[0] = 0;
            break;
        default:
            cpu.d[0] = 0;
            break;
    }
}

void AmigaHal::call_mathffp(M68kCpu& cpu, int16_t lvo) {
    switch (lvo) {
        case -30: // SPFix(d0=fnum) -> d0=int32
            cpu.d[0] = static_cast<uint32_t>(static_cast<int32_t>(ffp_to_float(cpu.d[0])));
            break;
        case -36: // SPFlt(d0=int32) -> d0=fnum
            cpu.d[0] = float_to_ffp(static_cast<float>(static_cast<int32_t>(cpu.d[0])));
            break;
        case -42: // SPCmp(d0=left, d1=right) -> d0=-1/0/+1 + CCR N/Z
        {
            const float a = ffp_to_float(cpu.d[0]);
            const float b = ffp_to_float(cpu.d[1]);
            const int32_t cmp = (a > b) ? 1 : (a < b) ? -1 : 0;
            cpu.d[0] = static_cast<uint32_t>(cmp);
            cpu.set_flags_nz00(cpu.d[0], 32);
            break;
        }
        case -48: // SPTst(d1=fnum) -> d0=-1/0/+1 + CCR N/Z
        {
            const float v = ffp_to_float(cpu.d[1]);
            const int32_t tst = (v > 0.0f) ? 1 : (v < 0.0f) ? -1 : 0;
            cpu.d[0] = static_cast<uint32_t>(tst);
            cpu.set_flags_nz00(cpu.d[0], 32);
            break;
        }
        case -54: // SPAbs(d0=fnum) -> d0=|fnum|
            if (cpu.d[0] != 0u) cpu.d[0] &= ~0x80u;
            break;
        case -60: // SPNeg(d0=fnum) -> d0=-fnum
            if (cpu.d[0] != 0u) cpu.d[0] ^= 0x80u;
            break;
        case -66: // SPAdd(d0=left, d1=right) -> d0=d0+d1
            cpu.d[0] = float_to_ffp(ffp_to_float(cpu.d[0]) + ffp_to_float(cpu.d[1]));
            break;
        case -72: // SPSub(d0=left, d1=right) -> d0=d0-d1
            cpu.d[0] = float_to_ffp(ffp_to_float(cpu.d[0]) - ffp_to_float(cpu.d[1]));
            break;
        case -78: // SPMul(d0=left, d1=right) -> d0=d0*d1
            cpu.d[0] = float_to_ffp(ffp_to_float(cpu.d[0]) * ffp_to_float(cpu.d[1]));
            break;
        case -84: // SPDiv(d0=left, d1=right) -> d0=d0/d1
        {
            const float denom = ffp_to_float(cpu.d[1]);
            cpu.d[0] = (denom != 0.0f) ? float_to_ffp(ffp_to_float(cpu.d[0]) / denom) : 0u;
            break;
        }
        case -90: // SPFloor(d0=fnum) -> d0=floor(fnum)
            cpu.d[0] = float_to_ffp(std::floor(ffp_to_float(cpu.d[0])));
            break;
        case -96: // SPCeil(d0=fnum) -> d0=ceil(fnum)
            cpu.d[0] = float_to_ffp(std::ceil(ffp_to_float(cpu.d[0])));
            break;
        default:
            cpu.d[0] = 0;
            break;
    }
}

uint8_t AmigaHal::mmio_read8(uint32_t addr) {
    // CIA-A decodes register index on bits 8..11 ($BFE001..$BFE0FF all mirror CIAAPRA!)
    if ((addr & 0x00ffff00u) == 0x00bfe000u) return ciaa_pra;
    return 0;
}

uint16_t AmigaHal::mmio_read16(uint32_t addr) {
    if (addr == 0x00dff006u) {
        vhposr = static_cast<uint16_t>((vhposr + 0x0100u) & 0xffffu);
        return vhposr;
    }
    if (addr == 0x00dff00cu) return joy1dat;
    if (addr == 0x00dff01cu) return intena;             // INTENAR
    if (addr == 0x00dff01eu) return audio.read_intreq(); // INTREQR
    if (addr >= 0x00dff000u && addr < 0x00dff200u) {
        return video.read_reg(static_cast<uint16_t>(addr - 0x00dff000u));
    }
    return 0;
}

void AmigaHal::mmio_write8(uint32_t addr, uint8_t val) {
    if (addr == 0x00bfe001u) ciaa_pra = val;
}

void AmigaHal::mmio_write16(M68kCpu& cpu, uint32_t addr, uint16_t val) {
    if (addr == 0x00dff09au) {
        if (val & 0x8000u) intena |= (val & 0x7fffu);
        else               intena &= static_cast<uint16_t>(~(val & 0x7fffu));
        return;
    }
    if (addr == 0x00dff09cu) {
        audio.write_intreq(val);
        return;
    }
    if (addr == 0x00dff096u) {
        audio.write_dmacon(val);
        video.write_reg(cpu, 0x0096u, val);
        return;
    }
    if (addr >= 0x00dff0a0u && addr < 0x00dff0e0u) {
        audio.write_reg(static_cast<uint16_t>(addr - 0x00dff000u), val);
        return;
    }
    if (addr >= 0x00dff000u && addr < 0x00dff200u) {
        video.write_reg(cpu, static_cast<uint16_t>(addr - 0x00dff000u), val);
    }
}

} // namespace wof::runtime
