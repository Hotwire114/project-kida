/* Button prompts for PC players. Original author code and drawings: every glyph here is drawn at start
 * by the code below (discs, outlines, keycaps and a small stroke font), nothing is taken from the game
 * or from any controller maker's artwork.
 *
 * The game writes a button into its text as a two-character code that its font draws as two 16x16
 * cells of page (896,256), CLUT (848,482): cross "]^", circle "}|", square "{&", triangle "[#",
 * L1 "_*", R1 "$%". The cells (u,v), left then right:
 *   cross (192,112)(208,112)   circle (48,208)(32,208)   square (16,208)(224,0)
 *   triangle (160,112)(176,0)  L1 (224,112)(208,0)       R1 (192,0)(208,0)   (L1 and R1 share "1")
 * Text is drawn right to left, so the right cell comes first. With a PC style chosen, every right cell
 * is dropped and the left cell draws the whole 32x16 button from this atlas (op 0x40 of the patched
 * renderer, see runtime-CMakeLists.txt). The style follows the last device used: keyboard keycaps
 * (labelled with the keys actually bound), Xbox-style lettered discs (A B X Y, LB RB) for Xbox and
 * other pads, modern PlayStation shapes for PS4/PS5 pads; a PS3 pad or ATLANTIS_PROMPTS=original keeps
 * the game's own icons. ATLANTIS_PROMPTS=xbox|playstation|keyboard pins one. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <ctype.h>
#include <SDL3/SDL.h>

SDL_Scancode psx_keybinds_get_button(int player, int button);
void gr_wide_clear_margins(int base_x, int y, int h, uint16_t color, int sides);

enum { B_CROSS, B_CIRCLE, B_SQUARE, B_TRIANGLE, B_L1, B_R1, NB };
enum { ST_ORIGINAL, ST_XBOX, ST_PLAYSTATION, ST_KEYBOARD };
#define GW 128              /* one button, 4x the 32x16 it covers */
#define GH 64
#define NS 3                /* atlas rows: xbox, playstation, keyboard */
#define AW (GW * NB)
#define AH (GH * NS)

const unsigned char *volatile at_glyph_atlas;   /* AW x AH RGBA, rows top first; read by the renderer */
volatile int at_glyph_atlas_ver;
volatile int at_glyph_unavailable;   /* set by the renderer when it cannot draw them (high-resolution window) */

/* ---- drawing ---------------------------------------------------------------------------------- */
typedef struct { float r, g, b, a; } Col;
static Col rgb(int hex) { Col c = { ((hex >> 16) & 255) / 255.f, ((hex >> 8) & 255) / 255.f, (hex & 255) / 255.f, 1.f }; return c; }
static float *g_cv;   /* current glyph canvas, GW x GH straight RGBA floats */

static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static void put(int x, int y, Col c, float cov) {
    if (cov <= 0.f) return;
    float *p = g_cv + (y * GW + x) * 4, a = c.a * clampf(cov, 0.f, 1.f), out = a + p[3] * (1.f - a);
    if (out <= 0.f) return;
    for (int k = 0; k < 3; k++) p[k] = ((&c.r)[k] * a + p[k] * p[3] * (1.f - a)) / out;
    p[3] = out;
}
/* Shapes as signed distances (negative inside), filled with a soft edge. They are laid out on a 96 x 72
 * canvas of square pixels: the 32x16 VRAM cell shows at about 4:3 on screen (the PS1's pixels are not
 * square), so the 128x64 atlas cell stretches each design to undo that. */
#define VX (96.f / GW)
#define VY (72.f / GH)
typedef float (*Sdf)(float x, float y, const float *a);
static void fill(Sdf f, const float *a, Col c) {
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) put(x, y, c, 0.5f - f((x + 0.5f) * VX, (y + 0.5f) * VY, a));
}
static float sd_circle(float x, float y, const float *a) { return hypotf(x - a[0], y - a[1]) - a[2]; }
static float sd_ring(float x, float y, const float *a) { return fabsf(hypotf(x - a[0], y - a[1]) - a[2]) - a[3] * 0.5f; }
static float sd_rrect(float x, float y, const float *a) {   /* cx cy hw hh radius */
    float qx = fabsf(x - a[0]) - a[2] + a[4], qy = fabsf(y - a[1]) - a[3] + a[4];
    float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0, in = qx > qy ? qx : qy;
    return hypotf(ox, oy) + (in < 0 ? in : 0) - a[4];
}
static float sd_rrect_line(float x, float y, const float *a) { return fabsf(sd_rrect(x, y, a)) - a[5] * 0.5f; }
static float seg(float x, float y, float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay, t = ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy + 1e-6f);
    t = clampf(t, 0.f, 1.f);
    return hypotf(x - ax - t * dx, y - ay - t * dy);
}
static float sd_poly_line(float x, float y, const float *a) {   /* n, thickness, then n points, closed */
    int n = (int)a[0]; float d = 1e9f;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        float s = seg(x, y, a[2 + 2 * i], a[3 + 2 * i], a[2 + 2 * j], a[3 + 2 * j]);
        if (s < d) d = s;
    }
    return d - a[1] * 0.5f;
}
static float sd_lines(float x, float y, const float *a) {   /* n segments, thickness, then 4 floats each */
    int n = (int)a[0]; float d = 1e9f;
    for (int i = 0; i < n; i++) {
        float s = seg(x, y, a[2 + 4 * i], a[3 + 4 * i], a[4 + 4 * i], a[5 + 4 * i]);
        if (s < d) d = s;
    }
    return d - a[1] * 0.5f;
}

/* A small stroke font on a 4 x 6 grid: strokes are polylines, '|' starts a new one. */
static const char *stroke_of(int ch) {
    if (ch == 'v') return "2 0 2 6|0 4.2 2 6 4 4.2";   /* down arrow; letters are upper case */
    switch (toupper(ch)) {
    case 'A': return "0 6 0 2 2 0 4 2 4 6|0 3.5 4 3.5";
    case 'B': return "0 0 0 6 3 6 4 5 4 4 3 3 0 3|0 0 3 0 4 1 4 2 3 3";
    case 'C': return "4 1 3 0 1 0 0 1 0 5 1 6 3 6 4 5";
    case 'D': return "0 0 0 6 2 6 4 4 4 2 2 0 0 0";
    case 'E': return "4 0 0 0 0 6 4 6|0 3 3 3";
    case 'F': return "4 0 0 0 0 6|0 3 3 3";
    case 'G': return "4 1 3 0 1 0 0 1 0 5 1 6 3 6 4 5 4 3 2 3";
    case 'H': return "0 0 0 6|4 0 4 6|0 3 4 3";
    case 'I': return "1 0 3 0|2 0 2 6|1 6 3 6";
    case 'J': return "4 0 4 5 3 6 1 6 0 5";
    case 'K': return "0 0 0 6|4 0 0 4|1.3 3 4 6";
    case 'L': return "0 0 0 6 4 6";
    case 'M': return "0 6 0 0 2 3 4 0 4 6";
    case 'N': return "0 6 0 0 4 6 4 0";
    case 'O': return "1 0 3 0 4 1 4 5 3 6 1 6 0 5 0 1 1 0";
    case 'P': return "0 6 0 0 3 0 4 1 4 2 3 3 0 3";
    case 'Q': return "1 0 3 0 4 1 4 5 3 6 1 6 0 5 0 1 1 0|2.5 4.5 4 6";
    case 'R': return "0 6 0 0 3 0 4 1 4 2 3 3 0 3|2 3 4 6";
    case 'S': return "4 1 3 0 1 0 0 1 0 2 1 3 3 3 4 4 4 5 3 6 1 6 0 5";
    case 'T': return "0 0 4 0|2 0 2 6";
    case 'U': return "0 0 0 5 1 6 3 6 4 5 4 0";
    case 'V': return "0 0 2 6 4 0";
    case 'W': return "0 0 1 6 2 3 3 6 4 0";
    case 'X': return "0 0 4 6|4 0 0 6";
    case 'Y': return "0 0 2 3 4 0|2 3 2 6";
    case 'Z': return "0 0 4 0 0 6 4 6";
    case '0': return "1 0 3 0 4 1 4 5 3 6 1 6 0 5 0 1 1 0|3.5 1 0.5 5";
    case '1': return "1 1 2 0 2 6|1 6 3 6";
    case '2': return "0 1 1 0 3 0 4 1 4 2 0 6 4 6";
    case '3': return "0 1 1 0 3 0 4 1 4 2 3 3 4 4 4 5 3 6 1 6 0 5|1.5 3 3 3";
    case '4': return "3 6 3 0 0 4 4 4";
    case '5': return "4 0 0 0 0 3 3 3 4 4 4 5 3 6 1 6 0 5";
    case '6': return "3 0 1 0 0 1 0 5 1 6 3 6 4 5 4 4 3 3 0 3";
    case '7': return "0 0 4 0 1 6";
    case '8': return "1 0 3 0 4 1 4 2 3 3 1 3 0 2 0 1 1 0|1 3 0 4 0 5 1 6 3 6 4 5 4 4 3 3";
    case '9': return "4 3 1 3 0 2 0 1 1 0 3 0 4 1 4 5 3 6 1 6";
    case '-': return "0.5 3 3.5 3";
    case '/': return "4 0 0 6";
    case '.': return "2 5.6 2 6";
    case '<': return "4 3 0 3|1.8 1 0 3 1.8 5";        /* arrows, for the cursor keys */
    case '>': return "0 3 4 3|2.2 1 4 3 2.2 5";
    case '^': return "2 6 2 0|0 1.8 2 0 4 1.8";
    default:  return NULL;
    }
}
#define MAXSEG 64
static float g_segs[2 + 4 * MAXSEG];
/* Text centred on (cx, cy), cap height hgt, stroke thickness th, squeezed to fit maxw. */
static void text(const char *s, float cx, float cy, float hgt, float th, float maxw, Col c) {
    int n = (int)strlen(s);
    if (!n) return;
    float sc = hgt / 6.f, adv = 4.f * sc + th * 1.6f, w = n * adv - th * 1.6f;
    if (w > maxw) { float k = maxw / w; sc *= k; adv *= k; w = maxw; }
    float x0 = cx - w * 0.5f, y0 = cy - hgt * 0.5f;
    int ns = 0;
    for (int i = 0; i < n; i++) {
        const char *st = stroke_of((unsigned char)s[i]);
        if (!st) continue;
        float px = 0, py = 0; int have = 0;
        const char *p = st;
        while (*p) {
            if (*p == '|') { have = 0; p++; continue; }
            char *e; float gx = strtof(p, &e); if (e == p) { p++; continue; } p = e;
            float gy = strtof(p, &e); p = e;
            const float qx = x0 + i * adv + gx * sc, qy = y0 + gy * (hgt / 6.f);   /* squeezed across only */
            if (have && ns < MAXSEG) {
                g_segs[2 + 4 * ns] = px; g_segs[3 + 4 * ns] = py; g_segs[4 + 4 * ns] = qx; g_segs[5 + 4 * ns] = qy; ns++;
            }
            px = qx; py = qy; have = 1;
            while (*p == ' ') p++;
        }
    }
    g_segs[0] = (float)ns; g_segs[1] = th;
    fill(sd_lines, g_segs, c);
}

/* ---- the three styles ------------------------------------------------------------------------- */
static const char *const B_XBOX[NB] = { "A", "B", "X", "Y", "LB", "RB" };
static const int X_COL[NB] = { 0x5fd35a, 0xf0574f, 0x4fa3f7, 0xf5c93a, 0xffffff, 0xffffff };

static void disc_base(void) {
    float shadow[3] = { 48, 38, 32 }, body[3] = { 48, 35.5f, 31.5f }, rim[4] = { 48, 35.5f, 29.8f, 2.4f };
    Col sh = rgb(0x000000); sh.a = 0.45f;
    fill(sd_circle, shadow, sh);
    fill(sd_circle, body, rgb(0x24272c));
    Col r = rgb(0x5a5f68); r.a = 0.9f;
    fill(sd_ring, rim, r);
}
static void bumper_base(void) {
    float shadow[5] = { 48, 38, 45, 31, 15 }, body[5] = { 48, 35.5f, 45, 31, 15 }, rim[6] = { 48, 35.5f, 43.3f, 29.3f, 13.3f, 2.4f };
    Col sh = rgb(0x000000); sh.a = 0.45f;
    fill(sd_rrect, shadow, sh);
    fill(sd_rrect, body, rgb(0x24272c));
    Col r = rgb(0x5a5f68); r.a = 0.9f;
    fill(sd_rrect_line, rim, r);
}
static void draw_xbox(int b) {
    if (b >= B_L1) { bumper_base(); text(B_XBOX[b], 48, 35.5f, 30, 6.f, 66, rgb(0xf2f2f2)); return; }
    disc_base();
    text(B_XBOX[b], 48, 35.5f, 32, 7.f, 40, rgb(X_COL[b]));
}
static void draw_playstation(int b) {
    if (b >= B_L1) { bumper_base(); text(b == B_L1 ? "L1" : "R1", 48, 35.5f, 30, 6.f, 66, rgb(0xf2f2f2)); return; }
    disc_base();
    const float th = 6.f;
    if (b == B_CROSS) {
        float a[2 + 8] = { 2, th, 35, 22.5f, 61, 48.5f, 61, 22.5f, 35, 48.5f };
        fill(sd_lines, a, rgb(0x7ea6ff));
    } else if (b == B_CIRCLE) {
        float a[4] = { 48, 35.5f, 15, th };
        fill(sd_ring, a, rgb(0xff6b6b));
    } else if (b == B_SQUARE) {
        float a[6] = { 48, 35.5f, 14, 14, 1.5f, th };
        fill(sd_rrect_line, a, rgb(0xf08ad8));
    } else {
        float a[2 + 6] = { 3, th, 48, 19.5f, 64.5f, 47.5f, 31.5f, 47.5f };
        fill(sd_poly_line, a, rgb(0x3ee0b4));
    }
}
/* A short label for a bound key: the layout's own name, cut to fit a keycap. */
static void key_label(SDL_Scancode sc, char *out, size_t n) {
    static const struct { const char *from, *to; } ab[] = {
        { "Return", "ENT" }, { "Enter", "ENT" }, { "Space", "SPC" }, { "Tab", "TAB" }, { "Escape", "ESC" },
        { "Backspace", "BKS" }, { "Left Shift", "SHF" }, { "Right Shift", "SHF" }, { "Left Ctrl", "CTL" },
        { "Right Ctrl", "CTL" }, { "Left Alt", "ALT" }, { "Right Alt", "ALT" }, { "Up", "^" }, { "Down", "v" },
        { "Left", "<" }, { "Right", ">" }, { "Delete", "DEL" }, { "Insert", "INS" }, { "Home", "HOM" },
        { "End", "END" }, { "PageUp", "PGU" }, { "PageDown", "PGD" },
    };
    out[0] = 0;
    if ((int)sc > 512 && (int)sc <= 517) { snprintf(out, n, "M%d", (int)sc - 512); return; }   /* mouse binds */
    if (sc == SDL_SCANCODE_UNKNOWN) { snprintf(out, n, "-"); return; }
    const char *name = SDL_GetKeyName(SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false));
    if (!name || !*name) name = SDL_GetScancodeName(sc);
    if (!name || !*name) { snprintf(out, n, "?"); return; }
    for (size_t i = 0; i < sizeof ab / sizeof ab[0]; i++)
        if (!SDL_strcasecmp(name, ab[i].from)) { snprintf(out, n, "%s", ab[i].to); return; }
    if (!strncmp(name, "Keypad ", 7)) name += 7;
    size_t k = 0;
    for (const char *p = name; *p && k + 1 < n && k < 3; p++)
        if (stroke_of(toupper((unsigned char)*p))) out[k++] = (char)toupper((unsigned char)*p);
    out[k] = 0;
    if (!k) snprintf(out, n, "?");
}
static void draw_keyboard(int b, const char *label) {
    const size_t len = strlen(label);
    const float hw = len <= 1 ? 31.f : len == 2 ? 40.f : 46.f;
    float shadow[5] = { 48, 38, hw, 31, 10 }, edge[5] = { 48, 36, hw, 31, 10 }, face[5] = { 48, 32.5f, hw - 4.f, 26, 8 };
    Col sh = rgb(0x000000); sh.a = 0.4f;
    fill(sd_rrect, shadow, sh);
    fill(sd_rrect, edge, rgb(0x8d939c));
    fill(sd_rrect, face, rgb(0xe9ecf0));
    text(label, 48, 32.5f, 28, 6.f, hw * 2.f - 18.f, rgb(0x23262b));
    (void)b;
}

static uint32_t g_keys_hash = 0xFFFFFFFFu;
static uint32_t keys_hash(void) {
    static const int idx[NB] = { 4, 5, 6, 7, 8, 9 };   /* PSX_KB_CROSS .. PSX_KB_R1 */
    uint32_t h = 2166136261u;
    for (int i = 0; i < NB; i++) h = (h ^ (uint32_t)psx_keybinds_get_button(1, idx[i])) * 16777619u;
    return h;
}
static void build_atlas(void) {
    static const int idx[NB] = { 4, 5, 6, 7, 8, 9 };
    unsigned char *px = (unsigned char *)calloc((size_t)AW * AH, 4);
    float *cv = (float *)malloc(sizeof(float) * GW * GH * 4);
    if (!px || !cv) { free(px); free(cv); return; }
    g_cv = cv;
    for (int s = 0; s < NS; s++)
        for (int b = 0; b < NB; b++) {
            memset(cv, 0, sizeof(float) * GW * GH * 4);
            if (s == 0) draw_xbox(b);
            else if (s == 1) draw_playstation(b);
            else { char lab[8]; key_label(psx_keybinds_get_button(1, idx[b]), lab, sizeof lab); draw_keyboard(b, lab); }
            for (int y = 0; y < GH; y++)
                for (int x = 0; x < GW; x++) {
                    const float *p = cv + (y * GW + x) * 4;
                    unsigned char *q = px + (((size_t)(s * GH + y) * AW) + (size_t)(b * GW + x)) * 4;
                    for (int k = 0; k < 4; k++) q[k] = (unsigned char)(clampf(p[k], 0.f, 1.f) * 255.f + 0.5f);
                }
        }
    free(cv);
    g_keys_hash = keys_hash();
    at_glyph_atlas = px;            /* the previous atlas stays allocated: the renderer may still read it */
    __atomic_add_fetch(&at_glyph_atlas_ver, 1, __ATOMIC_RELEASE);
    if (getenv("ATLANTIS_PROMPTS_DUMP")) {   /* dev: write the atlas out as a PPM on black */
        FILE *f = fopen(getenv("ATLANTIS_PROMPTS_DUMP"), "wb");
        if (f) {
            fprintf(f, "P6 %d %d 255\n", AW, AH);
            for (size_t i = 0; i < (size_t)AW * AH; i++) {
                unsigned char o[3]; const unsigned char *q = px + i * 4;
                for (int k = 0; k < 3; k++) o[k] = (unsigned char)(q[k] * q[3] / 255 + 48 * (255 - q[3]) / 255);
                fwrite(o, 1, 3, f);
            }
            fclose(f);
        }
    }
}

/* ---- which device ----------------------------------------------------------------------------- */
static int g_style = -1, g_pinned = -1;
static int style_for_pad(SDL_Gamepad *gp) {
    switch (SDL_GetGamepadType(gp)) {
    case SDL_GAMEPAD_TYPE_PS3: return ST_ORIGINAL;
    case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: return ST_PLAYSTATION;
    default: return ST_XBOX;
    }
}
static int pad_active(SDL_Gamepad *gp) {
    for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; b++)
        if (b != SDL_GAMEPAD_BUTTON_GUIDE && SDL_GetGamepadButton(gp, (SDL_GamepadButton)b)) return 1;
    for (int a = 0; a < SDL_GAMEPAD_AXIS_COUNT; a++) {
        const int v = SDL_GetGamepadAxis(gp, (SDL_GamepadAxis)a);
        if (v > 20000 || v < -20000) return 1;
    }
    return 0;
}
static int keyboard_active(void) {
    static const int idx[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 14, 15 };
    int n = 0; const bool *keys = SDL_GetKeyboardState(&n);
    if (!keys) return 0;
    for (size_t i = 0; i < sizeof idx / sizeof idx[0]; i++) {
        const int sc = (int)psx_keybinds_get_button(1, idx[i]);
        if (sc > 0 && sc < n && keys[sc]) return 1;
    }
    return 0;
}

/* Once a VBlank (atlantis_pc.c). */
static void pinned_init(void) {
    if (g_pinned >= 0) return;
    const char *e = getenv("ATLANTIS_PROMPTS");
    g_pinned = !e || !SDL_strcasecmp(e, "auto") ? 99
             : !SDL_strcasecmp(e, "original") || !SDL_strcasecmp(e, "ps1") ? ST_ORIGINAL
             : !SDL_strcasecmp(e, "xbox") ? ST_XBOX
             : !SDL_strcasecmp(e, "playstation") || !SDL_strcasecmp(e, "ps") ? ST_PLAYSTATION
             : !SDL_strcasecmp(e, "keyboard") ? ST_KEYBOARD : 99;
}
/* PC menu (at_pcmenu.c): 99 = follow the device in use, else a fixed style. */
int at_prompts_pinned(void) { pinned_init(); return g_pinned; }
void at_prompts_set_style(int pinned) { pinned_init(); g_pinned = pinned; if (pinned != 99) g_style = pinned; }
void at_prompts_vblank(void) {
    static int tick;
    pinned_init();
    if (!at_glyph_atlas || ((++tick & 63) == 0 && keys_hash() != g_keys_hash)) build_atlas();
    if (g_pinned != 99) { g_style = g_pinned; return; }
    int count = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    int pad_style = -1, any_pad = -1;
    for (int i = 0; ids && i < count; i++) {
        SDL_Gamepad *gp = SDL_GetGamepadFromID(ids[i]);
        if (!gp) continue;
        if (any_pad < 0) any_pad = style_for_pad(gp);
        if (pad_style < 0 && pad_active(gp)) pad_style = style_for_pad(gp);
    }
    SDL_free(ids);
    if (pad_style >= 0) g_style = pad_style;
    else if (keyboard_active()) g_style = ST_KEYBOARD;
    else if (g_style < 0) g_style = any_pad >= 0 ? any_pad : ST_KEYBOARD;
}

/* From the textured-rect wrapper: 1 = handled (drawn or dropped), 0 = draw the game's own cell. */
int at_prompts_cell(int x, int y, int w, int h, int u, int v, int cx, int cy, unsigned tp) {
    if (w != 16 || h != 16 || cx != 848 || cy != 482 || (tp & 0x19F) != 0x01E) return 0;
    if (g_style <= ST_ORIGINAL || !at_glyph_atlas || at_glyph_unavailable) return 0;
    int b = -1;
    switch ((u << 8) | v) {
    case (192 << 8) | 112: b = B_CROSS; break;
    case (48 << 8) | 208:  b = B_CIRCLE; break;
    case (16 << 8) | 208:  b = B_SQUARE; break;
    case (160 << 8) | 112: b = B_TRIANGLE; break;
    case (224 << 8) | 112: b = B_L1; break;
    case (192 << 8) | 0:   b = B_R1; break;
    case (208 << 8) | 112: case (32 << 8) | 208: case (224 << 8) | 0: case (176 << 8) | 0: case (208 << 8) | 0:
        return 1;   /* right halves: the left cell draws the whole button */
    default: return 0;
    }
    gr_wide_clear_margins(x, y, 16, (uint16_t)((g_style - ST_XBOX) * NB + b), 0x40 | (32 << 8));
    return 1;
}

/* The front end's own button icons (SELECT / EXIT / CONFIRM under the Options boards, ...) are not
 * font cells but sprites from the same page, drawn by the sprite routine 0x800504C0: 24x14 discs
 * cross (232,160), circle (208,160), square (128,176), triangle (152,176) and 32x14 L1 (144,160),
 * R1 (176,160); the CLUT gives each its colour, so it is not checked. With a PC style chosen they
 * become the same buttons as in the text, in a 2:1 box of the sprite's height centred on it. */
void at_aim_seen(void);   /* at_pcmenu.c */
int at_prompts_sprite(int x, int y, int w, int h, int u, int v, unsigned tp) {
    /* The aiming view's crosshair, a 38x21 half-transparent sprite: drawn smooth at any resolution. Its place in
     * the texture page differs by level (Fire Trial 192,64, Outer Atlantis 64,64), so only its size is checked. */
    const int crosshair = w == 38 && h == 21;
    if (crosshair) at_aim_seen();
    if (crosshair && !at_glyph_unavailable) {
        static int own = -1;
        if (own < 0) { const char *e = getenv("ATLANTIS_CROSSHAIR"); own = !(e && !strcmp(e, "original")); }
        if (own) { gr_wide_clear_margins(x, y, h, 255, 0x40 | (w << 8)); return 1; }
    }
    if (h < 12 || h > 16 || (w != 24 && w != 32) || (tp & 0x19F) != 0x01E) return 0;
    if (g_style <= ST_ORIGINAL || !at_glyph_atlas || at_glyph_unavailable) return 0;
    int b = -1;
    switch ((u << 8) | v) {
    case (232 << 8) | 160: b = B_CROSS; break;
    case (208 << 8) | 160: b = B_CIRCLE; break;
    case (128 << 8) | 176: b = B_SQUARE; break;
    case (152 << 8) | 176: b = B_TRIANGLE; break;
    case (144 << 8) | 160: b = B_L1; break;
    case (176 << 8) | 160: b = B_R1; break;
    default: return 0;
    }
    const int bw = 2 * h;
    gr_wide_clear_margins(x + (w - bw) / 2, y, h, (uint16_t)((g_style - ST_XBOX) * NB + b), 0x40 | (bw << 8));
    return 1;
}
