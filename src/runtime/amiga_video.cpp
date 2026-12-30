// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime/amiga_video.hpp"
#include "runtime/m68k_cpu.hpp"

#include <algorithm>
#include <cstring>

namespace wof::runtime {

namespace {

uint32_t amiga_color_to_rgba(uint16_t c12) {
    const uint32_t r = ((c12 >> 8) & 0xfu) * 17u;
    const uint32_t g = ((c12 >> 4) & 0xfu) * 17u;
    const uint32_t b = (c12 & 0xfu) * 17u;
    return 0xff000000u | (b << 16) | (g << 8) | r;
}

uint16_t eval_minterm(uint8_t lf, uint16_t a, uint16_t b, uint16_t c) {
    uint16_t out = 0;
    if (lf & 0x01u) out |= static_cast<uint16_t>(~a & ~b & ~c);
    if (lf & 0x02u) out |= static_cast<uint16_t>(~a & ~b &  c);
    if (lf & 0x04u) out |= static_cast<uint16_t>(~a &  b & ~c);
    if (lf & 0x08u) out |= static_cast<uint16_t>(~a &  b &  c);
    if (lf & 0x10u) out |= static_cast<uint16_t>( a & ~b & ~c);
    if (lf & 0x20u) out |= static_cast<uint16_t>( a & ~b &  c);
    if (lf & 0x40u) out |= static_cast<uint16_t>( a &  b & ~c);
    if (lf & 0x80u) out |= static_cast<uint16_t>( a &  b &  c);
    return out;
}

} // namespace

uint16_t AmigaVideo::read_reg(uint16_t offset) const {
    if (offset == 0x002u) {
        // DMACONR: bit 14 (BBUSY) is always 0 since our Blitter finishes synchronously
        return regs[0x096u >> 1] & 0x3fffu;
    }
    if (offset < 0x200u) return regs[offset >> 1];
    return 0;
}

void AmigaVideo::write_reg(M68kCpu& cpu, uint16_t offset, uint16_t val) {
    if (offset >= 0x200u) return;

    if (offset == 0x096u) { // DMACON set/clear
        if (val & 0x8000u) regs[offset >> 1] |= (val & 0x7fffu);
        else               regs[offset >> 1] &= static_cast<uint16_t>(~(val & 0x7fffu));
        return;
    }

    regs[offset >> 1] = val;

    if (offset == 0x080u) {
        cop1lc = (cop1lc & 0x0000ffffu) | (static_cast<uint32_t>(val) << 16);
    } else if (offset == 0x082u) {
        cop1lc = (cop1lc & 0xffff0000u) | val;
    } else if (offset == 0x058u) { // BLTSIZE triggers hardware Blitter
        execute_blitter(cpu, val);
    }
}

void AmigaVideo::execute_blitter(M68kCpu& cpu, uint16_t bltsize) {
    const uint16_t bltcon0 = regs[0x040u >> 1];
    const uint16_t bltcon1 = regs[0x042u >> 1];
    const uint16_t afwm    = regs[0x044u >> 1];
    const uint16_t alwm    = regs[0x046u >> 1];

    uint32_t apt = ((static_cast<uint32_t>(regs[0x050u >> 1]) << 16) | regs[0x052u >> 1]) & 0x00fffffeu;
    uint32_t bpt = ((static_cast<uint32_t>(regs[0x04cu >> 1]) << 16) | regs[0x04eu >> 1]) & 0x00fffffeu;
    uint32_t cpt = ((static_cast<uint32_t>(regs[0x048u >> 1]) << 16) | regs[0x04au >> 1]) & 0x00fffffeu;
    uint32_t dpt = ((static_cast<uint32_t>(regs[0x054u >> 1]) << 16) | regs[0x056u >> 1]) & 0x00fffffeu;

    const int16_t amod = static_cast<int16_t>(regs[0x064u >> 1] & 0xfffeu);
    const int16_t bmod = static_cast<int16_t>(regs[0x062u >> 1] & 0xfffeu);
    const int16_t cmod = static_cast<int16_t>(regs[0x060u >> 1] & 0xfffeu);
    const int16_t dmod = static_cast<int16_t>(regs[0x066u >> 1] & 0xfffeu);

    const uint8_t lf    = static_cast<uint8_t>(bltcon0 & 0xffu);
    const int ash       = (bltcon0 >> 12) & 0xf;
    const int bsh       = (bltcon1 >> 12) & 0xf;
    const bool use_a    = (bltcon0 & 0x0800u) != 0;
    const bool use_b    = (bltcon0 & 0x0400u) != 0;
    const bool use_c    = (bltcon0 & 0x0200u) != 0;
    const bool use_d    = (bltcon0 & 0x0100u) != 0;
    const bool desc     = (bltcon1 & 0x0002u) != 0;
    const int step      = desc ? -2 : 2;

    int height = (bltsize >> 6) & 0x3ff;
    if (height == 0) height = 1024;
    int width = bltsize & 0x3f;
    if (width == 0) width = 64;

    uint16_t adat = regs[0x074u >> 1];
    uint16_t bdat = regs[0x072u >> 1];
    uint16_t cdat = regs[0x070u >> 1];

    uint16_t aold = 0, bold = 0;

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (use_a) { adat = cpu.read16(apt); apt = static_cast<uint32_t>(static_cast<int32_t>(apt) + step); }
            if (use_b) { bdat = cpu.read16(bpt); bpt = static_cast<uint32_t>(static_cast<int32_t>(bpt) + step); }
            if (use_c) { cdat = cpu.read16(cpt); cpt = static_cast<uint32_t>(static_cast<int32_t>(cpt) + step); }

            uint16_t amask = 0xffffu;
            if (x == 0) amask &= afwm;
            if (x == width - 1) amask &= alwm;
            const uint16_t amasked = static_cast<uint16_t>(adat & amask);

            uint16_t aval = amasked;
            uint16_t bval = bdat;
            if (ash != 0) {
                aval = desc ? static_cast<uint16_t>((amasked << ash) | (aold >> (16 - ash)))
                            : static_cast<uint16_t>((aold << (16 - ash)) | (amasked >> ash));
            }
            if (bsh != 0) {
                bval = desc ? static_cast<uint16_t>((bdat << bsh) | (bold >> (16 - bsh)))
                            : static_cast<uint16_t>((bold << (16 - bsh)) | (bdat >> bsh));
            }
            aold = amasked;
            bold = bdat;

            const uint16_t dout = eval_minterm(lf, aval, bval, cdat);
            if (use_d) {
                cpu.write16(dpt, dout);
                dpt = static_cast<uint32_t>(static_cast<int32_t>(dpt) + step);
            }
        }
        if (use_a) apt = static_cast<uint32_t>(static_cast<int32_t>(apt) + (desc ? -amod : amod));
        if (use_b) bpt = static_cast<uint32_t>(static_cast<int32_t>(bpt) + (desc ? -bmod : bmod));
        if (use_c) cpt = static_cast<uint32_t>(static_cast<int32_t>(cpt) + (desc ? -cmod : cmod));
        if (use_d) dpt = static_cast<uint32_t>(static_cast<int32_t>(dpt) + (desc ? -dmod : dmod));
    }

    // Write back updated pointers
    regs[0x050u >> 1] = static_cast<uint16_t>(apt >> 16); regs[0x052u >> 1] = static_cast<uint16_t>(apt & 0xffffu);
    regs[0x04cu >> 1] = static_cast<uint16_t>(bpt >> 16); regs[0x04eu >> 1] = static_cast<uint16_t>(bpt & 0xffffu);
    regs[0x048u >> 1] = static_cast<uint16_t>(cpt >> 16); regs[0x04au >> 1] = static_cast<uint16_t>(cpt & 0xffffu);
    regs[0x054u >> 1] = static_cast<uint16_t>(dpt >> 16); regs[0x056u >> 1] = static_cast<uint16_t>(dpt & 0xffffu);
}

void AmigaVideo::render_frame(const M68kCpu& cpu) {
    // Working copy of display state updated by Copper instructions per scanline
    uint32_t bplpt[6] = {};
    uint16_t color[32] = {};
    for (int i = 0; i < 6; ++i) {
        bplpt[i] = (static_cast<uint32_t>(regs[(0x0e0u + i * 4) >> 1]) << 16) |
                   regs[(0x0e2u + i * 4) >> 1];
    }
    for (int i = 0; i < 32; ++i) {
        color[i] = regs[(0x180u + i * 2) >> 1];
    }
    uint16_t bplcon0 = regs[0x100u >> 1];
    uint16_t bplcon1 = regs[0x102u >> 1];
    int16_t  bpl1mod = static_cast<int16_t>(regs[0x108u >> 1]);
    int16_t  bpl2mod = static_cast<int16_t>(regs[0x10au >> 1]);
    uint16_t diwstrt = regs[0x08eu >> 1];

    // Standard NTSC/PAL visible top line (typically 0x2C = 44)
    int vstart = (diwstrt != 0) ? ((diwstrt >> 8) & 0xff) : 44;
    if (vstart < 20 || vstart > 80) vstart = 44;

    uint32_t cop_pc = cop1lc & 0x00fffffeu;
    int cop_wait_v = -1;
    bool cop_done = (cop_pc == 0);

    auto read_ram16 = [&](uint32_t addr) -> uint16_t {
        if (addr + 1 < cpu.ram.size()) {
            return static_cast<uint16_t>((static_cast<uint16_t>(cpu.ram[addr]) << 8) | cpu.ram[addr + 1]);
        }
        return 0;
    };
    auto read_ram8 = [&](uint32_t addr) -> uint8_t {
        return (addr < cpu.ram.size()) ? cpu.ram[addr] : 0;
    };

    for (int y = 0; y < kHeight; ++y) {
        const int vpos = vstart + y;

        // Execute Copper instructions up to current scanline vpos
        int guard = 0;
        while (!cop_done && ++guard < 256) {
            if (cop_wait_v >= 0 && vpos < cop_wait_v) break;
            cop_wait_v = -1;

            const uint16_t w1 = read_ram16(cop_pc);
            const uint16_t w2 = read_ram16(cop_pc + 2);
            cop_pc += 4;

            if (w1 == 0xffffu && w2 == 0xfffeu) {
                cop_done = true;
                break;
            }
            if ((w1 & 1u) != 0) {
                // WAIT (w2 bit 0 == 0) or SKIP (w2 bit 0 == 1)
                if ((w2 & 1u) == 0) {
                    const int target_v = (w1 >> 8) & 0xff;
                    if (target_v > vpos) {
                        cop_wait_v = target_v;
                        break;
                    }
                }
            } else {
                const uint16_t reg = w1 & 0x01feu;
                if (reg >= 0x180u && reg < 0x1c0u) {
                    color[(reg - 0x180u) >> 1] = w2;
                } else if (reg >= 0x0e0u && reg < 0x0f8u) {
                    const int pl = (reg - 0x0e0u) >> 2;
                    if ((reg & 2u) == 0) bplpt[pl] = (bplpt[pl] & 0x0000ffffu) | (static_cast<uint32_t>(w2) << 16);
                    else                 bplpt[pl] = (bplpt[pl] & 0xffff0000u) | w2;
                } else if (reg == 0x100u) {
                    bplcon0 = w2;
                } else if (reg == 0x102u) {
                    bplcon1 = w2;
                } else if (reg == 0x108u) {
                    bpl1mod = static_cast<int16_t>(w2);
                } else if (reg == 0x10au) {
                    bpl2mod = static_cast<int16_t>(w2);
                } else if (reg == 0x08eu) {
                    diwstrt = w2;
                }
            }
        }

        const int num_planes = (bplcon0 >> 12) & 7;
        const bool hires = (bplcon0 & 0x8000u) != 0;
        const int scroll = bplcon1 & 0xf;
        uint32_t* dst = framebuffer.data() + static_cast<std::size_t>(y) * kWidth;

        if (num_planes == 0) {
            const uint32_t bg = amiga_color_to_rgba(color[0]);
            std::fill_n(dst, kWidth, bg);
            continue;
        }

        const int line_pixels = hires ? 640 : 320;
        const int line_bytes = line_pixels / 8;

        for (int x = 0; x < line_pixels; ++x) {
            const int sx = x - scroll;
            uint8_t idx = 0;
            if (sx >= 0) {
                const uint32_t boff = static_cast<uint32_t>(sx >> 3);
                const uint8_t mask = static_cast<uint8_t>(0x80u >> (sx & 7));
                for (int pl = 0; pl < num_planes && pl < 6; ++pl) {
                    if (read_ram8(bplpt[pl] + boff) & mask) {
                        idx |= static_cast<uint8_t>(1u << pl);
                    }
                }
            }
            const uint32_t rgba = amiga_color_to_rgba(color[idx & 31u]);
            if (hires) {
                dst[x] = rgba;
            } else {
                dst[x * 2 + 0] = rgba;
                dst[x * 2 + 1] = rgba;
            }
        }

        for (int pl = 0; pl < num_planes && pl < 6; ++pl) {
            const int16_t mod = (pl & 1) ? bpl2mod : bpl1mod;
            bplpt[pl] = static_cast<uint32_t>(static_cast<int32_t>(bplpt[pl]) + line_bytes + mod);
        }
    }
}

} // namespace wof::runtime
