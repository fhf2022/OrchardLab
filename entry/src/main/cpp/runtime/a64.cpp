// SPDX-License-Identifier: GPL-3.0-or-later
#include "a64.h"
#include <bit>
#include <cstring>

namespace orchard::runtime::a64 {
// Encodings and register semantics follow the Arm A-profile A64 ISA.
// Bits 31..28 of flags are NZCV, in guest order.
namespace {
constexpr uint32_t N = 1u << 31, Z = 1u << 30, C = 1u << 29, V = 1u << 28;

uint64_t mask(unsigned n)
{
    return n == 64 ? UINT64_MAX : (uint64_t{1} << n) - 1;
}
uint64_t extend(uint64_t v, unsigned width)
{
    uint64_t top = 1ull << (width - 1);
    return ((v & mask(width)) ^ top) - top;
}
uint64_t shift(uint64_t v, unsigned type, unsigned distance, bool wide)
{
    if (!wide) v = uint32_t(v);
    switch (type) {
        case 0: return v << distance;
        case 1: return v >> distance;
        case 2: return wide ? uint64_t(int64_t(v) >> distance) : uint32_t(int32_t(v) >> distance);
        default: return wide ? std::rotr(v, distance) : std::rotr(uint32_t(v), distance);
    }
}

bool bitmask(uint32_t op, bool wide, uint64_t& out)
{
    unsigned s = (op >> 10) & 63, r = (op >> 16) & 63;
    unsigned width = std::bit_width(((op >> 16) & 64u) | (~s & 63u));
    if (width < 2 || (!wide && width > 6)) return false;
    unsigned size = 1u << (width - 1);
    s &= size - 1;
    r &= size - 1;
    if (s == size - 1) return false;
    uint64_t bits = mask(s + 1);
    if (r) bits = ((bits >> r) | (bits << (size - r))) & mask(size);
    out = 0;
    for (unsigned i = 0; i < (wide ? 64u : 32u); i += size) out |= bits << i;
    return true;
}
}

bool Cpu::condition(unsigned cc) const
{
    bool value;
    switch (cc >> 1) {
        case 0: value = flags & Z; break;
        case 1: value = flags & C; break;
        case 2: value = flags & N; break;
        case 3: value = flags & V; break;
        case 4: value = (flags & C) && !(flags & Z); break;
        case 5: value = bool(flags & N) == bool(flags & V); break;
        case 6: value = !(flags & Z) && (bool(flags & N) == bool(flags & V)); break;
        default: return true;
    }
    return value != bool(cc & 1);
}

void Cpu::nz(uint64_t value, bool wide)
{
    if (!wide) value = uint32_t(value);
    flags = !value ? Z : (value >> (wide ? 63 : 31)) ? N : 0;
}

uint64_t Cpu::sum(uint64_t a, uint64_t b, bool subtract, bool setFlags, bool wide)
{
    auto bits = wide ? UINT64_MAX : UINT32_MAX;
    a &= bits;
    b &= bits;
    const uint64_t value = (subtract ? a - b : a + b) & bits;
    if (setFlags) {
        nz(value, wide);
        if (subtract ? a >= b : value < a) flags |= C;
        auto overflow = (subtract ? (a ^ b) : ~(a ^ b)) & (a ^ value);
        if (overflow & (1ull << (wide ? 63 : 31))) flags |= V;
    }
    return value;
}

bool Cpu::execute(uint32_t op)
{
    const unsigned d = op & 31, n = (op >> 5) & 31, m = (op >> 16) & 31;
    bool wide = op >> 31, subtract = op & (1u << 30), set = op & (1u << 29);
    const unsigned bits = wide ? 64 : 32;
    const auto opt = (op >> 29) & 3;
    const auto amount = (op >> 10) & 63;
    if ((op & 0x1f000000) == 0x10000000) { // ADR / ADRP
        const auto imm = extend((((op >> 5) & 0x7ffff) << 2) | opt, 21);
        put(d, wide ? (stopped & ~4095ull) + (imm << 12) : stopped + imm);
    } else if ((op & 0x1f800000) == 0x11000000) { // add/sub immediate
        uint64_t value = (op >> 10) & 4095;
        if (op & (1u << 22)) value <<= 12;
        put(d, sum(get(n, true), value, subtract, set, wide), wide, !set);
    } else if ((op & 0x1f000000) == 0x0b000000) { // shifted or extended
        bool ext = op & (1u << 21);
        unsigned kind = (op >> 22) & 3;
        uint64_t value;
        if (ext) {
            if (kind || (amount & 7) > 4) return false;
            unsigned size = 8u << ((amount >> 3) & 3);
            value = (amount & 32 ? extend(get(m), size) : (get(m) & mask(size))) << (amount & 7);
        } else {
            if (kind == 3 || amount >= bits) return false;
            value = shift(get(m), kind, amount, wide);
        }
        put(d, sum(get(n, ext), value, subtract, set, wide), wide, !set && ext);
    } else if ((op & 0x1f800000) == 0x12800000) { // MOVN, MOVZ, MOVK
        unsigned count = ((op >> 21) & 3) * 16;
        if (opt == 1 || count >= bits) return false;
        uint64_t value = uint64_t((op >> 5) & 65535) << count;
        if (opt == 0) value = ~value;
        if (opt == 3) value |= get(d) & ~(0xffffull << count);
        put(d, value, wide);
    } else if ((op & 0x1f800000) == 0x12000000 || (op & 0x1f000000) == 0x0a000000) {
        bool immediate = (op & 0x1f800000) == 0x12000000;
        uint64_t v;
        if (immediate) {
            if (!bitmask(op, wide, v)) return false;
        } else {
            if (amount >= bits) return false;
            v = shift(get(m), (op >> 22) & 3, amount, wide);
            if (op & (1u << 21)) v = ~v;
        }
        v = opt == 1 ? get(n) | v : opt == 2 ? get(n) ^ v : get(n) & v;
        put(d, v, wide, immediate && opt != 3);
        if (opt == 3) nz(v, wide);
    } else if ((op & 0x1f800000) == 0x13000000) { // SBFM, BFM, UBFM
        unsigned r = (op >> 16) & 63, s = amount;
        if (r >= bits || s >= bits || opt == 3 || ((op >> 22) & 1) != wide) return false;
        unsigned length = r <= s ? s - r + 1 : s + 1;
        unsigned left = r <= s ? 0 : bits - r;
        uint64_t value = (get(n) >> (r <= s ? r : 0)) & mask(length);
        if (opt == 0) value = extend(value, length);
        value <<= left;
        if (opt == 1) value |= get(d) & ~(mask(length) << left);
        put(d, value, wide);
    } else if ((op & 0x3fe00800) == 0x1a800000) { // conditional select
        uint64_t other = subtract ? ~get(m) : get(m);
        if (op & 0x400) ++other;
        put(d, condition((op >> 12) & 15) ? get(n) : other, wide);
    } else if ((op & 0x3fe00410) == 0x3a400000) { // conditional compare
        if (condition((op >> 12) & 15))
            sum(get(n), (op & 0x800) ? m : get(m), subtract, true, wide);
        else flags = (op & 15) << 28;
    } else if ((op & 0xff600000) == 0x9b200000) { // SMADDL / UMADDL, subtract variants
        auto product = (op & 0x800000) ?
            uint64_t(uint32_t(get(n))) * uint32_t(get(m)) :
            uint64_t(int64_t(int32_t(get(n))) * int32_t(get(m)));
        put(d, get((op >> 10) & 31) + ((op & 0x8000) ? -product : product));
    } else if ((op & 0xff60fc00) == 0x9b407c00) { // SMULH / UMULH
        if (op & 0x800000) put(d, (__uint128_t(get(n)) * get(m)) >> 64);
        else put(d, (__int128(int64_t(get(n))) * int64_t(get(m))) >> 64);
    } else if ((op & 0x7fe0f000) == 0x1ac02000) { // variable shifts
        put(d, shift(get(n), (op >> 10) & 3, get(m) & (bits - 1), wide), wide);
    } else if ((op & 0x7fe0fc00) == 0x1ac00800) { // UDIV
        auto divisor = get(m) & mask(bits);
        put(d, divisor ? (get(n) & mask(bits)) / divisor : 0, wide);
    } else if ((op & 0x7ffffc00) == 0x5ac01000) { // CLZ
        put(d, wide ? std::countl_zero(get(n)) : std::countl_zero(uint32_t(get(n))));
    } else if ((op & 0xfffffc00) == 0xdac00c00 || (op & 0xfffffc00) == 0x5ac00800) {
        put(d, wide ? __builtin_bswap64(get(n)) : __builtin_bswap32(get(n)));
    } else if ((op & 0x7fa00000) == 0x13800000) { // EXTR (also ROR immediate)
        if (amount >= bits || bool(op & 0x400000) != wide) return false;
        auto value = (get(m) & mask(bits)) >> amount;
        if (amount) value |= get(n) << (bits - amount);
        put(d, value, wide);
    } else if ((op & 0x7fe00000) == 0x1b000000) { // MADD, MSUB
        auto product = get(n) * get(m);
        put(d, get((op >> 10) & 31) + ((op & 0x8000) ? -product : product), wide);
    } else return false;
    return true;
}

bool Cpu::regTransfer(unsigned d, uint64_t addr, unsigned size, bool load, bool vector,
                      bool sign, bool wide)
{
    if (!load) exclusiveBytes = 0;
    if (vector) {
        if (load) {
            v[d].fill(0);
            return bus.read(addr, v[d].data(), size) || fail("load-v");
        }
        return bus.write(addr, v[d].data(), size) || fail("store-v");
    }
    uint64_t val = 0;
    if (load) {
        if (!bus.read(addr, &val, size)) return fail("load");
        put(d, sign ? extend(val, size * 8) : val, wide);
        return true;
    }
    val = get(d);
    return bus.write(addr, &val, size) || fail("store");
}

bool Cpu::transfer(uint32_t op)
{
    unsigned d = op & 31, n = (op >> 5) & 31, kind = op >> 30;
    bool vector = op & (1 << 26);
    uint64_t base = get(n, true);
    // No other virtual thread can interleave a private memory operation.
    if ((op & 0x3fff7c00) == 0x085f7c00) { // LDXR / LDAXR
        const auto bytes = 1u << kind;
        if (base % bytes || !regTransfer(d, base, bytes, true, false)) return false;
        exclusiveBytes = bytes;
        exclusiveAddress = base;
        return true;
    }
    if ((op & 0x3fe07c00) == 0x08007c00) { // STXR / STLXR
        const auto bytes = 1u << kind, rs = (op >> 16) & 31;
        if (base % bytes || (rs != 31 && (rs == d || rs == n))) return false;
        const bool matched = exclusiveBytes == bytes && exclusiveAddress == base;
        exclusiveBytes = 0;
        if (matched && !regTransfer(d, base, bytes, false, false)) return false;
        put(rs, !matched);
        return true;
    }
    if ((op & 0xbfa07c00) == 0x08207c00) { // CASP, CASPA, CASPL, CASPAL
        const unsigned rs = (op >> 16) & 31, bytes = 4u << kind;
        if ((rs | d) & 1 || base % (2 * bytes)) return false;
        exclusiveBytes = 0;
        uint8_t expected[16]{}, desired[16]{}, value[16]{};
        for (unsigned i = 0; i < 2; ++i) {
            auto compare = get(rs + i), replace = get(d + i);
            memcpy(expected + i * bytes, &compare, bytes);
            memcpy(desired + i * bytes, &replace, bytes);
        }
        if (!bus.read(base, value, 2 * bytes)) return fail("atomic-load");
        if (!memcmp(value, expected, 2 * bytes) && !bus.write(base, desired, 2 * bytes)) return fail("atomic-write");
        for (unsigned i = 0; i < 2; ++i) {
            uint64_t prior = 0;
            memcpy(&prior, value + i * bytes, bytes);
            put(rs + i, prior);
        }
        return true;
    }
    if ((op & 0x3fa07c00) == 0x08a07c00) { // CAS, CASA, CASL, CASAL
        const auto rs = (op >> 16) & 31, bytes = 1u << kind;
        exclusiveBytes = 0;
        uint64_t observed = 0, desired = get(d);
        if (base % bytes || !bus.read(base, &observed, bytes)) return fail("atomic-load");
        if (observed == (get(rs) & mask(bytes * 8)) && !bus.write(base, &desired, bytes))
            return fail("atomic-write");
        put(rs, observed);
        return true;
    }
    if ((op & 0x3ffffc00) == 0x38bfc000) { // LDAPR, LDAPRB, LDAPRH
        const unsigned bytes = 1u << kind;
        return base % bytes == 0 && regTransfer(d, base, bytes, true, false);
    }
    if ((op & 0x3f200c00) == 0x38200000) { // atomic read-modify-write
        const auto src = get((op >> 16) & 31);
        const auto bytes = 1u << kind;
        exclusiveBytes = 0;
        uint64_t old = 0, value = 0;
        if (base % bytes || !bus.read(base, &old, bytes)) return fail("atomic-load");
        switch ((op >> 12) & 15) {
            case 0: value = old + src; break;
            case 1: value = old & ~src; break;
            case 2: value = old ^ src; break;
            case 3: value = old | src; break;
            case 8: value = src; break;
            default: return false;
        }
        if (!bus.write(base, &value, bytes)) return fail("atomic-write");
        put(d, old);
        return true;
    }
    if ((op & 0x3fbffc00) == 0x089ffc00) { // LDAR / STLR, one virtual thread
        return regTransfer(d, base, 1u << kind, op & (1u << 22), false);
    }
    if ((op & 0x3b000000) == 0x18000000) { // literal
        if (kind == 3) return false;
        uint64_t addr = stopped + (extend(op >> 5, 19) << 2);
        return regTransfer(d, addr, vector ? 4u << kind : kind == 1 ? 8 : 4, true, vector, kind == 2);
    }
    if ((op & 0x3a000000) == 0x28000000) { // pair
        bool load = op & (1 << 22);
        if (kind == 3 || (!vector && kind == 1 && !load)) return false;
        unsigned mode = (op >> 23) & 3;
        unsigned size = vector ? 4u << kind : kind == 2 ? 8 : 4;
        uint64_t delta = extend(op >> 15, 7) * size;
        auto addr = mode == 1 ? base : base + delta;
        if (!regTransfer(d, addr, size, load, vector, kind == 1) ||
            !regTransfer((op >> 10) & 31, addr + size, size, load, vector, kind == 1)) return false;
        if (mode == 1 || mode == 3) put(n, base + delta, true, true);
        return true;
    }
    if ((op & 0x3a000000) != 0x38000000) return false;
    unsigned scale = kind;
    auto opc = (op >> 22) & 3;
    bool load = opc & 1, sign = false;
    if (opc & 2) {
        if (vector) {
            if (kind) return false;
            scale = 4;
        } else {
            if (kind == 3 || (kind == 2 && load)) return false;
            sign = load = true;
        }
    }
    unsigned mode = 0;
    uint64_t delta = 0;
    if (op & (1u << 24)) {
        delta = uint64_t((op >> 10) & 4095) << scale;
    } else if (op & (1u << 21)) {
        if (((op >> 10) & 3) != 2) return false;
        auto ext = (op >> 13) & 7;
        if (!(ext & 2)) return false;
        delta = get((op >> 16) & 31);
        if (!(ext & 1)) delta = (ext & 4) ? extend(delta, 32) : uint32_t(delta);
        if (op & (1u << 12)) delta <<= scale;
    } else {
        mode = (op >> 10) & 3;
        if (mode == 2) return false;
        delta = extend(op >> 12, 9);
    }
    if (!regTransfer(d, mode == 1 ? base : base + delta, 1u << scale, load, vector, sign, opc != 3)) return false;
    if (mode) put(n, base + delta, true, true);
    return true;
}

bool Cpu::auth(uint32_t op)
{
    // Match the guest return-address signing convention using the device's
    // authenticated return instructions on held register values. An address
    // can only be consumed by the bounded guest fetch below.
    if ((op & 0xffffff3f) == 0xd503211f) { // PAC/AUT I[A/B]1716
        constexpr uint32_t kind[] = {0, 0x400, 0x1000, 0x1400};
        return auth(0xdac10000 | kind[(op >> 6) & 3] | (16 << 5) | 17);
    }
    if ((op & 0xffffc000) == 0xdac10000) {
        const unsigned dest = op & 31, n = (op >> 5) & 31;
        if (dest == 31 || ((op & 0x2000) && n != 31)) return false;
        const uint64_t modifier = (op & 0x2000) ? 0 : get(n, true);
        auto& word = x[dest];
        if (!(op & 0x1000) && !bus.pointer(word)) return fail("sign-target");
        switch ((op >> 10) & 7) {
            case 0: asm volatile("pacia %0, %1" : "+r"(word) : "r"(modifier)); break;
            case 1: asm volatile("pacib %0, %1" : "+r"(word) : "r"(modifier)); break;
            case 2: asm volatile("pacda %0, %1" : "+r"(word) : "r"(modifier)); break;
            case 3: asm volatile("pacdb %0, %1" : "+r"(word) : "r"(modifier)); break;
            case 4: asm volatile("autia %0, %1" : "+r"(word) : "r"(modifier)); break;
            case 5: asm volatile("autib %0, %1" : "+r"(word) : "r"(modifier)); break;
            case 6: asm volatile("autda %0, %1" : "+r"(word) : "r"(modifier)); break;
            case 7: asm volatile("autdb %0, %1" : "+r"(word) : "r"(modifier)); break;
        }
        return !(op & 0x1000) || bus.pointer(word) || fail("authenticated-address");
    }
    if ((op & 0xfedff800) == 0xd61f0800) {
        const bool zero = !(op & 0x01000000);
        if (zero && (op & 31) != 31) return false;
        auto target = get((op >> 5) & 31);
        const uint64_t modifier = zero ? 0 : get(op & 31, true);
        if (op & 0x400) asm volatile("autib %0, %1" : "+r"(target) : "r"(modifier));
        else asm volatile("autia %0, %1" : "+r"(target) : "r"(modifier));
        if (!bus.fetch(target)) return fail("indirect");
        const auto rn = (op >> 5) & 31;
        branchType = (op & 0x200000) ? 1 : (rn == 16 || rn == 17) ? 3 : 2;
        if (op & 0x200000) { x[30] = pc; ++calls; }
        pc = target;
        return true;
    }
    auto lr = x[30];
    switch (op) {
        case 0xd503237f: asm volatile("pacib %0, %1" : "+r"(lr) : "r"(sp)); break;
        case 0xd503233f: asm volatile("pacia %0, %1" : "+r"(lr) : "r"(sp)); break;
        case 0xd50323ff: case 0xd65f0fff:
            asm volatile("autib %0, %1" : "+r"(lr) : "r"(sp)); break;
        case 0xd50323bf: case 0xd65f0bff:
            asm volatile("autia %0, %1" : "+r"(lr) : "r"(sp)); break;
        default: return false;
    }
    if (op == 0xd65f0fff || op == 0xd65f0bff) {
        if (!bus.fetch(lr)) return fail("return");
        pc = lr;
        ++returns;
    } else x[30] = lr;
    return true;
}

bool Cpu::step(uint32_t op)
{
    const unsigned d = op & 31, n = (op >> 5) & 31;
    const auto incoming = branchType;
    branchType = 0;
    if ((op & 0xffffff3f) == 0xd503241f) { // BTI c / j / jc
        const unsigned accepts = (op >> 6) & 3;
        return !incoming || (accepts & incoming) || fail("branch-target");
    }
    auto branch19 = [&]() { pc = stopped + (extend(op >> 5, 19) << 2); };
    if ((op & 0x7c000000) == 0x14000000) { // B, BL
        if (op >> 31) { x[30] = pc; ++calls; }
        pc = stopped + (extend(op, 26) << 2);
    } else if ((op & 0xff000010) == 0x54000000) {
        if (condition(op & 15)) branch19();
    } else if ((op & 0x7e000000) == 0x34000000) {
        auto val = op >> 31 ? get(d) : uint32_t(get(d));
        if (bool(val) == bool(op & (1 << 24))) branch19();
    } else if ((op & 0x7e000000) == 0x36000000) {
        unsigned bit = ((op >> 26) & 32) | ((op >> 19) & 31);
        if (((get(d) >> bit) & 1) == ((op >> 24) & 1))
            pc = stopped + (extend(op >> 5, 14) << 2);
    } else if ((op & 0xfffffc1f) == 0xd61f0000 || (op & 0xfffffc1f) == 0xd63f0000 ||
               (op & 0xfffffc1f) == 0xd65f0000) {
        auto addr = get(n);
        if ((op & 0xfffffc1f) == 0xd61f0000) branchType = n == 16 || n == 17 ? 3 : 2;
        if ((op & 0xfffffc1f) == 0xd63f0000) { x[30] = pc; ++calls; branchType = 1; }
        if ((op & 0xfffffc1f) == 0xd65f0000) ++returns;
        pc = addr;
    } else if (op == 0xd4001001) {
        exclusiveBytes = 0;
        ++services;
        if (!bus.service(x, flags)) return fail("service");
    } else if ((op & 0xfff00000) == 0xd5300000) {
        uint64_t sys = 0;
        if (!bus.systemRegister((op >> 5) & 65535, sys)) return fail("system-register");
        put(d, sys);
    } else if ((op & 0xfffff0ff) == 0xd503305f) { // CLREX
        exclusiveBytes = 0;
    } else if (op == 0xd503201f || op == 0xd5033fdf || op == 0xd5033bbf || op == 0xd50339bf) {
        // NOP / instruction and data barriers in this single-threaded model.
    } else if ((op & 0xfffffbe0) == 0xdac143e0 && d != 31) {
        // XPACI / XPACD are used for pointer comparisons. These do not
        // implement AUT or authenticated branches, which always verify.
        auto address = x[d];
        if (op & 0x400) asm volatile("xpacd %0" : "+r"(address));
        else asm volatile("xpaci %0" : "+r"(address));
        if (!bus.pointer(address)) return fail("pointer-range");
        x[d] = address;
    } else if ((op & 0xffffc000) == 0xdac10000 || (op & 0xfedff800) == 0xd61f0800) {
        return auth(op);
    } else if ((op & 0xdf20fc00) == 0x4e201c00 || (op & 0xfffffc00) == 0x6e205800 ||
               (op & 0xffe0fc00) == 0x6e203400 || (op & 0xffe0fc00) == 0x6e203c00 ||
               (op & 0xffe0fc00) == 0x6e208c00 || (op & 0xfffffc00) == 0x4e209800) {
        const auto m = (op >> 16) & 31;
        for (size_t i = 0; i < 16; ++i) {
            uint8_t a = v[n][i], b = v[m][i];
            switch (op & 0xffe0fc00) {
                case 0x4ea01c00: v[d][i] = a | b; break;
                case 0x4e201c00: v[d][i] = a & b; break;
                case 0x6e201c00: v[d][i] = a ^ b; break;
                case 0x4e601c00: v[d][i] = a & ~b; break;
                case 0x4ee01c00: v[d][i] = a | ~b; break;
                case 0x6e601c00: v[d][i] = (v[d][i] & a) | (~v[d][i] & b); break;
                case 0x6ea01c00: v[d][i] = (b & a) | (~b & v[d][i]); break;
                case 0x6ee01c00: v[d][i] = (~b & a) | (b & v[d][i]); break;
                case 0x6e205800: v[d][i] = ~a; break;
                case 0x6e203400: v[d][i] = a > b ? 255 : 0; break;
                case 0x6e203c00: v[d][i] = a >= b ? 255 : 0; break;
                case 0x6e208c00: v[d][i] = a == b ? 255 : 0; break;
                case 0x4e209800: v[d][i] = !a ? 255 : 0; break;
            }
        }
    } else if ((op & 0xbf80fc00) == 0x2f00a400) { // USHLL, USHLL2
        const auto immediate = (op >> 16) & 127;
        if (immediate < 8 || immediate >= 64) return false;
        const unsigned bits = std::bit_floor(immediate), width = bits / 8;
        auto input = v[n];
        const size_t offset = op & (1u << 30) ? 8 : 0;
        for (unsigned i = 0; i < 8; i += width) {
            uint64_t a = 0;
            memcpy(&a, input.data() + offset + i, width);
            a <<= (immediate - bits);
            memcpy(v[d].data() + 2 * i, &a, width * 2);
        }
    } else if ((op & 0xbffffc00) == 0x0ea09800 || (op & 0xbfe0fc00) == 0x2ea08c00) { // CMEQ .s
        const auto m = (op >> 16) & 31, bytes = (op >> 30) & 1 ? 16u : 8u;
        for (unsigned i = 0; i < bytes; i += 4) {
            uint32_t a = 0, b = 0;
            memcpy(&a, v[n].data() + i, 4);
            if (op & (1u << 29)) memcpy(&b, v[m].data() + i, 4);
            memset(v[d].data() + i, a == b ? 255 : 0, 4);
        }
        if (bytes == 8) std::fill(v[d].begin() + 8, v[d].end(), 0);
    } else if ((op & 0x9f3efc00) == 0x0e30a800) { // SMINV / SMAXV / UMINV / UMAXV
        const unsigned width = 1u << ((op >> 22) & 3), bytes = (op >> 30) & 1 ? 16 : 8;
        if (width * 4 > bytes) return false;
        uint64_t best = 0;
        const uint64_t signBit = (op & (1u << 29)) ? 0 : (1ull << (width * 8 - 1));
        for (unsigned i = 0; i < bytes; i += width) {
            uint64_t value = 0;
            memcpy(&value, v[n].data() + i, width);
            const auto a = value ^ signBit, b = best ^ signBit;
            if (!i || ((op & (1u << 16)) ? a < b : a > b)) best = value;
        }
        v[d].fill(0);
        memcpy(v[d].data(), &best, width);
    } else if ((op & 0xffe08400) == 0x6e000400) { // INS (element)
        const unsigned lane = (op >> 16) & 31, source = (op >> 11) & 15;
        if (!(lane & 15)) return false;
        const unsigned width = 1u << std::countr_zero(lane);
        if (source % width) return false;
        memmove(v[d].data() + (lane - width) / 2, v[n].data() + source, width);
    } else if ((op & 0xbfe0fc00) == 0x0e003c00) { // UMOV
        auto lane = (op >> 16) & 31;
        if (!(lane & 15)) return false;
        unsigned count = 1u << std::countr_zero(lane);
        uint64_t value = 0;
        memcpy(&value, v[n].data() + (lane - count) / 2, count);
        put(d, value);
    } else if ((op & 0xfffffc00) == 0x1e260000) {
        uint32_t value;
        memcpy(&value, v[n].data(), 4);
        put(d, value);
    } else if ((op & 0xfffffc00) == 0x1e270000) {
        uint32_t value = get(n);
        v[d].fill(0);
        memcpy(v[d].data(), &value, 4);
    } else if ((op & 0x7ffffc00) == 0x5ac00000) {
        put(d, op >> 31 ? __builtin_bitreverse64(get(n)) : __builtin_bitreverse32(uint32_t(get(n))));
    } else if ((op & 0xfffffc00) == 0x9e660000) {
        uint64_t value;
        memcpy(&value, v[n].data(), 8);
        put(d, value);
    } else if ((op & 0xfffffc00) == 0x9e670000 || (op & 0xfffffc00) == 0x4e181c00) {
        uint64_t value = get(n);
        if (op >> 31) v[d].fill(0);
        memcpy(v[d].data() + (op >> 31 ? 0 : 8), &value, 8);
    } else if ((op & 0xbfe0f400) == 0x0e000400) { // DUP general register / element
        const unsigned lane = (op >> 16) & 31, bytes = (op >> 30) & 1 ? 16 : 8;
        if (!(lane & 15)) return false;
        const unsigned width = 1u << std::countr_zero(lane);
        if (width >= bytes) return false;
        auto value = get(n);
        if (!(op & 0x800)) memcpy(&value, v[n].data() + (lane - width) / 2, width);
        v[d].fill(0);
        for (unsigned i = 0; i < bytes; i += width) memcpy(v[d].data() + i, &value, width);
    } else if ((op & 0x9f3ffc00) == 0x0e200800 || (op & 0xbf3ffc00) == 0x0e201800) { // REV
        const unsigned group = op & 0x1000 ? 2 : op & 0x20000000 ? 4 : 8;
        const unsigned width = 1u << ((op >> 22) & 3), bytes = (op >> 30) & 1 ? 16 : 8;
        if (width >= group) return false;
        auto input = v[n];
        v[d].fill(0);
        for (unsigned i = 0; i < bytes; ++i)
            v[d][i] = input[i ^ (group - width)];
    } else if ((op & 0xbf20fc00) == 0x2e204400) { // USHL
        const unsigned width = 1u << ((op >> 22) & 3), bytes = (op >> 30) & 1 ? 16 : 8;
        if (width >= bytes) return false;
        const auto m = (op >> 16) & 31;
        for (unsigned i = 0; i < bytes; i += width) {
            uint64_t value = 0;
            memcpy(&value, v[n].data() + i, width);
            const int shift = int8_t(v[m][i]);
            if (shift >= int(width * 8) || shift <= -int(width * 8)) value = 0;
            else value = shift < 0 ? value >> -shift : value << shift;
            memcpy(v[d].data() + i, &value, width);
        }
        if (bytes == 8) std::fill(v[d].begin() + 8, v[d].end(), 0);
    } else if ((op & 0xbf20bc00) == 0x0e001800) { // UZP1, UZP2
        const unsigned width = 1u << ((op >> 22) & 3), bytes = (op >> 30) & 1 ? 16 : 8;
        if (width >= bytes) return false;
        auto a = v[n], b = v[(op >> 16) & 31];
        v[d].fill(0);
        const unsigned off = op & 0x4000 ? width : 0;
        for (unsigned i = 0; i < bytes / 2; i += width) {
            memcpy(v[d].data() + i, a.data() + 2 * i + off, width);
            memcpy(v[d].data() + bytes / 2 + i, b.data() + 2 * i + off, width);
        }
    } else if ((op & 0xbf3ffc00) == 0x0e212800) { // XTN, XTN2
        const unsigned width = 1u << ((op >> 22) & 3), offset = (op >> 30) & 1 ? 8 : 0;
        if (width > 4) return false;
        auto input = v[n];
        if (!offset) v[d].fill(0);
        for (unsigned i = 0; i < 8; i += width)
            memcpy(v[d].data() + offset + i, input.data() + 2 * i, width);
    } else if ((op & 0x9ff80c00) == 0x0f000400) { // AdvSIMD integer modified immediate
        const bool invert = (op >> 29) & 1;
        const unsigned mode = (op >> 12) & 15, bytes = (op >> 30) & 1 ? 16 : 8;
        const uint32_t imm = ((op >> 11) & 0xe0) | n;
        if (mode == 15) return false;
        uint64_t value = 0;
        unsigned width = 4;
        if (mode < 8) value = imm << (8 * (mode >> 1));
        else if (mode < 12) {
            width = 2;
            value = imm << (8 * ((mode >> 1) & 1));
        } else if (mode < 14) {
            const unsigned shift = mode == 12 ? 8 : 16;
            value = (imm << shift) | mask(shift);
        } else if (invert) {
            width = 8;
            for (unsigned i = 0; i < 8; ++i)
                if (imm & (1u << i)) value |= 255ull << (i * 8);
        } else {
            width = 1;
            value = imm;
        }
        if (invert && mode != 14) value = ~value;
        for (unsigned i = 0; i < bytes; ++i) {
            auto part = uint8_t(value >> (8 * (i % width)));
            if (mode < 12 && (mode & 1)) v[d][i] = invert ? v[d][i] & part : v[d][i] | part;
            else v[d][i] = part;
        }
        if (bytes == 8) std::fill(v[d].begin() + 8, v[d].end(), 0);
    } else if ((op & 0x0a000000) == 0x08000000) {
        return transfer(op);
    } else if ((op & 0xfe000000) == 0xd4000000 || (op >> 24) == 0xd6) {
        return auth(op);
    } else return execute(op);
    return true;
}

bool Cpu::run(unsigned limit, uint64_t until)
{
    for (; steps < limit;) {
        stopped = pc;
        if (until && pc == until) return true;
        if (pc & 3) return fail("alignment");
        auto word = bus.fetch(pc);
        if (!word) return fail("fetch");
        ++steps;
        pc += 4;
        if (!step(word.u32(0))) return false;
    }
    return fail("budget");
}
}
