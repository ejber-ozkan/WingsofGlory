// SPDX-License-Identifier: GPL-3.0-or-later
#include "lifter.hpp"
#include "decoder.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <vector>

namespace wof::recomp {

namespace {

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

std::string hex32(uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08Xu", v);
    return buf;
}

std::string emit_ea_addr(const Ea& ea, int size_bits) {
    const int step = (size_bits == 8 && ea.reg == 7) ? 2 : (size_bits / 8);
    switch (ea.mode) {
        case 2: return "cpu.a[" + std::to_string(ea.reg) + "]";
        case 3: return "([&]{ uint32_t _a = cpu.a[" + std::to_string(ea.reg) + "]; cpu.a[" + std::to_string(ea.reg) + "] += " + std::to_string(step) + "; return _a; }())";
        case 4: return "(cpu.a[" + std::to_string(ea.reg) + "] -= " + std::to_string(step) + ")";
        case 5: return "(cpu.a[" + std::to_string(ea.reg) + "] + " + std::to_string(ea.disp) + ")";
        case 6: {
            const int xreg = (ea.ext_word >> 12) & 7;
            const bool is_a = (ea.ext_word & 0x8000u) != 0;
            const bool is_l = (ea.ext_word & 0x0800u) != 0;
            const std::string xr = (is_a ? "cpu.a[" : "cpu.d[") + std::to_string(xreg) + "]";
            const std::string xv = is_l ? ("static_cast<int32_t>(" + xr + ")")
                                        : ("static_cast<int32_t>(static_cast<int16_t>(" + xr + "))");
            return "(cpu.a[" + std::to_string(ea.reg) + "] + " + xv + " + " + std::to_string(ea.disp) + ")";
        }
        case 7:
            if (ea.reg == 0 || ea.reg == 1 || ea.reg == 2) return hex32(static_cast<uint32_t>(ea.disp));
            if (ea.reg == 3) {
                const int xreg = (ea.ext_word >> 12) & 7;
                const bool is_a = (ea.ext_word & 0x8000u) != 0;
                const bool is_l = (ea.ext_word & 0x0800u) != 0;
                const std::string xr = (is_a ? "cpu.a[" : "cpu.d[") + std::to_string(xreg) + "]";
                const std::string xv = is_l ? ("static_cast<int32_t>(" + xr + ")")
                                            : ("static_cast<int32_t>(static_cast<int16_t>(" + xr + "))");
                return "(" + hex32(static_cast<uint32_t>(ea.disp)) + " + " + xv + ")";
            }
            return "0u";
        default:
            return "0u";
    }
}

std::string mem_read_fn(int bits) {
    return (bits == 8) ? "cpu.read8" : (bits == 16) ? "cpu.read16" : "cpu.read32";
}

std::string mem_write_fn(int bits) {
    return (bits == 8) ? "cpu.write8" : (bits == 16) ? "cpu.write16" : "cpu.write32";
}

std::string emit_ea_read(const Ea& ea, int bits) {
    if (ea.mode == 0) return "get_d(cpu, " + std::to_string(ea.reg) + ", " + std::to_string(bits) + ")";
    if (ea.mode == 1) return (bits == 16) ? ("(cpu.a[" + std::to_string(ea.reg) + "] & 0xffffu)")
                                          : ("cpu.a[" + std::to_string(ea.reg) + "]");
    if (ea.mode == 7 && ea.reg == 4) return hex32(static_cast<uint32_t>(ea.disp));
    return mem_read_fn(bits) + "(" + emit_ea_addr(ea, bits) + ")";
}

void emit_ea_write(std::ostream& out, const Ea& ea, int bits, const std::string& expr) {
    if (ea.mode == 0) {
        out << "        set_d(cpu, " << static_cast<int>(ea.reg) << ", " << expr << ", " << bits << ");\n";
    } else if (ea.mode == 1) {
        if (bits == 16) out << "        cpu.a[" << static_cast<int>(ea.reg) << "] = static_cast<uint32_t>(sext(" << expr << ", 16));\n";
        else            out << "        cpu.a[" << static_cast<int>(ea.reg) << "] = " << expr << ";\n";
    } else {
        out << "        " << mem_write_fn(bits) << "(" << emit_ea_addr(ea, bits) << ", static_cast<uint" << bits << "_t>(" << expr << "));\n";
    }
}

void emit_insn(std::ostream& out, const DecodedInsn& ins, const std::set<uint32_t>& block_pcs) {
    out << "    case " << hex32(ins.pc) << ": { // op=0x" << std::hex << ins.opcode << std::dec << "\n";
    out << "        ++cpu.instr_count;\n";

    const int bits = ins.size_bits;
    switch (ins.kind) {
        case OpKind::Nop:
            break;

        case OpKind::Move:
            out << "        uint32_t _v = " << emit_ea_read(ins.src, bits) << ";\n";
            emit_ea_write(out, ins.dst, bits, "_v");
            out << "        cpu.set_flags_nz00(_v, " << bits << ");\n";
            break;

        case OpKind::MoveA:
            out << "        cpu.a[" << static_cast<int>(ins.dst.reg) << "] = static_cast<uint32_t>(sext("
                << emit_ea_read(ins.src, bits) << ", " << bits << "));\n";
            break;

        case OpKind::MoveQ:
            out << "        cpu.d[" << static_cast<int>(ins.reg_a) << "] = static_cast<uint32_t>(" << ins.imm << ");\n";
            out << "        cpu.set_flags_nz00(cpu.d[" << static_cast<int>(ins.reg_a) << "], 32);\n";
            break;

        case OpKind::Lea:
            out << "        cpu.a[" << static_cast<int>(ins.reg_a) << "] = " << emit_ea_addr(ins.src, 32) << ";\n";
            break;

        case OpKind::Pea:
            out << "        cpu.push32(" << emit_ea_addr(ins.src, 32) << ");\n";
            break;

        case OpKind::Link:
            out << "        cpu.push32(cpu.a[" << static_cast<int>(ins.reg_a) << "]);\n";
            out << "        cpu.a[" << static_cast<int>(ins.reg_a) << "] = cpu.a[7];\n";
            out << "        cpu.a[7] = static_cast<uint32_t>(static_cast<int32_t>(cpu.a[7]) + " << ins.imm << ");\n";
            break;

        case OpKind::Unlk:
            out << "        cpu.a[7] = cpu.a[" << static_cast<int>(ins.reg_a) << "];\n";
            out << "        cpu.a[" << static_cast<int>(ins.reg_a) << "] = cpu.pop32();\n";
            break;

        case OpKind::Swap:
            out << "        cpu.d[" << static_cast<int>(ins.reg_a) << "] = (cpu.d[" << static_cast<int>(ins.reg_a)
                << "] >> 16) | (cpu.d[" << static_cast<int>(ins.reg_a) << "] << 16);\n";
            out << "        cpu.set_flags_nz00(cpu.d[" << static_cast<int>(ins.reg_a) << "], 32);\n";
            break;

        case OpKind::Ext:
            if (bits == 16) {
                out << "        set_d(cpu, " << static_cast<int>(ins.reg_a) << ", static_cast<uint32_t>(sext(cpu.d["
                    << static_cast<int>(ins.reg_a) << "], 8)), 16);\n";
            } else {
                out << "        cpu.d[" << static_cast<int>(ins.reg_a) << "] = static_cast<uint32_t>(sext(cpu.d["
                    << static_cast<int>(ins.reg_a) << "], 16));\n";
            }
            out << "        cpu.set_flags_nz00(cpu.d[" << static_cast<int>(ins.reg_a) << "], " << bits << ");\n";
            break;

        case OpKind::Clr:
            emit_ea_write(out, ins.dst, bits, "0u");
            out << "        cpu.set_flags_nz00(0u, " << bits << ");\n";
            break;

        case OpKind::Tst:
            out << "        cpu.set_flags_nz00(" << emit_ea_read(ins.dst, bits) << ", " << bits << ");\n";
            break;

        case OpKind::Not:
            if (ins.dst.mode <= 1) {
                out << "        uint32_t _v = ~" << emit_ea_read(ins.dst, bits) << ";\n";
                emit_ea_write(out, ins.dst, bits, "_v");
            } else {
                out << "        uint32_t _a = " << emit_ea_addr(ins.dst, bits) << ";\n";
                out << "        uint32_t _v = ~" << mem_read_fn(bits) << "(_a);\n";
                out << "        " << mem_write_fn(bits) << "(_a, static_cast<uint" << bits << "_t>(_v));\n";
            }
            out << "        cpu.set_flags_nz00(_v, " << bits << ");\n";
            break;

        case OpKind::Neg:
        case OpKind::NegX: {
            const char* wx = (ins.kind == OpKind::NegX) ? "true" : "false";
            if (ins.dst.mode <= 1) {
                out << "        uint32_t _v = cpu.sub_flags(0u, " << emit_ea_read(ins.dst, bits) << ", " << bits << ", " << wx << ");\n";
                emit_ea_write(out, ins.dst, bits, "_v");
            } else {
                out << "        uint32_t _a = " << emit_ea_addr(ins.dst, bits) << ";\n";
                out << "        uint32_t _v = cpu.sub_flags(0u, " << mem_read_fn(bits) << "(_a), " << bits << ", " << wx << ");\n";
                out << "        " << mem_write_fn(bits) << "(_a, static_cast<uint" << bits << "_t>(_v));\n";
            }
            break;
        }

        case OpKind::AddQ:
        case OpKind::SubQ: {
            const bool is_add = (ins.kind == OpKind::AddQ);
            if (ins.dst.mode == 1) {
                out << "        cpu.a[" << static_cast<int>(ins.dst.reg) << "] " << (is_add ? "+= " : "-= ") << ins.imm << "u;\n";
            } else if (ins.dst.mode == 0) {
                out << "        uint32_t _v = cpu." << (is_add ? "add_flags" : "sub_flags")
                    << "(get_d(cpu, " << static_cast<int>(ins.dst.reg) << ", " << bits << "), " << ins.imm << "u, " << bits << ");\n";
                out << "        set_d(cpu, " << static_cast<int>(ins.dst.reg) << ", _v, " << bits << ");\n";
            } else {
                out << "        uint32_t _a = " << emit_ea_addr(ins.dst, bits) << ";\n";
                out << "        uint32_t _v = cpu." << (is_add ? "add_flags" : "sub_flags")
                    << "(" << mem_read_fn(bits) << "(_a), " << ins.imm << "u, " << bits << ");\n";
                out << "        " << mem_write_fn(bits) << "(_a, static_cast<uint" << bits << "_t>(_v));\n";
            }
            break;
        }

        case OpKind::AddA:
        case OpKind::SubA:
            out << "        cpu.a[" << static_cast<int>(ins.reg_a) << "] "
                << (ins.kind == OpKind::AddA ? "+= " : "-= ")
                << "static_cast<uint32_t>(sext(" << emit_ea_read(ins.src, bits) << ", " << bits << "));\n";
            break;

        case OpKind::Add:
        case OpKind::Sub: {
            const char* fn = (ins.kind == OpKind::Add) ? "add_flags" : "sub_flags";
            if (!ins.dir_left) {
                out << "        uint32_t _s = " << emit_ea_read(ins.src, bits) << ";\n";
                out << "        uint32_t _v = cpu." << fn << "(get_d(cpu, " << static_cast<int>(ins.reg_a) << ", " << bits << "), _s, " << bits << ");\n";
                out << "        set_d(cpu, " << static_cast<int>(ins.reg_a) << ", _v, " << bits << ");\n";
            } else {
                out << "        uint32_t _a = " << emit_ea_addr(ins.src, bits) << ";\n";
                out << "        uint32_t _v = cpu." << fn << "(" << mem_read_fn(bits) << "(_a), get_d(cpu, " << static_cast<int>(ins.reg_a) << ", " << bits << "), " << bits << ");\n";
                out << "        " << mem_write_fn(bits) << "(_a, static_cast<uint" << bits << "_t>(_v));\n";
            }
            break;
        }

        case OpKind::AddI:
        case OpKind::SubI:
        case OpKind::CmpI: {
            const bool is_cmp = (ins.kind == OpKind::CmpI);
            const char* fn = (ins.kind == OpKind::AddI) ? "add_flags" : "sub_flags";
            if (ins.dst.mode <= 1) {
                out << "        uint32_t _v = cpu." << fn << "(" << emit_ea_read(ins.dst, bits) << ", "
                    << hex32(static_cast<uint32_t>(ins.imm)) << ", " << bits << (is_cmp ? ", false, true" : "") << ");\n";
                if (!is_cmp) emit_ea_write(out, ins.dst, bits, "_v");
                else out << "        (void)_v;\n";
            } else {
                out << "        uint32_t _a = " << emit_ea_addr(ins.dst, bits) << ";\n";
                out << "        uint32_t _v = cpu." << fn << "(" << mem_read_fn(bits) << "(_a), "
                    << hex32(static_cast<uint32_t>(ins.imm)) << ", " << bits << (is_cmp ? ", false, true" : "") << ");\n";
                if (!is_cmp) out << "        " << mem_write_fn(bits) << "(_a, static_cast<uint" << bits << "_t>(_v));\n";
                else out << "        (void)_v;\n";
            }
            break;
        }

        case OpKind::Cmp:
            out << "        (void)cpu.sub_flags(get_d(cpu, " << static_cast<int>(ins.reg_a) << ", " << bits << "), "
                << emit_ea_read(ins.src, bits) << ", " << bits << ", false, true);\n";
            break;

        case OpKind::CmpA:
            out << "        (void)cpu.sub_flags(cpu.a[" << static_cast<int>(ins.reg_a) << "], static_cast<uint32_t>(sext("
                << emit_ea_read(ins.src, bits) << ", " << bits << ")), 32, false, true);\n";
            break;

        case OpKind::And:
        case OpKind::Or: {
            const char* opstr = (ins.kind == OpKind::And) ? "&" : "|";
            if (!ins.dir_left) {
                out << "        uint32_t _v = get_d(cpu, " << static_cast<int>(ins.reg_a) << ", " << bits << ") " << opstr << " " << emit_ea_read(ins.src, bits) << ";\n";
                out << "        set_d(cpu, " << static_cast<int>(ins.reg_a) << ", _v, " << bits << ");\n";
            } else {
                out << "        uint32_t _a = " << emit_ea_addr(ins.src, bits) << ";\n";
                out << "        uint32_t _v = " << mem_read_fn(bits) << "(_a) " << opstr << " get_d(cpu, " << static_cast<int>(ins.reg_a) << ", " << bits << ");\n";
                out << "        " << mem_write_fn(bits) << "(_a, static_cast<uint" << bits << "_t>(_v));\n";
            }
            out << "        cpu.set_flags_nz00(_v, " << bits << ");\n";
            break;
        }

        case OpKind::AndI:
        case OpKind::OrI:
        case OpKind::EorI: {
            const char* opstr = (ins.kind == OpKind::AndI) ? "&" : (ins.kind == OpKind::OrI) ? "|" : "^";
            if (ins.dst.mode <= 1) {
                out << "        uint32_t _v = " << emit_ea_read(ins.dst, bits) << " " << opstr << " " << hex32(static_cast<uint32_t>(ins.imm)) << ";\n";
                emit_ea_write(out, ins.dst, bits, "_v");
            } else {
                out << "        uint32_t _a = " << emit_ea_addr(ins.dst, bits) << ";\n";
                out << "        uint32_t _v = " << mem_read_fn(bits) << "(_a) " << opstr << " " << hex32(static_cast<uint32_t>(ins.imm)) << ";\n";
                out << "        " << mem_write_fn(bits) << "(_a, static_cast<uint" << bits << "_t>(_v));\n";
            }
            out << "        cpu.set_flags_nz00(_v, " << bits << ");\n";
            break;
        }

        case OpKind::Eor:
            if (ins.dst.mode <= 1) {
                out << "        uint32_t _v = " << emit_ea_read(ins.dst, bits) << " ^ get_d(cpu, " << static_cast<int>(ins.reg_a) << ", " << bits << ");\n";
                emit_ea_write(out, ins.dst, bits, "_v");
            } else {
                out << "        uint32_t _a = " << emit_ea_addr(ins.dst, bits) << ";\n";
                out << "        uint32_t _v = " << mem_read_fn(bits) << "(_a) ^ get_d(cpu, " << static_cast<int>(ins.reg_a) << ", " << bits << ");\n";
                out << "        " << mem_write_fn(bits) << "(_a, static_cast<uint" << bits << "_t>(_v));\n";
            }
            out << "        cpu.set_flags_nz00(_v, " << bits << ");\n";
            break;

        case OpKind::MulS:
            out << "        int32_t _v = static_cast<int16_t>(cpu.d[" << static_cast<int>(ins.reg_a) << "]) * static_cast<int16_t>(" << emit_ea_read(ins.src, 16) << ");\n";
            out << "        cpu.d[" << static_cast<int>(ins.reg_a) << "] = static_cast<uint32_t>(_v);\n";
            out << "        cpu.set_flags_nz00(cpu.d[" << static_cast<int>(ins.reg_a) << "], 32);\n";
            break;

        case OpKind::MulU:
            out << "        uint32_t _v = (cpu.d[" << static_cast<int>(ins.reg_a) << "] & 0xffffu) * (" << emit_ea_read(ins.src, 16) << " & 0xffffu);\n";
            out << "        cpu.d[" << static_cast<int>(ins.reg_a) << "] = _v;\n";
            out << "        cpu.set_flags_nz00(_v, 32);\n";
            break;

        case OpKind::DivS:
            out << "        int16_t _s = static_cast<int16_t>(" << emit_ea_read(ins.src, 16) << ");\n";
            out << "        if (_s != 0) {\n";
            out << "            int32_t _d = static_cast<int32_t>(cpu.d[" << static_cast<int>(ins.reg_a) << "]);\n";
            out << "            int32_t _q = _d / _s, _r = _d % _s;\n";
            out << "            if (_q >= -32768 && _q <= 32767) {\n";
            out << "                cpu.d[" << static_cast<int>(ins.reg_a) << "] = (static_cast<uint32_t>(static_cast<uint16_t>(_r)) << 16) | static_cast<uint16_t>(_q);\n";
            out << "                cpu.set_flags_nz00(static_cast<uint32_t>(_q), 16);\n";
            out << "            } else { cpu.sr |= kFlagV; }\n";
            out << "        }\n";
            break;

        case OpKind::DivU:
            out << "        uint16_t _s = static_cast<uint16_t>(" << emit_ea_read(ins.src, 16) << ");\n";
            out << "        if (_s != 0) {\n";
            out << "            uint32_t _d = cpu.d[" << static_cast<int>(ins.reg_a) << "];\n";
            out << "            uint32_t _q = _d / _s, _r = _d % _s;\n";
            out << "            if (_q <= 0xffffu) {\n";
            out << "                cpu.d[" << static_cast<int>(ins.reg_a) << "] = ((_r & 0xffffu) << 16) | (_q & 0xffffu);\n";
            out << "                cpu.set_flags_nz00(_q, 16);\n";
            out << "            } else { cpu.sr |= kFlagV; }\n";
            out << "        }\n";
            break;

        case OpKind::Btst:
        case OpKind::Bchg:
        case OpKind::Bclr:
        case OpKind::Bset: {
            const std::string bit_expr = ins.reg_count
                ? ("(cpu.d[" + std::to_string(ins.reg_a) + "] & " + (ins.dst.mode == 0 ? "31u" : "7u") + ")")
                : (std::to_string(ins.imm & (ins.dst.mode == 0 ? 31 : 7)) + "u");
            out << "        uint32_t _m = 1u << " << bit_expr << ";\n";
            if (ins.dst.mode == 0) {
                out << "        if (cpu.d[" << static_cast<int>(ins.dst.reg) << "] & _m) cpu.sr &= ~kFlagZ; else cpu.sr |= kFlagZ;\n";
                if (ins.kind == OpKind::Bset) out << "        cpu.d[" << static_cast<int>(ins.dst.reg) << "] |= _m;\n";
                else if (ins.kind == OpKind::Bclr) out << "        cpu.d[" << static_cast<int>(ins.dst.reg) << "] &= ~_m;\n";
                else if (ins.kind == OpKind::Bchg) out << "        cpu.d[" << static_cast<int>(ins.dst.reg) << "] ^= _m;\n";
            } else {
                out << "        uint32_t _a = " << emit_ea_addr(ins.dst, 8) << ";\n";
                out << "        uint8_t _v = cpu.read8(_a);\n";
                out << "        if (_v & _m) cpu.sr &= ~kFlagZ; else cpu.sr |= kFlagZ;\n";
                if (ins.kind == OpKind::Bset) out << "        cpu.write8(_a, static_cast<uint8_t>(_v | _m));\n";
                else if (ins.kind == OpKind::Bclr) out << "        cpu.write8(_a, static_cast<uint8_t>(_v & ~_m));\n";
                else if (ins.kind == OpKind::Bchg) out << "        cpu.write8(_a, static_cast<uint8_t>(_v ^ _m));\n";
            }
            break;
        }

        case OpKind::ShiftReg: {
            const std::string cnt = ins.reg_count
                ? ("(cpu.d[" + std::to_string(ins.imm) + "] & 63u)")
                : (std::to_string(ins.imm) + "u");
            out << "        uint32_t _cnt = " << cnt << ";\n";
            out << "        uint32_t _v = get_d(cpu, " << static_cast<int>(ins.reg_a) << ", " << bits << ");\n";
            out << "        bool _last_c = false;\n";
            out << "        if (_cnt > 0) {\n";
            if (ins.shift_type == 0) { // AS
                if (ins.dir_left) {
                    out << "            _last_c = (_cnt <= " << bits << "u) && ((_v >> (" << bits << "u - _cnt)) & 1u);\n";
                    out << "            _v = (_cnt >= " << bits << "u) ? 0u : (_v << _cnt);\n";
                } else {
                    out << "            int32_t _sv = sext(_v, " << bits << ");\n";
                    out << "            _last_c = (_cnt <= " << bits << "u) ? ((_sv >> (_cnt - 1u)) & 1) != 0 : (_sv < 0);\n";
                    out << "            _v = static_cast<uint32_t>(_sv >> (_cnt >= " << bits << "u ? " << (bits - 1) << "u : _cnt));\n";
                }
            } else if (ins.shift_type == 1) { // LS
                if (ins.dir_left) {
                    out << "            _last_c = (_cnt <= " << bits << "u) && ((_v >> (" << bits << "u - _cnt)) & 1u);\n";
                    out << "            _v = (_cnt >= " << bits << "u) ? 0u : (_v << _cnt);\n";
                } else {
                    out << "            _last_c = (_cnt <= " << bits << "u) && ((_v >> (_cnt - 1u)) & 1u);\n";
                    out << "            _v = (_cnt >= " << bits << "u) ? 0u : (_v >> _cnt);\n";
                }
            } else { // RO / ROX
                out << "            uint32_t _r = _cnt % " << bits << "u;\n";
                if (ins.dir_left) {
                    out << "            if (_r) _v = (_v << _r) | (_v >> (" << bits << "u - _r));\n";
                    out << "            _last_c = (_v & 1u) != 0;\n";
                } else {
                    out << "            if (_r) _v = (_v >> _r) | (_v << (" << bits << "u - _r));\n";
                    out << "            _last_c = ((_v >> " << (bits - 1) << "u) & 1u) != 0;\n";
                }
            }
            out << "            set_d(cpu, " << static_cast<int>(ins.reg_a) << ", _v, " << bits << ");\n";
            out << "            cpu.set_flags_nz00(_v, " << bits << ");\n";
            if (ins.shift_type != 3) {
                out << "            if (_last_c) cpu.sr |= (kFlagC | kFlagX); else cpu.sr &= static_cast<uint16_t>(~kFlagX);\n";
            } else {
                out << "            if (_last_c) cpu.sr |= kFlagC;\n";
            }
            out << "        } else {\n";
            out << "            cpu.set_flags_nz00(_v, " << bits << ");\n";
            out << "        }\n";
            break;
        }

        case OpKind::ShiftMem:
            out << "        uint32_t _a = " << emit_ea_addr(ins.dst, 16) << ";\n";
            out << "        uint16_t _v = cpu.read16(_a);\n";
            if (ins.dir_left) out << "        bool _last_c = (_v & 0x8000u) != 0;\n";
            else              out << "        bool _last_c = (_v & 0x0001u) != 0;\n";
            if (ins.shift_type == 0 && !ins.dir_left) out << "        _v = static_cast<uint16_t>(static_cast<int16_t>(_v) >> 1);\n";
            else if (ins.dir_left)                     out << "        _v = static_cast<uint16_t>(_v << 1);\n";
            else                                       out << "        _v = static_cast<uint16_t>(_v >> 1);\n";
            out << "        cpu.write16(_a, _v);\n";
            out << "        cpu.set_flags_nz00(_v, 16);\n";
            out << "        if (_last_c) cpu.sr |= (kFlagC | kFlagX); else cpu.sr &= static_cast<uint16_t>(~kFlagX);\n";
            break;

        case OpKind::MoveM: {
            const int step = bits / 8;
            if (!ins.dir_left) { // reg -> mem
                if (ins.dst.mode == 4) { // -(An), reversed mask order (A7..A0, D7..D0)
                    out << "        uint32_t _a = cpu.a[" << static_cast<int>(ins.dst.reg) << "];\n";
                    for (int bit = 0; bit < 16; ++bit) {
                        if (ins.mask & (1u << bit)) {
                            const int r = 15 - bit;
                            const std::string rstr = (r >= 8) ? ("cpu.a[" + std::to_string(r - 8) + "]")
                                                              : ("cpu.d[" + std::to_string(r) + "]");
                            out << "        _a -= " << step << "; " << mem_write_fn(bits) << "(_a, static_cast<uint" << bits << "_t>(" << rstr << "));\n";
                        }
                    }
                    out << "        cpu.a[" << static_cast<int>(ins.dst.reg) << "] = _a;\n";
                } else {
                    out << "        uint32_t _a = " << emit_ea_addr(ins.dst, bits) << ";\n";
                    for (int bit = 0; bit < 16; ++bit) {
                        if (ins.mask & (1u << bit)) {
                            const std::string rstr = (bit >= 8) ? ("cpu.a[" + std::to_string(bit - 8) + "]")
                                                                : ("cpu.d[" + std::to_string(bit) + "]");
                            out << "        " << mem_write_fn(bits) << "(_a, static_cast<uint" << bits << "_t>(" << rstr << ")); _a += " << step << ";\n";
                        }
                    }
                }
            } else { // mem -> reg
                if (ins.dst.mode == 3) {
                    out << "        uint32_t _a = cpu.a[" << static_cast<int>(ins.dst.reg) << "];\n";
                } else {
                    out << "        uint32_t _a = " << emit_ea_addr(ins.dst, bits) << ";\n";
                }
                for (int bit = 0; bit < 16; ++bit) {
                    if (ins.mask & (1u << bit)) {
                        const std::string rstr = (bit >= 8) ? ("cpu.a[" + std::to_string(bit - 8) + "]")
                                                            : ("cpu.d[" + std::to_string(bit) + "]");
                        if (bits == 16) out << "        " << rstr << " = static_cast<uint32_t>(sext(cpu.read16(_a), 16)); _a += 2;\n";
                        else            out << "        " << rstr << " = cpu.read32(_a); _a += 4;\n";
                    }
                }
                if (ins.dst.mode == 3) {
                    out << "        cpu.a[" << static_cast<int>(ins.dst.reg) << "] = _a;\n";
                }
            }
            break;
        }

        case OpKind::Scc:
            emit_ea_write(out, ins.dst, 8, "cpu.eval_cc(" + std::to_string(ins.cc) + ") ? 0xffu : 0x00u");
            break;

        case OpKind::Exg:
            if (ins.imm == 0x08) out << "        std::swap(cpu.d[" << static_cast<int>(ins.reg_a) << "], cpu.d[" << static_cast<int>(ins.reg_b) << "]);\n";
            else if (ins.imm == 0x09) out << "        std::swap(cpu.a[" << static_cast<int>(ins.reg_a) << "], cpu.a[" << static_cast<int>(ins.reg_b) << "]);\n";
            else out << "        std::swap(cpu.d[" << static_cast<int>(ins.reg_a) << "], cpu.a[" << static_cast<int>(ins.reg_b) << "]);\n";
            break;

        case OpKind::Bra:
            out << "        cpu.pc = " << hex32(*ins.branch_target) << "; continue;\n";
            out << "    }\n";
            return;

        case OpKind::Bcc:
            out << "        if (cpu.eval_cc(" << static_cast<int>(ins.cc) << ")) { cpu.pc = " << hex32(*ins.branch_target) << "; continue; }\n";
            break;

        case OpKind::DBcc:
            out << "        if (!cpu.eval_cc(" << static_cast<int>(ins.cc) << ")) {\n";
            out << "            int16_t _c = static_cast<int16_t>(cpu.d[" << static_cast<int>(ins.reg_a) << "] & 0xffffu) - 1;\n";
            out << "            set_d(cpu, " << static_cast<int>(ins.reg_a) << ", static_cast<uint16_t>(_c), 16);\n";
            out << "            if (_c != -1) { cpu.pc = " << hex32(*ins.branch_target) << "; continue; }\n";
            out << "        }\n";
            break;

        case OpKind::Bsr:
            out << "        cpu.push32(" << hex32(ins.pc + ins.length) << ");\n";
            out << "        cpu.pc = " << hex32(*ins.call_target) << "; continue;\n";
            out << "    }\n";
            return;

        case OpKind::Jmp:
            if (ins.dst.mode == 5 && ins.dst.reg == 6 && ins.dst.disp < 0) {
                out << "        if (cpu.a[6] >= 0x00F00000u && cpu.hal) {\n";
                out << "            cpu.hal->call_lvo(cpu, cpu.a[6], " << ins.dst.disp << ");\n";
                out << "            cpu.pc = cpu.pop32();\n";
                out << "            if (cpu.pc == 0u) { cpu.halted = true; return; }\n";
                out << "            continue;\n";
                out << "        }\n";
            }
            out << "        cpu.pc = " << emit_ea_addr(ins.dst, 32) << "; continue;\n";
            out << "    }\n";
            return;

        case OpKind::Jsr:
            // Detect AmigaOS JSR d16(A6) LVO calls cleanly!
            if (ins.dst.mode == 5 && ins.dst.reg == 6 && ins.dst.disp < 0) {
                out << "        if (cpu.a[6] >= 0x00F00000u && cpu.hal) {\n";
                out << "            cpu.hal->call_lvo(cpu, cpu.a[6], " << ins.dst.disp << ");\n";
                out << "        } else {\n";
                out << "            cpu.push32(" << hex32(ins.pc + ins.length) << ");\n";
                out << "            cpu.pc = " << emit_ea_addr(ins.dst, 32) << "; continue;\n";
                out << "        }\n";
            } else {
                out << "        uint32_t _t = " << emit_ea_addr(ins.dst, 32) << ";\n";
                out << "        cpu.push32(" << hex32(ins.pc + ins.length) << ");\n";
                out << "        cpu.pc = _t; continue;\n";
                out << "    }\n";
                return;
            }
            break;

        case OpKind::Rts:
            out << "        cpu.pc = cpu.pop32();\n";
            out << "        if (cpu.pc == 0u) { cpu.halted = true; return; }\n";
            out << "        continue;\n";
            out << "    }\n";
            return;

        case OpKind::Rtr:
            out << "        cpu.sr = (cpu.sr & 0xff00u) | (cpu.pop16() & 0x00ffu);\n";
            out << "        cpu.pc = cpu.pop32();\n";
            out << "        if (cpu.pc == 0u) { cpu.halted = true; return; }\n";
            out << "        continue;\n";
            out << "    }\n";
            return;

        case OpKind::Rte:
            out << "        cpu.sr = cpu.pop16();\n";
            out << "        cpu.pc = cpu.pop32();\n";
            out << "        if (cpu.pc == 0u) { cpu.halted = true; return; }\n";
            out << "        continue;\n";
            out << "    }\n";
            return;

        case OpKind::MoveFromSr:
            emit_ea_write(out, ins.dst, 16, "cpu.sr");
            break;

        case OpKind::MoveToCcr:
            out << "        cpu.sr = (cpu.sr & 0xff00u) | (" << emit_ea_read(ins.dst, 16) << " & 0x00ffu);\n";
            break;

        case OpKind::MoveToSr:
            out << "        cpu.sr = static_cast<uint16_t>(" << emit_ea_read(ins.dst, 16) << ");\n";
            break;

        case OpKind::AndICcr:
            out << "        cpu.sr = (cpu.sr & 0xff00u) | ((cpu.sr & 0x00ffu) & " << (ins.imm & 0xff) << "u);\n";
            break;

        case OpKind::OrICcr:
            out << "        cpu.sr = (cpu.sr & 0xff00u) | ((cpu.sr & 0x00ffu) | " << (ins.imm & 0xff) << "u);\n";
            break;

        case OpKind::EorICcr:
            out << "        cpu.sr = (cpu.sr & 0xff00u) | ((cpu.sr & 0x00ffu) ^ " << (ins.imm & 0xff) << "u);\n";
            break;

        case OpKind::AddX:
        case OpKind::SubX: {
            const char* fn = (ins.kind == OpKind::AddX) ? "add_flags" : "sub_flags";
            if (!ins.dir_left) {
                out << "        uint32_t _v = cpu." << fn << "(get_d(cpu, " << static_cast<int>(ins.reg_a) << ", " << bits
                    << "), get_d(cpu, " << static_cast<int>(ins.reg_b) << ", " << bits << "), " << bits << ", true);\n";
                out << "        set_d(cpu, " << static_cast<int>(ins.reg_a) << ", _v, " << bits << ");\n";
            } else {
                const int step = bits / 8;
                out << "        cpu.a[" << static_cast<int>(ins.reg_b) << "] -= " << step << ";\n";
                out << "        cpu.a[" << static_cast<int>(ins.reg_a) << "] -= " << step << ";\n";
                out << "        uint32_t _v = cpu." << fn << "(" << mem_read_fn(bits) << "(cpu.a[" << static_cast<int>(ins.reg_a) << "]), "
                    << mem_read_fn(bits) << "(cpu.a[" << static_cast<int>(ins.reg_b) << "]), " << bits << ", true);\n";
                out << "        " << mem_write_fn(bits) << "(cpu.a[" << static_cast<int>(ins.reg_a) << "], static_cast<uint" << bits << "_t>(_v));\n";
            }
            break;
        }

        case OpKind::CmpM: {
            const int step = bits / 8;
            out << "        uint32_t _s = " << mem_read_fn(bits) << "(cpu.a[" << static_cast<int>(ins.reg_b) << "]); cpu.a[" << static_cast<int>(ins.reg_b) << "] += " << step << ";\n";
            out << "        uint32_t _d = " << mem_read_fn(bits) << "(cpu.a[" << static_cast<int>(ins.reg_a) << "]); cpu.a[" << static_cast<int>(ins.reg_a) << "] += " << step << ";\n";
            out << "        (void)cpu.sub_flags(_d, _s, " << bits << ", false, true);\n";
            break;
        }

        default:
            out << "        // [UNLIFTED op=0x" << std::hex << ins.opcode << std::dec << "]\n";
            break;
    }

    const uint32_t next_pc = ins.pc + ins.length;
    if (block_pcs.count(next_pc)) {
        out << "        cpu.pc = " << hex32(next_pc) << "; break;\n";
    } else {
        out << "        cpu.pc = " << hex32(next_pc) << "; continue;\n";
    }
    out << "    }\n";
}

} // namespace

LiftStats lift_hunk_to_cpp(const wof::assets::HunkExecutable& exe,
                           const std::filesystem::path& out_cpp_path,
                           std::string_view module_name,
                           uint32_t code_base,
                           uint32_t data_base) {
    LiftStats stats;
    stats.code_base = code_base;
    stats.data_base = data_base;
    if (!exe.ok || exe.segments.empty() || exe.segments[0].kind != wof::assets::HunkKind::Code) {
        stats.error = "Executable must have a valid Hunk 0 CODE segment";
        return stats;
    }

    // Build relocated copies of CODE (Hunk 0) and DATA (Hunk 1)
    std::vector<uint32_t> hunk_bases(exe.segments.size(), 0u);
    hunk_bases[0] = stats.code_base;
    if (exe.segments.size() > 1) hunk_bases[1] = stats.data_base;
    if (exe.segments.size() > 2) hunk_bases[2] = stats.data_base + 0x00020000u;

    std::vector<uint8_t> code = exe.segments[0].bytes;
    const uint32_t code_end = stats.code_base + static_cast<uint32_t>(code.size());

    // Apply standard WHDLoad manual-protection bypass on canonical 77,644-byte wings Hunk 0
    // (replaces `JSR manual_check(A4)` at offset 0x58 with `MOVE.W #1, D0`, matching Broderbund ADF).
    if (code.size() == 77644u && code[0x58] == 0x4eu && code[0x59] == 0xacu &&
        code[0x5a] == 0x82u && code[0x5b] == 0x96u) {
        code[0x58] = 0x30u; code[0x59] = 0x3cu;
        code[0x5a] = 0x00u; code[0x5b] = 0x01u;
    }

    // Apply HUNK_RELOC32 to Hunk 0 CODE and collect all code pointer targets
    std::set<uint32_t> seed_pcs;
    seed_pcs.insert(stats.code_base);

    for (const auto& rel : exe.segments[0].relocs) {
        if (rel.offset + 4 <= code.size() && rel.target_hunk < hunk_bases.size()) {
            const uint32_t val = read_be32(code.data() + rel.offset) + hunk_bases[rel.target_hunk];
            write_be32(code.data() + rel.offset, val);
            if (rel.target_hunk == 0 && val >= stats.code_base && val < code_end && (val & 1u) == 0) {
                seed_pcs.insert(val);
            }
        }
    }
    if (exe.segments.size() > 1) {
        const auto& data_seg = exe.segments[1];
        for (const auto& rel : data_seg.relocs) {
            if (rel.target_hunk == 0 && rel.offset + 4 <= data_seg.bytes.size()) {
                const uint32_t val = read_be32(data_seg.bytes.data() + rel.offset) + stats.code_base;
                if (val >= stats.code_base && val < code_end && (val & 1u) == 0) {
                    seed_pcs.insert(val);
                }
            }
        }
    }
    // Also seed all Manx Aztec C `LINK A5, #imm` (0x4E55) function prologues
    for (std::size_t off = 0; off + 4 <= code.size(); off += 2) {
        if (code[off] == 0x4eu && code[off + 1] == 0x55u) {
            seed_pcs.insert(stats.code_base + static_cast<uint32_t>(off));
        }
    }

    stats.functions_discovered = seed_pcs.size();

    // Recursive-descent disassembly of all reachable instructions
    std::map<uint32_t, DecodedInsn> insns;
    std::queue<uint32_t> work;
    for (uint32_t s : seed_pcs) work.push(s);
    // Also seed all HUNK_SYMBOL code symbols (e.g., songplay & wofsongs!)
    for (const auto& sym : exe.segments[0].symbols) {
        const uint32_t addr = stats.code_base + sym.value;
        if (addr >= stats.code_base && addr < code_end && (addr & 1u) == 0) {
            seed_pcs.insert(addr);
            work.push(addr);
        }
    }

    while (!work.empty()) {
        uint32_t pc = work.front();
        work.pop();

        while (pc >= stats.code_base && pc < code_end && (pc & 1u) == 0) {
            if (insns.count(pc)) break;
            DecodedInsn ins = decode_m68k(code, stats.code_base, pc);
            insns.emplace(pc, ins);
            if (ins.kind == OpKind::Unknown) {
                ++stats.unknown_opcodes;
                break;
            }
            if (ins.branch_target && *ins.branch_target >= stats.code_base && *ins.branch_target < code_end) {
                work.push(*ins.branch_target);
                // Manx Aztec C compiles switch() statements as forward BRA over case bodies:
                // seed the immediately following address so all switch cases are discovered.
                if (ins.kind == OpKind::Bra && *ins.branch_target > pc && pc + ins.length < *ins.branch_target) {
                    work.push(pc + ins.length);
                }
            }
            if (ins.call_target && *ins.call_target >= stats.code_base && *ins.call_target < code_end) {
                work.push(*ins.call_target);
            }
            // Discover PC-relative callback/ISR entry points loaded via LEA d16(PC), An
            // (e.g., Wings of Fury's Level-4 audio ISR at 0x0010EBAA installed into $00000070).
            if (ins.kind == OpKind::Lea && ins.src.mode == 7 && ins.src.reg == 2) {
                const uint32_t tgt = static_cast<uint32_t>(ins.src.disp);
                if (tgt >= stats.code_base && tgt + 2 <= code_end && (tgt & 1u) == 0 && !insns.count(tgt)) {
                    const uint32_t off = tgt - stats.code_base;
                    const uint16_t w0 = static_cast<uint16_t>((static_cast<uint16_t>(code[off]) << 8) | code[off + 1]);
                    if (w0 == 0x48e7u || w0 == 0x4e55u || w0 == 0x16c0u) {
                        work.push(tgt);
                    }
                }
            }
            if (ins.ends_block) break;
            pc += ins.length;
        }
    }

    stats.instructions_lifted = insns.size();
    std::set<uint32_t> all_pcs;
    for (const auto& [pc, _] : insns) all_pcs.insert(pc);

    // Emit C++20 file
    std::filesystem::create_directories(out_cpp_path.parent_path());
    std::ofstream out(out_cpp_path);
    if (!out) {
        stats.error = "Cannot open output file: " + out_cpp_path.string();
        return stats;
    }

    out << "// Auto-generated by m68k_recomp from user-supplied Amiga binary.\n";
    out << "// Do NOT commit generated files to version control.\n";
    out << "#include \"runtime/m68k_cpu.hpp\"\n";
    out << "#include \"runtime/amiga_hal.hpp\"\n";
    out << "#include <utility>\n\n";
    out << "namespace wof::recomp_gen {\n";
    out << "using namespace wof::runtime;\n\n";

    // Partition lifted instructions into fixed 2 KiB code pages so each C++ function has a tiny stack frame
    // and compiles quickly on MSVC, Clang, and GCC.
    constexpr uint32_t kPageShift = 11u; // 2048 bytes per page
    std::map<uint32_t, std::vector<const DecodedInsn*>> pages;
    for (const auto& [pc, ins] : insns) {
        const uint32_t page_id = (pc - stats.code_base) >> kPageShift;
        pages[page_id].push_back(&ins);
    }

    for (const auto& [page_id, list] : pages) {
        out << "static void page_" << page_id << "(M68kCpu& cpu, uint64_t limit) {\n";
        out << "    while (!cpu.halted && !cpu.yield_frame && cpu.instr_count < limit) {\n";
        out << "        switch (cpu.pc) {\n";
        for (const DecodedInsn* ins : list) {
            emit_insn(out, *ins, all_pcs);
        }
        out << "        default:\n";
        out << "            return;\n";
        out << "        }\n";
        out << "    }\n";
        out << "}\n\n";
    }

    out << "void run_" << module_name << "(M68kCpu& cpu, uint64_t max_steps) {\n";
    out << "    const uint64_t limit = (max_steps == 0) ? ~0ull : (cpu.instr_count + max_steps);\n";
    out << "    while (!cpu.halted && !cpu.yield_frame && cpu.instr_count < limit) {\n";
    out << "        if (cpu.pc >= 0x00EF0000u && cpu.pc < 0x00F80000u && cpu.hal) {\n";
    out << "            const uint32_t lib_base = (cpu.pc + 0x1000u) & 0xFFFF0000u;\n";
    out << "            const int16_t lvo = static_cast<int16_t>(static_cast<int32_t>(cpu.pc) - static_cast<int32_t>(lib_base));\n";
    out << "            cpu.hal->call_lvo(cpu, lib_base, lvo);\n";
    out << "            cpu.pc = cpu.pop32();\n";
    out << "            if (cpu.pc == 0u) { cpu.halted = true; return; }\n";
    out << "            continue;\n";
    out << "        }\n";
    out << "        if (cpu.pc >= 0x00200000u && cpu.pc < 0x00210000u && cpu.read16(cpu.pc) == 0x4EF9u) {\n";
    out << "            cpu.pc = cpu.read32(cpu.pc + 2u);\n";
    out << "            continue;\n";
    out << "        }\n";
    out << "        const uint64_t before_cnt = cpu.instr_count;\n";
    out << "        if (cpu.pc < " << hex32(stats.code_base) << " || cpu.pc >= " << hex32(code_end) << ") {\n";
    out << "            return;\n";
    out << "        }\n";
    out << "        switch ((cpu.pc - " << hex32(stats.code_base) << ") >> " << kPageShift << "u) {\n";
    for (const auto& [page_id, _] : pages) {
        out << "        case " << page_id << "u: page_" << page_id << "(cpu, limit); break;\n";
    }
    out << "        default: cpu.halted = true; return;\n";
    out << "        }\n";
    out << "        if (cpu.instr_count == before_cnt) { cpu.halted = true; return; }\n";
    out << "    }\n";
    out << "}\n\n";
    out << "} // namespace wof::recomp_gen\n";

    stats.ok = true;
    return stats;
}

} // namespace wof::recomp
