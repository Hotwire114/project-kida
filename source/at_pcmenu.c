/* Atlantis Recomp: the PC menu, inside the game's own Options screen. LGPL-2.1-or-later.
 * Original author code. No game code, glyphs or text are included: the game draws every
 * letter itself, with its own font routine, chalk font and colours.
 *
 * Front end (overlay module 9, loaded at 0x8009DCB8) > OPTIONS: a chalkboard with the title
 * OPTIONS and three rows, Controller, Sound, Screen Adjust. Its drawer (0x800A17C0..) gets each
 * text from the message table (0x8002963C, id | 0x09000000) and draws it with the text routine
 * 0x80051C04(ctx 0x8008A614, tag list): varargs words tagged in the top byte, 1 = x, 2 = y,
 * 6 = colour 0xBBGGRR, 4 = layout flags (6 = centred on x, 4 = left edge at x), and last the text
 * pointer (top byte 0x80 ends the list; the 5th and 6th words are the caller's sp+16 / sp+20).
 * Rows are centred on x 356 at y 98, 128, 158; the title at y 56. Colour 0xB0B080 for a row, a
 * pulsing one for the cursor row; the cursor is the word at 0x800ABEE4 (0..2, no wrap). The font
 * cell size is the two bytes at ctx + 0x3A/0x3B (22 x 22 for this font).
 *
 * This file:
 *  - moves the three rows up a little and adds a fourth, PC Options. The game's cursor still
 *    covers its three rows; on Screen Adjust a Down press (which the game ignores there) lights
 *    PC Options instead, and Up goes back;
 *  - Cross on PC Options turns the board into PC OPTIONS: Screen, Resolution, Smoothing, Filter,
 *    Draw Distance, Detail, Loading, Controls (a page: Buttons, Camera Turn and Tilt, Aim) and Exit, a smaller cell size so they fit. Left/Right (or
 *    Cross) change a value at once; Triangle, Circle or Exit go back. While it is open the game
 *    sees no buttons. Values are saved to launcher.ini ([options], as Shaolin Recomp's launcher).
 *  - at start-up the saved values are handed to the runtime and the rest of the port as the
 *    environment variables they already read (only those the user has not set).
 * Extra rows go through the game's own text routine, into its own primitive list: when the game
 * calls it for a row, our rows run first, each with its return address set to the routine's own
 * entry, so every return comes back into this wrapper (the generated code splits the routine after
 * its four argument spills and resumes the body by paths no wrap sees, so a return to the game
 * cannot be watched). After our last row the game's call is put back as it was and runs.
 * Our texts live at 0x8000F000, RAM below the game's code. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <windows.h>
#include "cpu_state.h"

extern uint8_t *g_psx_ram;
uint32_t psx_read_word(uint32_t addr);
void psx_write_word(uint32_t addr, uint32_t val);
int at_dynres_choose(int scale);   /* runtime main.cpp, Atlantis patch (runtime-CMakeLists.txt) */
int at_dynres_cap(void);
int gl_renderer_request_internal_scale(int scale);
int gl_renderer_set_post_aa(int mode);
int gl_renderer_post_aa(void);
void gr_set_texture_filter(int mode);
int gr_texture_filter(void);
#include "gpu_gl_renderer.h"
void at_set_aspect(int n, int d);                 /* atlantis_pc.c */
int at_aspect_index(void);
void at_set_view(double far_k, double near_k);
void at_get_view(double *far_k, double *near_k);
void at_prompts_set_style(int pinned);            /* at_prompts.c: 99 auto, 0 original, 1 xbox, 2 ps, 3 keyboard */
int at_prompts_pinned(void);
int at_fast_loading_on(void);                     /* atlantis_pc.c */
void at_set_fast_loading(int on);

#define FE_MODULE       0x0009DCB8u   /* overlay module number */
#define FE_MODULE_ID    9u
#define OPT_CURSOR      0x000ABEE4u
#define VBLANKS         0x00092054u
#define FONT_FN         0x80051C04u
#define FONT_CTX        0x8008A614u
#define RA_TITLE        0x800A1804u
#define RA_ROW0         0x800A184Cu
#define RA_ROW1         0x800A1894u
#define RA_ROW2         0x800A18DCu
#define COL_DIM         0x06B0B080u
#define X_CENTRE        0x164
#define TEXT_BASE       0x0000F000u
#define ROW_Y0          90            /* the game's 98, 128, 158 become 90, 116, 142; PC Options 168 */
#define ROW_STEP        26
#define PAGE_Y0         78            /* the page's rows, in the game's small capitals */
#define PAGE_STEP       12
#define LABEL_X         248
#define VALUE_X         372

#define BTN_UP 0x0010u
#define BTN_RIGHT 0x0020u
#define BTN_DOWN 0x0040u
#define BTN_LEFT 0x0080u
#define BTN_TRIANGLE 0x1000u
#define BTN_CIRCLE 0x2000u
#define BTN_CROSS 0x4000u

static uint32_t rd32(uint32_t p) { uint32_t v; memcpy(&v, g_psx_ram + (p & 0x1FFFFCu), 4); return v; }
static int dev_int(const char *name, int def) { const char *e = getenv(name); return e ? atoi(e) : def; }

/* ---- Settings ------------------------------------------------------------- */
enum { R_ASPECT, R_RES, R_AA, R_FILTER, R_DIST, R_DETAIL, R_BUTTONS, R_CAMX, R_CAMY, R_AIMY, R_LOADING, R_CONTROLS, R_EXIT, R_BACK, R_COUNT };
static const char *row_label[R_COUNT] = {"SCREEN", "RESOLUTION", "SMOOTHING", "FILTER", "DISTANCE", "DETAIL", "BUTTONS", "CAM TURN", "CAM TILT", "AIM", "LOADING", "CONTROLS", "EXIT", "BACK"};
static const char *aspect_names[] = {"4X3", "16X9", "21X9"};   /* the font has no colon */
static const int aspect_n[] = {4, 16, 21}, aspect_d[] = {3, 9, 9};
static const char *res_names[] = {"NATIVE", "720P", "1080P", "1440P", "4K"};
static const char *res_env[] = {"native", "720", "1080", "1440", "2160"};
static const int res_scale[] = {1, 3, 5, 6, 9};   /* as the runtime maps the presets at start-up */
static const char *aa_names[] = {"OFF", "FXAA", "FXAA HQ"};
static const char *aa_env[] = {"off", "fxaa", "fxaa_hq"};
static const char *filter_names[] = {"SHARP", "SMOOTH", "XBR"};
static const int filter_modes[] = {0, 1, 3};
static const char *dist_names[] = {"NORMAL", "FAR", "FARTHEST"};
static const double dist_k[] = {1.0, 2.0, 4.0};
static const char *detail_names[] = {"NORMAL", "HIGH", "HIGHEST"};
static const double detail_k[] = {1.0, 2.0, 4.0};
static const char *button_names[] = {"AUTO", "PS1", "XBOX", "PS5", "KEYBOARD"};
static const int button_pin[] = {99, 0, 1, 2, 3};
static const char *button_env[] = {"auto", "original", "xbox", "playstation", "keyboard"};
/* The two pages' rows: PC OPTIONS, and its CONTROLS. */
static const int page_rows[2][9] = {{R_ASPECT, R_RES, R_AA, R_FILTER, R_DIST, R_DETAIL, R_LOADING, R_CONTROLS, R_EXIT},
                                    {R_BUTTONS, R_CAMX, R_CAMY, R_AIMY, R_BACK}};
static const int page_n[2] = {9, 5};
static int page_no;
static int v[R_COUNT];
/* Camera left/right, camera up/down (right stick), aiming up/down (left stick and D-pad while the
 * crosshair shows: the game's own way is a flight stick's, up looks down). 1 = turned round. */
static int invert[3];
static const char *invert_key[] = {"invert_camera_x", "invert_camera_y", "invert_aim_y"};
static const char *invert_env[] = {"ATLANTIS_INVERT_CAMERA_X", "ATLANTIS_INVERT_CAMERA_Y", "ATLANTIS_INVERT_AIM_Y"};
static char ini[MAX_PATH];

static void ini_path(void) {
    if (ini[0]) return;
    char exe[MAX_PATH]; GetModuleFileNameA(NULL, exe, MAX_PATH);
    char *s = strrchr(exe, '\\'); if (s) *s = 0;                 /* runtime folder */
    s = strrchr(exe, '\\'); if (s) *s = 0;                       /* game folder */
    snprintf(ini, sizeof ini, "%s\\launcher.ini", exe);
}
static int ini_get(const char *key, int count) {
    int x = (int)GetPrivateProfileIntA("options", key, -1, ini);
    return x >= 0 && x < count ? x : -1;
}
static void save_int(const char *key, int x) { char t[16]; snprintf(t, sizeof t, "%d", x); WritePrivateProfileStringA("options", key, t, ini); }
static void env_default(const char *name, const char *value) {
    if (getenv(name)) return;
    char t[96]; snprintf(t, sizeof t, "%s=%s", name, value); _putenv(t);
}

/* Start-up: saved values become the variables the runtime and atlantis_pc.c already read. A
 * variable the user set wins. (Texture filter has none: applied at the first VBlank.) */
static int start_filter = -1;
__attribute__((constructor)) static void at_pcmenu_defaults(void) {
    ini_path();
    char t[32]; int x;
    if ((x = ini_get("aspect", 3)) > 0) { snprintf(t, sizeof t, "%d:%d", aspect_n[x], aspect_d[x]); env_default("ATLANTIS_ASPECT", t); }
    if ((x = ini_get("resolution", 5)) >= 0) env_default("PSX_INTERNAL_RESOLUTION", res_env[x]);
    if ((x = ini_get("antialiasing", 3)) >= 0) env_default("PSX_AA_MODE", aa_env[x]);
    if ((x = ini_get("draw_distance", 3)) >= 0) { snprintf(t, sizeof t, "%g", dist_k[x]); env_default("ATLANTIS_DRAWDIST", t); }
    if ((x = ini_get("detail", 3)) >= 0) { snprintf(t, sizeof t, "%g", detail_k[x]); env_default("ATLANTIS_DETAIL", t); }
    if ((x = ini_get("buttons", 5)) >= 0) env_default("ATLANTIS_PROMPTS", button_env[x]);
    if ((x = ini_get("fast_loading", 2)) >= 0) env_default("ATLANTIS_FAST_LOADING", x ? "1" : "0");
    if ((x = ini_get("mouse", 2)) >= 0) env_default("ATLANTIS_MOUSE", x ? "1" : "0");
    if ((x = ini_get("intro_skip", 3)) >= 0) { snprintf(t, sizeof t, "%d", x); env_default("ATLANTIS_INTRO_SKIP", t); }
    start_filter = ini_get("filter", 3);
    for (int i = 0; i < 3; i++) { const char *e = getenv(invert_env[i]); invert[i] = e ? atoi(e) != 0 : ini_get(invert_key[i], 2) == 1; }
}
void at_pcmenu_vblank(void) {
    static int done; if (done) return; done = 1;
    if (start_filter >= 0) gr_set_texture_filter(filter_modes[start_filter]);
}

static int nearest(const double *k, int n, double want) {
    int b = 0; for (int i = 1; i < n; i++) if (fabs(k[i] - want) < fabs(k[b] - want)) b = i;
    return b;
}
static int res_choice = -1;   /* the resolution picked on this page this session */
/* The page shows what is in force now (launcher.ini, environment or defaults). */
static void read_state(void) {
    v[R_ASPECT] = at_aspect_index();
    /* Resolution: the one chosen, not the scale drawn this moment (dynamic resolution lowers that for a
     * while when the graphics card falls behind). */
    GlDynresStats st; memset(&st, 0, sizeof st); gl_renderer_dynres_stats(&st);
    int s = at_dynres_cap() > 0 ? at_dynres_cap() : st.level > 0 ? st.level : 1; v[R_RES] = 0;
    for (int i = 0; i < 5; i++) if (res_scale[i] <= s) v[R_RES] = i;
    if (res_choice >= 0) v[R_RES] = res_choice;   /* above the start-up surfaces: applies from the next start */
    v[R_AA] = gl_renderer_post_aa(); if (v[R_AA] < 0 || v[R_AA] > 2) v[R_AA] = 0;
    const int f = gr_texture_filter(); v[R_FILTER] = f == 3 ? 2 : f == 1 ? 1 : 0;
    double kf = 1, kn = 1; at_get_view(&kf, &kn);
    v[R_DIST] = nearest(dist_k, 3, kf); v[R_DETAIL] = nearest(detail_k, 3, kn);
    const int p = at_prompts_pinned(); v[R_BUTTONS] = 0;
    for (int i = 0; i < 5; i++) if (button_pin[i] == p) v[R_BUTTONS] = i;
    v[R_LOADING] = at_fast_loading_on() ? 0 : 1;
    for (int i = 0; i < 3; i++) v[R_CAMX + i] = invert[i];
}
static int wrapi(int x, int n) { return (x % n + n) % n; }
static void change(int row, int dir) {
    switch (row) {
    case R_ASPECT: v[row] = wrapi(v[row] + dir, 3); at_set_aspect(aspect_n[v[row]], aspect_d[v[row]]); save_int("aspect", v[row]); break;
    case R_RES:
        v[row] = wrapi(v[row] + dir, 5); res_choice = v[row];
        /* Live up to the scale the render surfaces were made for at start-up; past it, from the next start. */
        if (at_dynres_choose(res_scale[v[row]]) < 0) gl_renderer_request_internal_scale(res_scale[v[row]]);
        save_int("resolution", v[row]); break;
    case R_AA: v[row] = wrapi(v[row] + dir, 3); gl_renderer_set_post_aa(v[row]); save_int("antialiasing", v[row]); break;
    case R_FILTER: v[row] = wrapi(v[row] + dir, 3); gr_set_texture_filter(filter_modes[v[row]]); save_int("filter", v[row]); break;
    case R_DIST: case R_DETAIL:
        v[row] = wrapi(v[row] + dir, 3); at_set_view(dist_k[v[R_DIST]], detail_k[v[R_DETAIL]]);
        save_int(row == R_DIST ? "draw_distance" : "detail", v[row]); break;
    case R_BUTTONS: v[row] = wrapi(v[row] + dir, 5); at_prompts_set_style(button_pin[v[row]]); save_int("buttons", v[row]); break;
    case R_CAMX: case R_CAMY: case R_AIMY:
        v[row] = !v[row]; invert[row - R_CAMX] = v[row]; save_int(invert_key[row - R_CAMX], v[row]); break;
    case R_LOADING: v[row] = !v[row]; at_set_fast_loading(!v[row]); save_int("fast_loading", !v[row]); break;
    }
}
static const char *row_value(int row) {
    switch (row) {
    case R_ASPECT: return aspect_names[v[row]];
    case R_RES: return res_names[v[row]];
    case R_AA: return aa_names[v[row]];
    case R_FILTER: return filter_names[v[row]];
    case R_DIST: return dist_names[v[row]];
    case R_DETAIL: return detail_names[v[row]];
    case R_BUTTONS: return button_names[v[row]];
    case R_CAMX: case R_CAMY: case R_AIMY: return v[row] ? "INVERTED" : "ORIGINAL";
    case R_LOADING: return v[row] ? "NORMAL" : "FAST";
    }
    return NULL;
}

/* ---- Menu state ----------------------------------------------------------- */
static int pc_sel;     /* game cursor on Screen Adjust: 1 = PC Options lit instead */
static int page_open, page_row;
static int was_on_screen;
static uint32_t seen_vbl, seen_any, lit_col = 0x06FFC080u;

static int option_screen(void) {
    if (!g_psx_ram || !seen_any || rd32(0x80000000u | FE_MODULE) != FE_MODULE_ID) return 0;
    return rd32(0x80000000u | VBLANKS) - seen_vbl < 12u;   /* drawn in the last few VBlanks */
}

/* ---- Mouse in the menus (as Shaolin Recomp) ------------------------------------------------
 * Wheel = Up/Down, left click = Cross, right click = Triangle (back), each pressed for a few frames
 * the way a pad press reaches the game. On the Options board and the PC OPTIONS page, pointing at a
 * row selects it. Only in the front end, the pause menu and the backpack (game state 0x80095F86 =
 * 3, 4, 5): in play a click would be a jump. ATLANTIS_MOUSE=0 (launcher.ini mouse=0) turns it off.
 * The picture's rows: a row whose text top is at game y has its middle at 4:3 picture fraction
 * (y + half a cell - MOUSE_Y0) / 256 (PAL lines; the front end's first line is MOUSE_Y0). */
int at_mouse_poll(double *fx, double *fy, int *moved, int *left, int *right, int *wheel);   /* at_window.cpp */
#define GAME_STATE  0x00095F86u
#define MOUSE_Y0    14.4
static int mouse_on = -1, pulse_t, q_up, q_down, q_cross, q_back; static uint16_t pulse_btn;
static void mouse_hover(double fx, double fy) {
    const double x = fx * 512.0, y = fy * 256.0 + MOUSE_Y0;
    if (x < 230 || x > 484) return;                                   /* the chalkboard */
    if (page_open) {
        const int r = (int)floor(page_no ? (y - (PAGE_Y0 + 4)) / (PAGE_STEP + 3) : (y - (PAGE_Y0 - 2)) / PAGE_STEP);
        if (r >= 0 && r < page_n[page_no]) page_row = r;
    } else {
        const int r = (int)floor((y - (ROW_Y0 - 2)) / ROW_STEP);       /* Controller, Sound, Screen Adjust, PC Options */
        if (r < 0 || r > 3) return;
        psx_write_word(0x80000000u | OPT_CURSOR, (uint32_t)(r < 3 ? r : 2)); pc_sel = r == 3;
    }
}
static uint16_t mouse_apply(uint16_t buttons) {
    if (mouse_on < 0) { const char *e = getenv("ATLANTIS_MOUSE"); mouse_on = !(e && !strcmp(e, "0")); }
    double fx = 0, fy = 0; int moved = 0, left = 0, right = 0, wheel = 0;
    const int inside = at_mouse_poll(&fx, &fy, &moved, &left, &right, &wheel);
    const uint8_t st = g_psx_ram ? g_psx_ram[GAME_STATE] : 0;
    if (!mouse_on || !g_psx_ram || st < 3 || st > 5) { q_up = q_down = q_cross = q_back = pulse_t = 0; return buttons; }
    if ((moved || left || right || wheel) && getenv("ATLANTIS_MOUSE_LOG")) { fprintf(stdout, "mouse: inside %d fx %.3f fy %.3f L%d R%d W%d opt %d st %d page %d row %d pc %d\n", inside, fx, fy, left, right, wheel, option_screen(), st, page_open, page_row, pc_sel); fflush(stdout); }
    if (inside && moved && option_screen()) { if (!was_on_screen) { was_on_screen = 1; pc_sel = 0; page_open = 0; read_state(); } mouse_hover(fx, fy); }
    if (wheel > 0) q_up = q_up + wheel > 3 ? 3 : q_up + wheel;
    if (wheel < 0) q_down = q_down - wheel > 3 ? 3 : q_down - wheel;
    if (left && inside) q_cross = 1;
    if (right) q_back = 1;
    if (!pulse_t) {                        /* next press: held 3 frames, then 3 frames released */
        if (q_cross) { q_cross = 0; pulse_btn = BTN_CROSS; pulse_t = 6; }
        else if (q_back) { q_back = 0; pulse_btn = BTN_TRIANGLE; pulse_t = 6; }
        else if (q_up) { q_up--; pulse_btn = BTN_UP; pulse_t = 6; }
        else if (q_down) { q_down--; pulse_btn = BTN_DOWN; pulse_t = 6; }
    }
    if (pulse_t) { if (pulse_t-- > 3) buttons = (uint16_t)(buttons & ~pulse_btn); }
    return buttons;
}

/* ---- Input: the game's pad 1 ----------------------------------------------- */
static uint32_t aim_vbl; static int aim_seen;
void at_aim_seen(void) { aim_vbl = rd32(0x80000000u | VBLANKS); aim_seen = 1; }   /* at_prompts.c: the crosshair was drawn */
static int aim_flipped(void) { return invert[2] && aim_seen && g_psx_ram && rd32(0x80000000u | VBLANKS) - aim_vbl < 6u; }
static uint16_t aim_buttons(uint16_t b) {   /* active-low */
    return aim_flipped() ? (uint16_t)((b & ~(BTN_UP | BTN_DOWN)) | (b & BTN_UP ? BTN_DOWN : 0) | (b & BTN_DOWN ? BTN_UP : 0)) : b;
}
void __real_sio_set_pad_sticks(int slot, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry);
void __wrap_sio_set_pad_sticks(int slot, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry) {
    if (slot == 0) {
        if (invert[0]) rx = (uint8_t)(255 - rx);
        if (invert[1]) ry = (uint8_t)(255 - ry);
        if (aim_flipped()) ly = (uint8_t)(255 - ly);
    }
    __real_sio_set_pad_sticks(slot, lx, ly, rx, ry);
}
void __real_sio_set_pad_state_slot(int slot, uint16_t buttons);
static uint16_t last_real = 0xFFFFu, swallowed;
void __wrap_sio_set_pad_state_slot(int slot, uint16_t buttons) {
    if (slot == 0) buttons = mouse_apply(buttons);
    if (slot != 0 || !option_screen()) {
        if (slot == 0) { last_real = buttons; swallowed = 0; page_open = 0; pc_sel = 0; was_on_screen = 0; }
        __real_sio_set_pad_state_slot(slot, slot == 0 ? aim_buttons(buttons) : buttons);
        return;
    }
    if (!was_on_screen) { was_on_screen = 1; pc_sel = 0; page_open = 0; read_state(); }
    const uint16_t held = (uint16_t)~buttons, pressed = (uint16_t)(held & last_real);   /* active-low */
    last_real = buttons;
    swallowed &= held;                                   /* a released button is the game's again */
    const uint32_t cursor = rd32(0x80000000u | OPT_CURSOR);
    if (page_open) {
        if (pressed & BTN_UP) page_row = wrapi(page_row - 1, page_n[page_no]);
        if (pressed & BTN_DOWN) page_row = wrapi(page_row + 1, page_n[page_no]);
        const int row = page_rows[page_no][page_row];
        if (pressed & (BTN_LEFT | BTN_RIGHT)) change(row, (pressed & BTN_LEFT) ? -1 : 1);
        if ((pressed & BTN_CROSS) && row == R_CONTROLS) { page_no = 1; page_row = 0; }
        else if ((pressed & (BTN_TRIANGLE | BTN_CIRCLE)) || ((pressed & BTN_CROSS) && (row == R_EXIT || row == R_BACK))) {
            if (page_no) { page_no = 0; page_row = 7; } else { page_open = 0; pc_sel = 1; }
        } else if (pressed & BTN_CROSS) change(row, 1);
        swallowed |= held;
    } else if (cursor == 2u) {
        if (pc_sel && (pressed & BTN_CROSS)) { page_open = 1; page_no = page_row = 0; read_state(); swallowed |= held; }
        else if (pc_sel && (pressed & (BTN_DOWN | BTN_UP))) { if (pressed & BTN_UP) pc_sel = 0; swallowed |= held & (BTN_DOWN | BTN_UP); }
        else if (!pc_sel && (pressed & BTN_DOWN)) { pc_sel = 1; swallowed |= BTN_DOWN; }
    } else pc_sel = 0;
    __real_sio_set_pad_state_slot(slot, (uint16_t)(buttons | swallowed));
}

/* ---- Drawing --------------------------------------------------------------- */
typedef struct { int16_t x, y; uint8_t flags, small; uint32_t colour; char text[24]; } Item;
static Item queue[32]; static int q_len, q_pos;
/* The small capitals (the game's own switch, 0x800A2C50): ctx +0x2C 0x050000D8, +0x38 0x104, cell 8 x 8;
 * the chalk font is 0x050000AF, 0x101, 22 x 22. Both are glyph sets of font resource 0x90 (+0x28). */
static uint8_t font_saved[8]; static int font_changed;

static uint32_t put_text(int slot, const char *s) {
    const uint32_t addr = TEXT_BASE + (uint32_t)slot * 32u;
    memset(g_psx_ram + addr, 0, 32); memcpy(g_psx_ram + addr, s, strlen(s) < 31 ? strlen(s) : 31);
    return 0x80000000u | addr;
}
static void font_restore(void) {
    if (!font_changed) return;
    uint8_t *c = g_psx_ram + (FONT_CTX & 0x1FFFFFu);
    memcpy(c + 0x2C, font_saved, 4); memcpy(c + 0x38, font_saved + 4, 4); font_changed = 0;
}
static void font_small(void) {
    uint8_t *c = g_psx_ram + (FONT_CTX & 0x1FFFFFu);
    if (!font_changed) { memcpy(font_saved, c + 0x2C, 4); memcpy(font_saved + 4, c + 0x38, 4); font_changed = 1; }
    const uint32_t set = 0x050000D8u; const uint16_t fl = 0x104u;
    memcpy(c + 0x2C, &set, 4); memcpy(c + 0x38, &fl, 2); c[0x3A] = 8; c[0x3B] = 8;
}
static void put_item(CPUState *cpu, const Item *it, int slot) {
    const uint32_t sp = cpu->gpr[29];
    cpu->gpr[4] = FONT_CTX;
    cpu->gpr[5] = 0x01000000u | (uint16_t)it->x;
    cpu->gpr[6] = 0x02000000u | (uint16_t)it->y;
    cpu->gpr[7] = 0x06000000u | (it->colour & 0xFFFFFFu);
    psx_write_word(sp + 16u, 0x04000000u | it->flags);
    psx_write_word(sp + 20u, put_text(slot, it->text));
    if (it->small) font_small(); else font_restore();
}
static void add(int x, int flags, int y, const char *text, uint32_t colour, int small) {
    if (q_len >= (int)(sizeof queue / sizeof queue[0])) return;
    Item *it = &queue[q_len++];
    snprintf(it->text, sizeof it->text, "%s", text);
    it->x = (int16_t)x; it->y = (int16_t)y; it->flags = (uint8_t)flags; it->small = (uint8_t)small; it->colour = colour;
}

static void page_items(void) {
    const int y0 = dev_int("ATLANTIS_PCM_Y0", PAGE_Y0), step = dev_int("ATLANTIS_PCM_STEP", PAGE_STEP);
    const int lx = dev_int("ATLANTIS_PCM_LX", LABEL_X), vx = dev_int("ATLANTIS_PCM_VX", VALUE_X);
    for (int r = 0; r < page_n[page_no]; r++) {
        const int row = page_rows[page_no][r], sub = page_no ? r * (step + 3) + 6 : r * step;
        const uint32_t col = r == page_row ? lit_col : COL_DIM;
        const char *val = row_value(row);
        if (!val) { add(X_CENTRE, 6, y0 + sub + 4, row_label[row], col, 1); continue; }
        add(lx, 4, y0 + sub, row_label[row], col, 1);
        add(vx, 4, y0 + sub, val, col, 1);
    }
}

/* The caller's tag words: a1, a2, a3, then its sp+16, sp+20 (the list ends at the text pointer).
 * Callers put the tags in any order (the title x, y, colour; the rows colour, x, y). */
static int tag_slot(CPUState *cpu, unsigned tag, uint32_t *val) {
    for (int i = 0; i < 5; i++) {
        const uint32_t w = i < 3 ? cpu->gpr[5 + i] : psx_read_word(cpu->gpr[29] + 16u + 4u * (uint32_t)(i - 3));
        if ((w >> 24) == 0x80u) return -1;
        if ((w >> 24) == tag) { if (val) *val = w; return i; }
    }
    return -1;
}
static void tag_set(CPUState *cpu, unsigned tag, uint32_t value) {
    const int i = tag_slot(cpu, tag, NULL);
    const uint32_t w = (tag << 24) | (value & 0xFFFFFFu);
    if (i < 0) return;
    if (i < 3) cpu->gpr[5 + i] = w; else psx_write_word(cpu->gpr[29] + 16u + 4u * (uint32_t)(i - 3), w);
}

/* The game's call held back while our rows run. */
static int held;
static uint32_t held_a[4], held_s16, held_s20, held_ra, held_sp;

void __real_func_80051C04(CPUState *cpu);
void __wrap_func_80051C04(CPUState *cpu) {
    const int fresh = cpu->pc == 0u || cpu->pc == FONT_FN;
    const uint32_t ra = cpu->gpr[31];
    if (fresh && held && ra == FONT_FN && cpu->gpr[29] == held_sp) {   /* one of our rows returned */
        if (q_pos < q_len) { put_item(cpu, &queue[q_pos], q_pos); q_pos++; }
        else {                                                         /* the game's own call, as it was */
            for (int k = 0; k < 4; k++) cpu->gpr[4 + k] = held_a[k];
            psx_write_word(held_sp + 16u, held_s16); psx_write_word(held_sp + 20u, held_s20);
            cpu->gpr[31] = held_ra; held = 0; q_len = q_pos = 0; font_restore();
        }
        __real_func_80051C04(cpu);
        return;
    }
    if (fresh && held) { held = 0; q_len = q_pos = 0; font_restore(); }   /* stale (a savestate load) */
    if (fresh && g_psx_ram && (ra == RA_TITLE || ra == RA_ROW0 || ra == RA_ROW1 || ra == RA_ROW2)
        && rd32(0x80000000u | FE_MODULE) == FE_MODULE_ID) {
        seen_vbl = rd32(0x80000000u | VBLANKS); seen_any = 1;
        q_len = 0; q_pos = 0;
        const int row = ra == RA_ROW0 ? 0 : ra == RA_ROW1 ? 1 : ra == RA_ROW2 ? 2 : -1;
        uint32_t col = 0;
        if (row >= 0 && tag_slot(cpu, 6, &col) >= 0 && (col & 0xFFFFFFu) != (COL_DIM & 0xFFFFFFu)) lit_col = col;   /* the cursor row's pulse */
        if (page_open) {
            if (row >= 0) { cpu->pc = ra; return; }                       /* the game's own rows: hidden */
            psx_write_word(cpu->gpr[29] + 20u, put_text(31, page_no ? "CONTROLS" : "PC OPTIONS"));   /* the title */
            page_items();
        } else if (row >= 0) {
            tag_set(cpu, 2, (uint16_t)(ROW_Y0 + row * ROW_STEP));
            if (row == 2) {
                if (pc_sel) tag_set(cpu, 6, COL_DIM);
                add(X_CENTRE, 6, ROW_Y0 + 3 * ROW_STEP, "PC Options", pc_sel ? lit_col : COL_DIM, 0);
            }
        }
        if (q_len) {                                                   /* ours first, then the game's */
            const uint32_t sp = cpu->gpr[29];
            for (int k = 0; k < 4; k++) held_a[k] = cpu->gpr[4 + k];
            held_s16 = psx_read_word(sp + 16u); held_s20 = psx_read_word(sp + 20u);
            held_ra = ra; held_sp = sp; held = 1;
            put_item(cpu, &queue[0], 0); q_pos = 1;
            cpu->gpr[31] = FONT_FN;
        }
    }
    __real_func_80051C04(cpu);
}
