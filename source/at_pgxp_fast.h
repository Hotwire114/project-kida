/* Project Kida: Precise 3D hooks picked at compile time. LGPL-2.1-or-later. Original author code.
 * The recompiled code calls a hook after every arithmetic, load and store instruction, and the runtime's hook
 * works out which kind it is each time. Each call's instruction is a constant, so the kind is known here: every
 * common one gets its own copy of the runtime's routine (made in runtime-CMakeLists.txt, atlantis_pgxp.cpp),
 * with the same results. With Precise 3D off, no call is made at all. */
#ifndef AT_PGXP_FAST_H
#define AT_PGXP_FAST_H
#include "pgxp_hooks.h"
#if defined(PSX_PGXP) && PSX_PGXP && defined(__clang__)
#define AT_PGXP_SPECIAL(X) X(00) X(02) X(03) X(10) X(12) X(20) X(21) X(22) X(23) X(24) X(25) X(26) X(27) X(2A) X(2B)
#define AT_PGXP_IMM(X)     X(08) X(09) X(0A) X(0B) X(0C) X(0D) X(0E) X(0F)
#define AT_PGXP_LOADS(X)   X(20) X(21) X(23) X(24) X(25)
#define AT_PGXP_STORES(X)  X(28) X(29) X(2B)
#ifdef __cplusplus
extern "C" {
#endif
extern int g_pgxp_active;
#define X(n) void at_pgxp_s##n(uint32_t, uint32_t, uint32_t, uint32_t);
AT_PGXP_SPECIAL(X)
#undef X
#define X(n) void at_pgxp_i##n(uint32_t, uint32_t, uint32_t, uint32_t);
AT_PGXP_IMM(X)
#undef X
#define X(n) void at_pgxp_l##n(uint32_t, uint32_t, uint32_t);
AT_PGXP_LOADS(X) AT_PGXP_STORES(X)
#undef X
#ifdef __cplusplus
}
#endif
static inline __attribute__((always_inline)) void at_pgxp_alu(struct CPUState *cpu, uint32_t i, uint32_t r, uint32_t a, uint32_t b) {
    if (!g_pgxp_active) return;
    if ((i >> 26) == 0u) switch (i & 63u) {
#define X(n) case 0x##n: at_pgxp_s##n(i, r, a, b); return;
        AT_PGXP_SPECIAL(X)
#undef X
        default: break;
    } else switch (i >> 26) {
#define X(n) case 0x##n: at_pgxp_i##n(i, r, a, b); return;
        AT_PGXP_IMM(X)
#undef X
        default: break;
    }
    psx_pgxp_alu(cpu, i, r, a, b);
}
static inline __attribute__((always_inline)) void at_pgxp_load(struct CPUState *cpu, uint32_t i, uint32_t a, uint32_t v) {
    if (!g_pgxp_active) return;
    switch (i >> 26) {
#define X(n) case 0x##n: at_pgxp_l##n(i, a, v); return;
        AT_PGXP_LOADS(X)
#undef X
        default: psx_pgxp_load(cpu, i, a, v);
    }
}
static inline __attribute__((always_inline)) void at_pgxp_store(struct CPUState *cpu, uint32_t i, uint32_t a, uint32_t v) {
    if (!g_pgxp_active) return;
    if (i != 0xAE620000u && i != 0xADE200B4u) switch (i >> 26) {   /* those two: atlantis_pc.c, __wrap_psx_pgxp_store */
#define X(n) case 0x##n: at_pgxp_l##n(i, a, v); return;
        AT_PGXP_STORES(X)
#undef X
        default: break;
    }
    psx_pgxp_store(cpu, i, a, v);
}
#undef PGXP_ALU
#undef PGXP_LOAD
#undef PGXP_STORE
#define PGXP_ALU(instr, res, s1, s2) at_pgxp_alu(cpu, (instr), (res), (s1), (s2))
#define PGXP_LOAD(instr, addr, val)  at_pgxp_load(cpu, (instr), (addr), (val))
#define PGXP_STORE(instr, addr, val) at_pgxp_store(cpu, (instr), (addr), (val))
#endif
#endif
