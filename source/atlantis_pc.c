/* Atlantis Recomp: 60 FPS for the native game. LGPL-2.1-or-later. Original author code.
 * No game code or data is contained here: only addresses the game uses at run time.
 *
 * Frame rate "60" (the default; ATLANTIS_FPS=original restores the PAL disc's own timing):
 *
 *  1. 60 Hz guest timing. The PAL release sets GP1(08h) to PAL, which gives 50 VBlanks a
 *     second. psx_video_timing_set_pal is wrapped so the guest clock runs NTSC VBlank timing
 *     (60 a second) while the GPU keeps decoding the PAL display layout. CD, SPU and timers
 *     keep real time.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <time.h>
#include "cpu_state.h"
#include "gpu.h"

extern uint8_t *g_psx_ram;
extern uint64_t psx_cycle_count;

/* Player builds: the runtime's forensic capture rings read the whole of VRAM back from the GPU
 * every frame. They stay available for development by setting the variables to 1. */
__attribute__((constructor)) static void at_defaults(void) {
    if (!getenv("PSX_DISPLAY_RING")) _putenv("PSX_DISPLAY_RING=0");
    if (!getenv("PSX_PRESENT_IMAGE_RING")) _putenv("PSX_PRESENT_IMAGE_RING=0");
}

static int at_mode = -1;   /* 1: 60 FPS, 0: original */
static int at_60(void) {
    if (at_mode < 0) {
        const char *e = getenv("ATLANTIS_FPS");
        at_mode = !(e && (!strcmp(e, "original") || !strcmp(e, "50") || !strcmp(e, "0")));
        fprintf(stdout, "atlantis: frame rate %s\n", at_mode ? "60 Hz timing" : "original (PAL 50 Hz)");
        fflush(stdout);
    }
    return at_mode;
}

/* 1. Guest VBlank timing. The game's own request is kept so a menu can switch live later. */
int __real_psx_video_timing_set_pal(int pal);
static int at_game_pal = 1;
int __wrap_psx_video_timing_set_pal(int pal) {
    at_game_pal = pal;
    return __real_psx_video_timing_set_pal(at_60() ? 0 : pal);
}

/* 2. Game frame every VBlank (experiment, ATLANTIS_STEP=1): the end-of-frame routine 0x80069400 waits
 * with VSync(2) (jal 0x80070094 at 0x800695CC, a0 = 2, returns to 0x800695D4): one game frame per two
 * VBlanks. VSync(0) runs a game frame every VBlank. Every per-frame step in the game then runs
 * twice as often; those are being halved one system at a time. */
static int at_step = -1;
static int at_every_vblank(void) {
    if (at_step < 0) {
        const char *e = getenv("ATLANTIS_STEP");
        at_step = e && !strcmp(e, "1");
        if (at_step) { fprintf(stdout, "atlantis: game frame every VBlank (experiment)\n"); fflush(stdout); }
    }
    return at_step;
}
#define AT_VSYNC2_RA 0x800695D4u
static int at_odd;   /* every other game frame, with a game frame every VBlank */
void __real_func_80070094(CPUState *cpu);
static uint32_t at_r32(uint32_t a);

/* Intro skip (ATLANTIS_INTRO_SKIP: 0 full intro, 1 skip the logos, 2 straight to the title).
 * The boot intro is the front end's state machine at 0x800A0C9C: state word 0x800ABEE0, timer
 * 0x800AB8C8, next screen 0x800AB854 (0 while the intro runs, 13 = title menu). States 1-2 Sony text,
 * 3 the Disney film (played with a frame count of -1, so no button ends it), 6 Eurocom, 9 the title
 * card, 10 frees the text layer, 11 the opening film (movie 1) and the title music, 12 -> title.
 * Skipping sets state 10 with its timer at 0 once the text layer exists (0x800AB938), so the layer is
 * freed the game's own way (from the runtime's VBlank hook). For 2 the opening film is not played:
 * the play-movie call (func_80063DC8(1, 30) from state 11) returns at once, before its video setup,
 * so its teardown is not needed either; state 11 then starts the title music and goes on to 12.
 * (Ending the film through the player's "ended" byte 0x8009667C worked in the dev build only.)
 * One-shot: off for good once the title is next, so the attract film and START GAME's film play. */
static int at_intro_mode = -1, at_intro_done;
static void at_intro_skip(void) {
    static int mode = -1;
    if (at_intro_done) return;
    if (mode < 0) { const char *e = getenv("ATLANTIS_INTRO_SKIP"); mode = at_intro_mode = e ? atoi(e) : 0; if (mode <= 0) at_intro_done = 1; return; }
    if (at_r32(0x8009DCB8u) != 9u) return;                       /* front-end module not in yet */
    uint32_t st = at_r32(0x800ABEE0u), next = at_r32(0x800AB854u);
    if (next != 0u || st >= 12u) { at_intro_done = 1; return; }
    if (st >= 1u && st <= 9u && at_r32(0x800AB938u) != 0u) {
        uint32_t ten = 10u, zero = 0u;
        memcpy(g_psx_ram + 0x0ABEE0u, &ten, 4); memcpy(g_psx_ram + 0x0AB8C8u, &zero, 4);
    }
}
void __real_func_80063DC8(CPUState *cpu);
void __wrap_func_80063DC8(CPUState *cpu) {   /* play movie (a0 movie, a1 frames before a button may end it) */
    if ((cpu->pc == 0u || cpu->pc == 0x80063DC8u) && at_intro_mode >= 2 && !at_intro_done && cpu->gpr[4] == 1u &&
        at_r32(0x8009DCB8u) == 9u && at_r32(0x800ABEE0u) == 11u && at_r32(0x800AB854u) == 0u) {
        cpu->pc = cpu->gpr[31]; return;
    }
    __real_func_80063DC8(cpu);
}

void __wrap_func_80070094(CPUState *cpu) {
    if (cpu->pc == 0u && cpu->gpr[31] == AT_VSYNC2_RA) {   /* dev: ATLANTIS_FRAMELOG = per-frame VBlank count */
        static FILE *fl; static int init;
        if (!init) { const char *e = getenv("ATLANTIS_FRAMELOG"); if (e) fl = fopen(e, "w"); init = 1; }
        if (fl) { fprintf(fl, "%u %u %u\n", at_r32(0x80092054u), (unsigned)g_psx_ram[0x95F86], (unsigned)psx_cycle_count); fflush(fl); }
    }
    if (cpu->pc == 0u && cpu->gpr[31] == AT_VSYNC2_RA && cpu->gpr[4] == 2u && at_every_vblank())
        cpu->gpr[4] = 0u;   /* VSync(0): wait for the next VBlank (VSync(1) does not wait at all) */
    __real_func_80070094(cpu);
}

/* Guest RAM helpers (KSEG0 addresses). */
static uint32_t at_r32(uint32_t a) { uint32_t v; memcpy(&v, g_psx_ram + (a & 0x1FFFFFu), 4); return v; }
static inline int16_t  at_r16(uint32_t a) { int16_t v; memcpy(&v, g_psx_ram + (a & 0x1FFFFFu), 2); return v; }
static inline uint8_t  at_r8(uint32_t a)  { return g_psx_ram[a & 0x1FFFFFu]; }
static inline void at_w32(uint32_t a, uint32_t v) { memcpy(g_psx_ram + (a & 0x1FFFFFu), &v, 4); }
static inline void at_w16(uint32_t a, int16_t v)  { memcpy(g_psx_ram + (a & 0x1FFFFFu), &v, 2); }
static inline void at_w8(uint32_t a, uint8_t v)   { g_psx_ram[a & 0x1FFFFFu] = v; }

/* 3. Half-step object physics (with a game frame every VBlank). 0x8003EEB4 integrates one object
 * (a0 = object, its body at object+0x0C; called once per object per frame from 0x8003E9E0):
 *   flag 0x4:        vel.z(+0x20) -= gravity(+0x44)
 *   flag 0x2000000:  pos(+0x00..0x08) += vel(+0x18..0x20)
 *   spin:            spin(+0x30,+0x34) -= sin(angle)>>4 when +0x77 != 0 (a pendulum pull);
 *                    angle(+0x28,+0x2A,+0x2C) += spin(+0x30,+0x34,+0x38); spin cleared unless flag 0x400000
 *   flag 0x800000:   vel *= drag(+0x66)/1024
 *   +0x24 = (horizontal distance moved this frame >> 10)^2
 * The routine is fed half-sized values (half velocity and spin, a quarter of the gravity, the square
 * root of the drag) and the results are scaled back to full-frame units when it has run, so every
 * object moves, falls, turns and slows at the original speed while being updated twice as often. */
static struct {
    int busy;
    uint32_t body;
    int32_t g, lsb[3];
    int16_t drag, spinlsb[3];
    uint8_t pend;
    uint32_t keep_spin;
} at_ph;
/* Behaviour pushes. 0x8003E8F8 updates one object: its behaviour code (type table gp+0x1554 by byte +0xA6,
 * then the callback at +0x34) changes the velocity, then the integrator moves it. The horizontal change the
 * behaviour code made this frame is halved before integrating: a steady push (walking, AI steering) then
 * builds speed at the original rate, and a set speed is still reached. Vertical velocity is left alone, so
 * jumps keep their height (gravity is halved above). */
#define AT_SNAP_N 64
static struct { uint32_t obj, body; int32_t v[2]; int16_t ang[3]; } at_snap[AT_SNAP_N];
static void at_snap_take(uint32_t obj) {
    uint32_t body = at_r32(obj + 0x0C) & 0x1FFFFFFFu;
    unsigned h = (obj >> 2) % AT_SNAP_N;
    if (body == 0 || body >= 0x200000u) { at_snap[h].obj = 0; return; }
    at_snap[h].obj = obj; at_snap[h].body = body;
    at_snap[h].v[0] = (int32_t)at_r32(body + 0x18);
    at_snap[h].v[1] = (int32_t)at_r32(body + 0x1C);
    for (int i = 0; i < 3; i++) at_snap[h].ang[i] = at_r16(body + 0x28 + 2 * i);
}
/* Turns the behaviour code made directly (spinning props add to the angle each frame) are halved too,
 * the shortest way round (angles are 12-bit). */
static void at_snap_angles(unsigned h, uint32_t body) {
    for (int i = 0; i < 3; i++) {
        int16_t nv = at_r16(body + 0x28 + 2 * i), o = at_snap[h].ang[i];
        int d = (int16_t)(uint16_t)(((nv - o) & 0xFFF) << 4) >> 4;
        if (d) at_w16(body + 0x28 + 2 * i, (int16_t)(nv - d + d / 2));
    }
}
/* The object is moved before the drag is applied, so with drag k a steady push a settles at a/(1-k) a frame.
 * Half steps with drag s = sqrt(k) settle at the same speed when the push is a/(1+s): about half. */
static void at_snap_apply(uint32_t obj, uint32_t body, int drag) {
    unsigned h = (obj >> 2) % AT_SNAP_N;
    if (at_snap[h].obj != obj) return;
    at_snap[h].obj = 0;
    at_snap_angles(h, body);
    double p = 0.5;
    if (drag > 0 && drag < 1024) p = 1.0 / (1.0 + sqrt(drag / 1024.0));
    for (int i = 0; i < 2; i++) {
        int32_t v = (int32_t)at_r32(body + 0x18 + 4 * i), o = at_snap[h].v[i];
        at_w32(body + 0x18 + 4 * i, (uint32_t)(o + (int32_t)lrint((v - o) * p)));
    }
}
void __real_func_8003E8F8(CPUState *cpu);
static uint32_t at_upd_ra[8], at_upd_obj[8]; static int at_upd_n;
void __wrap_func_8003E8F8(CPUState *cpu) {
    if (cpu->pc == 0u && at_every_vblank()) {
        at_snap_take(cpu->gpr[4]);
        if (at_upd_n < 8) { at_upd_ra[at_upd_n] = cpu->gpr[31]; at_upd_obj[at_upd_n] = cpu->gpr[4]; at_upd_n++; }
    }
    __real_func_8003E8F8(cpu);
    /* Back in the caller: an object that was not integrated still gets its turns halved. */
    while (at_upd_n > 0 && cpu->pc == at_upd_ra[at_upd_n - 1]) {
        uint32_t obj = at_upd_obj[--at_upd_n]; unsigned h = (obj >> 2) % AT_SNAP_N;
        if (at_snap[h].obj == obj) { at_snap[h].obj = 0; at_snap_angles(h, at_snap[h].body); }
        break;
    }
}

static void at_phys_pre(uint32_t obj) {
    uint32_t body = at_r32(obj + 0x0C);
    if ((body & 0x1FFFFFFFu) == 0 || (body & 0x1FFFFFFFu) >= 0x200000u) { at_ph.busy = 0; return; }
    at_ph.busy = 1; at_ph.body = body;
    at_snap_apply(obj, body, (at_r32(obj) & 0x800000u) ? at_r16(body + 0x66) : 0);
    at_ph.keep_spin = at_r32(obj + 4) & 0x400000u;
    for (int i = 0; i < 3; i++) {
        int32_t v = (int32_t)at_r32(body + 0x18 + 4 * i);
        at_ph.lsb[i] = v & 1; at_w32(body + 0x18 + 4 * i, (uint32_t)(v >> 1));
    }
    at_ph.g = (int32_t)at_r32(body + 0x44);
    at_w32(body + 0x44, (uint32_t)(at_ph.g >> 2));
    at_ph.drag = at_r16(body + 0x66);
    if (at_ph.drag > 0 && at_ph.drag < 1024) {
        double k = sqrt((double)at_ph.drag * 1024.0);
        at_w16(body + 0x66, (int16_t)(k + 0.5));
    }
    /* Pendulum pull, a quarter of it in half units, done here; the routine's own is switched off. */
    at_ph.pend = at_r8(body + 0x77);
    int32_t s[2] = { (int32_t)at_r32(body + 0x30), (int32_t)at_r32(body + 0x34) };
    if (at_ph.pend && at_r8(obj + 0xA6) != 4) {
        for (int i = 0; i < 2; i++) {
            uint16_t ang = (uint16_t)at_r16(body + 0x28 + 2 * i) & 0xFFFu;
            s[i] -= (at_r16(0x8008CF0Cu + 4u * ang) >> 4) / 2;   /* full units: half the pull per half frame */
        }
    }
    at_w8(body + 0x77, 0);
    for (int i = 0; i < 2; i++) { at_ph.spinlsb[i] = (int16_t)(s[i] & 1); at_w32(body + 0x30 + 4 * i, (uint32_t)(s[i] >> 1)); }
    int16_t sz = at_r16(body + 0x38);
    at_ph.spinlsb[2] = (int16_t)(sz & 1); at_w16(body + 0x38, (int16_t)(sz >> 1));
}
static void at_phys_post(void) {
    if (!at_ph.busy) return;
    uint32_t body = at_ph.body; at_ph.busy = 0;
    for (int i = 0; i < 3; i++) {
        int32_t v = (int32_t)at_r32(body + 0x18 + 4 * i);
        at_w32(body + 0x18 + 4 * i, (uint32_t)(v * 2 + at_ph.lsb[i]));
    }
    at_w32(body + 0x44, (uint32_t)at_ph.g);
    at_w16(body + 0x66, at_ph.drag);
    at_w8(body + 0x77, at_ph.pend);
    if (at_ph.keep_spin) {
        for (int i = 0; i < 2; i++) at_w32(body + 0x30 + 4 * i, (uint32_t)((int32_t)at_r32(body + 0x30 + 4 * i) * 2 + at_ph.spinlsb[i]));
        at_w16(body + 0x38, (int16_t)(at_r16(body + 0x38) * 2 + at_ph.spinlsb[2]));
    }
    at_w32(body + 0x24, at_r32(body + 0x24) * 4u);   /* distance moved^2 over a whole frame */
}
void __real_func_8003EEB4(CPUState *cpu);
void __wrap_func_8003EEB4(CPUState *cpu) {
    if (!at_every_vblank()) { __real_func_8003EEB4(cpu); return; }
    if (cpu->pc == 0u) at_phys_pre(cpu->gpr[4]);
    __real_func_8003EEB4(cpu);
    /* Done with the part that moves the object once it leaves the routine's body (its call to
     * 0x80049818, or its return); a time-slice break inside resumes here later. */
    if (cpu->pc < 0x8003EEB4u || cpu->pc >= 0x8003F0FCu) at_phys_post();
}
/* Walk with own slowdown. 0x80012224 (a0 = angles, a1 = push, a2 = body; the guardian robots in Treachery
 * and other characters walking by the generic mover at 0x80011718) halves the horizontal velocity and then
 * adds the push turned by the heading: v = v/2 + P each frame. Taken as a push, the halving made them walk
 * ~6% slow at 60 fps. Here the decay is part of the half step: v = sqrt(1/2) v + P/(1+sqrt(k/2)) (k = drag),
 * which settles at the original speed per original frame, and the result is the baseline for the push
 * scaling above, so it is not scaled again. ATLANTIS_NOVHALF=1 disables. */
static struct { int on; uint32_t ra, body; int32_t v[2]; } at_vh;
void __real_func_80012224(CPUState *cpu);
void __wrap_func_80012224(CPUState *cpu) {
    if (cpu->pc == 0u && at_every_vblank() && !at_vh.on && !getenv("ATLANTIS_NOVHALF")) {
        at_vh.on = 1; at_vh.ra = cpu->gpr[31]; at_vh.body = cpu->gpr[6] & 0x1FFFFFu;
        for (int i = 0; i < 2; i++) at_vh.v[i] = (int32_t)at_r32(at_vh.body + 0x18 + 4 * i);
    }
    __real_func_80012224(cpu);
    if (!at_vh.on || cpu->pc != at_vh.ra) return;
    at_vh.on = 0;
    unsigned h = AT_SNAP_N;
    for (unsigned j = 0; j < AT_SNAP_N; j++)
        if (at_snap[j].obj && (at_snap[j].body & 0x1FFFFFu) == at_vh.body) { h = j; break; }
    if (h == AT_SNAP_N) return;
    uint32_t obj = at_snap[h].obj;
    double k = 0.5;
    if (at_r32(obj) & 0x800000u) {
        int d = at_r16(at_vh.body + 0x66);
        if (d > 0 && d < 1024) k *= d / 1024.0;
    }
    double q = 1.0 / (1.0 + sqrt(k));
    for (int i = 0; i < 2; i++) {
        int32_t v = at_vh.v[i], n = (int32_t)at_r32(at_vh.body + 0x18 + 4 * i);
        int32_t nv = (int32_t)lrint(v * 0.70710678 + (n - v / 2) * q);
        at_w32(at_vh.body + 0x18 + 4 * i, (uint32_t)nv);
        at_snap[h].v[i] = nv;
    }
}

/* 4. Half-step camera. 0x80054FF4 (a0 = point to follow) is the camera's follow step: the camera object
 * (body at gp+0x1FE0) is a spring (vel = (vel + pull) * 0x9999/65536, pos -= vel), the look-at point
 * (camera struct gp+0x1FE4, +0x28..+0x30) eases toward the player by 0x6666/65536 a frame, a zoom value
 * (gp+0x1FA4) steps by 0xCCC, and the view angle (+0x60) is taken from the result. Its constants are in
 * the code, so instead each value is moved half of the way the routine moved it: for a smoothing
 * step x' = Ax + b, (x + x')/2 is the half step to first order (two of them decay as 0.64 where one full
 * step decays as 0.6). */
typedef struct { uint32_t a; int32_t old; uint8_t kind; } AtField;   /* kind 0: word, 1: 12-bit angle (half) */
typedef struct { int active; uint32_t ra; int n; AtField f[16]; } AtHalf;
static void at_half_add(AtHalf *h, uint32_t a, uint8_t kind) {
    if (h->n >= 16 || (a & 0x1FFFFFFFu) >= 0x200000u) return;
    h->f[h->n].a = a; h->f[h->n].kind = kind;
    h->f[h->n].old = kind ? at_r16(a) : (int32_t)at_r32(a);
    h->n++;
}
static void at_half_finish(AtHalf *h) {
    for (int i = 0; i < h->n; i++) {
        AtField *f = &h->f[i];
        if (f->kind) {
            int16_t nv = at_r16(f->a);
            int d = (int16_t)(uint16_t)(((nv - f->old) & 0xFFF) << 4) >> 4;   /* shortest way, -2048..2047 */
            at_w16(f->a, (int16_t)(f->old + d / 2));
        } else {
            int32_t nv = (int32_t)at_r32(f->a);
            at_w32(f->a, (uint32_t)(f->old + (int32_t)(((int64_t)nv - f->old) / 2)));
        }
    }
    h->active = 0;
}
/* Run a guest routine with its state changes halved; finished when control returns to its caller. */
#define __real_at_cam_inner __real_func_80054FF4
#define AT_HALF_WRAP(name, setup_fn)                                             \
    static AtHalf at_h_##name;                                                  \
    void __real_##name(CPUState *cpu);                                          \
    void __wrap_##name(CPUState *cpu) {                                         \
        AtHalf *h = &at_h_##name;                                               \
        if (cpu->pc == 0u && at_every_vblank() && !h->active) {                 \
            h->n = 0; h->ra = cpu->gpr[31]; setup_fn(h); h->active = h->n > 0;        \
        }                                                                       \
        __real_##name(cpu);                                                     \
        if (h->active && cpu->pc == h->ra) at_half_finish(h);                  \
    }

static void at_cam_setup(AtHalf *h) {
    if (getenv("ATLANTIS_NOCAM")) return;   /* experiment switch */
    uint32_t body = at_r32(0x80096BECu), cam = at_r32(0x80096BF0u);
    for (int i = 0; i < 3; i++) at_half_add(h, body + 4u * i, 0);
    for (int i = 0; i < 3; i++) at_half_add(h, body + 0x18u + 4u * i, 0);
    for (int i = 0; i < 3; i++) at_half_add(h, cam + 0x28u + 4u * i, 0);
    at_half_add(h, cam + 0x60u, 1);
    at_half_add(h, 0x80096BB0u, 0);
}
AT_HALF_WRAP(at_cam_inner, at_cam_setup)
/* Development log (ATLANTIS_CAMLOG=file): one line per camera follow step. */
static FILE *at_camlog; static uint32_t at_camlog_ra, at_camlog_tgt[3];
void __wrap_func_80054FF4(CPUState *cpu) {
    static int init; if (!init) { const char *e = getenv("ATLANTIS_CAMLOG"); if (e) at_camlog = fopen(e, "w"); init = 1; }
    if (at_camlog && cpu->pc == 0u) {
        at_camlog_ra = cpu->gpr[31];
        for (int i = 0; i < 3; i++) at_camlog_tgt[i] = at_r32(cpu->gpr[4] + 4u * i);
    }
    __wrap_at_cam_inner(cpu);
    if (at_camlog && at_camlog_ra && cpu->pc == at_camlog_ra) {
        uint32_t m = at_r32(0x80096BE8u), c = at_r32(0x80096BECu), k = at_r32(0x80096BF0u);
        fprintf(at_camlog, "%u %u milo %d %d cam %d %d tgt %d %d look %d %d ang %d head %d\n",
            at_r32(0x80092054u), at_r32(0x8009675Cu),
            (int32_t)at_r32(m) >> 12, (int32_t)at_r32(m + 4) >> 12, (int32_t)at_r32(c) >> 12, (int32_t)at_r32(c + 4) >> 12,
            (int32_t)at_r32(k + 0x1C) >> 12, (int32_t)at_r32(k + 0x20) >> 12,
            (int32_t)at_r32(k + 0x28) >> 12, (int32_t)at_r32(k + 0x2C) >> 12, at_r16(k + 0x60) & 0xFFF, at_r16(m + 0x2C) & 0xFFF);
        at_camlog_ra = 0;
    }
}

/* 5. Animation at the original rate. 0x8003A220 (a0 = object, channel at object+8) advances an animation by
 * one whole frame (+0x20 frame, +0x24 previous, +0x14 event countdown, blends) and poses the model. Frames
 * are whole numbers, so with a game frame every VBlank it runs on every other one: poses change 30 times
 * a second as on the disc while movement and camera run at 60. */
void __real_func_800691D8(CPUState *cpu);
/* The game frame routine 0x800691D8 first adds 1 to the frame count gp+0x1B50 (0x8009675C: sine wobbles,
 * texture cycles, every-4th-frame jobs, timestamps) and 2 to the VBlank ticks gp+0x1B54 (0x80096760: scrolls,
 * timestamps), unless paused (0x80095C51). With a game frame every VBlank the ticks get 1 (they still count
 * VBlanks) and the frame count only moves on the frames that step animation, so both keep the disc's pace. */
static int at_cnt_pending; static uint32_t at_cnt_f, at_cnt_t, at_cnt2;
void __wrap_func_800691D8(CPUState *cpu) {   /* one call a game frame */
    if (cpu->pc == 0u && at_every_vblank()) {
        at_odd ^= 1;
        at_cnt_pending = 1; at_cnt_f = at_r32(0x8009675Cu); at_cnt_t = at_r32(0x80096760u);
        at_cnt2 = at_r32(0x80095F78u);
        /* More counts of frames (gp+0x1370, +0x1374, +0x1FAC), added to at several places in the frame:
         * one added during a frame that did not step animation is taken back when the next one starts. */
        static const uint32_t cnt[3] = { 0x80095F7Cu, 0x80095F80u, 0x80096BB8u };
        static uint32_t last[3]; static int have;
        for (int i = 0; i < 3; i++) {
            uint32_t v = at_r32(cnt[i]);
            if (have && !at_odd && v == last[i] + 1u) at_w32(cnt[i], v - 1u), v--;
            last[i] = v;
        }
        have = 1;
    }
    __real_func_800691D8(cpu);
    if (at_cnt_pending) {
        uint32_t f = at_r32(0x8009675Cu), t = at_r32(0x80096760u);
        if (f == at_cnt_f + 1u && t == at_cnt_t + 2u) {
            at_w32(0x80096760u, t - 1u);
            if (at_odd) at_w32(0x8009675Cu, f - 1u);
            at_cnt_pending = 0;
        } else if (f != at_cnt_f || cpu->pc < 0x800691D8u || cpu->pc > 0x80069210u)
            at_cnt_pending = 0;   /* paused, or past the adds; a time-slice break before them keeps waiting */
    }
}
void __real_func_8003A220(CPUState *cpu);
void __wrap_func_8003A220(CPUState *cpu) {
    if (cpu->pc == 0u && at_odd && at_every_vblank()) { cpu->pc = cpu->gpr[31]; return; }
    __real_func_8003A220(cpu);
}

/* A second frame count, gp+0x136C (0x80095F78: texture cycles /3 /5, flicker &1, scrolls), is added to at
 * 0x80039DE8 in the block 0x80039DDC of func_80039D74 (also entered at 0x80039DD4). On the frames that do not
 * step animation the add is taken back as soon as the routine hands control back. */
static void at_cnt2_fix(void) {
    if (at_odd && at_every_vblank() && at_r32(0x80095F78u) == at_cnt2 + 1u) at_w32(0x80095F78u, at_cnt2);
}
void __real_func_80039D74(CPUState *cpu);
void __wrap_func_80039D74(CPUState *cpu) { __real_func_80039D74(cpu); at_cnt2_fix(); }
void __real_func_80039DD4(CPUState *cpu);
void __wrap_func_80039DD4(CPUState *cpu) { __real_func_80039DD4(cpu); at_cnt2_fix(); }

/* 6. Every other frame: routines that count whole frames down, run as on the disc on the frames that step
 * animation. 0x8003F240: an object's list of timed moves (32-byte entries: a delta added each frame to a
 * part's position and angles while a byte counts down). 0x800244D4: effect items circling a point
 * (angle -= step byte each frame). */
#define AT_EVERY_OTHER(name)                                                        void __real_##name(CPUState *cpu);                                              void __wrap_##name(CPUState *cpu) {                                                 if (cpu->pc == 0u && at_odd && at_every_vblank()) { cpu->pc = cpu->gpr[31]; return; }         __real_##name(cpu);                                                         }
AT_EVERY_OTHER(func_8003F240)
AT_EVERY_OTHER(func_800244D4)

/* 7. CPU time for a game frame every VBlank. The game was written for a frame every two VBlanks; one VBlank
 * of PS1 CPU time does not hold a whole frame, so with a frame every VBlank game.toml [timing] sets
 * guest_cycle_scale (each instruction charged a fraction of its PS1 cost) with guest_cycle_scale_gated: the
 * extra speed applies while the game works and not while it waits. VSync's wait helper v_wait(target, a1) at
 * 0x8007020C spins until the VBlank count (0x80092054) reaches target and gives up after a1 << 15 loop
 * turns: counted in turns, not time, so a faster clock gives up early. Its budget grows with the scale, and
 * a wait for a later VBlank shuts the gate (spinning faster gains nothing); each VBlank opens it again. */
void psx_guest_cycle_scale_gate_open(int open);
void psx_guest_cycle_scale_set(uint32_t scale);
void psx_guest_cycle_scale_set_gated(int gated);
/* 7b. The same while a frame is every two VBlanks. Scenes that show a lot (the stage-intro fly-outs) take
 * more than two VBlanks of PS1 CPU time on some frames (0x80062EE4 unpacking data in the intros: 3-5
 * VBlanks), so the game mixes 2-VBlank frames with long ones: choppy camera moves.
 * A gated scale of 4 by default (ATLANTIS_CPU=1 is the PS1's speed) lets such frames finish in time;
 * waits still run at full cost, so the game's pace stays a frame every two VBlanks. */
static int at_cpu_boost(void) {
    static int scale = -1;
    if (scale < 0) {
        const char *e = getenv("ATLANTIS_CPU");
        scale = e ? atoi(e) : 4;
        if (at_every_vblank() && !e) scale = 0;          /* game.toml [timing] has the 60 fps value */
        if (scale > 64) scale = 64;
        if (scale >= 1) { psx_guest_cycle_scale_set((uint32_t)scale); psx_guest_cycle_scale_set_gated(1); }
        fprintf(stdout, "atlantis: guest CPU scale %d\n", scale); fflush(stdout);
    }
    return at_every_vblank() || scale > 1;
}
void __real_func_8007020C(CPUState *cpu);
void __wrap_func_8007020C(CPUState *cpu) {
    if (cpu->pc == 0u && at_cpu_boost()) {
        cpu->gpr[5] <<= 6;   /* covers the largest scale (64) */
        if ((int32_t)at_r32(0x80092054u) < (int32_t)cpu->gpr[4]) psx_guest_cycle_scale_gate_open(0);
    }
    __real_func_8007020C(cpu);
}
/* 7d. No spinning in VSync. v_wait keeps its timeout count on the stack (sp+16), so every turn stores and the
 * runtime's idle skip (no stores allowed) never took it: the rest of every frame was emulated turn by turn, and
 * the CPU boost made that four times as many turns. The same skip for this one loop: at its head 0x80070234,
 * once turns repeat exactly (same registers, one store, no MMIO, the count one lower, the same cycles), guest
 * time moves to the next device event in whole turns and the count drops by as many, as if they had run.
 * ATLANTIS_WAITSKIP=0 turns it off. */
extern int g_psx_call_bail, g_precise_mode, g_ls_mode, g_ls_replay_active;
extern uint64_t g_guest_store_count, g_mmio_access_count;
int psx_get_in_exception(void);
int psx_idle_skip_is_enabled(void);
uint32_t psx_idle_cycles_to_next_observable_event(void);
void psx_advance_cycles(uint32_t cycles);
uint64_t at_wait_skips, at_wait_turns;
static int at_wait_skip(CPUState *cpu) {
    static uint32_t gpr[32], hi, lo, count, quantum; static int have, streak;
    static uint64_t cyc, stores, mmio;
    const uint32_t slot = cpu->gpr[29] + 16u, n = at_r32(slot);
    const uint64_t now = psx_cycle_count;
    int same = have && g_guest_store_count == stores + 1u && g_mmio_access_count == mmio && n == count - 1u &&
               cpu->hi == hi && cpu->lo == lo && now > cyc && now - cyc <= 32768u;
    for (int i = 1; same && i < 32; i++) same = cpu->gpr[i] == gpr[i];
    const uint32_t q = same ? (uint32_t)(now - cyc) : 0u;
    streak = same && q == quantum ? streak + 1 : 0;
    quantum = q;
    if (!same) { for (int i = 1; i < 32; i++) gpr[i] = cpu->gpr[i]; hi = cpu->hi; lo = cpu->lo; }
    have = 1; count = n; cyc = now; stores = g_guest_store_count; mmio = g_mmio_access_count;
    if (streak < 4) return 0;
    const uint32_t dist = psx_idle_cycles_to_next_observable_event();
    if (dist <= q) return 0;                       /* one real turn reaches it */
    uint32_t k = (dist + q - 1u) / q;
    if ((int32_t)n < 3) return 0;                  /* the timeout itself always runs */
    if (k > n - 2u) k = n - 2u;
    if ((uint64_t)k * q > 1200000u) return 0;
    at_w32(slot, n - k);
    at_wait_skips++; at_wait_turns += k;
    have = 0; streak = 0;                          /* the event may have changed anything: learn again */
    psx_advance_cycles(k * q);
    return 1;
}
void __real_psx_idle_note_check(CPUState *cpu, uint32_t check_pc);
void __wrap_psx_idle_note_check(CPUState *cpu, uint32_t check_pc) {
    static int on = -1;
    if (check_pc == 0x80070234u && g_psx_ram) {
        if (on < 0) { const char *e = getenv("ATLANTIS_WAITSKIP"); on = !(e && !strcmp(e, "0")); }
        if (on && psx_idle_skip_is_enabled() && !g_ls_replay_active && !psx_get_in_exception() && !g_psx_call_bail &&
            !g_precise_mode && !g_ls_mode && at_wait_skip(cpu)) return;
    }
    __real_psx_idle_note_check(cpu, check_pc);
}
/* 8. Fast loading (default on; ATLANTIS_FAST_LOADING=0 or the PC menu's LOADING row turns it off).
 * The game paces its own loads, a block about every 22 frames (a level: ~600 VBlanks, 10 s, whatever the
 * drive's speed: 2x and 4x drives measured the same), so the lever is the runtime's turbo loads: while the
 * drive streams data the guest is not held to the wall clock. Every VBlank, timer and disc deadline still
 * happens in order, so the game sees the same machine, only sooner (a level 10.0 s -> 2.6 s, title ->
 * Options 1.8 -> 0.6 s of reading). Not while a read is armed with XA/FMV mode bits: the Options screen's
 * speech and each level's music start just after its load are XA reads (mode 0xE8) that briefly look like
 * data, and turbo there would make the professor or the stage intro jump ahead; real loads read in mode
 * 0xA0. The CPU boost (7b) is off while turbo runs: loads do not need it and it slows the unpaced run
 * (3.2 s -> 2.6 s for a level). */
extern int g_turbo_loads_enabled;
int fntrace_is_game_started(void);
#include "mdec.h"    /* mdec_recently_active */
#include "cdrom.h"   /* cdrom_load_in_progress, cdrom_xa_stream_active, cdrom_debug_snapshot */
static int at_fast = -1;
int at_fast_loading_on(void) {
    if (at_fast < 0) { const char *e = getenv("ATLANTIS_FAST_LOADING"); at_fast = !(e && !strcmp(e, "0")); }
    return at_fast;
}
void at_set_fast_loading(int on) {   /* PC menu */
    at_fast = on ? 1 : 0;
    fprintf(stdout, "atlantis: fast loading %s\n", on ? "on" : "off"); fflush(stdout);
}
static int at_loading_turbo(void) {   /* once a VBlank: 1 while turbo may be running */
    /* Not the runtime's cdrom_fmv_stream_pending(): it also counts mode bit 0x20 (whole 2340-byte
     * sectors), which every Atlantis data load sets (0xA0); only the XA bit 0x40 marks speech/music/movies. */
    CDROMDebugState cd; cdrom_debug_snapshot(&cd);
    /* Loading screens only. The levels also read their next area (53 blocks) while the player walks: turbo there
     * froze the picture for a third of a second and skipped the game ahead, seen as a hang. State 2 = play,
     * 4 = pause, 5 = backpack, in levels 2..14. */
    const uint8_t lv = g_psx_ram ? g_psx_ram[0x95A1Eu] : 0, st = g_psx_ram ? g_psx_ram[0x95F86u] : 0;
    const int in_play = lv >= 2 && lv <= 14 && (st == 2 || st == 4 || st == 5) && !getenv("ATLANTIS_OLDTURBO");
    g_turbo_loads_enabled = !in_play && at_fast_loading_on() && fntrace_is_game_started()
                         && !cdrom_xa_stream_active() && !(cd.mode_reg & 0x40u);
    return g_turbo_loads_enabled && cdrom_load_in_progress();
}

/* 9. Even movie pacing. The movie player decodes a frame as soon as its data is in from the disc and
 * shows it at once (GP1(05h), double-buffered). Video and XA audio sectors are interleaved, so the data
 * of every fourth frame of the 15 fps films is complete a VBlank early: frames stayed on screen
 * 4, 4, 4, 3, 5 VBlanks, a hitch every quarter second (on the PlayStation the decode itself took long
 * enough to hide it). The game cannot simply flip later: it decodes the next frame bit by bit into the
 * buffer it believes is hidden. So the 24-bit present (the movies' path) keeps a copy of the picture it
 * last showed, and when the display start changes one present before the movie's usual step, it shows
 * that copy once more; the new picture follows at the next present, on the beat.
 * ATLANTIS_MOVIE_PACE=0 turns it off. */
void __real_gl_renderer_present(const uint32_t *pixels, int src_w, int src_h, int linear, int force_4_3, int content_w);
void __wrap_gl_renderer_present(const uint32_t *pixels, int src_w, int src_h, int linear, int force_4_3, int content_w) {
    static int on = -1, n_hist, held;
    static uint32_t *copy; static size_t copy_cap; static int copy_w, copy_h;
    static uint32_t disp, since, hist[8];
    if (on < 0) { const char *e = getenv("ATLANTIS_MOVIE_PACE"); on = !(e && !strcmp(e, "0")); }
    GpuDisplayInfo di; gpu_get_display_info(&di);
    const uint32_t cur = di.display_x | (di.display_y << 10);
    const size_t n = (src_w > 0 && src_h > 0) ? (size_t)src_w * (size_t)src_h : 0;
    if (!on || !pixels || !n || !di.depth24 || !mdec_recently_active(30)) {
        n_hist = 0; held = 0; disp = cur; since = 0; copy_w = 0;
        __real_gl_renderer_present(pixels, src_w, src_h, linear, force_4_3, content_w);
        return;
    }
    since++;
    if (cur != disp && !held && copy_w == src_w && copy_h == src_h) {
        uint32_t step = 0;   /* the usual step: the most common of the last 8 */
        for (int i = 0, best = 0; i < 8 && i < n_hist; i++) {
            int c = 0; for (int j = 0; j < 8 && j < n_hist; j++) c += hist[j] == hist[i];
            if (c > best) { best = c; step = hist[i]; }
        }
        if (n_hist >= 4 && step >= 3 && step <= 8 && since + 1 == step) {
            held = 1;   /* early: the last picture once more */
            __real_gl_renderer_present(copy, src_w, src_h, linear, force_4_3, content_w);
            return;
        }
    }
    if (cur != disp) { hist[n_hist & 7] = since; n_hist++; since = 0; disp = cur; }
    held = 0;
    if (copy_cap < n) { free(copy); copy = (uint32_t *)malloc(n * 4); copy_cap = copy ? n : 0; }
    if (copy) { memcpy(copy, pixels, n * 4); copy_w = src_w; copy_h = src_h; }
    __real_gl_renderer_present(pixels, src_w, src_h, linear, force_4_3, content_w);
}

void __real_psx_guest_cycle_scale_vblank(void);
static void at_apply_aspect(void);
static void at_frozen_vblank(void);
void at_prompts_vblank(void);
void at_ach_vblank(void);       /* at_achievements.c */
void at_pcmenu_vblank(void);

/* 7c. Performance in the log. Once at start the host (Windows, or Wine/Proton and the Steam Deck), then
 * a line a minute in runtime.log: guest VBlanks a second, how many host VBlanks ran late and the
 * longest, the game's frame rate and its gaps, the render scale. A stutter report then says whether the
 * game fell behind (and where: films or play) or the screen did. */
typedef struct { int level, ceiling, pending; uint64_t steps, deferred, refused; int last_from, last_to;
                 double last_ms, last_prep_ms, last_seed_ms, last_rects_ms, last_wide_ms; int last_rects;
                 uint64_t hr_reallocs, wide_reallocs; } AtDynresStats;   /* = GlDynresStats (gpu_gl_renderer.h) */
void gl_renderer_dynres_stats(AtDynresStats *out);
#ifdef _WIN32
__declspec(dllimport) void *__stdcall GetModuleHandleA(const char *name);
__declspec(dllimport) void *__stdcall GetProcAddress(void *module, const char *name);
#endif
static void at_host_note(void) {
    const char *wine = NULL, *sys = NULL;
#ifdef _WIN32
    void *nt = GetModuleHandleA("ntdll.dll");
    if (nt) {
        const char *(*gv)(void) = (const char *(*)(void))GetProcAddress(nt, "wine_get_version");
        void (*hv)(const char **, const char **) = (void (*)(const char **, const char **))GetProcAddress(nt, "wine_get_host_version");
        if (gv) wine = gv();
        if (hv) { const char *rel = NULL; hv(&sys, &rel); }
    }
#endif
    const char *deck = getenv("SteamDeck"), *proton = getenv("STEAM_COMPAT_DATA_PATH");
    if (wine) printf("atlantis: host Wine %s on %s%s%s\n", wine, sys ? sys : "?", proton ? " (Proton)" : "",
                     deck && !strcmp(deck, "1") ? ", Steam Deck" : "");
    else printf("atlantis: host Windows\n");
    fflush(stdout);
}
#ifdef AT_DEV_BUILD
/* Testing: ATLANTIS_SLOW=70 holds the game at 70% speed, as a PC that can't keep up would. */
static void at_slow_vblank(void) {
    static double next; static int pct = -1;
    if (pct < 0) { const char *e = getenv("ATLANTIS_SLOW"); pct = e ? atoi(e) : 0; }
    if (pct < 5 || pct > 99) return;
    for (;;) {
        struct timespec ts; timespec_get(&ts, TIME_UTC);
        const double now = ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
        if (now < next && next - now < 1000.0) continue;
        next = (now - next > 100.0 || next - now > 1000.0 ? now : next) + 100000.0 / 60.0 / pct;
        return;
    }
}
#endif
static void at_perf_vblank(int movie) {
    static double t0, last; static int init, calls, film, late25, late50, gaps50; static double worst;
    static uint32_t gf_last; static double gf_t; static uint64_t steps0; static int frames;
    struct timespec ts; timespec_get(&ts, TIME_UTC);
    const double now = ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
    const uint32_t gf = at_r32(0x8009675Cu);
    if (!init) { init = 1; at_host_note(); t0 = last = gf_t = now; gf_last = gf; return; }
    const double dt = now - last; last = now; calls++;
    if (dt > 25.0) late25++;
    if (dt > 50.0) late50++;
    if (dt > worst) worst = dt;
    film += movie != 0;
    if (gf != gf_last) { if (!movie && gf - gf_last == 1u && now - gf_t > 50.0) gaps50++; frames += gf - gf_last == 1u; gf_last = gf; gf_t = now; }
    if (now - t0 < 60000.0) return;
    const double secs = (now - t0) / 1000.0;
    AtDynresStats ds; memset(&ds, 0, sizeof ds); gl_renderer_dynres_stats(&ds);
    printf("atlantis: last %.0f s: %.1f VBlanks/s (%d in films), late VBlanks >25 ms %d, >50 ms %d, longest %.0f ms; "
           "game %.1f frames/s, gaps >50 ms %d; render scale %dx of %dx, %llu changes\n",
           secs, calls / secs, film, late25, late50, worst, frames / secs, gaps50,
           ds.level, ds.ceiling, (unsigned long long)(ds.steps - steps0));
    fflush(stdout);
    t0 = now; calls = film = late25 = late50 = gaps50 = frames = 0; worst = 0; steps0 = ds.steps;
}

void __wrap_psx_guest_cycle_scale_vblank(void) {
    if (g_psx_ram) at_intro_skip();
    at_pcmenu_vblank();
    at_apply_aspect();
    at_frozen_vblank();
    at_prompts_vblank();
    at_ach_vblank();
    const int loading = at_loading_turbo();
    /* Not while a movie plays (a colour MDEC decode in the last half second): the player decodes as fast
     * as it is let and paces itself, so the boost only cost host time, and the game fell to ~44 VBlanks a
     * second (the opening film at 11 frames a second in uneven steps instead of a steady 15). */
    const int movie = mdec_recently_active(30);
#ifdef AT_DEV_BUILD
    at_slow_vblank();
#endif
    if (g_psx_ram) at_perf_vblank(movie);
    if (g_psx_ram) {   /* dev: ATLANTIS_MOVIELOG = per-VBlank timeline (movie frame, level byte at the end) */
        static FILE *ml; static int init;
        if (!init) { const char *e = getenv("ATLANTIS_MOVIELOG"); if (e) ml = fopen(e, "w"); init = 1; }
        if (ml) {
            struct timespec ts; timespec_get(&ts, TIME_UTC);
            GpuDisplayInfo di; gpu_get_display_info(&di);
            fprintf(ml, "%u %u %u %.3f %llu %u %u %d %u %u\n", at_r32(0x80092054u), at_r32(0x80096678u), mdec_get_decode_count(),
                    ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6, (unsigned long long)psx_cycle_count, di.display_x, di.display_y, movie, (unsigned)g_psx_ram[0x95F86], at_r32(0x8009675Cu));
        }
    }
    /* Not before the game's own code runs: the BIOS boot (logo, reading SYSTEM.CNF) waits on disc
     * timing by spinning, and with the boost it never got past its first disc read (black screen). */
    if (g_psx_ram) psx_guest_cycle_scale_gate_open(fntrace_is_game_started() && at_cpu_boost() && !loading && !movie);
    __real_psx_guest_cycle_scale_vblank();
}

/* 4b. Camera swing. The camera's target chooser 0x800541C8 keeps the target on a leash from the player (yaw
 * from him to the last target) and, while the flags gp+0x1F94 & 0x101 / 0x202 are set (moving sideways), turns
 * that yaw by the step gp+0x1F88 each update: the camera swings round behind him and he, steering relative to
 * the camera, circles with it. With an update every VBlank the step is halved for the chooser's run (odd steps
 * alternate their rounding), so the swing keeps the disc's pace. */
static int at_swing_on; static uint32_t at_swing_ra; static int32_t at_swing_keep;
void __real_func_800541C8(CPUState *cpu);
void __wrap_func_800541C8(CPUState *cpu) {
    if (cpu->pc == 0u && at_every_vblank() && !at_swing_on && !getenv("ATLANTIS_NOSWING")) {
        at_swing_keep = (int32_t)at_r32(0x80096B94u);
        at_swing_on = 1; at_swing_ra = cpu->gpr[31];
        at_w32(0x80096B94u, (uint32_t)((at_swing_keep + (at_odd ? 1 : 0)) >> 1));
    }
    __real_func_800541C8(cpu);
    if (at_swing_on && cpu->pc == at_swing_ra) {
        at_swing_on = 0;
        at_w32(0x80096B94u, (uint32_t)at_swing_keep);
    }
}

/* 6. Widescreen (ATLANTIS_ASPECT = 16:9 | 21:9; default 4:3). The runtime's native-wide mode renders the
 * extra width beside the 512 x 256 picture (gameplay frames: [widescreen] gte_game_mode; menus, cards and
 * movies stay 4:3). The game's own culling is widened in three places:
 *   - the 3D renderers' "all corners left of 0 / right of 511" rejects (recipe/widescreen-cull.toml,
 *     branch_keep_sites; kept while wide);
 *   - the room portal walk 0x8005C828: the root room's screen rectangle, set to (0,0,511,255) at 0x8005CDC0
 *     and handed in by 0x8005CE50, is widened by the live margin here. Rooms seen through doorways are
 *     clipped to it, and objects (0x80045770) and room boxes (0x80045044) are tested against these
 *     rectangles, so everything inside the wide frame is drawn and culling still works beyond it.
 * The window is reshaped to the aspect (it opens at 4:3). */
int psx_ws_x_margin(void);
int psx_debug_display_aspect(int num, int den, int adaptive);
void psx_mod_set_world_scene_predicate(int (*predicate)(void));
void at_window_fit_aspect(int n, int d);
void pgxp_set_preserve_projection(int enabled);
void pgxp_set_tolerance(float pixels);
void psx_mod_set_native_wide_projection_correction(int enabled);
/* A level is on screen (also while paused or in the backpack, which draw over the still world): level byte
 * 0x80095A1E is a playable level (2..14) and the game state 0x80095F86 is 2 (play), 4 (pause) or 5
 * (backpack); 3 is the front end, 6 loading. Without this those menus, which stop the 3D, went 4:3. */
static int at_world_scene(void) {
    if (!g_psx_ram) return 0;
    const uint8_t lv = at_r8(0x80095A1Eu), st = at_r8(0x80095F86u);
    return lv >= 2 && lv <= 14 && (st == 2 || st == 4 || st == 5);
}
/* The front end (level byte outside 2..14: title, menus, intro movies) is 4:3 art and video with
 * nothing past its edges: present it native 4:3, with the blurred side fill (at_ws_fill in the
 * renderer copy, runtime-CMakeLists.txt) instead of black bars. Native 4:3 also renders it without
 * the wide offset, so the stone-door transition stays inside the 4:3 picture as on the PS1. */
void gpu_ws_set_native_scene_predicate(int (*predicate)(void));
extern int at_menu_fill, at_movie_zoom;
static int at_wide;   /* a wide aspect is on */
static int at_front_end(void) {
    if (!g_psx_ram) return 0;
    const uint8_t lv = at_r8(0x80095A1Eu);
    return lv < 2 || lv > 14;
}
static int at_asp_n = 4, at_asp_d = 3;
/* Any time (the PC menu, at_pcmenu.c): 4:3 or a wider n:d. */
void at_set_aspect(int n, int d) {
    static int preds;
    const int wide = n > 0 && d > 0 && n * 3 > d * 4;
    if (!wide) { n = 4; d = 3; }
    if (wide && !preds) {
        psx_mod_set_world_scene_predicate(at_world_scene);
        gpu_ws_set_native_scene_predicate(at_front_end);
        preds = 1;
    }
    int ok = psx_debug_display_aspect(n, d, 0);
    if (ok) { at_window_fit_aspect(n, d); at_wide = wide; at_asp_n = n; at_asp_d = d; }
    fprintf(stdout, "atlantis: aspect %d:%d %s\n", n, d, ok ? "on" : "refused"); fflush(stdout);
}
/* 0 4:3, 1 16:9 (or another wide one), 2 21:9: the PC menu's rows. */
int at_aspect_index(void) {
    if (!at_wide) return 0;
    return at_asp_n * 9 >= at_asp_d * 21 ? 2 : 1;
}
static void at_apply_aspect(void) {
    static int done; if (done) return; done = 1;
    psx_mod_set_native_wide_projection_correction(1);   /* section 6c; its clipping applies while wide */
    pgxp_set_tolerance(-1.0f);   /* the default, 0.5, put every corner past half a pixel back on a whole one: wobble and cracks */
    pgxp_set_preserve_projection(1);   /* unclipped neighbours exact too, or hairline cracks open beside clipped pieces */
    const char *e = getenv("ATLANTIS_ASPECT"); int n = 4, d = 3;
    if (e && sscanf(e, "%d:%d", &n, &d) == 2 && n > 0 && d > 0 && n * 3 > d * 4) at_set_aspect(n, d);
}
uint16_t psx_read_half(uint32_t addr);
void psx_write_half(uint32_t addr, uint16_t val);
void __real_func_8005C828(CPUState *cpu);
void __wrap_func_8005C828(CPUState *cpu) {
    if (cpu->pc == 0u && cpu->gpr[31] == 0x8005CE50u) {
        /* The rectangle is on the stack, which this game keeps in the scratchpad: use the bus. */
        const int m = psx_ws_x_margin();
        const uint32_t r = cpu->gpr[5];
        if (m > 0 && psx_read_half(r) == 0 && psx_read_half(r + 4) == 0x1FF) {
            psx_write_half(r, (uint16_t)-m);
            psx_write_half(r + 4, (uint16_t)(0x1FF + m));
        }
    }
    __real_func_8005C828(cpu);
}

/* The doorway test 0x8005C2F8, for a doorway partly behind the camera: it is off screen when all four corners
 * are beyond 3 x depth on one side. The 4:3 picture's edge is at 256 / 97 = 2.6 x depth, 16:9's at 3.5, so the
 * next room vanished while still in the sides (issue #1, Fire: a wall and 220 polygons behind it). For
 * such a doorway the camera's sideways axis is scaled by the picture's width during the test; it takes no screen
 * position from it then. Like 0x8005B430 it runs in pieces, so the axis is put back when it returns to its caller. */
void __real_func_8005C2F8(CPUState *cpu);
static uint32_t at_door_ra, at_door_keep[3];
void __wrap_func_8005C2F8(CPUState *cpu) {
    if (cpu->pc == 0u || cpu->pc == 0x8005C2F8u) {
        static int old = -1;
        if (old < 0) old = getenv("ATLANTIS_OLDDOOR") != NULL;
        const int m = old ? 0 : psx_ws_x_margin();
        at_door_ra = 0;
        if (m > 0) {
            const uint32_t q = cpu->gpr[4] + 8u, r0 = cpu->gte_ctrl[0], r1 = cpu->gte_ctrl[1];
            const uint32_t r3 = cpu->gte_ctrl[3], r4 = cpu->gte_ctrl[4];
            int behind = 0;
            for (uint32_t i = 0; i < 4; i++) {
                int64_t d[3];
                for (uint32_t k = 0; k < 3; k++) d[k] = (int32_t)(at_r32(q + i * 12u + k * 4u) - at_r32(0x80096FE0u + k * 4u));
                behind += (int16_t)r3 * d[0] + (int16_t)(r3 >> 16) * d[1] + (int16_t)r4 * d[2] + (int64_t)(int32_t)cpu->gte_ctrl[7] * 4096 < 0;
            }
            if (behind > 0 && behind < 4) {
                const int w = 256 + m;
                at_door_keep[0] = r0; at_door_keep[1] = r1; at_door_keep[2] = cpu->gte_ctrl[5]; at_door_ra = cpu->gpr[31];
                cpu->gte_ctrl[0] = (uint32_t)(uint16_t)((int16_t)r0 * 256 / w) | ((uint32_t)(uint16_t)((int16_t)(r0 >> 16) * 256 / w) << 16);
                cpu->gte_ctrl[1] = (uint32_t)(uint16_t)((int16_t)r1 * 256 / w) | (r1 & 0xFFFF0000u);
                cpu->gte_ctrl[5] = (uint32_t)((int64_t)(int32_t)at_door_keep[2] * 256 / w);
            }
        }
    }
    __real_func_8005C2F8(cpu);
    if (at_door_ra && cpu->pc == at_door_ra) {
        at_door_ra = 0;
        cpu->gte_ctrl[0] = at_door_keep[0]; cpu->gte_ctrl[1] = at_door_keep[1]; cpu->gte_ctrl[5] = at_door_keep[2];
    }
}

/* Pause and backpack in widescreen. Those screens clear the frame and redraw the frozen game
 * picture from a 512-wide grey copy in RAM, tinted by the sprite colour, so the side bands of
 * the wide surface came out black. On the first clear of each buffer after the screen opens,
 * the sides still hold that buffer's last game frame: they are kept (renderer op 0x10), then
 * drawn back after every clear, made grey and tinted the way the game makes the middle (0x20),
 * while the screen stays open. A tint is the game's sprite colour 0xBBGGRR, 0x80 = 1.0: pause 0x804080, backpack
 * 0x808040 (read from captured frames). */
void gr_wide_clear_margins(int base_x, int y, int h, uint16_t color, int sides);
void __real_gr_wide_clear(int base_x, int y, int h, uint16_t color);
static uint32_t at_frozen_tint(void) {
    if (!g_psx_ram) return 0;
    const uint8_t lv = at_r8(0x80095A1Eu), st = at_r8(0x80095F86u);
    if (lv < 2 || lv > 14) return 0;
    if (st == 4) return 0x804080u;     /* pause */
    if (st == 5) return 0x808040u;     /* backpack */
    return 0;
}
static int at_kept[4], at_nkept;
static int at_frz_grace;   /* vblanks a frame kept at 0x8005B430 survives before the menu state */
static uint16_t at_tint5(uint32_t tint) {
    return (uint16_t)(((tint >> 3) & 31) | (((tint >> 11) & 31) << 5) | (((tint >> 19) & 31) << 10));
}
/* Every frame: gameplay frames never clear, so the kept frame is let go here once the screen
 * has closed (a later pause, maybe in another level, keeps its own). */
static void at_frozen_vblank(void) {
    if (at_frozen_tint()) at_frz_grace = 0;
    else if (at_frz_grace > 0) at_frz_grace--;
    else at_nkept = 0;
    at_menu_fill = at_wide && at_front_end();
    at_movie_zoom = at_wide;
}
void __wrap_gr_wide_clear(int base_x, int y, int h, uint16_t color) {
    int *const kept = at_kept;
    const uint32_t tint = psx_ws_x_margin() > 0 ? at_frozen_tint() : 0;
    if (!tint) {
        if (!at_frz_grace) at_nkept = 0;
        __real_gr_wide_clear(base_x, y, h, color);
        return;
    }
    int have = 0;
    for (int i = 0; i < at_nkept; i++) have |= kept[i] == base_x;
    if (!have && at_nkept < 4) {
        /* Fallback (normally 0x8005B430 kept the frame already). The two buffers are the
         * halves of one surface (rows 0 and 256): keep the displayed half, the last frame
         * shown, and draw both halves from it, so nothing flickers. */
        gr_wide_clear_margins(base_x, y < 256 ? 256 : 0, 256, 0, 0x10);
        kept[at_nkept++] = base_x;
    }
    __real_gr_wide_clear(base_x, y, h, color);
    gr_wide_clear_margins(base_x, y, h, at_tint5(tint), 0x20);
}
/* High internal resolution. The game's frozen picture is a 1x grey copy of the screen: made by
 * 0x8005B430 (StoreImage of the half it has just drawn, rows from the draw area) and drawn every
 * frame by 0x8005B5D0 as eight 64x256 8-bit sprites, before the HUD and menu. Both run in
 * pieces (each call they make returns to the dispatcher, which resumes them inside their body),
 * so the end of a call is the piece that returns to the caller's ra.
 *  - When 0x8005B430 ends, the half it copied is kept at the internal resolution (op 0x10).
 *  - While 0x8005B5D0 runs, each of its sprites is replaced by the same columns of the kept
 *    frame, grey and tinted like the game's (op 0x80), in the same place in the draw order, so
 *    the HUD and menu still go on top. The side bands are drawn at every clear (op 0x20). */
void gr_get_draw_area(int *x1, int *y1, int *x2, int *y2);
void __real_func_8005B430(CPUState *cpu);
static uint32_t at_b430_ra;
static int at_b430_y;
void __wrap_func_8005B430(CPUState *cpu) {
    const uint32_t in = cpu->pc;
    if (in < 0x8005B434u || in >= 0x8005B5D0u) {   /* a fresh call: the half the game copies */
        int dx1 = 0, dy1 = 0, dx2 = 0, dy2 = 0;
        gr_get_draw_area(&dx1, &dy1, &dx2, &dy2);
        at_b430_y = dy1 >= 256 ? 256 : 0;
        at_b430_ra = cpu->gpr[31];
    }
    __real_func_8005B430(cpu);
    if (!at_b430_ra || cpu->pc != at_b430_ra) return;
    at_b430_ra = 0;
    if (!at_wide || psx_ws_x_margin() <= 0) return;
    GpuDisplayInfo di;
    gpu_get_display_info(&di);
    if (di.disabled || di.depth24) return;
    const int base_x = (int)di.display_x;
    at_nkept = 0;
    gr_wide_clear_margins(base_x, at_b430_y, 256, 0, 0x10);
    at_kept[at_nkept++] = base_x;
    at_frz_grace = 30;
}
void __real_gr_draw_textured_rect(int x, int y, int w, int h, int u, int v, uint16_t cx, uint16_t cy, uint16_t tp);
extern int at_frz_rect_x, at_frz_rect_w;
static int at_in_b5d0;
int at_prompts_cell(int x, int y, int w, int h, int u, int v, int cx, int cy, unsigned tp);
int at_prompts_sprite(int x, int y, int w, int h, int u, int v, unsigned tp);
void __wrap_gr_draw_textured_rect(int x, int y, int w, int h, int u, int v, uint16_t cx, uint16_t cy, uint16_t tp) {
    if (at_prompts_cell(x, y, w, h, u, v, cx, cy, tp)) return;   /* PC button prompts (at_prompts.c) */
    if (at_prompts_sprite(x, y, w, h, u, v, tp)) return;           /* the front end's icon sprites */
    if (at_in_b5d0 && at_nkept && w == 64 && h == 256 && (tp & 0x180) == 0x080 &&
        psx_ws_x_margin() > 0) {
        const uint32_t tint = at_frozen_tint();
        if (tint) {
            at_frz_rect_x = x; at_frz_rect_w = w;
            gr_wide_clear_margins(at_kept[0], y, h, at_tint5(tint), 0x80);
            return;
        }
    }
    __real_gr_draw_textured_rect(x, y, w, h, u, v, cx, cy, tp);
}
void __real_func_8005B5D0(CPUState *cpu);
static uint32_t at_b5d0_ra;
void __wrap_func_8005B5D0(CPUState *cpu) {
    const uint32_t in = cpu->pc;
    if (in < 0x8005B5D4u || in >= 0x8005B800u) { at_b5d0_ra = cpu->gpr[31]; at_in_b5d0 = 1; }
    __real_func_8005B5D0(cpu);
    if (at_b5d0_ra && cpu->pc == at_b5d0_ra) { at_b5d0_ra = 0; at_in_b5d0 = 0; }
}

/* 6b. The sky. 0x8004F320 (a0 = sky mesh, a1 = packet pointer; returns the new pointer) draws the sky
 * dome as 64 cells of Gouraud strips. The GTE cannot draw a triangle that reaches behind the camera (it
 * clamps the corners to +-1024) and the GPU drops one wider than 1023 pixels, so the game skipped every
 * cell with its last corner behind the camera and any cell beside the 512-wide picture: holes at the edges,
 * largest when looking up, also at 4:3. Here each triangle is clipped properly to the
 * picture (as wide as it is now) and written as the same packets, so nothing is missing or clamped.
 *   cell table: 64 words at r32(mesh + 12) + mesh + 12, each the offset of a cell from itself (0 = none);
 *   strips at cell + 0x14, vertices of 8 bytes: x 9 bits at 2, y 10 at 12, z 10 at 22, then the colour.
 *   Low bits: first vertex bit 0 = winding; second = steps nearer in the ordering table; later ones
 *   bit 0 = repeat the middle vertex (turns the strip), bit 1 = the strip goes on; -1 ends the list. */
void pgxp_gte_push_sxy(int32_t x16, int32_t y16, uint16_t sz3, uint32_t packed);
void pgxp_store_gte_reg(uint32_t addr, uint8_t reg);
typedef struct { float x, y, z, r, g, b; } AtSkyV;
static float at_sky_dist(const AtSkyV *v, int plane, const float *k) {
    switch (plane) {
    case 0: return v->z - 1.0f;
    case 1: return v->x - k[0] * v->z;     /* left   */
    case 2: return k[1] * v->z - v->x;     /* right  */
    case 3: return v->y - k[2] * v->z;     /* top    */
    default: return k[3] * v->z - v->y;    /* bottom */
    }
}
static int at_sky_clip(AtSkyV *p, int n, const float *k) {
    AtSkyV q[12];
    for (int pl = 0; pl < 5 && n; pl++) {
        int m = 0;
        for (int i = 0; i < n; i++) {
            const AtSkyV *a = &p[i], *b = &p[(i + 1) % n];
            const float da = at_sky_dist(a, pl, k), db = at_sky_dist(b, pl, k);
            if (da >= 0.0f) q[m++] = *a;
            if ((da >= 0.0f) != (db >= 0.0f)) {
                /* from the inside corner out, so neighbours sharing the edge get the same point */
                const AtSkyV *s = da >= 0.0f ? a : b, *e = da >= 0.0f ? b : a;
                const float ds = da >= 0.0f ? da : db, de = da >= 0.0f ? db : da, t = ds / (ds - de);
                AtSkyV *o = &q[m++];
                o->x = s->x + (e->x - s->x) * t; o->y = s->y + (e->y - s->y) * t; o->z = s->z + (e->z - s->z) * t;
                o->r = s->r + (e->r - s->r) * t; o->g = s->g + (e->g - s->g) * t; o->b = s->b + (e->b - s->b) * t;
            }
        }
        for (int i = 0; i < m; i++) p[i] = q[i];
        n = m;
    }
    return n;
}
void __real_func_8004F320(CPUState *cpu);
void __wrap_func_8004F320(CPUState *cpu) {
    static int off = -1;
    if (off < 0) off = getenv("ATLANTIS_OLDSKY") != NULL;
    if (cpu->pc != 0u || off || !g_psx_ram) { __real_func_8004F320(cpu); return; }
    const uint32_t *c = cpu->gte_ctrl;
    const float H = (float)(uint16_t)c[26], ox = (float)(int32_t)c[24] / 65536.0f, oy = (float)(int32_t)c[25] / 65536.0f;
    float R[9], T[3];
    for (int i = 0; i < 9; i++) R[i] = (float)(int16_t)(c[i >> 1] >> ((i & 1) * 16)) / 4096.0f;
    for (int i = 0; i < 3; i++) T[i] = (float)(int32_t)c[5 + i];
    if (H < 1.0f) { __real_func_8004F320(cpu); return; }
    const float m = (float)psx_ws_x_margin() + 8.0f;
    const float k[4] = { (-m - ox) / H, (512.0f + m - ox) / H, (-8.0f - oy) / H, (264.0f - oy) / H };
    uint32_t pkt = at_r32(0x80096FC8u);
    const uint32_t ot = at_r32(at_r32(0x80096384u) + 0x44u) + at_r32(cpu->gpr[28] + 0x171Cu) * 4u;
    const uint32_t mesh = cpu->gpr[4] + 12u, table = mesh + at_r32(mesh);
    for (int cell = 0; cell < 64; cell++) {
        const uint32_t at = table + (uint32_t)cell * 4u, rel = at_r32(at);
        if (!rel) continue;
        uint32_t p = at + rel + 0x14u;
        for (int guard = 0; guard < 4096; guard++) {
            uint32_t w = at_r32(p);
            if (w == 0xFFFFFFFFu) break;
            AtSkyV v[3];
            int have = 0, wind = (int)(w & 1u), more = 1;
            uint32_t slot = 0, head = 0;
            while (more && guard++ < 4096) {
                w = at_r32(p);
                const uint32_t col = at_r32(p + 4u);
                p += 8u;
                const float x = (float)((int32_t)(w << 21) >> 23), y = (float)((int32_t)(w << 10) >> 22), z = (float)((int32_t)w >> 22);
                AtSkyV n;
                n.x = R[0] * x + R[1] * y + R[2] * z + T[0];
                n.y = R[3] * x + R[4] * y + R[5] * z + T[1];
                n.z = R[6] * x + R[7] * y + R[8] * z + T[2];
                n.r = (float)(col & 255u); n.g = (float)((col >> 8) & 255u); n.b = (float)((col >> 16) & 255u);
                if (have < 3) v[have++] = n; else { v[0] = v[1]; v[1] = v[2]; v[2] = n; }
                if (have == 2) { slot = ot - (w & 3u) * 4u; head = at_r32(slot); }
                if (have < 3) continue;
                more = (int)((w >> 1) & 1u);
                wind ^= 1;
                const float det = v[0].x * (v[1].y * v[2].z - v[1].z * v[2].y) - v[0].y * (v[1].x * v[2].z - v[1].z * v[2].x)
                                + v[0].z * (v[1].x * v[2].y - v[1].y * v[2].x);
                if (wind ? det > 0.0f : det < 0.0f) {
                    AtSkyV q[12];
                    q[0] = v[0]; q[1] = v[1]; q[2] = v[2];
                    const int cnt = at_sky_clip(q, 3, k);
                    for (int i = 1; i + 1 < cnt; i++) {
                        const AtSkyV *t[3] = { &q[0], &q[i], &q[i + 1] };
                        at_w32(pkt, (head & 0xFFFFFFu) | 0x06000000u);
                        for (int j = 0; j < 3; j++) {
                            const float sx = ox + H * t[j]->x / t[j]->z, sy = oy + H * t[j]->y / t[j]->z;
                            const int32_t x16 = (int32_t)(sx * 65536.0f), y16 = (int32_t)(sy * 65536.0f);
                            const uint32_t xy = (uint32_t)(uint16_t)(x16 >> 16) | ((uint32_t)(uint16_t)(y16 >> 16) << 16);
                            const uint32_t a = pkt + 4u + (uint32_t)j * 8u;
                            const uint32_t rgb = (uint32_t)(t[j]->r + 0.5f) | ((uint32_t)(t[j]->g + 0.5f) << 8) | ((uint32_t)(t[j]->b + 0.5f) << 16);
                            at_w32(a, rgb | (j ? 0u : 0x30000000u));
                            at_w32(a + 4u, xy);
                            pgxp_gte_push_sxy(x16, y16, (uint16_t)(t[j]->z < 1.0f ? 1.0f : t[j]->z), xy);
                            pgxp_store_gte_reg(a + 4u, 14);
                        }
                        head = pkt & 0xFFFFFFu;
                        pkt += 0x1Cu;
                    }
                }
                if (w & 1u) { const AtSkyV s = v[1]; v[0] = s; v[1] = v[2]; v[2] = s; wind ^= 1; }
            }
            if (slot) at_w32(slot, head & 0xFFFFFFu);
        }
    }
    at_w32(0x80096FC8u, pkt);
    cpu->gpr[2] = pkt;
    cpu->pc = cpu->gpr[31];
}

/* 6c. Walls and floors close to the camera. Polygons nearer than 0x300 are cut in four (0x80046A98), and in
 * four again below 0x100, and the new corners are written as whole pixels made from clamped GTE results:
 *   - a piece reaching behind the camera came out bent, facing the wrong way or over the GPU's 1023-pixel
 *     limit, and was dropped: holes at the sides of the wide picture near walls;
 *   - none of the new corners had an exact position or depth, so Precise 3D did nothing up close.
 * The generated code reports its stores to the precision tracker (PSX_PGXP files), which is hooked here:
 * after each new corner is stored (0x80047024 first cut, 0x80047B38 second) it gets its exact position,
 * depth and signed projection, and the runtime clips the pieces that need it (wide projection correction,
 * switched on in at_apply_aspect). The routine slides new corners between the straight
 * middle of the edge and the true one by depth, to hide the cut from uncut neighbours; with textures in
 * true perspective both lie on the same line and look the same, so the true one is always used. */
typedef struct { float x, y, z, near_z; } AtProjection;   /* PGXPProjection */
int  pgxp_active(void);
int  pgxp_projection_tracking(void);
void pgxp_gte_set_projection(const AtProjection *projection);
int  at_projective_on(void);
int  pgxp_load_projection(uint32_t addr, uint32_t packed, AtProjection *out);
int  pgxp_get_gte_projection(uint32_t index, uint32_t packed, AtProjection *out);
int  pgxp_get_gte_sxy_checked(uint32_t index, uint32_t expect, int check, int32_t *x16, int32_t *y16);
int  pgxp_load_precise_word(uint32_t addr, uint32_t packed, int32_t *x16, int32_t *y16, uint16_t *z);
int  gpu_texture_correction_enabled(void);
void psx_mod_set_native_wide_projection_correction(int enabled);
extern uint32_t g_debug_last_store_pc;
static int at_near_off = -1;
static int32_t at_clamp11(int32_t v) { return v < -1024 ? -1024 : v > 1023 ? 1023 : v; }
static void at_near_corner(CPUState *cpu, uint32_t addr, int second) {
    const uint32_t *g = cpu->gpr, sxy = cpu->gte_data[14];
    const uint32_t a = g[18] + g[13] * 20u, b = g[18] + g[14] * 20u, wa = cpu->read_word(a), wb = cpu->read_word(b);
    const int32_t z = (int32_t)cpu->read_word(addr + 4u);
    int32_t ex, ey;
    if (!pgxp_get_gte_sxy_checked(2, sxy, 1, &ex, &ey)) return;
    /* The true middle of the edge in space. The game rounds the new corner to whole units before it is
     * projected, which close up is pixels off the edge: a crack beside a neighbour that is not cut. */
    AtProjection p, pa, pb;
    int have = pgxp_load_projection(a, wa, &pa) && pgxp_load_projection(b, wb, &pb);
    if (have) {
        p.x = (pa.x + pb.x) * 0.5f; p.y = (pa.y + pb.y) * 0.5f; p.z = (pa.z + pb.z) * 0.5f; p.near_z = pa.near_z;
        if (p.z >= 1.0f) {
            const double x = (double)p.x / p.z, y = (double)p.y / p.z;
            ex = (int32_t)((x < -4096.0 ? -4096.0 : x > 4095.0 ? 4095.0 : x) * 65536.0);
            ey = (int32_t)((y < -4096.0 ? -4096.0 : y > 4095.0 ? 4095.0 : y) * 65536.0);
        }
    } else have = pgxp_get_gte_projection(2, sxy, &p);
    if (!gpu_texture_correction_enabled()) {
        /* As the game places it: the edge's middle on screen, or part of the way to the true corner. */
        int32_t ax, ay, bx, by; uint16_t za, zb;
        if (!pgxp_load_precise_word(a, wa, &ax, &ay, &za)) { ax = (int32_t)(int16_t)wa * 65536; ay = ((int32_t)wa >> 16) * 65536; }
        if (!pgxp_load_precise_word(b, wb, &bx, &by, &zb)) { bx = (int32_t)(int16_t)wb * 65536; by = ((int32_t)wb >> 16) * 65536; }
        const int middle = second ? cpu->read_word(g[29] + 332u) != 0u || z >= 0x180
                                  : ((cpu->read_word(g[29] + 320u) >> (g[17] & 31u)) & 1u) || z >= (int32_t)g[25];
        const double w = middle ? 1.0 : (double)(int32_t)cpu->gte_data[8] / 4096.0;
        ex = (int32_t)(ex + (((double)ax + bx) * 0.5 - ex) * w);
        ey = (int32_t)(ey + (((double)ay + by) * 0.5 - ey) * w);
    }
    const uint32_t word = ((uint32_t)at_clamp11(ex >> 16) & 0xFFFFu) | ((uint32_t)at_clamp11(ey >> 16) << 16);
    cpu->write_word(addr, word);
    pgxp_gte_push_sxy(ex, ey, (uint16_t)(z < 0 ? 0 : z > 0xFFFF ? 0xFFFF : z), word);
    if (have) pgxp_gte_set_projection(&p);
    pgxp_store_gte_reg(addr, 14);
}
void __real_psx_pgxp_store(CPUState *cpu, uint32_t instr, uint32_t addr, uint32_t value);
void __wrap_psx_pgxp_store(CPUState *cpu, uint32_t instr, uint32_t addr, uint32_t value) {
    __real_psx_pgxp_store(cpu, instr, addr, value);
    if (instr != 0xAE620000u && instr != 0xADE200B4u) return;
    if (at_near_off < 0) at_near_off = getenv("ATLANTIS_OLDNEAR") != NULL;
    /* Widescreen only: at 4:3 the runtime cuts nothing at the camera, and exact corners beside clamped
     * neighbours leave hairline cracks the original does not have. */
    if (at_near_off || !pgxp_active() || !at_projective_on()) return;
    if (g_debug_last_store_pc == 0x80047024u) at_near_corner(cpu, addr, 0);
    else if (g_debug_last_store_pc == 0x80047B38u || g_debug_last_store_pc == 0x800481ECu) at_near_corner(cpu, addr, 1);
}
/* The pieces' facing test reads NCLIP's result (mfc2 $s4, MAC0). With a corner clamped or behind the
 * camera that sign means nothing: take it from the true projections instead. */
void __real_psx_pgxp_cop2(CPUState *cpu, uint32_t instr, uint32_t value, uint32_t addr);
void __wrap_psx_pgxp_cop2(CPUState *cpu, uint32_t instr, uint32_t value, uint32_t addr) {
    __real_psx_pgxp_cop2(cpu, instr, value, addr);
    if (instr != 0x4814C000u || at_near_off > 0 || !at_projective_on()) return;
    AtProjection p[3];
    int bad = 0;
    for (int i = 0; i < 3; i++) {
        const uint32_t w = cpu->gte_data[12 + i];
        const int32_t x = (int16_t)w, y = (int32_t)w >> 16;
        if (!pgxp_get_gte_projection((uint32_t)i, w, &p[i])) return;
        bad |= p[i].z < p[i].near_z || x == -1024 || x == 1023 || y == -1024 || y == 1023;
    }
    if (!bad) return;
    const double d = (double)p[0].x * ((double)p[1].y * p[2].z - (double)p[1].z * p[2].y)
                   - (double)p[0].y * ((double)p[1].x * p[2].z - (double)p[1].z * p[2].x)
                   + (double)p[0].z * ((double)p[1].x * p[2].y - (double)p[1].y * p[2].x);
    cpu->gpr[20] = d > 0.0 ? 1u : d < 0.0 ? 0xFFFFFFFFu : 0u;
}

/* Draw distance and detail. Per mesh, the caller (0x80045360 / 0x8004564C) loads a near and a far
 * depth into scratch 0x1F800050 / 0x1F800052, then 0x80045044 tests the mesh's bounding box:
 * dropped when its nearest corner is past far / 2. Meshes nearer than `near` go to the close
 * renderer 0x8004629C (textured, subdivided), farther ones to 0x80045FB0 (the flat low-detail look),
 * which draws triangles with near <= z <= far / 2. Both file triangles by ((z + 32 - 16384)^2 >> 16):
 * in order only up to z = 16352, so far is capped at 2 * 16352 and near at 16352.
 * Defaults: far x2 (draw distance), near x4 (full detail further out). ATLANTIS_DRAWDIST and
 * ATLANTIS_DETAIL override them; 1 is the PS1 look. */
static double at_dd_env(const char *name, double def) { const char *e = getenv(name); return e ? atof(e) : def; }
static double at_kf = -1.0, at_kn = 1.0;
static void at_view_init(void) {
    if (at_kf < 0.0) { at_kf = at_dd_env("ATLANTIS_DRAWDIST", 2.0); at_kn = at_dd_env("ATLANTIS_DETAIL", 4.0); }
}
void at_get_view(double *far_k, double *near_k) { at_view_init(); *far_k = at_kf; *near_k = at_kn; }
void at_set_view(double far_k, double near_k) { at_view_init(); at_kf = far_k; at_kn = near_k; }   /* PC menu */
void __real_func_80045044(CPUState *cpu);
void __wrap_func_80045044(CPUState *cpu) {
    at_view_init();
    const double kf = at_kf, kn = at_kn;
    if (kf != 1.0) {
        const uint16_t far0 = psx_read_half(0x1F800052u);
        if (far0 && far0 < 32704u) {
            double f = far0 * kf; if (f > 32704.0) f = 32704.0; if (f < 2.0) f = 2.0;
            psx_write_half(0x1F800052u, (uint16_t)f);
        }
    }
    if (kn != 1.0) {
        const uint16_t n0 = psx_read_half(0x1F800050u);
        double n = n0 * kn; if (n > 16352.0) n = n0 > 16352u ? n0 : 16352.0;
        psx_write_half(0x1F800050u, (uint16_t)n);
    }
    __real_func_80045044(cpu);
}

/* Both renderers end in a `J self` hang when a triangle's sort index passes 4096 (depth past ~32768),
 * which the PS1 never reached. Rather than freeze, file such a triangle in the farthest bucket:
 * resume at the in-range path with the index clamped (registers as the skipped branch leaves them). */
void __real_func_8004629C(CPUState *cpu);
void __wrap_func_8004629C(CPUState *cpu) {
    if (cpu->pc == 0x8004678Cu) { cpu->gpr[16] = 4096u; cpu->gpr[5] = 0x1F800000u; cpu->pc = 0x80046794u; }
    __real_func_8004629C(cpu);
}
void __real_func_80045FB0(CPUState *cpu);
void __wrap_func_80045FB0(CPUState *cpu) {
    if (cpu->pc == 0x800461D8u) { cpu->gpr[24] = 4096u; cpu->gpr[4] = 4096u << 2; cpu->pc = 0x800461E0u; }
    __real_func_80045FB0(cpu);
}

/* SPU DMA cost (runtime-CMakeLists.txt patches dma.c to ask here). The hardware takes 48 cycles a word;
 * the stage intros upload sound data about once a second and wait for it, a 3-5 VBlank hitch each time.
 * 4 cycles a word by default (12x; not 0: an instant completion IRQ can storm, see dma.c);
 * ATLANTIS_SPUDMA=48 is the hardware's. */
unsigned atlantis_spu_dma_cycles_per_word(void) {
    static int c = -1;
    if (c < 0) { const char *e = getenv("ATLANTIS_SPUDMA"); c = e ? atoi(e) : 4; if (c < 1) c = 1; if (c > 48) c = 48; }
    return (unsigned)c;
}

/* ---- Sound while the game runs slow -------------------------------------------------------------------
 * A slow PC makes less sound than the speakers play. The runtime trims its speed by 0.5% at most, so its
 * buffer ran dry and the sound broke into fragments. When the buffer is low, this repeats short pieces
 * (5-40 ms, joined where the waveform matches best), so the sound lasts longer at the same pitch. With
 * the buffer healthy the samples pass through untouched. ATLANTIS_OLDSOUND turns it off. */
enum { AT_ST_HIST = 2100, AT_ST_JOIN = 256, AT_ST_MIN = 220, AT_ST_MAX = 1764, AT_ST_IN = 4096 };
static int16_t at_st_buf[(AT_ST_HIST + AT_ST_IN) * 2];
static int at_st_hist, at_st_pend;      /* frames already played, then frames waiting for a join */
static double at_st_need;               /* frames still to add */
unsigned long long at_st_joins, at_st_added;
int at_sound_old(void) {
    static int old = -1;
    if (old < 0) old = getenv("ATLANTIS_OLDSOUND") != NULL;
    return old;
}
static int at_st_lag(const int16_t *now, int most) {   /* how far back the sound looks most like now */
    int best = AT_ST_MIN, step = 4, lo = AT_ST_MIN, hi = most;
    double top = -1e30;
    for (int pass = 0; pass < 2; pass++) {
        for (int d = lo; d <= hi; d += step) {
            double xy = 0, yy = 1;
            for (int i = 0; i < AT_ST_JOIN; i += 2) {
                const double x = now[i * 2] + now[i * 2 + 1], y = now[(i - d) * 2] + now[(i - d) * 2 + 1];
                xy += x * y; yy += y * y;
            }
            const double q = xy / sqrt(yy);
            if (q > top) { top = q; best = d; }
        }
        lo = best - 3 < AT_ST_MIN ? AT_ST_MIN : best - 3; hi = best + 3 > most ? most : best + 3; step = 1;
    }
    return best;
}
/* in: n new frames. out: room for n + AT_ST_JOIN + AT_ST_MAX frames. Returns the frames to play. */
int at_sound_stretch(const int16_t *in, int n, double fill_ms, double target_ms, int playing, int16_t *out) {
    const double low = target_ms * 0.6;
    if (n > AT_ST_IN - AT_ST_JOIN) n = AT_ST_IN - AT_ST_JOIN;
    memcpy(at_st_buf + (at_st_hist + at_st_pend) * 2, in, (size_t)n * 4u);
    at_st_pend += n;
    if (!playing || fill_ms >= low) at_st_need = 0;
    else at_st_need += n * 4.0 * (low - fill_ms) / low;
    if (at_st_need > 2.0 * AT_ST_MAX) at_st_need = 2.0 * AT_ST_MAX;
    int16_t *now = at_st_buf + at_st_hist * 2;
    int made = 0, from = 0;
    if (at_st_need >= 1.5 * AT_ST_MIN && at_st_hist >= AT_ST_HIST) {
        if (at_st_pend < AT_ST_JOIN) return 0;
        const int most = at_st_need > AT_ST_MAX ? AT_ST_MAX : (int)at_st_need, d = at_st_lag(now, most);
        for (int i = 0; i < AT_ST_JOIN * 2; i++) {
            const int w = i / 2;
            out[i] = (int16_t)((now[i] * (AT_ST_JOIN - w) + now[i - d * 2] * w) / AT_ST_JOIN);
        }
        made = AT_ST_JOIN; from = AT_ST_JOIN - d;
        at_st_need -= d; at_st_joins++; at_st_added += (unsigned)d;
    }
    memcpy(out + made * 2, now + from * 2, (size_t)(at_st_pend - from) * 4u);
    made += at_st_pend - from;
    at_st_hist += at_st_pend; at_st_pend = 0;
    if (at_st_hist > AT_ST_HIST) {
        memmove(at_st_buf, at_st_buf + (at_st_hist - AT_ST_HIST) * 2, AT_ST_HIST * 4u);
        at_st_hist = AT_ST_HIST;
    }
    return made;
}
