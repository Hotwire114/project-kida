/* Project Kida achievements (list in at_achievements.h). LGPL-2.1-or-later. Original author code.
 *
 * Everything is read from the game at each VBlank; nothing in the game is changed.
 *
 *  - Level: 0x80095A1D is the level being played (2..14 the story in order, 1 the front end, 15
 *    the Save Game board, 16 the ending film). 0x80095A1E is the one to load next. Starting a game
 *    sets it from the front end; a finished level hands over to the next (by way of the Save Game
 *    board, which returns to the level in its resume word 0x800992D4).
 *    A level counts as finished when the game moves on from it, in play, to a later one: the last
 *    story level seen is kept until the front end comes back (a loaded game, a quit, a game over),
 *    and moving from it to a later level, or from Save Kida (14) to the ending (16), finishes it.
 *  - Attract demos: the title plays levels by itself with 0x80095F8F = 1 (set by the front end's
 *    demo picker, 0x8009F104). Nothing counts while it is set.
 *  - Level Selector (the front end's cheat code, 0x800A728C: 0x80096A50 |= 7; bit 0 shows LEVEL
 *    SELECTOR, bit 2 opens the Special Features): while bits 0-1 are set, levels do not count.
 *  - Green crystals: the progress record at 0x80099238 keeps one bit per level at +0x88
 *    (0x800992C0), set as the crystal is picked up (item kind 0x3A, "Green Crystal"; the item
 *    setup at 0x800154C4 removes a crystal whose bit is set). The front end opens the Model Viewer
 *    at 13 bits over levels 2..14 and 16 (0x800A3498). Hidden extra lives: the same at +0x8C
 *    (0x800992C4), item kind 0x3B, "Extra Life". Both checked: a Mansion pickup set bit 2.
 *  - A charged weapon: the backpack's COMBINE runs func_80019CD0(a, b) (called from 0x8001AC18), which
 *    looks the pair up in the combine table at 0x80088008 (0x22 entries of 16 bytes: kind, kind,
 *    result, colour), takes both items, gives the result and returns its kind (-1: no such pair).
 *    Its caller is in the same generated file, so a linker wrap never sees the call: instead the
 *    backpack is read each VBlank (0x80097040: up to 20 entries of int16 kind, u8 count, u8; -1 ends;
 *    the count of entries at $gp+804 = 0x80094F30). A combine is a crystal used up while a powered
 *    weapon kind appears, in the same level. Weapons charged by a crystal (Blue 9, Orange
 *    0xA, Purple 0xB): the Atlantean Boomerang (1) gives Long Range (2), High Power (3) or Lightning
 *    Storm (0x33); the Atlantean Bolt Staff (0x20) gives 0x3E..0x40. Item kinds: the table at
 *    0x800878EC, 28 bytes each, word 5 = message id.
 *
 * The pop-up: a small card at the top left of the window, drawn by the runtime's host overlay (the
 * image its on-screen messages use, wrapped here: host_osd_image / host_osd_needs_present), so it
 * shows over levels, menus and films alike. Rendered with Windows' own fonts (Palatino Linotype,
 * as the launcher) at the overlay's 480-line scale. ATLANTIS_ACH_POPUPS=0 (launcher: Achievements >
 * Pop-ups) turns it off; achievements are earned all the same. ATLANTIS_ACH_PREVIEW=<index> shows
 * that card over and over without earning it (screenshots). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <windows.h>
#include "at_achievements.h"
#include "at_recomplauncher.h"

extern uint8_t *g_psx_ram;

#define LEVEL_NOW     0x00095A1Du
#define DEMO          0x00095F8Fu
#define CHEATS        0x00096A50u
#define GREEN_BITS    0x000992C0u
#define LIFE_BITS     0x000992C4u
#define INVENTORY     0x00097040u      /* the backpack */
#define INV_COUNT     0x00094F30u      /* its entries in use ($gp+804) */
#define STORY_BITS    0x00017FFCu      /* levels 2..14 and 16, as the front end counts them */

static uint32_t rd32(uint32_t a) { uint32_t v; memcpy(&v, g_psx_ram + (a & 0x1FFFFCu), 4); return v; }
static uint8_t rd8(uint32_t a) { return g_psx_ram[a & 0x1FFFFFu]; }
static int bits(uint32_t v) { int n = 0; while (v) { n += (int)(v & 1u); v >>= 1; } return n; }

/* ---- State: achievements.ini / achievements.json next to launcher.ini ---------------------- */
static char ini[MAX_PATH], json[MAX_PATH];
static long long unlocked[AT_A_COUNT];
static uint32_t green, lives;
static int loaded;
static void paths(void) {
    const char *e = getenv("ATLANTIS_ACHIEVEMENTS");   /* tests: another file */
    if (e && *e) snprintf(ini, sizeof ini, "%s", e);
    else {   /* the game runs from <game folder>\runtime */
        char exe[MAX_PATH]; GetModuleFileNameA(NULL, exe, MAX_PATH);
        char *s = strrchr(exe, '\\'); if (s) *s = 0; s = strrchr(exe, '\\'); if (s) *s = 0;
        snprintf(ini, sizeof ini, "%s\\achievements.ini", exe);
    }
    snprintf(json, sizeof json, "%s", ini);
    char *dot = strrchr(json, '.'); if (dot) strcpy(dot, ".json");
}
static void load(void) {
    if (loaded) return;
    loaded = 1; paths();
    for (int i = 0; i < AT_A_COUNT; i++) {
        char v[32]; GetPrivateProfileStringA("achievements", at_achievements[i].id, "0", v, sizeof v, ini);
        unlocked[i] = _atoi64(v);
    }
    green = (uint32_t)GetPrivateProfileIntA("progress", "green", 0, ini) & STORY_BITS;
    lives = (uint32_t)GetPrivateProfileIntA("progress", "lives", 0, ini) & STORY_BITS;
    at_rl_start();
    for (int i = 0; i < AT_A_COUNT; i++) if (unlocked[i]) at_rl_event(at_achievements[i].id, 1);
}
static void json_str(FILE *f, const char *s) {
    fputc('"', f); for (; *s; s++) { if (*s == '"' || *s == '\\') fputc('\\', f); fputc(*s, f); } fputc('"', f);
}
static void save(void) {
    char v[32];
    for (int i = 0; i < AT_A_COUNT; i++) if (unlocked[i]) {
        snprintf(v, sizeof v, "%lld", unlocked[i]); WritePrivateProfileStringA("achievements", at_achievements[i].id, v, ini); }
    snprintf(v, sizeof v, "%u", green); WritePrivateProfileStringA("progress", "green", v, ini);
    snprintf(v, sizeof v, "%u", lives); WritePrivateProfileStringA("progress", "lives", v, ini);
    /* achievements.json: the whole list with points, for launchers that show achievements */
    char tmp[MAX_PATH + 8]; snprintf(tmp, sizeof tmp, "%s.tmp", json);
    FILE *f = fopen(tmp, "wb"); if (!f) return;
    int total = 0, earned = 0;
    for (int i = 0; i < AT_A_COUNT; i++) { total += at_achievements[i].points; if (unlocked[i]) earned += at_achievements[i].points; }
    fprintf(f, "{\n  \"game\": \"Atlantis: The Lost Empire\",\n  \"id\": \"SCES-03533\",\n  \"points_total\": %d,\n  \"points_earned\": %d,\n  \"achievements\": [\n", total, earned);
    for (int i = 0; i < AT_A_COUNT; i++) {
        const AtAchievement *a = &at_achievements[i];
        fprintf(f, "    {\"id\": "); json_str(f, a->id); fprintf(f, ", \"name\": "); json_str(f, a->name);
        fprintf(f, ", \"description\": "); json_str(f, a->desc);
        fprintf(f, ", \"points\": %d, \"unlocked\": %lld", a->points, unlocked[i]);
        if (a->progress_goal) fprintf(f, ", \"progress\": %d, \"goal\": %d", bits(green), a->progress_goal);
        fprintf(f, "}%s\n", i + 1 < AT_A_COUNT ? "," : "");
    }
    fprintf(f, "  ]\n}\n"); fclose(f);
    MoveFileExA(tmp, json, MOVEFILE_REPLACE_EXISTING);
}

/* ---- Unlocks -------------------------------------------------------------------------------- */
static int queue[AT_A_COUNT + 1], queue_n;
/* live: earned at this moment, not found in a loaded save. RecompLauncher also hears of one earned again
 * live: there it moves up from Casual to Ranked. */
static void unlock(int i, int live) {
    load();
    if (live || !unlocked[i]) at_rl_event(at_achievements[i].id, !live);
    if (unlocked[i]) return;
    unlocked[i] = (long long)time(NULL);
    save();
    fprintf(stdout, "atlantis: achievement %s (%d points)\n", at_achievements[i].id, at_achievements[i].points); fflush(stdout);
    if (queue_n < AT_A_COUNT) queue[queue_n++] = i;
}
/* The backpack: crystals held (Blue, Orange, Purple) and which powered weapons are in it (bit per
 * entry of `powered`). */
static const int powered[] = {2, 3, 0x33, 0x3E, 0x3F, 0x40};   /* boomerangs, then Kida's staffs */
static void backpack(int *crystals, unsigned *weapons) {
    *crystals = 0; *weapons = 0;
    uint32_t n = rd32(INV_COUNT); if (n > 20) n = 20;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t a = INVENTORY + i * 4u;
        const int kind = (int16_t)(g_psx_ram[a] | g_psx_ram[a + 1] << 8), count = g_psx_ram[a + 2];
        if (kind < 0) break;
        if (kind >= 9 && kind <= 11) *crystals += count;
        for (unsigned k = 0; k < sizeof powered / sizeof *powered; k++) if (kind == powered[k]) *weapons |= 1u << k;
    }
}
static int inv_level = -1, inv_crystals; static unsigned inv_weapons;
static void backpack_vblank(int level) {
    int c; unsigned w; backpack(&c, &w);
    if (inv_level == level && c < inv_crystals && (w & ~inv_weapons)) {
        unsigned k = 0; while (!((w & ~inv_weapons) >> k & 1u)) k++;
        fprintf(stdout, "atlantis: combined a crystal into item kind 0x%X\n", (unsigned)powered[k]); fflush(stdout);
        unlock(AT_A_CHARGED, 1);
    }
    inv_level = level; inv_crystals = c; inv_weapons = w;
}

/* ---- The card ------------------------------------------------------------------------------ *
 * Authored at the overlay's scale (a 480-line window; the runtime enlarges it by whole steps,
 * 2x at 1080p). Deep-sea blue glass, an old-gold frame and edge, a green Atlantean crystal, the
 * label in small gold capitals and the name in cream. It opens rightwards from its gold edge,
 * the edge flashes as it lands, then the name is written out a letter at a time. */
#define CARD_H        46
#define CARD_IN_MS    240u
#define CARD_TYPE_MS  24u
#define CARD_HOLD_MS  3800u
static uint32_t card_px[512 * CARD_H];
static int card_w, card_on;
static HDC card_dc; static HBITMAP card_bmp; static uint32_t *card_bits; static HFONT font_label, font_name;
static int popups = -1;
static int popups_on(void) {
    if (popups < 0) {
        const char *e = getenv("ATLANTIS_ACH_POPUPS");
        if (e && *e) popups = *e != '0';
        else {   /* launcher.ini [options] achievement_popups, as the launcher writes it */
            char li[MAX_PATH]; snprintf(li, sizeof li, "%s", ini); char *s = strrchr(li, '\\');
            if (s) strcpy(s + 1, "launcher.ini");
            popups = GetPrivateProfileIntA("options", "achievement_popups", 1, li) != 0;
        }
    }
    return popups;
}
static int card_setup(void) {
    if (card_dc) return 1;
    BITMAPINFO bi; memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = 512; bi.bmiHeader.biHeight = -CARD_H;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    card_dc = CreateCompatibleDC(NULL);
    card_bmp = CreateDIBSection(card_dc, &bi, DIB_RGB_COLORS, (void **)&card_bits, NULL, 0);
    if (!card_dc || !card_bmp || !card_bits) return 0;
    SelectObject(card_dc, card_bmp);
    font_label = CreateFontW(-10, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, VARIABLE_PITCH, L"Palatino Linotype");
    font_name = CreateFontW(-15, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                            ANTIALIASED_QUALITY, VARIABLE_PITCH, L"Palatino Linotype");
    SetBkMode(card_dc, TRANSPARENT);
    return 1;
}
static void px_set(int x, int y, int r, int g, int b) {
    if (x < 0 || y < 0 || x >= 512 || y >= CARD_H) return;
    card_bits[y * 512 + x] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}
static void rect(int x0, int y0, int w, int h, int r, int g, int b) {
    for (int y = y0; y < y0 + h; y++) for (int x = x0; x < x0 + w; x++) px_set(x, y, r, g, b);
}
static int text_w(HFONT f, const char *s) {
    SelectObject(card_dc, f); SIZE sz = {0, 0}; GetTextExtentPoint32A(card_dc, s, (int)strlen(s), &sz); return sz.cx;
}
/* The crystal: a long gem, its faces shaded light to dark green, a gold rim. */
static void crystal(int cx, int top, int h) {
    const int half = h * 5 / 16;
    for (int y = 0; y < h; y++) {
        const double f = y < h / 3 ? (double)y / (h / 3) : (double)(h - 1 - y) / (h - 1 - h / 3);
        const int w = (int)(half * f + 0.5);
        for (int x = -w; x <= w; x++) {
            const int lit = x < 0 ? 1 : 0, edge = x == -w || x == w;
            if (edge) px_set(cx + x, top + y, 214, 176, 92);
            else if (lit) px_set(cx + x, top + y, 96 + (y < h / 3 ? 80 : 30), 236, 150);
            else px_set(cx + x, top + y, 22, 150 - y, 86);
        }
    }
    px_set(cx - 1, top + 3, 236, 255, 236); px_set(cx - 2, top + 5, 236, 255, 236);
}
static void card_render(int idx, int width, int shown_letters, double flash) {
    const AtAchievement *a = &at_achievements[idx];
    /* background: deep water, lighter at the top */
    for (int y = 0; y < CARD_H; y++) {
        const double t = (double)y / (CARD_H - 1);
        rect(0, y, 512, 1, (int)(14 - 6 * t), (int)(44 - 18 * t), (int)(66 - 24 * t));
    }
    /* old-gold frame: hairlines top and bottom, the bright edge at the left */
    rect(0, 0, 512, 1, 138, 106, 46); rect(0, CARD_H - 1, 512, 1, 138, 106, 46); rect(width - 1, 0, 1, CARD_H, 138, 106, 46);
    rect(0, 0, 3, CARD_H, 214 + (int)(41 * flash), 172 + (int)(76 * flash), 84 + (int)(150 * flash));
    crystal(22, 8, CARD_H - 16);
    char label[40]; snprintf(label, sizeof label, "ACHIEVEMENT   +%d", a->points);
    if (shown_letters >= 0) {
        SelectObject(card_dc, font_label); SetTextColor(card_dc, RGB(214, 176, 92));
        TextOutA(card_dc, 40, 6, label, (int)strlen(label));
        rect(40, 20, text_w(font_label, label), 1, 110, 84, 38);
        char name[64]; snprintf(name, sizeof name, "%s", a->name);
        if (shown_letters < (int)strlen(name)) name[shown_letters] = 0;
        SelectObject(card_dc, font_name); SetTextColor(card_dc, RGB(242, 230, 196));
        TextOutA(card_dc, 40, 22, name, (int)strlen(name));
    }
    GdiFlush();
    card_w = width;
    for (int y = 0; y < CARD_H; y++)
        for (int x = 0; x < width; x++) card_px[y * width + x] = 0xFF000000u | (card_bits[y * 512 + x] & 0xFFFFFFu);
}
static int card_full_width(int idx) {
    const AtAchievement *a = &at_achievements[idx];
    char label[40]; snprintf(label, sizeof label, "ACHIEVEMENT   +%d", a->points);
    int w = text_w(font_label, label), n = text_w(font_name, a->name);
    w = 40 + (w > n ? w : n) + 14;
    return w > 500 ? 500 : w < 160 ? 160 : w;
}
static int preview_index(void) {
    const char *e = getenv("ATLANTIS_ACH_PREVIEW"); if (!e || !*e) return -1;
    const int i = atoi(e); return i >= 0 && i < AT_A_COUNT ? i : -1;
}
static ULONGLONG card_start; static int card_key = -1;
static void card_vblank(void) {
    const int pv = preview_index();
    if ((!popups_on() || at_rl_quiet()) && pv < 0) {   /* RecompLauncher shows its own pop-up */ queue_n = 0; card_on = 0; return; }
    if (!queue_n && pv >= 0) queue[queue_n++] = pv;
    if (!queue_n || !card_setup()) { card_on = 0; return; }
    const ULONGLONG now = GetTickCount64();
    if (!card_start) card_start = now;
    const ULONGLONG t = now - card_start;
    if (t >= CARD_IN_MS + CARD_HOLD_MS) {
        memmove(queue, queue + 1, sizeof queue[0] * (size_t)--queue_n);
        card_start = 0; card_on = 0; card_key = -1;
        return;
    }
    const int idx = queue[0], full = card_full_width(idx);
    int width, letters;
    if (t < CARD_IN_MS) {
        const double p = 1.0 - (double)t / CARD_IN_MS;
        width = full - (int)(full * p * p * p); if (width < 4) width = 4;
        letters = -1;
    } else { width = full; letters = (int)((t - CARD_IN_MS) / CARD_TYPE_MS) + 1; }
    const double flash = t < CARD_IN_MS + 400u ? 1.0 - (double)t / (CARD_IN_MS + 400u) : 0.0;
    const int key = (width << 16) ^ (letters << 4) ^ (int)(flash * 15) ^ (idx << 26);
    if (key != card_key) { card_render(idx, width, letters, flash); card_key = key; }
    card_on = 1;
}

/* The runtime's host overlay (top left, enlarged by whole steps): our card while one is up. */
int __real_host_osd_image(const uint32_t **pixels, int *w, int *h);
int __wrap_host_osd_image(const uint32_t **pixels, int *w, int *h) {
    if (card_on && card_w > 0) {
        if (pixels) *pixels = card_px;
        if (w) *w = card_w;
        if (h) *h = CARD_H;
        return 1;
    }
    return __real_host_osd_image(pixels, w, h);
}
int __real_host_osd_needs_present(void);
int __wrap_host_osd_needs_present(void) { return card_on || __real_host_osd_needs_present(); }

/* ---- Every VBlank ------------------------------------------------------------------------------ */
static int last_story = 0, prev_level = -1;
static void level_finished(int level) {
    if (level < 2 || level > 14) return;
    fprintf(stdout, "atlantis: level %d finished\n", level); fflush(stdout);
    unlock(AT_A_LEVEL_FIRST + (level - 2), 1);
}
/* The crystals and lives a loaded game brings with it are not finds: whatever the record holds up to 2 s
 * after the front end (or a save state) hands over to a level came from there. */
static uint32_t seen_green, seen_lives;
static int since_load;
void __real_psx_frontend_on_savestate_loaded(void);
void __wrap_psx_frontend_on_savestate_loaded(void) {
    __real_psx_frontend_on_savestate_loaded();
    since_load = 0; inv_level = -1;
    at_rl_casual("save_state");
}
void at_ach_vblank(void) {
    if (!g_psx_ram) return;
    load();
    at_rl_frame();
    const int level = rd8(LEVEL_NOW), demo = rd8(DEMO) != 0, cheats = (rd32(CHEATS) & 3u) != 0;
    static int cheated;
    if (cheats && !cheated && !demo) at_rl_casual("cheats");
    if (!demo) cheated = cheats;
    if (demo) { since_load = 0; last_story = 0; prev_level = level; inv_level = -1; card_vblank(); return; }
    if (level != prev_level) {
        fprintf(stdout, "atlantis: level %d -> %d (last story level %d%s)\n", prev_level, level, last_story,
                cheats ? ", level selector on" : ""); fflush(stdout);
        if (level >= 2 && level <= 14 && (prev_level < 2 || prev_level > 15)) {
            since_load = 0;
            if (level > 2 || rd32(GREEN_BITS) || rd32(LIFE_BITS)) at_rl_save_loaded();   /* not a new game */
        }
        if (prev_level >= 0) {
            if (level >= 2 && level <= 14) {
                if (last_story >= 2 && level > last_story && !cheats) level_finished(last_story);
                last_story = level;
            } else if (level == 16) {
                if (last_story == 14 && !cheats) level_finished(14);
                last_story = 0;
            } else if (level != 15) last_story = 0;   /* the front end: a loaded game starts afresh */
        } else if (level >= 2 && level <= 14) last_story = level;
        prev_level = level;
    }
    if (level >= 2 && level <= 14) {
        const uint32_t g = rd32(GREEN_BITS) & STORY_BITS, l = rd32(LIFE_BITS) & STORY_BITS;
        const int playing = since_load >= 100, found = playing && (g & ~seen_green), life = playing && (l & ~seen_lives);
        if (!playing) since_load++;
        seen_green = g; seen_lives = l;
        if ((g | green) != green || (l | lives) != lives) {
            green |= g; lives |= l; save();
            fprintf(stdout, "atlantis: green crystals %d (%05X), extra lives %d (%05X)\n", bits(green), green, bits(lives), lives); fflush(stdout);
        }
        static const int goal[3] = {1, 7, AT_GREEN_GOAL};   /* AT_A_GREEN_1, _7, _ALL */
        for (int i = 0; i < 3; i++) {
            const int a = AT_A_GREEN_1 + i;
            if (!unlocked[a] ? bits(green) >= goal[i] : found && bits(g) >= goal[i]) unlock(a, found);
        }
        if (lives && (!unlocked[AT_A_EXTRA_LIFE] || life)) unlock(AT_A_EXTRA_LIFE, life);
        backpack_vblank(level);
    } else inv_level = -1;
    card_vblank();
}
