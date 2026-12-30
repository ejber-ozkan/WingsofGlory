// SPDX-License-Identifier: GPL-3.0-or-later
#include "decoder.hpp"

namespace wof::recomp {

namespace {

bool read_u16(std::span<const uint8_t> code, uint32_t base, uint32_t addr, uint16_t& out) {
    if (addr < base || addr + 2 > base + code.size()) return false;
    const std::size_t off = addr - base;
    out = static_cast<uint16_t>((static_cast<uint16_t>(code[off]) << 8) | code[off + 1]);
    return true;
}

bool read_u32(std::span<const uint8_t> code, uint32_t base, uint32_t addr, uint32_t& out) {
    uint16_t hi = 0, lo = 0;
    if (!read_u16(code, base, addr, hi) || !read_u16(code, base, addr + 2, lo)) return false;
    out = (static_cast<uint32_t>(hi) << 16) | lo;
    return true;
}

bool decode_ea(std::span<const uint8_t> code, uint32_t base, uint32_t& cur,
               uint8_t mode, uint8_t reg, int size_bits, Ea& ea) {
    ea.mode = mode;
    ea.reg = reg;
    ea.valid = true;
    uint16_t w = 0;
    uint32_t l = 0;
    switch (mode) {
        case 0: case 1: case 2: case 3: case 4:
            return true;
        case 5: // d16(An)
            if (!read_u16(code, base, cur, w)) return false;
            ea.disp = static_cast<int16_t>(w);
            cur += 2;
            return true;
        case 6: // d8(An,Xn)
            if (!read_u16(code, base, cur, w)) return false;
            ea.ext_word = w;
            ea.disp = static_cast<int8_t>(w & 0xffu);
            cur += 2;
            return true;
        case 7:
            switch (reg) {
                case 0: // abs.W
                    if (!read_u16(code, base, cur, w)) return false;
                    ea.disp = static_cast<int16_t>(w);
                    cur += 2;
                    return true;
                case 1: // abs.L
                    if (!read_u32(code, base, cur, l)) return false;
                    ea.disp = static_cast<int32_t>(l);
                    cur += 4;
                    return true;
                case 2: // d16(PC)
                    if (!read_u16(code, base, cur, w)) return false;
                    ea.disp = static_cast<int32_t>(cur) + static_cast<int16_t>(w);
                    cur += 2;
                    return true;
                case 3: // d8(PC,Xn)
                    if (!read_u16(code, base, cur, w)) return false;
                    ea.ext_word = w;
                    ea.disp = static_cast<int32_t>(cur) + static_cast<int8_t>(w & 0xffu);
                    cur += 2;
                    return true;
                case 4: // #imm
                    if (size_bits == 32) {
                        if (!read_u32(code, base, cur, l)) return false;
                        ea.disp = static_cast<int32_t>(l);
                        cur += 4;
                    } else {
                        if (!read_u16(code, base, cur, w)) return false;
                        ea.disp = (size_bits == 8) ? static_cast<int32_t>(w & 0xffu)
                                                   : static_cast<int32_t>(static_cast<int16_t>(w));
                        cur += 2;
                    }
                    return true;
                default:
                    ea.valid = false;
                    return false;
            }
        default:
            ea.valid = false;
            return false;
    }
}

int decode_std_size(uint8_t s) {
    if (s == 0) return 8;
    if (s == 1) return 16;
    if (s == 2) return 32;
    return 0;
}

} // namespace

DecodedInsn decode_m68k(std::span<const uint8_t> code, uint32_t base_addr, uint32_t pc) {
    DecodedInsn ins;
    ins.pc = pc;
    uint16_t op = 0;
    if (!read_u16(code, base_addr, pc, op)) return ins;
    ins.opcode = op;
    uint32_t cur = pc + 2;

    const uint8_t hi4 = static_cast<uint8_t>(op >> 12);
    const uint8_t ea_mode = static_cast<uint8_t>((op >> 3) & 7u);
    const uint8_t ea_reg  = static_cast<uint8_t>(op & 7u);
    const uint8_t rx      = static_cast<uint8_t>((op >> 9) & 7u);

    auto finish = [&]() -> DecodedInsn {
        ins.length = cur - pc;
        return ins;
    };

    switch (hi4) {
        case 0x0: { // Bit ops / Immediate ALU
            if ((op & 0x0100u) != 0) {
                // Dynamic bit op: BTST/BCHG/BCLR/BSET Dn, <ea> (or MOVEP if ea_mode==1)
                if (ea_mode == 1) break; // MOVEP rare
                const uint8_t btype = static_cast<uint8_t>((op >> 6) & 3u);
                ins.kind = (btype == 0) ? OpKind::Btst : (btype == 1) ? OpKind::Bchg
                         : (btype == 2) ? OpKind::Bclr : OpKind::Bset;
                ins.reg_a = rx;
                ins.reg_count = true;
                ins.size_bits = (ea_mode == 0) ? 32 : 8;
                if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, ins.size_bits, ins.dst)) ins.kind = OpKind::Unknown;
                return finish();
            }
            if ((op & 0x0f00u) == 0x0800u) {
                // Static bit op: BTST/BCHG/BCLR/BSET #imm, <ea>
                uint16_t bitnum = 0;
                if (!read_u16(code, base_addr, cur, bitnum)) break;
                cur += 2;
                const uint8_t btype = static_cast<uint8_t>((op >> 6) & 3u);
                ins.kind = (btype == 0) ? OpKind::Btst : (btype == 1) ? OpKind::Bchg
                         : (btype == 2) ? OpKind::Bclr : OpKind::Bset;
                ins.imm = bitnum & 0xffu;
                ins.reg_count = false;
                ins.size_bits = (ea_mode == 0) ? 32 : 8;
                if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, ins.size_bits, ins.dst)) ins.kind = OpKind::Unknown;
                return finish();
            }
            // Immediate ALU: ORI(0), ANDI(2), SUBI(4), ADDI(6), EORI(A), CMPI(C)
            const uint8_t sub = static_cast<uint8_t>((op >> 8) & 0xfu);
            const int sz = decode_std_size(static_cast<uint8_t>((op >> 6) & 3u));
            if (sz == 0) break;
            if (op == 0x003cu || op == 0x023cu || op == 0x0a3cu) {
                uint16_t w = 0;
                if (!read_u16(code, base_addr, cur, w)) break;
                cur += 2;
                ins.imm = w & 0xffu;
                ins.size_bits = 8;
                ins.kind = (sub == 0) ? OpKind::OrICcr : (sub == 2) ? OpKind::AndICcr : OpKind::EorICcr;
                return finish();
            }
            uint32_t imm = 0;
            if (sz == 32) {
                if (!read_u32(code, base_addr, cur, imm)) break;
                cur += 4;
            } else {
                uint16_t w = 0;
                if (!read_u16(code, base_addr, cur, w)) break;
                imm = (sz == 8) ? (w & 0xffu) : w;
                cur += 2;
            }
            ins.imm = static_cast<int32_t>(imm);
            ins.size_bits = sz;
            if      (sub == 0x0) ins.kind = OpKind::OrI;
            else if (sub == 0x2) ins.kind = OpKind::AndI;
            else if (sub == 0x4) ins.kind = OpKind::SubI;
            else if (sub == 0x6) ins.kind = OpKind::AddI;
            else if (sub == 0xa) ins.kind = OpKind::EorI;
            else if (sub == 0xc) ins.kind = OpKind::CmpI;
            else break;
            if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, sz, ins.dst)) ins.kind = OpKind::Unknown;
            return finish();
        }

        case 0x1: case 0x2: case 0x3: { // MOVE / MOVEA
            const int sz = (hi4 == 1) ? 8 : (hi4 == 3) ? 16 : 32;
            const uint8_t dst_mode = static_cast<uint8_t>((op >> 6) & 7u);
            const uint8_t dst_reg  = rx;
            ins.size_bits = sz;
            ins.kind = (dst_mode == 1) ? OpKind::MoveA : OpKind::Move;
            if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, sz, ins.src) ||
                !decode_ea(code, base_addr, cur, dst_mode, dst_reg, sz, ins.dst)) {
                ins.kind = OpKind::Unknown;
            }
            return finish();
        }

        case 0x4: { // Misc
            if (op == 0x4e71u) { ins.kind = OpKind::Nop; return finish(); }
            if (op == 0x4e73u) { ins.kind = OpKind::Rte; ins.ends_block = true; return finish(); }
            if (op == 0x4e75u) { ins.kind = OpKind::Rts; ins.ends_block = true; return finish(); }
            if (op == 0x4e77u) { ins.kind = OpKind::Rtr; ins.ends_block = true; return finish(); }
            if ((op & 0xfff8u) == 0x4e50u) { // LINK An, #d16
                uint16_t d = 0;
                if (!read_u16(code, base_addr, cur, d)) break;
                cur += 2;
                ins.kind = OpKind::Link;
                ins.reg_a = ea_reg;
                ins.imm = static_cast<int16_t>(d);
                return finish();
            }
            if ((op & 0xfff8u) == 0x4e58u) { // UNLK An
                ins.kind = OpKind::Unlk;
                ins.reg_a = ea_reg;
                return finish();
            }
            if ((op & 0xfff8u) == 0x4840u) { // SWAP Dn
                ins.kind = OpKind::Swap;
                ins.reg_a = ea_reg;
                return finish();
            }
            if ((op & 0xffb8u) == 0x4880u && ea_mode == 0) { // EXT.W / EXT.L
                ins.kind = OpKind::Ext;
                ins.reg_a = ea_reg;
                ins.size_bits = (op & 0x0040u) ? 32 : 16;
                return finish();
            }
            if ((op & 0xfff0u) == 0x4e40u) { // TRAP #v
                ins.kind = OpKind::Trap;
                ins.imm = op & 0xfu;
                return finish();
            }
            if ((op & 0xffc0u) == 0x4ec0u || (op & 0xffc0u) == 0x4e80u) { // JMP / JSR
                const bool is_jmp = (op & 0x0040u) != 0;
                ins.kind = is_jmp ? OpKind::Jmp : OpKind::Jsr;
                ins.ends_block = is_jmp;
                if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, 32, ins.dst)) {
                    ins.kind = OpKind::Unknown;
                    break;
                }
                if (ins.dst.mode == 7 && (ins.dst.reg == 0 || ins.dst.reg == 1 || ins.dst.reg == 2)) {
                    const uint32_t tgt = static_cast<uint32_t>(ins.dst.disp);
                    if (is_jmp) ins.branch_target = tgt;
                    else        ins.call_target = tgt;
                }
                return finish();
            }
            if ((op & 0xf1c0u) == 0x41c0u) { // LEA <ea>, An
                ins.kind = OpKind::Lea;
                ins.reg_a = rx;
                if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, 32, ins.src)) ins.kind = OpKind::Unknown;
                return finish();
            }
            if ((op & 0xffc0u) == 0x4840u && ea_mode != 0) { // PEA <ea>
                ins.kind = OpKind::Pea;
                if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, 32, ins.src)) ins.kind = OpKind::Unknown;
                return finish();
            }
            if ((op & 0xfb80u) == 0x4880u && ea_mode >= 2) { // MOVEM
                uint16_t mask = 0;
                if (!read_u16(code, base_addr, cur, mask)) break;
                cur += 2;
                ins.kind = OpKind::MoveM;
                ins.mask = mask;
                ins.dir_left = (op & 0x0400u) != 0; // true = mem->reg, false = reg->mem
                ins.size_bits = (op & 0x0040u) ? 32 : 16;
                if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, ins.size_bits, ins.dst)) ins.kind = OpKind::Unknown;
                return finish();
            }
            if ((op & 0xff00u) == 0x4200u || (op & 0xff00u) == 0x4400u ||
                (op & 0xff00u) == 0x4600u || (op & 0xff00u) == 0x4000u ||
                (op & 0xff00u) == 0x4a00u) {
                const uint8_t sub = static_cast<uint8_t>((op >> 8) & 0xfu);
                const uint8_t szc = static_cast<uint8_t>((op >> 6) & 3u);
                if (szc == 3) {
                    if (sub == 0x0) { ins.kind = OpKind::MoveFromSr; ins.size_bits = 16; }
                    else if (sub == 0x4) { ins.kind = OpKind::MoveToCcr; ins.size_bits = 16; }
                    else if (sub == 0x6) { ins.kind = OpKind::MoveToSr; ins.size_bits = 16; }
                    else if (sub == 0xa) { ins.kind = OpKind::Tas; ins.size_bits = 8; }
                    else break;
                    if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, ins.size_bits, ins.dst)) ins.kind = OpKind::Unknown;
                    return finish();
                }
                ins.size_bits = decode_std_size(szc);
                ins.kind = (sub == 0x0) ? OpKind::NegX : (sub == 0x2) ? OpKind::Clr
                         : (sub == 0x4) ? OpKind::Neg  : (sub == 0x6) ? OpKind::Not : OpKind::Tst;
                if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, ins.size_bits, ins.dst)) ins.kind = OpKind::Unknown;
                return finish();
            }
            if ((op & 0xf1c0u) == 0x4180u) { // CHK <ea>, Dn
                ins.kind = OpKind::Chk;
                ins.reg_a = rx;
                ins.size_bits = 16;
                if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, 16, ins.src)) ins.kind = OpKind::Unknown;
                return finish();
            }
            break;
        }

        case 0x5: { // ADDQ / SUBQ / Scc / DBcc
            const uint8_t szc = static_cast<uint8_t>((op >> 6) & 3u);
            if (szc == 3) {
                ins.cc = static_cast<uint8_t>((op >> 8) & 0xfu);
                if (ea_mode == 1) { // DBcc Dn, d16
                    uint16_t d = 0;
                    if (!read_u16(code, base_addr, cur, d)) break;
                    ins.kind = OpKind::DBcc;
                    ins.reg_a = ea_reg;
                    ins.branch_target = cur + static_cast<int16_t>(d);
                    cur += 2;
                    return finish();
                }
                ins.kind = OpKind::Scc;
                ins.size_bits = 8;
                if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, 8, ins.dst)) ins.kind = OpKind::Unknown;
                return finish();
            }
            ins.kind = (op & 0x0100u) ? OpKind::SubQ : OpKind::AddQ;
            ins.imm = (rx == 0) ? 8 : rx;
            ins.size_bits = decode_std_size(szc);
            if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, ins.size_bits, ins.dst)) ins.kind = OpKind::Unknown;
            return finish();
        }

        case 0x6: { // BRA / BSR / Bcc
            const uint8_t cc = static_cast<uint8_t>((op >> 8) & 0xfu);
            int32_t disp = static_cast<int8_t>(op & 0xffu);
            const uint32_t disp_base = cur;
            if (disp == 0) {
                uint16_t w = 0;
                if (!read_u16(code, base_addr, cur, w)) break;
                disp = static_cast<int16_t>(w);
                cur += 2;
            }
            const uint32_t target = static_cast<uint32_t>(static_cast<int32_t>(disp_base) + disp);
            ins.cc = cc;
            if (cc == 0) {
                ins.kind = OpKind::Bra;
                ins.branch_target = target;
                ins.ends_block = true;
            } else if (cc == 1) {
                ins.kind = OpKind::Bsr;
                ins.call_target = target;
            } else {
                ins.kind = OpKind::Bcc;
                ins.branch_target = target;
            }
            return finish();
        }

        case 0x7: { // MOVEQ
            if ((op & 0x0100u) == 0) {
                ins.kind = OpKind::MoveQ;
                ins.reg_a = rx;
                ins.imm = static_cast<int8_t>(op & 0xffu);
                ins.size_bits = 32;
                return finish();
            }
            break;
        }

        case 0x8: case 0xc: { // OR/DIVU/DIVS (8) and AND/MULU/MULS/EXG (C)
            const bool is_and = (hi4 == 0xc);
            const uint8_t opmode = static_cast<uint8_t>((op >> 6) & 7u);
            if (opmode == 3 || opmode == 7) {
                ins.kind = is_and ? ((opmode == 3) ? OpKind::MulU : OpKind::MulS)
                                  : ((opmode == 3) ? OpKind::DivU : OpKind::DivS);
                ins.reg_a = rx;
                ins.size_bits = 16;
                if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, 16, ins.src)) ins.kind = OpKind::Unknown;
                return finish();
            }
            if (is_and && (op & 0x0130u) == 0x0100u && (opmode == 5 || opmode == 6)) {
                const uint8_t exg_mode = static_cast<uint8_t>((op >> 3) & 0x1fu);
                if (exg_mode == 0x08 || exg_mode == 0x09 || exg_mode == 0x11) {
                    ins.kind = OpKind::Exg;
                    ins.reg_a = rx;
                    ins.reg_b = ea_reg;
                    ins.imm = exg_mode;
                    return finish();
                }
            }
            const int sz = decode_std_size(opmode & 3u);
            if (sz == 0) break;
            ins.kind = is_and ? OpKind::And : OpKind::Or;
            ins.reg_a = rx;
            ins.dir_left = (opmode >= 4); // true: Dn op <ea> -> <ea>; false: <ea> op Dn -> Dn
            ins.size_bits = sz;
            if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, sz, ins.src)) ins.kind = OpKind::Unknown;
            return finish();
        }

        case 0x9: case 0xd: { // SUB/SUBA/SUBX (9) and ADD/ADDA/ADDX (D)
            const bool is_add = (hi4 == 0xd);
            const uint8_t opmode = static_cast<uint8_t>((op >> 6) & 7u);
            if (opmode == 3 || opmode == 7) {
                ins.kind = is_add ? OpKind::AddA : OpKind::SubA;
                ins.reg_a = rx;
                ins.size_bits = (opmode == 3) ? 16 : 32;
                if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, ins.size_bits, ins.src)) ins.kind = OpKind::Unknown;
                return finish();
            }
            if ((op & 0x0130u) == 0x0100u && (opmode & 3u) < 3) {
                ins.kind = is_add ? OpKind::AddX : OpKind::SubX;
                ins.reg_a = rx;
                ins.reg_b = ea_reg;
                ins.dir_left = (op & 0x0008u) != 0; // true = -(An), false = Dn
                ins.size_bits = decode_std_size(opmode & 3u);
                return finish();
            }
            ins.kind = is_add ? OpKind::Add : OpKind::Sub;
            ins.reg_a = rx;
            ins.dir_left = (opmode >= 4);
            ins.size_bits = decode_std_size(opmode & 3u);
            if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, ins.size_bits, ins.src)) ins.kind = OpKind::Unknown;
            return finish();
        }

        case 0xb: { // CMP / CMPA / CMPM / EOR
            const uint8_t opmode = static_cast<uint8_t>((op >> 6) & 7u);
            if (opmode == 3 || opmode == 7) {
                ins.kind = OpKind::CmpA;
                ins.reg_a = rx;
                ins.size_bits = (opmode == 3) ? 16 : 32;
                if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, ins.size_bits, ins.src)) ins.kind = OpKind::Unknown;
                return finish();
            }
            if (opmode < 3) {
                ins.kind = OpKind::Cmp;
                ins.reg_a = rx;
                ins.size_bits = decode_std_size(opmode);
                if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, ins.size_bits, ins.src)) ins.kind = OpKind::Unknown;
                return finish();
            }
            if (ea_mode == 1) {
                ins.kind = OpKind::CmpM;
                ins.reg_a = rx;
                ins.reg_b = ea_reg;
                ins.size_bits = decode_std_size(opmode & 3u);
                return finish();
            }
            ins.kind = OpKind::Eor;
            ins.reg_a = rx;
            ins.size_bits = decode_std_size(opmode & 3u);
            if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, ins.size_bits, ins.dst)) ins.kind = OpKind::Unknown;
            return finish();
        }

        case 0xe: { // Shifts & Rotates
            const uint8_t szc = static_cast<uint8_t>((op >> 6) & 3u);
            ins.dir_left = (op & 0x0100u) != 0;
            if (szc == 3) {
                ins.kind = OpKind::ShiftMem;
                ins.shift_type = static_cast<uint8_t>((op >> 9) & 3u);
                ins.size_bits = 16;
                if (!decode_ea(code, base_addr, cur, ea_mode, ea_reg, 16, ins.dst)) ins.kind = OpKind::Unknown;
                return finish();
            }
            ins.kind = OpKind::ShiftReg;
            ins.size_bits = decode_std_size(szc);
            ins.shift_type = static_cast<uint8_t>((op >> 3) & 3u);
            ins.reg_count = (op & 0x0020u) != 0;
            ins.reg_a = ea_reg;
            ins.imm = ins.reg_count ? rx : ((rx == 0) ? 8 : rx);
            return finish();
        }

        default:
            break;
    }

    return finish();
}

} // namespace wof::recomp
