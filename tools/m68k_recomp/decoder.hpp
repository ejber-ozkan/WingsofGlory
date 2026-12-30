// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace wof::recomp {

enum class OpKind {
    Unknown,
    Move, MoveA, MoveQ, MoveM, MoveFromSr, MoveToCcr, MoveToSr,
    Lea, Pea, Exg, Swap, Ext, Clr, Tst, Neg, NegX, Not, Tas,
    Add, AddA, AddI, AddQ, AddX,
    Sub, SubA, SubI, SubQ, SubX,
    Cmp, CmpA, CmpI, CmpM,
    MulS, MulU, DivS, DivU,
    And, AndI, AndICcr, Or, OrI, OrICcr, Eor, EorI, EorICcr,
    Btst, Bchg, Bclr, Bset,
    ShiftReg, ShiftMem,
    Bra, Bsr, Bcc, DBcc, Scc,
    Jmp, Jsr, Rts, Rtr, Rte, Link, Unlk, Nop, Trap, Chk,
};

struct Ea {
    uint8_t mode = 0; // 0..7
    uint8_t reg  = 0; // 0..7
    int32_t disp = 0; // d16, abs.W/L, or #imm
    uint16_t ext_word = 0; // brief extension word for mode 6 / PC-indexed
    bool valid = false;
};

struct DecodedInsn {
    uint32_t pc = 0;
    uint32_t length = 2; // bytes
    uint16_t opcode = 0;
    OpKind kind = OpKind::Unknown;
    int size_bits = 0; // 8, 16, 32
    uint8_t cc = 0;
    uint8_t reg_a = 0; // primary reg (dst or src depending on op)
    uint8_t reg_b = 0; // secondary reg
    uint16_t mask = 0; // MOVEM register mask
    int32_t imm = 0;   // MOVEQ/ADDQ/SUBQ/LINK/Bcc target/shift count
    uint8_t shift_type = 0; // 0=AS, 1=LS, 2=ROX, 3=RO
    bool dir_left = false;  // shifts: true=left, false=right; MOVEM/ALU: direction
    bool reg_count = false; // shifts: count in Dn vs imm
    Ea src;
    Ea dst;

    bool ends_block = false;
    std::optional<uint32_t> branch_target;
    std::optional<uint32_t> call_target;
};

// Decode one MC68000 instruction at `pc` given `code` mapped at `base_addr`.
DecodedInsn decode_m68k(std::span<const uint8_t> code, uint32_t base_addr, uint32_t pc);

} // namespace wof::recomp
