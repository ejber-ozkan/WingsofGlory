// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace wof::runtime {

// CCR flag masks
constexpr uint16_t kFlagC = 0x0001u;
constexpr uint16_t kFlagV = 0x0002u;
constexpr uint16_t kFlagZ = 0x0004u;
constexpr uint16_t kFlagN = 0x0008u;
constexpr uint16_t kFlagX = 0x0010u;

struct AmigaHal;

struct M68kCpu {
    std::array<uint32_t, 8> d{};
    std::array<uint32_t, 8> a{};
    uint32_t pc = 0;
    uint16_t sr = 0x0000u;
    bool halted = false;
    bool yield_frame = false;
    uint64_t instr_count = 0;

    // 8 MiB flat Amiga address space (0x000000..0x7FFFFF: Hunks at 0x100000..0x2BFFFF, Heap at 0x300000..0x7FFFFF)
    std::vector<uint8_t> ram;
    AmigaHal* hal = nullptr;

    // Recompiled function dispatcher (populated by generated code)
    std::function<void(M68kCpu&, uint32_t)> call_target;

    M68kCpu() : ram(8u * 1024u * 1024u, 0u) {}

    // Flag helpers
    bool flag_c() const { return (sr & kFlagC) != 0; }
    bool flag_v() const { return (sr & kFlagV) != 0; }
    bool flag_z() const { return (sr & kFlagZ) != 0; }
    bool flag_n() const { return (sr & kFlagN) != 0; }
    bool flag_x() const { return (sr & kFlagX) != 0; }

    void set_flags_nz00(uint32_t val, int bits) {
        sr &= static_cast<uint16_t>(~(kFlagN | kFlagZ | kFlagV | kFlagC));
        const uint32_t mask = (bits == 8) ? 0xffu : (bits == 16) ? 0xffffu : 0xffffffffu;
        const uint32_t sign = 1u << (bits - 1);
        const uint32_t v = val & mask;
        if (v == 0) sr |= kFlagZ;
        if (v & sign) sr |= kFlagN;
    }

    bool eval_cc(uint8_t cc) const {
        switch (cc & 0xfu) {
            case 0x0: return true;                                  // T
            case 0x1: return false;                                 // F
            case 0x2: return !flag_c() && !flag_z();                // HI
            case 0x3: return flag_c() || flag_z();                  // LS
            case 0x4: return !flag_c();                             // CC
            case 0x5: return flag_c();                              // CS
            case 0x6: return !flag_z();                             // NE
            case 0x7: return flag_z();                              // EQ
            case 0x8: return !flag_v();                             // VC
            case 0x9: return flag_v();                              // VS
            case 0xa: return !flag_n();                             // PL
            case 0xb: return flag_n();                              // MI
            case 0xc: return flag_n() == flag_v();                  // GE
            case 0xd: return flag_n() != flag_v();                  // LT
            case 0xe: return !flag_z() && (flag_n() == flag_v());   // GT
            case 0xf: return flag_z() || (flag_n() != flag_v());    // LE
            default:  return false;
        }
    }

    // Big-endian memory access with Amiga MMIO routing
    uint8_t  read8(uint32_t addr);
    uint16_t read16(uint32_t addr);
    uint32_t read32(uint32_t addr);
    void write8(uint32_t addr, uint8_t val);
    void write16(uint32_t addr, uint16_t val);
    void write32(uint32_t addr, uint32_t val);

    void push16(uint16_t v) { a[7] -= 2; write16(a[7], v); }
    void push32(uint32_t v) { a[7] -= 4; write32(a[7], v); }
    uint16_t pop16() { uint16_t v = read16(a[7]); a[7] += 2; return v; }
    uint32_t pop32() { uint32_t v = read32(a[7]); a[7] += 4; return v; }

    // Exact arithmetic helpers (with X/N/Z/V/C flags)
    uint32_t add_flags(uint32_t dst, uint32_t src, int bits, bool with_x = false) {
        const uint64_t mask = (bits == 8) ? 0xffull : (bits == 16) ? 0xffffull : 0xffffffffull;
        const uint64_t sign = 1ull << (bits - 1);
        const uint64_t dv = dst & mask;
        const uint64_t sv = src & mask;
        const uint64_t c_in = (with_x && flag_x()) ? 1ull : 0ull;
        const uint64_t sum = dv + sv + c_in;
        const uint64_t r = sum & mask;

        const bool carry = (sum > mask);
        const bool overflow = (((~(dv ^ sv)) & (dv ^ r)) & sign) != 0;
        const bool neg = (r & sign) != 0;

        sr &= static_cast<uint16_t>(~(kFlagX | kFlagN | kFlagV | kFlagC));
        if (!with_x) sr &= static_cast<uint16_t>(~kFlagZ);
        if (carry)    sr |= (kFlagC | kFlagX);
        if (overflow) sr |= kFlagV;
        if (neg)      sr |= kFlagN;
        if (r == 0) {
            if (!with_x) sr |= kFlagZ;
        } else {
            sr &= static_cast<uint16_t>(~kFlagZ);
        }
        return static_cast<uint32_t>(r);
    }

    uint32_t sub_flags(uint32_t dst, uint32_t src, int bits, bool with_x = false, bool is_cmp = false) {
        const uint64_t mask = (bits == 8) ? 0xffull : (bits == 16) ? 0xffffull : 0xffffffffull;
        const uint64_t sign = 1ull << (bits - 1);
        const uint64_t dv = dst & mask;
        const uint64_t sv = src & mask;
        const uint64_t c_in = (with_x && flag_x()) ? 1ull : 0ull;
        const uint64_t diff = dv - sv - c_in;
        const uint64_t r = diff & mask;

        const bool borrow = (dv < sv + c_in);
        const bool overflow = (((dv ^ sv) & (dv ^ r)) & sign) != 0;
        const bool neg = (r & sign) != 0;

        sr &= static_cast<uint16_t>(~(kFlagN | kFlagV | kFlagC));
        if (!is_cmp) sr &= static_cast<uint16_t>(~kFlagX);
        if (!with_x) sr &= static_cast<uint16_t>(~kFlagZ);
        if (borrow) {
            sr |= kFlagC;
            if (!is_cmp) sr |= kFlagX;
        }
        if (overflow) sr |= kFlagV;
        if (neg)      sr |= kFlagN;
        if (r == 0) {
            if (!with_x) sr |= kFlagZ;
        } else {
            sr &= static_cast<uint16_t>(~kFlagZ);
        }
        return static_cast<uint32_t>(r);
    }
};

// Sized register setters (preserving upper bits for .B and .W, matching 68000)
inline void set_d(M68kCpu& cpu, int reg, uint32_t val, int bits) {
    if (bits == 8)       cpu.d[reg] = (cpu.d[reg] & 0xffffff00u) | (val & 0xffu);
    else if (bits == 16) cpu.d[reg] = (cpu.d[reg] & 0xffff0000u) | (val & 0xffffu);
    else                 cpu.d[reg] = val;
}

inline uint32_t get_d(const M68kCpu& cpu, int reg, int bits) {
    if (bits == 8)       return cpu.d[reg] & 0xffu;
    if (bits == 16)      return cpu.d[reg] & 0xffffu;
    return cpu.d[reg];
}

inline int32_t sext(uint32_t v, int bits) {
    if (bits == 8)  return static_cast<int8_t>(v & 0xffu);
    if (bits == 16) return static_cast<int16_t>(v & 0xffffu);
    return static_cast<int32_t>(v);
}

} // namespace wof::runtime
