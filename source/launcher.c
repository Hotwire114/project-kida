/* Project Kida launcher (Atlantis native recomp). LGPL-2.1-or-later. Original author code, from the
 * Shaolin Recomp launcher. No original or translated game code is linked into this binary, and no
 * picture from the game or the film: the look (deep water, light shafts, a bronze running-wave band,
 * a glowing crystal) is drawn by code below. The native game is a private build made on the
 * player's PC from their own disc.
 *
 * Pages: Find your game / Install folder (until a disc validates) -> setup progress -> Main (Play,
 * Options, Controls, Game installation, Quit). Keyboard, mouse and XInput controllers all drive it.
 *
 * Settings live in <game folder>\launcher.ini [options], the same keys and values the game's own
 * PC OPTIONS page reads and writes (at_pcmenu.c): aspect, resolution, antialiasing, filter,
 * draw_distance, detail, buttons, fast_loading, mouse, intro_skip, invert_camera_x, invert_camera_y, invert_aim_y. The launcher only adds window, vsync,
 * keyboard and precise_3d (written into game.toml).
 *
 * Switches: --render-preview <page> <out.bmp>  draws one page to a file and exits (tests);
 *           --data-root <dir>                    another game folder (for this run);
 *           --import <file.cue|.bin>             import that disc image at once (tests);
 *           AT_TEST_PICK=<dir> (environment)     the folder the folder picker would return (tests);
 *           --play                               start the game at once;
 *           --setup                              first-time setup for a folder holding the disc (tests). */
#define COBJMACROS
#define _WIN32_WINNT 0x0A00
#define WINVER 0x0A00
#include "disc_reader.h"
#include <time.h>
#include <wctype.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <process.h>
#include <math.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <winhttp.h>
#include "zip_extract.h"
#include "report_zip.h"

#define AT_VERSION "0.9.4"
#define APP_TITLE L"Project Kida \u2014 Atlantis native recomp"
#define EXE_NAME "SCES_035.33"
#define EXE_NAME_W L"SCES_035.33"
#define EXE_HASH "4d6a1bd8e8930e26c089af040ec48472e1d2792c36d2b6a5af5485069cff6c07"
#define GAME_NAME L"Atlantis: The Lost Empire"

/* ---- State --------------------------------------------------------------- */
static wchar_t appdir[32768], store[32768], ini[32768];
static HWND mainwindow;
enum { P_IMPORT, P_SETUP, P_MAIN, P_OPTIONS, P_INSTALL, P_CONTROLS, P_ACH, P_COUNT };
static int page, sel, installed, disc_present, has_audio;
static volatile LONG busy;          /* 1 copying the disc, 2 setup/build running, 3 moving the game folder */
static HANDLE worker, game_process;
static int build_percent = -1;
static wchar_t status_text[512] = L"";
static unsigned notice_serial;   /* key/click clear the message line only when their action showed none */
static int game_crashed;

/* Options (launcher.ini [options]); shared keys use the game's own numbering (at_pcmenu.c). */
static int opt_res;              /* native, 720p, 1080p, 1440p, 4K           ("resolution") */
static int opt_aspect;           /* 4:3, 16:9, 21:9                           ("aspect") */
static int opt_window;           /* window, borderless, fullscreen            (launcher only) */
static int opt_filter;           /* sharp, smooth, xBR                        ("filter") */
static int opt_aa;               /* off, FXAA, FXAA HQ                        ("antialiasing") */
static int opt_dist;             /* normal, far, farthest                     ("draw_distance") */
static int opt_detail;           /* normal, high, highest                     ("detail") */
static int opt_buttons;          /* auto, PS1, Xbox, PlayStation 5, keyboard  ("buttons") */
static int opt_vsync = 1;
static int opt_fast_loading = 1;
static int opt_pgxp = 1;         /* precise 3D: PGXP geometry + perspective-correct textures ("precise_3d") */
static int opt_intro = 1;        /* intro: full, skip the logos, straight to the title ("intro_skip") */
static int opt_mouse = 1;        /* mouse in the game's menus ("mouse") */
static int opt_inv_camx, opt_inv_camy, opt_inv_aimy;   /* turned-round camera and aiming ("invert_camera_x", "invert_camera_y", "invert_aim_y") */
static int opt_ach_popups = 1;   /* the game's achievement cards ("achievement_popups", read by at_achievements.c) */
static int opt_keys;
static int opt_update = 1;       /* automatic launcher updates ("auto_update") */             /* keyboard: 0 PC layout, 1 classic, 2 custom (keybinds.ini left alone) */
static const wchar_t *keys_names[] = {L"PC (WASD)", L"Classic (arrows)", L"Custom"};
static const wchar_t *invert_names[] = {L"Original", L"Inverted"};
static const wchar_t *res_names[] = {L"Native", L"720p", L"1080p", L"1440p", L"4K"};
static const char *res_values[] = {"native", "720p", "1080p", "1440p", "4k"};
static const wchar_t *window_names[] = {L"Window", L"Borderless", L"Fullscreen"};
static const wchar_t *filter_names[] = {L"Sharp", L"Smooth", L"xBR"};
static const char *filter_values[] = {"nearest", "bilinear", "xbr"};
static const wchar_t *aspect_names[] = {L"4:3", L"16:9 widescreen", L"21:9 ultrawide"};
static const wchar_t *aa_names[] = {L"Off", L"FXAA", L"FXAA HQ"};
static const char *aa_values[] = {"off", "fxaa", "fxaa_hq"};
static const wchar_t *dist_names[] = {L"Original", L"Far", L"Farthest"};
static const wchar_t *detail_names[] = {L"Original", L"High", L"Highest"};
static const wchar_t *intro_names[] = {L"Full intro", L"Skip logos", L"Straight to title"};
static const wchar_t *button_names[] = {L"Automatic", L"PlayStation (original)", L"Xbox", L"PlayStation 5", L"Keyboard"};

static void join(wchar_t *d, const wchar_t *a, const wchar_t *b) { swprintf(d, 32768, L"%ls\\%ls", a, b); }
static int exists(const wchar_t *p) { DWORD a = GetFileAttributesW(p); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
static void ensure(const wchar_t *p) { SHCreateDirectoryExW(NULL, p, NULL); }
static void notice(const wchar_t *t) { wcsncpy(status_text, t, 511); status_text[511] = 0; notice_serial++; if (mainwindow) InvalidateRect(mainwindow, NULL, FALSE); }

/* First run: a resolution matched to the monitor, widescreen on a wide one, FXAA. */
static void monitor_defaults(int *res, int *aspect) {
    HMONITOR m = MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY); MONITORINFO mi; memset(&mi, 0, sizeof mi); mi.cbSize = sizeof mi;
    int w = 1920, h = 1080;
    if (m && GetMonitorInfoW(m, &mi)) { w = mi.rcMonitor.right - mi.rcMonitor.left; h = mi.rcMonitor.bottom - mi.rcMonitor.top; }
    *res = h >= 2160 ? 4 : h >= 1440 ? 3 : h >= 1080 ? 2 : 1;
    double r = h > 0 ? (double)w / h : 16.0 / 9.0;
    *aspect = r >= 2.2 ? 2 : r >= 1.7 ? 1 : 0;
}
static int ini_int(const wchar_t *key, int def, int count) {
    int v = (int)GetPrivateProfileIntW(L"options", key, -1, ini);
    return v < 0 || v >= count ? def : v;
}
static void save_settings(void) {
    wchar_t v[16];
#define W_(k, x) swprintf(v, 16, L"%d", x); WritePrivateProfileStringW(L"options", k, v, ini);
    W_(L"resolution", opt_res) W_(L"aspect", opt_aspect) W_(L"window", opt_window) W_(L"filter", opt_filter)
    W_(L"antialiasing", opt_aa) W_(L"draw_distance", opt_dist) W_(L"detail", opt_detail) W_(L"buttons", opt_buttons)
    W_(L"vsync", opt_vsync) W_(L"fast_loading", opt_fast_loading) W_(L"keyboard", opt_keys)
    W_(L"precise_3d", opt_pgxp) W_(L"intro_skip", opt_intro) W_(L"mouse", opt_mouse) W_(L"invert_camera_x", opt_inv_camx) W_(L"invert_camera_y", opt_inv_camy) W_(L"invert_aim_y", opt_inv_aimy) W_(L"achievement_popups", opt_ach_popups)
#undef W_
}
static void load_settings(void) {
    int res, aspect; monitor_defaults(&res, &aspect);
    int first = (int)GetPrivateProfileIntW(L"options", L"resolution", -1, ini) < 0;
    opt_res = ini_int(L"resolution", res, 5); opt_aspect = ini_int(L"aspect", aspect, 3);
    opt_window = ini_int(L"window", 0, 3); opt_filter = ini_int(L"filter", 0, 3); opt_aa = ini_int(L"antialiasing", 1, 3);
    opt_dist = ini_int(L"draw_distance", 1, 3); opt_detail = ini_int(L"detail", 2, 3);   /* the game's own PC defaults: far x2, near x4 */
    opt_buttons = ini_int(L"buttons", 0, 5); opt_vsync = ini_int(L"vsync", 1, 2); opt_fast_loading = ini_int(L"fast_loading", 1, 2);
    opt_keys = ini_int(L"keyboard", 0, 3); opt_pgxp = ini_int(L"precise_3d", 1, 2); opt_intro = ini_int(L"intro_skip", 1, 3); opt_mouse = ini_int(L"mouse", 1, 2);
    opt_inv_camx = ini_int(L"invert_camera_x", 0, 2); opt_inv_camy = ini_int(L"invert_camera_y", 0, 2); opt_inv_aimy = ini_int(L"invert_aim_y", 0, 2);
    opt_ach_popups = ini_int(L"achievement_popups", 1, 2); opt_update = (int)GetPrivateProfileIntW(L"options", L"auto_update", 1, ini) != 0;
    if (first && GetFileAttributesW(store) != INVALID_FILE_ATTRIBUTES) save_settings();   /* the game reads the same file */
}
static void refresh_install_state(void) {
    wchar_t p[32768], q[32768], c[32768];
    join(p, store, L"game-track1.bin"); join(c, store, L"installed-disc.cue"); disc_present = exists(p) && exists(c);
    join(p, store, L"game-track2.bin"); has_audio = exists(p);
    join(p, store, L"local-build.json"); join(q, store, L"runtime\\AtlantisNative.exe");
    installed = disc_present && exists(p) && exists(q);
}

/* ---- Disc check (before any game file is used) ----------------------------
 * The European disc has two tracks: track 1 data (MODE2/2352), track 2 about three minutes of CD
 * audio. Accepted: a .cue with one file per track (track 2 optional), a .cue whose single .bin holds
 * both tracks (split here at track 2's first index), a track-1 .bin (a .cue beside it that names it
 * is used for the audio track), or an .iso. */
typedef struct { wchar_t data[32768], audio[32768]; unsigned long long data_len, audio_off, audio_len; char audio_index[160]; } Source;
static Source chosen;
static void describe_not_a_disc(const wchar_t *path) {
    FILE *f = _wfopen(path, L"rb"); unsigned char m[8] = {0}; size_t n = 0;
    if (!f) { fail("The file could not be opened. If you picked a .cue, keep its .bin files in the same folder."); return; }
    n = fread(m, 1, 8, f); fclose(f);
    if (n >= 4 && !memcmp(m, "PK\3\4", 4)) fail("This is a zip file. Extract it first, then pick the .cue or .bin inside.");
    else if (n >= 6 && !memcmp(m, "7z\xBC\xAF\x27\x1C", 6)) fail("This is a 7z archive. Extract it first, then pick the .cue or .bin inside.");
    else if (n >= 4 && !memcmp(m, "Rar!", 4)) fail("This is a RAR archive. Extract it first, then pick the .cue or .bin inside.");
    else if (n >= 8 && !memcmp(m, "MComprHD", 8)) fail("CHD images aren't supported. Pick a .bin/.cue rip of your disc instead.");
    else fail("This file isn't a PlayStation disc image. Pick the .cue (or track 1 .bin) of your Atlantis disc.");
}
static unsigned long long file_bytes(const wchar_t *p) {
    WIN32_FILE_ATTRIBUTE_DATA a; if (!GetFileAttributesExW(p, GetFileExInfoStandard, &a)) return 0;
    return (unsigned long long)a.nFileSizeHigh << 32 | a.nFileSizeLow;
}
static int msf(const char *t) { int m, s, f; return sscanf(t, "%d:%d:%d", &m, &s, &f) == 3 && s < 60 && f < 75 ? (m * 60 + s) * 75 + f : -1; }
/* A .cue: FILE / TRACK / INDEX lines, at most two tracks. */
static int read_cue(const wchar_t *cue, Source *src) {
    FILE *f = _wfopen(cue, L"rb"); if (!f) return fail("The .cue file could not be opened.");
    char text[16384] = {0}; size_t n = fread(text, 1, sizeof text - 1, f); fclose(f);
    if (n == sizeof text - 1) return fail("This .cue is too long to be this game's.");
    wchar_t dir[32768]; wcscpy(dir, cue); PathRemoveFileSpecW(dir);
    char files[2][260] = {{0}}; int nfiles = 0, track = 0, track_file[3] = {0}, idx0[3] = {-1, -1, -1}, idx1[3] = {-1, -1, -1};
    char mode1[32] = "";
    for (char *line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        while (*line == ' ' || *line == '\t') line++;
        if (!_strnicmp(line, "FILE", 4)) {
            char *q = strchr(line, '"'), *e = q ? strchr(q + 1, '"') : NULL;
            if (!q || !e || e - q - 1 > 255) return fail("This .cue names a file in a way that isn't supported.");
            if (nfiles == 2) return fail("This .cue describes more than two files: it isn't this game's disc.");
            memcpy(files[nfiles], q + 1, (size_t)(e - q - 1)); files[nfiles][e - q - 1] = 0;
            if (strstr(files[nfiles], "..") || strchr(files[nfiles], ':')) return fail("The .cue points outside its own folder.");
            nfiles++;
        } else if (!_strnicmp(line, "TRACK", 5)) {
            int t = 0; char m[32] = ""; sscanf(line + 5, "%d %31s", &t, m);
            if (t < 1 || t > 2 || t != track + 1) return fail("This .cue describes more than two tracks: it isn't this game's disc.");
            track = t; track_file[t] = nfiles - 1;
            if (t == 1) { snprintf(mode1, sizeof mode1, "%s", m); }
            else if (_strnicmp(m, "AUDIO", 5)) return fail("Track 2 of this .cue isn't CD audio: it isn't this game's disc.");
        } else if (!_strnicmp(line, "INDEX", 5) && track) {
            int i = -1; char t[32] = ""; sscanf(line + 5, "%d %31s", &i, t);
            int v = msf(t); if (v < 0) return fail("This .cue has a broken time stamp.");
            if (i == 0) idx0[track] = v; else if (i == 1) idx1[track] = v;
        }
    }
    if (!nfiles || !track || track_file[1] != 0 || idx1[1] != 0) return fail("This .cue doesn't describe a PlayStation data track.");
    if (_strnicmp(mode1, "MODE2/2352", 10) && _strnicmp(mode1, "MODE1/2352", 10)) return fail("Track 1 of this .cue isn't a raw PlayStation data track.");
    wchar_t name[260];
    MultiByteToWideChar(CP_UTF8, 0, files[0], -1, name, 260); wcscpy(src->data, dir); PathAppendW(src->data, name);
    if (!exists(src->data)) return fail("The .bin named by the .cue isn't next to it.");
    src->data_len = file_bytes(src->data); src->audio[0] = 0; src->audio_len = 0; src->audio_off = 0; src->audio_index[0] = 0;
    if (track < 2) return 1;
    int start = idx0[2] >= 0 ? idx0[2] : idx1[2]; if (idx1[2] < 0) return fail("Track 2 of this .cue has no start.");
    if (track_file[2] == 1) {   /* its own file */
        MultiByteToWideChar(CP_UTF8, 0, files[1], -1, name, 260); wcscpy(src->audio, dir); PathAppendW(src->audio, name);
        if (!exists(src->audio)) return fail("The track 2 .bin named by the .cue isn't next to it.");
        src->audio_len = file_bytes(src->audio);
    } else {                    /* one .bin with both tracks: split at track 2's first index */
        unsigned long long at = (unsigned long long)start * 2352;
        if (at == 0 || at >= src->data_len) return fail("Track 2 of this .cue starts outside its .bin.");
        wcscpy(src->audio, src->data); src->audio_off = at; src->audio_len = src->data_len - at; src->data_len = at;
        idx1[2] -= start; if (idx0[2] >= 0) idx0[2] -= start;
    }
    char a[64], b[64] = "";
    if (idx0[2] >= 0) snprintf(b, sizeof b, "    INDEX 00 %02d:%02d:%02d\n", idx0[2] / 4500, idx0[2] / 75 % 60, idx0[2] % 75);
    snprintf(a, sizeof a, "    INDEX 01 %02d:%02d:%02d\n", idx1[2] / 4500, idx1[2] / 75 % 60, idx1[2] % 75);
    snprintf(src->audio_index, sizeof src->audio_index, "%s%s", b, a);
    return 1;
}
/* A .bin or .iso picked directly: a .cue beside it that names it describes the whole disc. */
static int resolve_source(const wchar_t *path, Source *src) {
    if (!_wcsicmp(PathFindExtensionW(path), L".cue")) return read_cue(path, src);
    wchar_t dir[32768], pat[32768], cue[32768]; wcscpy(dir, path); PathRemoveFileSpecW(dir); join(pat, dir, L"*.cue");
    WIN32_FIND_DATAW d; HANDLE h = FindFirstFileW(pat, &d);
    if (h != INVALID_HANDLE_VALUE) {
        char want[1040]; WideCharToMultiByte(CP_UTF8, 0, PathFindFileNameW(path), -1, want, sizeof want, NULL, NULL);
        do {
            join(cue, dir, d.cFileName); FILE *f = _wfopen(cue, L"rb"); if (!f) continue;
            char text[16384] = {0}; fread(text, 1, sizeof text - 1, f); fclose(f);
            char needle[1060]; snprintf(needle, sizeof needle, "\"%s\"", want);
            if (StrStrIA(text, needle)) {
                Source s = {0};
                if (read_cue(cue, &s) && !_wcsicmp(s.data, path)) { FindClose(h); *src = s; return 1; }
            }
        } while (FindNextFileW(h, &d));
        FindClose(h);
    }
    wcscpy(src->data, path); src->data_len = file_bytes(path); src->audio[0] = 0; src->audio_len = src->audio_off = 0; src->audio_index[0] = 0;
    return 1;
}
static int validate_disc(const wchar_t *path) {
    Disc d = {0}; Entry root, entry; unsigned char *bytes = NULL; char hash[65]; int ok = 0;
    if (!open_disc(path, &d, &root)) describe_not_a_disc(path);
    else if (!find_file(&d, root, "/" EXE_NAME, &entry)) {
        Entry cnf; char id[16] = {0}, msg[240]; unsigned char *t = NULL;
        if (find_file(&d, root, "/SYSTEM.CNF", &cnf) && cnf.size < 4096 && (t = read_entry(&d, cnf))) {
            char text[4097]; memcpy(text, t, cnf.size); text[cnf.size] = 0; char *b = strstr(text, "cdrom:");
            if (b) { b += 6; while (*b == '\\' || *b == '/') b++; for (int i = 0; i < 15 && b[i] && b[i] != ';' && b[i] > ' '; i++) id[i] = b[i]; }
        }
        free(t);
        if (id[0]) snprintf(msg, sizeof msg, "This is a different game or region (%s). Only the European disc of Atlantis: The Lost Empire, SCES-03533, is supported.", id);
        else snprintf(msg, sizeof msg, "This disc image has no PlayStation game on it. Pick the .cue of your Atlantis disc.");
        fail(msg);
    } else {
        bytes = read_entry(&d, entry);
        if (bytes && entry.size >= 2048 && !memcmp(bytes, "PS-X EXE", 8) && sha256(bytes, entry.size, hash) && !strcmp(hash, EXE_HASH)) ok = 1;
        else fail("This is Atlantis, but its game file doesn't match the original disc: the copy is modified or damaged. Rip it again from your disc.");
    }
    free(bytes); if (d.fp) fclose(d.fp); return ok;
}

/* ---- Setup: toolkit download (WinHTTP, BCrypt, zip_extract.h), then setup_game.py ---- */
static void toolkit_dir(wchar_t *out) {
    char id[64] = "kida-toolkit-1"; wchar_t path[32768]; join(path, appdir, L"recipe\\toolkit.json");
    FILE *f = _wfopen(path, L"rb");
    if (f) { char text[8192] = {0}; fread(text, 1, sizeof text - 1, f); fclose(f); char *p = strstr(text, "\"id\"");
        if (p && (p = strchr(p + 4, '"'))) { char *e = strchr(p + 1, '"'); if (e && e - p - 1 < 63) { memcpy(id, p + 1, (size_t)(e - p - 1)); id[e - p - 1] = 0; } } }
    wchar_t wid[64]; MultiByteToWideChar(CP_UTF8, 0, id, -1, wid, 64); swprintf(out, 32768, L"%ls\\toolkits\\%ls", store, wid);
}
static void toolkit_python(wchar_t *out) { wchar_t ws[32768]; toolkit_dir(ws); swprintf(out, 32768, L"%ls\\work\\tooling\\toolchain\\python\\python.exe", ws); }
static int run_hidden(wchar_t *cmd, HANDLE *process) {
    STARTUPINFOW si = {0}; PROCESS_INFORMATION pi = {0}; si.cb = sizeof si;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, appdir, &si, &pi)) return 0;
    CloseHandle(pi.hThread); *process = pi.hProcess; return 1;
}
static int pin_field(const char *json, const char *pin, const char *key, char *out, size_t cap) {
    char want[64]; snprintf(want, sizeof want, "\"%s\"", pin); const char *p = strstr(json, want); if (!p || !(p = strchr(p, '{'))) return 0;
    const char *end = strchr(p, '}'); if (!end) return 0;
    snprintf(want, sizeof want, "\"%s\"", key); const char *k = strstr(p, want); if (!k || k > end || !(k = strchr(k + strlen(want), ':'))) return 0; k++;
    while (*k == ' ') k++;
    size_t n = 0; if (*k == '"') { k++; while (k[n] && k[n] != '"') n++; } else while (k[n] >= '0' && k[n] <= '9') n++;
    if (!n || n >= cap) return 0; memcpy(out, k, n); out[n] = 0; return 1;
}
static void setup_status(const char *m) {
    wchar_t p[32768]; join(p, store, L"build-status.txt"); FILE *f = _wfopen(p, L"wb"); if (f) { fputs(m, f); fclose(f); }
    join(p, store, L"setup.log"); f = _wfopen(p, L"ab"); if (f) { fprintf(f, "%s\n", m); fclose(f); }
}
static void unpack_progress(unsigned done, unsigned total) {
    char t[128]; snprintf(t, sizeof t, "Installing the verified compiler and Python (%u%%)\nprogress=%u\n", total ? done * 100 / total : 100, total ? done * 4 / total : 4);
    wchar_t p[32768]; join(p, store, L"build-status.txt"); FILE *f = _wfopen(p, L"wb"); if (f) { fputs(t, f); fclose(f); }
}
static int file_sha256(const wchar_t *path, char *hex, unsigned long long *bytes) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL); if (f == INVALID_HANDLE_VALUE) return 0;
    BCRYPT_ALG_HANDLE alg = NULL; BCRYPT_HASH_HANDLE h = NULL; unsigned char digest[32], *buf = malloc(1 << 20); int ok = 0; *bytes = 0;
    if (buf && BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) >= 0 && BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0) >= 0) {
        DWORD got; ok = 1;
        while (ReadFile(f, buf, 1 << 20, &got, NULL) && got) { if (BCryptHashData(h, buf, got, 0) < 0) { ok = 0; break; } *bytes += got; }
        if (ok && BCryptFinishHash(h, digest, 32, 0) < 0) ok = 0;
    }
    if (h) BCryptDestroyHash(h); if (alg) BCryptCloseAlgorithmProvider(alg, 0); free(buf); CloseHandle(f);
    if (ok) for (int i = 0; i < 32; i++) sprintf(hex + 2 * i, "%02x", digest[i]);
    return ok;
}
static int archive_ok(const wchar_t *p, const char *size, const char *sha) { char hex[65]; unsigned long long n; return file_sha256(p, hex, &n) && n == _strtoui64(size, NULL, 10) && !strcmp(hex, sha); }
static int http_download(const char *url, const wchar_t *out) {
    wchar_t wurl[2048], host[256], pathq[2048]; MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 2048);
    URL_COMPONENTS u; memset(&u, 0, sizeof u); u.dwStructSize = sizeof u; u.lpszHostName = host; u.dwHostNameLength = 256; u.lpszUrlPath = pathq; u.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(wurl, 0, 0, &u) || u.nScheme != INTERNET_SCHEME_HTTPS) return 0;
    int ok = 0; HINTERNET s = WinHttpOpen(L"ProjectKida-setup", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0), c = NULL, r = NULL;
    if (!s) s = WinHttpOpen(L"ProjectKida-setup", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (s) { WinHttpSetTimeouts(s, 30000, 30000, 60000, 600000); c = WinHttpConnect(s, host, u.nPort, 0); }
    if (c) r = WinHttpOpenRequest(c, L"GET", pathq, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (r && WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, NULL)) {
        DWORD code = 0, len = sizeof code; WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &len, WINHTTP_NO_HEADER_INDEX);
        HANDLE f = code == 200 ? CreateFileW(out, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL) : INVALID_HANDLE_VALUE;
        if (f != INVALID_HANDLE_VALUE) { static char buf[1 << 16]; DWORD got, wrote; ok = 1;
            while (WinHttpReadData(r, buf, sizeof buf, &got)) { if (!got) break; if (!WriteFile(f, buf, got, &wrote, NULL) || wrote != got) { ok = 0; break; } }
            CloseHandle(f); }
    }
    if (r) WinHttpCloseHandle(r); if (c) WinHttpCloseHandle(c); if (s) WinHttpCloseHandle(s); return ok;
}
static void remove_tree(const wchar_t *in) {
    wchar_t dir[32768]; if (wcsncmp(in, L"\\\\?\\", 4)) swprintf(dir, 32768, L"\\\\?\\%ls", in); else wcscpy(dir, in);
    WIN32_FIND_DATAW d; wchar_t pat[32768], p[32768]; swprintf(pat, 32768, L"%ls\\*", dir); HANDLE h = FindFirstFileW(pat, &d);
    if (h != INVALID_HANDLE_VALUE) { do { if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")) continue; join(p, dir, d.cFileName);
        if (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) { if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveDirectoryW(p); else DeleteFileW(p); }   /* a link: never follow it */
        else if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) remove_tree(p); else { SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL); DeleteFileW(p); } } while (FindNextFileW(h, &d)); FindClose(h); }
    RemoveDirectoryW(dir);
}
static unsigned __stdcall setup_worker(void *arg) {
    int force = arg != NULL; wchar_t python[32768], path[32768]; toolkit_python(python);
    join(path, store, L"setup.log"); FILE *lf = _wfopen(path, L"wb"); if (lf) fclose(lf);
    if (!exists(python)) {
        char json[8192] = {0}, file[128], url[1024], size[32], sha[80]; join(path, appdir, L"recipe\\toolkit.json");
        FILE *f = _wfopen(path, L"rb"); if (f) { fread(json, 1, sizeof json - 1, f); fclose(f); }
        if (!pin_field(json, "toolchain", "file", file, sizeof file) || !pin_field(json, "toolchain", "url", url, sizeof url) ||
            !pin_field(json, "toolchain", "size", size, sizeof size) || !pin_field(json, "toolchain", "sha256", sha, sizeof sha)) {
            setup_status("SETUP FAILED: recipe/toolkit.json is damaged. Re-download this release."); return 1; }
        wchar_t ws[32768]; toolkit_dir(ws);
        wchar_t receipt[32768]; join(receipt, ws, L"toolkit-ready.json");
        if (exists(receipt)) { setup_status("SETUP FAILED: an installed build tool is damaged. Remove only the toolkits folder to prepare it again."); return 1; }
        if (GetFileAttributesW(ws) != INVALID_FILE_ATTRIBUTES) remove_tree(ws);
        wchar_t cache[32768], zip[32768], partial[32768], wfile[128]; join(cache, store, L"downloads"); ensure(cache);
        MultiByteToWideChar(CP_UTF8, 0, file, -1, wfile, 128); join(zip, cache, wfile); swprintf(partial, 32768, L"%ls.partial", zip);
        if (archive_ok(zip, size, sha)) setup_status("Verified cached download of the build tools");
        else {
            setup_status("Downloading build tools (about 210 MB, first installation only)\nprogress=1\n"); int got = 0;
            for (int attempt = 1; attempt <= 3 && !got; attempt++) { got = http_download(url, partial) && archive_ok(partial, size, sha); if (!got && attempt < 3) { setup_status("Retrying the download"); Sleep(3000); } }
            if (!got || !MoveFileExW(partial, zip, MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(partial); setup_status("SETUP FAILED: the build tools could not be downloaded (or failed their SHA-256 check). Check your internet connection and try again."); return 1; }
        }
        wchar_t stage[32768], dest[32768]; swprintf(stage, 32768, L"%ls\\toolkits\\new-%llu", store, (unsigned long long)GetTickCount64() % 1000000);
        join(dest, stage, L"work\\tooling\\toolchain"); ensure(dest);
        char why[300]; if (!zip_extract(zip, dest, unpack_progress, why, sizeof why)) { remove_tree(stage); char t[400]; snprintf(t, sizeof t, "SETUP FAILED: the build tools could not be unpacked: %s", why); setup_status(t); return 1; }
        wchar_t parent[32768]; wcscpy(parent, ws); PathRemoveFileSpecW(parent); ensure(parent);
        if (!MoveFileW(stage, ws)) { remove_tree(stage); setup_status("SETUP FAILED: the build tools could not be put in place."); return 1; }
        if (!exists(python)) { setup_status("SETUP FAILED: the build tools have no portable Python."); return 1; }
    }
    wchar_t script[32768], cmd[65536]; join(script, appdir, L"tools\\setup_game.py");
    swprintf(cmd, 65536, L"\"%ls\" \"%ls\" --data-root \"%ls\"%ls", python, script, store, force ? L" --force-compile" : L"");
    HANDLE p; if (!run_hidden(cmd, &p)) { setup_status("SETUP FAILED: the build tools' Python could not start."); return 1; }
    WaitForSingleObject(p, INFINITE); DWORD code = 1; GetExitCodeProcess(p, &code); CloseHandle(p); return code;
}
static void start_setup(int force) {
    wchar_t st[32768]; join(st, store, L"build-status.txt"); DeleteFileW(st);
    uintptr_t t = _beginthreadex(NULL, 0, setup_worker, force ? (void *)1 : NULL, 0, NULL);
    if (!t) { notice(L"The setup could not start."); return; }
    worker = (HANDLE)t; busy = 2; build_percent = 0; page = P_SETUP; sel = 0;
    notice(L"Preparing your native game. This takes a while the first time.");
}

/* Copy the chosen disc into the game folder (game-track1.bin, game-track2.bin, installed-disc.cue), then set up. */
static unsigned long long copy_total, copy_done;
static int copy_range(const wchar_t *src, unsigned long long off, unsigned long long len, const wchar_t *dst) {
    wchar_t tmp[32768]; swprintf(tmp, 32768, L"%ls.partial", dst);
    HANDLE in = CreateFileW(src, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (in == INVALID_HANDLE_VALUE) return 0;
    HANDLE out = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) { CloseHandle(in); return 0; }
    LARGE_INTEGER at; at.QuadPart = (LONGLONG)off; int ok = SetFilePointerEx(in, at, NULL, FILE_BEGIN);
    char *buf = malloc(1 << 20); if (!buf) ok = 0;
    while (ok && len) {
        DWORD want = len > (1u << 20) ? (1u << 20) : (DWORD)len, got = 0, wrote = 0;
        if (!ReadFile(in, buf, want, &got, NULL) || got != want || !WriteFile(out, buf, got, &wrote, NULL) || wrote != got) ok = 0;
        len -= got; copy_done += got; if (copy_total) build_percent = (int)(copy_done * 100 / copy_total);
    }
    free(buf); CloseHandle(in); CloseHandle(out);
    if (!ok || !MoveFileExW(tmp, dst, MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(tmp); return 0; }
    return 1;
}
static unsigned __stdcall copy_worker(void *arg) {
    (void)arg; wchar_t t1[32768], t2[32768], cue[32768]; ensure(store);
    join(t1, store, L"game-track1.bin"); join(t2, store, L"game-track2.bin"); join(cue, store, L"installed-disc.cue");
    DeleteFileW(cue);   /* no half-installed disc counts as installed */
    copy_total = chosen.data_len + chosen.audio_len; copy_done = 0;
    if (!copy_range(chosen.data, 0, chosen.data_len, t1)) return 1;
    if (chosen.audio[0]) { if (!copy_range(chosen.audio, chosen.audio_off, chosen.audio_len, t2)) return 1; }
    else DeleteFileW(t2);
    FILE *f = _wfopen(cue, L"wb"); if (!f) return 1;
    fputs("FILE \"game-track1.bin\" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n", f);
    if (chosen.audio[0]) fprintf(f, "FILE \"game-track2.bin\" BINARY\n  TRACK 02 AUDIO\n%s", chosen.audio_index);
    fclose(f); return 0;
}
static void import_disc(const wchar_t *path) {
    if (busy) { notice(L"Wait until the current step has finished."); return; }
    if (game_process) { notice(L"Close the game first."); return; }
    Source s = {0};
    if (!resolve_source(path, &s) || !validate_disc(s.data)) { wchar_t w[300]; MultiByteToWideChar(CP_UTF8, 0, error_text, -1, w, 300); notice(w); return; }
    if (s.data_len % 2352) { notice(L"This is Atlantis, but as an .iso it has lost the disc's movie and speech sectors. Pick the .cue (or .bin) of a raw rip instead."); return; }
    chosen = s;
    uintptr_t t = _beginthreadex(NULL, 0, copy_worker, NULL, 0, NULL);
    if (!t) { notice(L"The disc image could not be copied."); return; }
    worker = (HANDLE)t; busy = 1; build_percent = 0; page = P_SETUP; sel = 0;
    notice(chosen.audio[0] ? L"Disc verified: Atlantis: The Lost Empire (Europe). Copying it into your game folder..."
                           : L"Disc verified: Atlantis (Europe), without its CD audio track (track 2): the game plays, minus that music. Copying it...");
}
static void find_game(void) {
    wchar_t path[32768] = {0}; OPENFILENAMEW o = {0}; o.lStructSize = sizeof o; o.hwndOwner = mainwindow;
    o.lpstrFilter = L"PlayStation disc image (*.cue;*.bin)\0*.cue;*.bin;*.iso\0All files\0*.*\0"; o.lpstrFile = path; o.nMaxFile = 32768;
    o.lpstrTitle = L"Find your Atlantis disc image (.cue)"; o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o)) return;
    import_disc(path);
}

/* ---- Game folder: where the game is installed (about 5 GB) ------------------------------------
 * %LOCALAPPDATA%\ProjectKida unless the player picks another folder or drive: Install folder on
 * the first page, Game folder under Game installation. The choice is kept in the registry
 * (HKCU\Software\ProjectKida, GameFolder), not in a file, so nothing has to stay in AppData.
 * A folder that already holds an installation is simply used. An installed game is copied to the
 * new folder (saves, settings and build tools included), the copy is pointed at, and only then is
 * the old folder removed, so stopping half way leaves the game where it was. */
#define REG_KEY L"Software\\ProjectKida"
static wchar_t default_store[32768], move_from[32768], move_to[32768];
static int store_missing, move_created;   /* store_missing: the chosen folder's drive isn't there (an unplugged USB drive) */
static int read_folder_choice(wchar_t *out) {
    DWORD n = 32768 * sizeof(wchar_t);
    return RegGetValueW(HKEY_CURRENT_USER, REG_KEY, L"GameFolder", RRF_RT_REG_SZ, NULL, out, &n) == ERROR_SUCCESS && out[0];
}
static void save_folder_choice(const wchar_t *p) {
    HKEY k; if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    if (!_wcsicmp(p, default_store)) RegDeleteValueW(k, L"GameFolder");
    else RegSetValueExW(k, L"GameFolder", 0, REG_SZ, (const BYTE *)p, (DWORD)((wcslen(p) + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
}
static int is_dir(const wchar_t *p) { DWORD a = GetFileAttributesW(p); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
/* \\?\ form, so the build tools' deep folders (past 260 characters) copy and delete too. */
static void long_form(wchar_t *out, const wchar_t *p) {
    if (!wcsncmp(p, L"\\\\?\\", 4)) wcscpy(out, p);
    else if (!wcsncmp(p, L"\\\\", 2)) swprintf(out, 32768, L"\\\\?\\UNC\\%ls", p + 2);
    else swprintf(out, 32768, L"\\\\?\\%ls", p);
}
static int inside(const wchar_t *child, const wchar_t *parent) {
    size_t n = wcslen(parent); return !_wcsnicmp(child, parent, n) && (child[n] == L'\\' || (n && parent[n - 1] == L'\\'));
}
static int holds_install(const wchar_t *d) {
    wchar_t p[32768]; join(p, d, L"game-track1.bin"); if (exists(p)) return 1;
    join(p, d, L"local-build.json"); if (exists(p)) return 1;
    join(p, d, L"toolkits"); if (is_dir(p)) return 1;
    join(p, d, L"downloads"); return is_dir(p);
}
static void store_changed(void) {
    join(ini, store, L"launcher.ini"); load_settings(); refresh_install_state(); store_missing = 0;
    page = installed ? P_MAIN : disc_present ? P_INSTALL : P_IMPORT; sel = 0;
}
static int pick_folder(wchar_t *out) {
    IFileOpenDialog *d = NULL; int ok = 0;
    const wchar_t *test = _wgetenv(L"AT_TEST_PICK");   /* tests: the folder the dialog would return */
    if (test && *test) { wcsncpy(out, test, 32767); out[32767] = 0; return 1; }
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&d))) return 0;
    DWORD o = 0; IFileOpenDialog_GetOptions(d, &o); IFileOpenDialog_SetOptions(d, o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    IFileOpenDialog_SetTitle(d, L"Choose where to install Project Kida (about 5 GB)");
    IFileOpenDialog_SetOkButtonLabel(d, L"Install here");
    wchar_t start[32768]; wcscpy(start, store); PathRemoveFileSpecW(start); IShellItem *si = NULL;
    if (is_dir(start) && SUCCEEDED(SHCreateItemFromParsingName(start, NULL, &IID_IShellItem, (void **)&si))) { IFileOpenDialog_SetFolder(d, si); IShellItem_Release(si); }
    if (SUCCEEDED(IFileOpenDialog_Show(d, mainwindow))) {
        IShellItem *it = NULL; PWSTR p = NULL;
        if (SUCCEEDED(IFileOpenDialog_GetResult(d, &it)) && SUCCEEDED(IShellItem_GetDisplayName(it, SIGDN_FILESYSPATH, &p))) { wcsncpy(out, p, 32767); out[32767] = 0; ok = 1; }
        if (p) CoTaskMemFree(p); if (it) IShellItem_Release(it);
    }
    IFileOpenDialog_Release(d); return ok;
}
static ULONGLONG tree_size(const wchar_t *dir) {
    wchar_t p[32768]; join(p, dir, L"*"); WIN32_FIND_DATAW d; HANDLE h = FindFirstFileW(p, &d); ULONGLONG n = 0;
    if (h == INVALID_HANDLE_VALUE) return 0;
    do { if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..") || (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        join(p, dir, d.cFileName);
        n += (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? tree_size(p) : ((ULONGLONG)d.nFileSizeHigh << 32 | d.nFileSizeLow);
    } while (FindNextFileW(h, &d));
    FindClose(h); return n;
}
static ULONGLONG move_total, move_done;
static DWORD CALLBACK move_progress(LARGE_INTEGER total, LARGE_INTEGER done, LARGE_INTEGER a, LARGE_INTEGER b, DWORD c, DWORD d, HANDLE e, HANDLE f, LPVOID g) {
    (void)total; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g;
    if (move_total) build_percent = (int)((move_done + (ULONGLONG)done.QuadPart) * 99 / move_total);
    return PROGRESS_CONTINUE;
}
static int copy_tree(const wchar_t *src, const wchar_t *dst) {
    wchar_t p[32768], q[32768]; join(p, src, L"*"); WIN32_FIND_DATAW d;
    if (!CreateDirectoryW(dst, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    HANDLE h = FindFirstFileW(p, &d); if (h == INVALID_HANDLE_VALUE) return 0;   /* even an empty folder lists "." */
    int ok = 1;
    do { if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..") || (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        join(p, src, d.cFileName); join(q, dst, d.cFileName);
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ok = copy_tree(p, q);
        else { ok = CopyFileExW(p, q, move_progress, NULL, NULL, 0); move_done += (ULONGLONG)d.nFileSizeHigh << 32 | d.nFileSizeLow; }
    } while (ok && FindNextFileW(h, &d));
    FindClose(h); return ok;
}
/* runtime\overlay_toolchain\compiler.txt names the build tools' clang by its full path. */
static void repoint_compiler(const wchar_t *from, const wchar_t *to) {
    wchar_t p[32768]; join(p, to, L"runtime\\overlay_toolchain\\compiler.txt");
    static char a[4 * 32768], b[4 * 32768]; char text[8192] = {0}; FILE *f = _wfopen(p, L"rb"); if (!f) return;
    fread(text, 1, sizeof text - 1, f); fclose(f);
    WideCharToMultiByte(CP_UTF8, 0, from, -1, a, sizeof a, NULL, NULL); WideCharToMultiByte(CP_UTF8, 0, to, -1, b, sizeof b, NULL, NULL);
    size_t n = strlen(a); if (_strnicmp(text, a, n)) return;
    if (!(f = _wfopen(p, L"wb"))) return; fputs(b, f); fputs(text + n, f); fclose(f);
}
static unsigned __stdcall move_worker(void *arg) {
    (void)arg; wchar_t from[32768], to[32768]; long_form(from, move_from); long_form(to, move_to);
    /* Same drive: one rename. Otherwise (or if something holds a file open): copy, then delete. */
    int same = PathGetDriveNumberW(move_from) >= 0 && PathGetDriveNumberW(move_from) == PathGetDriveNumberW(move_to);
    if (same) { RemoveDirectoryW(to); if (MoveFileW(from, to)) { build_percent = 99; repoint_compiler(move_from, move_to); save_folder_choice(move_to); return 0; } }
    move_total = tree_size(from) + 1; move_done = 0;
    if (!copy_tree(from, to)) { remove_tree(to); if (!move_created) CreateDirectoryW(to, NULL); return 1; }
    repoint_compiler(move_from, move_to); save_folder_choice(move_to);
    remove_tree(from); return 0;
}
static int ascii_usable(const wchar_t *p) {
    int plain = 1; for (const wchar_t *c = p; *c; c++) if (*c > 127) plain = 0;
    if (plain) return 1;
    wchar_t s[32768]; if (!GetShortPathNameW(p, s, 32768)) return 0;
    for (const wchar_t *c = s; *c; c++) if (*c > 127) return 0;
    return 1;
}
static void choose_folder(void) {
    if (busy) { notice(L"Wait until the current step has finished."); return; }
    if (game_process) { notice(L"Close the game first."); return; }
    wchar_t f[32768], target[32768];
    if (!pick_folder(f)) return;
    PathRemoveBackslashW(f);
    /* An installation already there is used as it is; an empty folder (one made in the dialog)
     * is used directly; any other folder gets a ProjectKida folder of its own. */
    if (holds_install(f) || (PathIsDirectoryEmptyW(f) && _wcsicmp(f, appdir) && !PathIsRootW(f))) wcscpy(target, f);
    else join(target, f, L"ProjectKida");
    if (!_wcsicmp(target, appdir)) join(target, appdir, L"game");
    if (!_wcsicmp(target, store)) { notice(L"Your game is already in that folder."); return; }
    if (inside(target, store)) { notice(L"That folder is inside your current game folder. Pick one outside it."); return; }
    wchar_t root[MAX_PATH]; wcsncpy(root, f, 3); root[3] = 0; UINT type = GetDriveTypeW(f[1] == L':' ? root : NULL);
    if (!wcsncmp(f, L"\\\\", 2) || type == DRIVE_REMOTE) { notice(L"Network folders can't hold the game: the build tools need a drive on this PC."); return; }
    if (type == DRIVE_CDROM) { notice(L"Pick a folder on a drive the game can write to."); return; }
    if (holds_install(target)) {   /* use an existing installation, e.g. after reinstalling Windows */
        wcscpy(store, target); save_folder_choice(store); store_changed();
        wchar_t m[600]; swprintf(m, 600, L"Using the Project Kida installation in %ls.", store); notice(m); return;
    }
    int created = !is_dir(target); ensure(target);
    wchar_t test[32768]; join(test, target, L"write-test.tmp"); FILE *t = _wfopen(test, L"wb");
    if (!t) { if (created) RemoveDirectoryW(target); notice(L"That folder can't be written to. Pick another one."); return; }
    fclose(t); DeleteFileW(test);
    if (!ascii_usable(target)) {
        if (created) RemoveDirectoryW(target);
        notice(L"The build tools can't use a folder path with non-English letters on this drive. Pick a folder like D:\\Games."); return;
    }
    int moving = holds_install(store) && !store_missing;
    ULONGLONG need = moving ? tree_size(store) + (200ull << 20) : (5ull << 30); ULARGE_INTEGER freeb;
    if (GetDiskFreeSpaceExW(target, &freeb, NULL, NULL) && freeb.QuadPart < need) {
        if (created) RemoveDirectoryW(target);
        wchar_t m[300]; swprintf(m, 300, L"Not enough space on that drive: %.1f GB free, about %.1f GB needed.", freeb.QuadPart / 1073741824.0, need / 1073741824.0); notice(m); return;
    }
    if (!moving) {   /* nothing installed yet: start using the new folder, keeping the launcher's settings */
        wchar_t a[32768], b[32768]; join(a, store, L"launcher.ini"); join(b, target, L"launcher.ini");
        if (exists(a)) CopyFileW(a, b, TRUE);
        if (!store_missing && !inside(appdir, store)) {   /* tidy the old folder if only the launcher's small files are in it */
            static const wchar_t *small[] = {L"launcher.ini", L"setup.log", L"build-status.txt"};
            for (int i = 0; i < 3; i++) { join(a, store, small[i]); DeleteFileW(a); }
            RemoveDirectoryW(store);
        }
        wcscpy(store, target); save_folder_choice(store); store_changed();
        wchar_t m[600]; swprintf(m, 600, L"The game will be installed in %ls.", store); notice(m); return;
    }
    if (inside(appdir, store)) { if (created) RemoveDirectoryW(target); notice(L"The launcher itself is inside the game folder, so it can't be moved from here."); return; }
    wchar_t q[1200]; swprintf(q, 1200, L"Move your game to %ls?\n\nYour saves, settings and build tools go with it (%.1f GB). This can take a few minutes; the old folder is removed once the copy is complete.",
                             target, (need - (200ull << 20)) / 1073741824.0);
    if (MessageBoxW(mainwindow, q, APP_TITLE, MB_YESNO | MB_ICONQUESTION) != IDYES) { if (created) RemoveDirectoryW(target); return; }
    wcscpy(move_from, store); wcscpy(move_to, target); move_created = created;
    uintptr_t th = _beginthreadex(NULL, 0, move_worker, NULL, 0, NULL);
    if (!th) { notice(L"The move could not start."); return; }
    worker = (HANDLE)th; busy = 3; build_percent = 0; page = P_SETUP; sel = 0;
    notice(L"Moving your game. Keep this window open.");
}

/* ---- Play ----------------------------------------------------------------- */
static void toml_path(FILE *f, const wchar_t *p) {
    static char out[4 * 32768]; WideCharToMultiByte(CP_UTF8, 0, p, -1, out, sizeof out, NULL, NULL);
    fputc('"', f); for (char *c = out; *c; c++) { if (*c == '\\') fputc('/', f); else { if (*c == '"') fputc('\\', f); fputc(*c, f); } } fputc('"', f);
}
static void runtime_dir(wchar_t *out) { join(out, store, L"runtime"); }
/* Keyboard (the runtime's keybinds.ini, SDL key names, up to two keys each). The game's button
 * pictures (at_prompts.c) show whichever keys are bound here. */
static const char *KEYS_PC =
    "# Project Kida keyboard layout (PC). Written by the launcher; choose Controls > Keyboard\n"
    "# layout > Custom (or Edit keyboard keys) to keep your own changes.\n"
    "[player1]\nup = W, Up\ndown = S, Down\nleft = A, Left\nright = D, Right\n"
    "cross = K, Space\ncircle = L\nsquare = J\ntriangle = I, Backspace\n"
    "l1 = U, Q\nr1 = O, E\nl2 = Y\nr2 = P\nl3 = None\nr3 = None\nstart = Escape, Return\nselect = Tab\n"
    "ls_up = W, Up\nls_down = S, Down\nls_left = A, Left\nls_right = D, Right\n"
    "rs_up = None\nrs_down = None\nrs_left = None\nrs_right = None\n";
static const char *KEYS_CLASSIC =
    "# Project Kida keyboard layout (classic). Written by the launcher.\n"
    "[player1]\nup = Up\ndown = Down\nleft = Left\nright = Right\n"
    "cross = X\ncircle = S\nsquare = Z\ntriangle = A\n"
    "l1 = Q\nr1 = W\nl2 = E\nr2 = R\nl3 = T\nr3 = Y\nstart = Return\nselect = Right Shift\n"
    "ls_up = Up\nls_down = Down\nls_left = Left\nls_right = Right\n"
    "rs_up = None\nrs_down = None\nrs_left = None\nrs_right = None\n";
static const char *KEYS_P2_OFF =   /* the keyboard drives player 1 only */
    "[player2]\nup = None\ndown = None\nleft = None\nright = None\ncross = None\ncircle = None\n"
    "square = None\ntriangle = None\nl1 = None\nr1 = None\nl2 = None\nr2 = None\nl3 = None\nr3 = None\n"
    "start = None\nselect = None\nls_up = None\nls_down = None\nls_left = None\nls_right = None\n";
static void write_keybinds(const wchar_t *runtime, int force) {
    wchar_t p[32768]; join(p, runtime, L"keybinds.ini");
    if (opt_keys == 2 && !force && exists(p)) return;
    FILE *f = _wfopen(p, L"wb"); if (!f) return;
    fputs(opt_keys == 1 ? KEYS_CLASSIC : KEYS_PC, f); fputs(KEYS_P2_OFF, f); fclose(f);
}
/* The game's config: the same facts as the build's, the video settings, and the widescreen pieces.
 * Those are inert at 4:3 and always written, so the game's own PC OPTIONS can switch to 16:9 or
 * 21:9 while it runs; the culling list must match the build's (recipe/widescreen-cull.toml). */
static int write_game_config(wchar_t *out) {
    wchar_t exe[32768], cue[32768], runtime[32768], saves[32768], settings[32768], cull[32768];
    join(out, store, L"game.toml"); join(exe, store, L"inputs\\" EXE_NAME_W); join(cue, store, L"installed-disc.cue");
    runtime_dir(runtime); join(saves, store, L"saves"); ensure(saves);
    FILE *f = _wfopen(out, L"wb"); if (!f) return 0;
    fputs("[game]\nname=\"Atlantis\"\nid=\"SCES-03533\"\nplayers=2\nexe=", f); toml_path(f, exe); fputs("\ndisc=", f); toml_path(f, cue);
    fputs("\nload_address=\"0x80010000\"\nentry_pc=\"0x80010008\"\ntext_size=\"0x8E000\"\nstack_base=\"0x801FFFF0\"\n", f);
    /* The runtime requires [recompiler]; its background compiler uses the same seeds and output. */
    wchar_t seeds[32768], gen[32768]; join(seeds, store, L"compile\\seeds.txt"); join(gen, store, L"compile\\framework-generated");
    fputs("[recompiler]\nstrict=true\nseeds=", f); toml_path(f, seeds); fputs("\nout_dir=", f); toml_path(f, gen); fputs("\n", f);
    fputs("[runtime]\nwindow_title=\"Project Kida\"\nbios_hle=false\nopenbios=true\nidle_skip=true\nfast_boot=true\nmemcard_dir=", f); toml_path(f, saves);   /* fast_boot: no BIOS start-up screen (as Shaolin) */
    fprintf(f, "\n[video]\nrenderer=\"opengl\"\nwindow_width=1280\ninternal_resolution=\"%s\"\ndynamic_resolution=true\ndynamic_resolution_min=\"native\"\ntexture_filtering=\"%s\"\nantialiasing_mode=\"%s\"\nvsync=\"%s\"\ngeometry_correction=%s\nperspective_texturing=%s\n",
            res_values[opt_res], filter_values[opt_filter], aa_values[opt_aa], opt_vsync ? "on" : "off",
            opt_pgxp ? "true" : "false", opt_pgxp ? "true" : "false");
    /* Player 1 is the first controller connected, now or later (the runtime opens one when it is
     * plugged in), and the keyboard always plays alongside it. Without this the player build's
     * default is the keyboard alone and no controller is ever opened. */
    fputs("[controller]\np1_device=\"gamepad\"\n", f);
    fputs("[widescreen]\nauto_ui_squash=true\nhud_sprt_squash=true\ngte_game_mode=true\n", f);
    join(cull, appdir, L"recipe\\widescreen-cull.toml");
    FILE *c = _wfopen(cull, L"rb");
    if (!c) { fclose(f); return 0; }
    char buf[4096]; size_t n; while ((n = fread(buf, 1, sizeof buf, c)) > 0) fwrite(buf, 1, n, f);
    fclose(c); fclose(f);
    /* Window mode lives in the runtime's own settings.toml ([video] fullscreen 0/1/2). */
    join(settings, runtime, L"settings.toml");
    f = _wfopen(settings, L"wb");
    if (f) { fprintf(f, "[video]\nfullscreen = %d\n", opt_window); fclose(f); }
    write_keybinds(runtime, 0);
    return 1;
}
/* The runtime writes a diagnostic dump (about 28 MB) when the game stops answering; keep only the
 * newest two, so a folder does not fill up over months of play. */
static void prune_freeze_dumps(const wchar_t *runtime) {
    wchar_t pat[32768], p[32768]; join(pat, runtime, L"psx_freeze_dump_*.json");
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(pat, &fd); if (h == INVALID_HANDLE_VALUE) return;
    struct { FILETIME t; wchar_t n[MAX_PATH]; } d[64]; int n = 0;
    do { if (n < 64) { d[n].t = fd.ftLastWriteTime; wcsncpy(d[n].n, fd.cFileName, MAX_PATH - 1); d[n].n[MAX_PATH - 1] = 0; n++; } } while (FindNextFileW(h, &fd));
    FindClose(h);
    for (int i = 0; i < n; i++) {
        int newer = 0; for (int j = 0; j < n; j++) if (CompareFileTime(&d[j].t, &d[i].t) > 0) newer++;
        if (newer >= 2) { join(p, runtime, d[i].n); DeleteFileW(p); }
    }
}
static void play(void) {
    if (game_process) { DWORD c; if (GetExitCodeProcess(game_process, &c) && c == STILL_ACTIVE) { notice(L"The game is already running."); return; } CloseHandle(game_process); game_process = NULL; }
    wchar_t cfg[32768], exe[32768], runtime[32768], cmd[65536]; runtime_dir(runtime); join(exe, runtime, L"AtlantisNative.exe");
    if (!exists(exe)) { notice(L"Your native game isn't built yet: choose Game installation > Rebuild game."); return; }
    save_settings();   /* the game reads its PC options from launcher.ini (at_pcmenu.c) */
    prune_freeze_dumps(runtime);
    if (!write_game_config(cfg)) { notice(L"The game settings could not be written."); return; }
    /* launcher.ini is the one source of the game's PC options: a variable left over from a test
     * shell would win over it (the game only fills in the ones that are not set). */
    static const wchar_t *env[] = {L"ATLANTIS_ASPECT", L"PSX_INTERNAL_RESOLUTION", L"PSX_AA_MODE", L"ATLANTIS_DRAWDIST",
                                   L"ATLANTIS_DETAIL", L"ATLANTIS_PROMPTS", L"ATLANTIS_FAST_LOADING",
                                   L"ATLANTIS_MOUSE", L"ATLANTIS_INVERT_CAMERA_X", L"ATLANTIS_INVERT_CAMERA_Y", L"ATLANTIS_INVERT_AIM_Y", L"ATLANTIS_INTRO_SKIP", L"ATLANTIS_ACH_POPUPS", L"ATLANTIS_ACHIEVEMENTS"};
    for (size_t i = 0; i < sizeof env / sizeof *env; i++) SetEnvironmentVariableW(env[i], NULL);
    SetEnvironmentVariableW(L"ATLANTIS_VERSION", L"" AT_VERSION);   /* for RecompLauncher (at_recomplauncher.c) */
    swprintf(cmd, 65536, L"\"%ls\" --game \"%ls\" --no-launcher", exe, cfg);
    wchar_t log[32768]; join(log, store, L"runtime.log");
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
    HANDLE lh = CreateFileW(log, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    STARTUPINFOW si = {0}; PROCESS_INFORMATION pi = {0}; si.cb = sizeof si;
    if (lh != INVALID_HANDLE_VALUE) { si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = si.hStdError = lh; }
    BOOL ok = CreateProcessW(NULL, cmd, NULL, NULL, lh != INVALID_HANDLE_VALUE, 0, NULL, runtime, &si, &pi);
    if (lh != INVALID_HANDLE_VALUE) CloseHandle(lh);
    if (!ok) { notice(L"The game could not start. Your antivirus may be holding it: allow the ProjectKida folder and try again."); return; }
    CloseHandle(pi.hThread); game_process = pi.hProcess; ShowWindow(mainwindow, SW_MINIMIZE);
    notice(L"The game is running. Some antivirus programs hold a newly built game for a moment on its first start.");
}

/* ---- Achievements (achievements.ini, written by the game: at_achievements.c) ---------- */
#include "at_achievements.h"
#define ACH_SHOWN 11   /* achievement rows on screen at once; the list scrolls */
static long long ach_time[AT_A_COUNT]; static unsigned ach_green; static int ach_top;
static wchar_t ach_name[AT_A_COUNT][40], ach_pts[AT_A_COUNT][24];
static void ach_load(void) {
    wchar_t p[32768]; join(p, store, L"achievements.ini");
    for (int i = 0; i < AT_A_COUNT; i++) {
        wchar_t id[64], v[32]; MultiByteToWideChar(CP_UTF8, 0, at_achievements[i].id, -1, id, 64);
        GetPrivateProfileStringW(L"achievements", id, L"0", v, 32, p); ach_time[i] = _wtoi64(v);
        /* the card's capitals, in title case for the list ("WHITMORE'S TRAINING" -> "Whitmore's Training") */
        MultiByteToWideChar(CP_UTF8, 0, at_achievements[i].name, -1, ach_name[i], 40);
        for (int k = 1; ach_name[i][k]; k++) if (ach_name[i][k - 1] != L' ') ach_name[i][k] = towlower(ach_name[i][k]);
        for (wchar_t *w = wcschr(ach_name[i], L' '); w; w = wcschr(w + 1, L' '))   /* "Heart of the City", "Trial by Ice" */
            if (!wcsncmp(w, L" Of ", 4) || !wcsncmp(w, L" The ", 5) || !wcsncmp(w, L" By ", 4) || !wcsncmp(w, L" To ", 4)) w[1] = towlower(w[1]);
        swprintf(ach_pts[i], 24, ach_time[i] ? L"✓  %d" : L"%d", at_achievements[i].points);
    }
    ach_green = GetPrivateProfileIntW(L"progress", L"green", 0, p) & 0x7FFCu;   /* levels 2..14 */
}
static void ach_totals(int *earned, int *total, int *count) {
    *earned = *total = *count = 0;
    for (int i = 0; i < AT_A_COUNT; i++) { *total += at_achievements[i].points; if (ach_time[i]) { *earned += at_achievements[i].points; ++*count; } }
}

/* ---- Rows ------------------------------------------------------------------ */
typedef struct { const wchar_t *label; const wchar_t *value; } Row;
static int row_dim[16];   /* rows() marks achievements not earned yet */
/* The folder rows show a path and open a folder picker: no arrows, left/right do nothing. */
static int folder_row(int i) { return (page == P_IMPORT && i == 1) || (page == P_INSTALL && i == 3); }
static int ach_row(int i) { return page == P_ACH && i < ACH_SHOWN; }   /* an achievement: a value without arrows */
enum { O_RES, O_ASPECT, O_WINDOW, O_FILTER, O_AA, O_PGXP, O_DIST, O_DETAIL, O_BUTTONS, O_VSYNC, O_FAST, O_INTRO, O_BACK };
static int rows(Row *r) {
    int n = 0; memset(row_dim, 0, sizeof row_dim);
    switch (page) {
    case P_IMPORT:
        r[n++] = (Row){L"Find your game (.cue)", NULL}; r[n++] = (Row){L"Install folder", store}; r[n++] = (Row){L"Quit", NULL}; break;
    case P_SETUP: r[n++] = (Row){busy ? L"Please wait" : L"Continue", NULL}; break;
    case P_MAIN: r[n++] = (Row){L"Play", NULL}; r[n++] = (Row){L"Options", NULL}; r[n++] = (Row){L"Controls", NULL};
        r[n++] = (Row){L"Achievements", NULL}; r[n++] = (Row){L"Game installation", NULL}; r[n++] = (Row){L"Quit", NULL}; break;
    case P_ACH:
        for (int i = ach_top; i < ach_top + ACH_SHOWN && i < AT_A_COUNT; i++) { row_dim[n] = !ach_time[i]; r[n++] = (Row){ach_name[i], ach_pts[i]}; }
        r[n++] = (Row){L"Pop-ups", opt_ach_popups ? L"On" : L"Off"};   /* row ACH_SHOWN */
        r[n++] = (Row){L"Back", NULL}; break;
    case P_CONTROLS:
        r[n++] = (Row){L"Keyboard", keys_names[opt_keys]};
        r[n++] = (Row){L"Edit keyboard keys", NULL};
        r[n++] = (Row){L"Mouse in menus", opt_mouse ? L"On" : L"Off"};
        r[n++] = (Row){L"Camera turn", invert_names[opt_inv_camx]}; r[n++] = (Row){L"Camera tilt", invert_names[opt_inv_camy]};
        r[n++] = (Row){L"Aim up/down", invert_names[opt_inv_aimy]};
        r[n++] = (Row){L"Back", NULL}; break;
    case P_OPTIONS:
        r[n++] = (Row){L"Render resolution", res_names[opt_res]}; r[n++] = (Row){L"Aspect ratio", aspect_names[opt_aspect]};
        r[n++] = (Row){L"Display", window_names[opt_window]}; r[n++] = (Row){L"Texture filter", filter_names[opt_filter]};
        r[n++] = (Row){L"Anti-aliasing", aa_names[opt_aa]}; r[n++] = (Row){L"Precise 3D", opt_pgxp ? L"On" : L"Off"};
        r[n++] = (Row){L"Draw distance", dist_names[opt_dist]};
        r[n++] = (Row){L"Detail", detail_names[opt_detail]}; r[n++] = (Row){L"Button pictures", button_names[opt_buttons]};
        r[n++] = (Row){L"V-Sync", opt_vsync ? L"On" : L"Off"}; r[n++] = (Row){L"Fast loading", opt_fast_loading ? L"On" : L"Off"};
        r[n++] = (Row){L"Intro", intro_names[opt_intro]}; r[n++] = (Row){L"Back", NULL}; break;
    case P_INSTALL:
        r[n++] = (Row){L"Rebuild game", NULL}; r[n++] = (Row){L"Change game disc", NULL}; r[n++] = (Row){L"Open game folder", NULL};
        r[n++] = (Row){L"Game folder", store}; r[n++] = (Row){L"Open setup log", NULL}; r[n++] = (Row){L"Report a problem", NULL};
        r[n++] = (Row){L"Automatic updates", opt_update ? L"On" : L"Off"}; r[n++] = (Row){L"Back", NULL}; break;
    }
    return n;
}
static const wchar_t *help_for(void) {
    if (page == P_OPTIONS) switch (sel) {
        case O_RES: return L"The resolution the game's 3D is drawn at, up to 4K. Lowered for a while if your graphics card falls behind. Also in the game: Options > PC Options.";
        case O_ASPECT: return opt_aspect ? L"A wider 3D view of each level, not a stretched picture. The HUD, movies and menus keep their shape."
                                         : L"The PlayStation's own 4:3 picture.";
        case O_WINDOW: return opt_window == 1 ? L"Borderless: a window the size of your screen, instant Alt+Tab." : opt_window == 2 ? L"Fullscreen: exclusive fullscreen, the display switches to the game." : L"A normal window. Alt+Enter switches to fullscreen in game.";
        case O_FILTER: return L"Sharp keeps the PlayStation's pixels; Smooth and xBR soften them.";
        case O_AA: return L"Smooths jagged polygon edges. FXAA HQ is sharper and costs a little more.";
        case O_DIST: return opt_dist ? L"Scenery is drawn further into the distance than on the PlayStation." : L"Scenery appears at the PlayStation's own distance.";
        case O_DETAIL: return opt_detail ? L"Objects keep their full detail further from the camera." : L"Objects switch to simpler shapes at the PlayStation's own distance.";
        case O_BUTTONS: return opt_buttons == 0 ? L"The game's button pictures follow what you play with: a controller's own buttons, or your keyboard's keys."
                             : L"The game's button pictures always show this style.";
        case O_VSYNC: return L"Matches frames to your display to stop tearing.";
        case O_FAST: return L"Loads finish much sooner. Movies, speech and music still play at normal speed.";
        case O_PGXP: return opt_pgxp ? L"Steadier, sharper 3D: polygons keep their exact positions instead of the PlayStation's whole-pixel wobble, and textures no longer warp across walls and floors."
                                     : L"The PlayStation's own 3D: vertices snap to whole pixels and textures warp at an angle.";
        case O_INTRO: return opt_intro == 0 ? L"The whole start-up: the publisher and studio logos, then the opening film."
                           : opt_intro == 1 ? L"Skips the logos and goes to the opening film. Start skips the film too."
                           : L"Skips the logos and the opening film: the game starts at its title menu. The film is still in Special Features.";
    }
    if (page == P_CONTROLS) switch (sel) {
        case 0: return opt_keys == 0 ? L"WASD move, K/Space X, L O, J Square, I/Backspace Triangle, U O Y P shoulders, Esc Start."
             : opt_keys == 1 ? L"Arrows move, X X, S O, Z Square, A Triangle, Q W E R shoulders, Enter Start."
             : L"Your own keys from keybinds.ini (Edit keyboard keys). The launcher leaves them alone.";
        case 1: return L"Opens keybinds.ini in Notepad and switches the layout to Custom.";
        case 2: return opt_mouse ? L"In the game's menus: move the mouse to point, click to choose, right-click to go back, the wheel to move up and down."
                                 : L"The game's menus ignore the mouse.";
        case 3: return L"Left and right on the right stick. Inverted turns the camera the other way around Milo. If you swapped the right stick in input.ini yourself, undo that first.";
        case 4: return L"Up and down on the right stick. Inverted tilts the camera the other way. If you swapped the right stick in input.ini yourself, undo that first.";
        case 5: return opt_inv_aimy ? L"While aiming, pushing up looks up and pushing down looks down."
                                    : L"While aiming, pushing up looks down and pushing down looks up, like a flight stick: the PlayStation game's own way.";
    }
    if (page == P_IMPORT) return sel == 1 ? L"Where the game is installed (about 5 GB). Choose to pick another folder or drive."
                                          : L"Pick the .cue of your own Atlantis: The Lost Empire disc (Europe, SCES-03533). Nothing of the game is downloaded.";
    if (page == P_INSTALL) switch (sel) {
        case 0: return L"Compiles your native game again from your installed disc.";
        case 1: return L"Choose a different disc image of Atlantis.";
        case 3: return L"Where the game is installed. Choose to move it to another folder or drive: saves and settings go with it.";
        case 6: return opt_update ? L"New versions of the launcher are fetched from the project's releases, checked and put in place when the launcher is idle. Your game, saves and settings stay as they are."
                              : L"The launcher never looks for new versions.";
        case 5: return L"Saves a ZIP to your Desktop with the launcher's picture, recent logs and your settings (no game data), to attach to a bug report.";
    }
    if (page == P_MAIN && sel == 0 && installed && !has_audio) return L"Your installed disc has no CD audio track (track 2): Change game disc with the full .cue to add it.";
    return NULL;
}
static void change(int dir) {
    if (page == P_CONTROLS) { if (sel == 0) { opt_keys = (opt_keys + (dir > 0 ? 1 : 2)) % 3; save_settings(); } else if (sel == 2) { opt_mouse = !opt_mouse; save_settings(); }
        else if (sel >= 3 && sel <= 5) { int *o = sel == 3 ? &opt_inv_camx : sel == 4 ? &opt_inv_camy : &opt_inv_aimy; *o = !*o; save_settings(); } return; }
    if (page == P_ACH) { if (sel == ACH_SHOWN) { opt_ach_popups = !opt_ach_popups; save_settings(); } return; }
    if (page == P_INSTALL) { if (sel == 6) { opt_update = !opt_update; WritePrivateProfileStringW(L"options", L"auto_update", opt_update ? L"1" : L"0", ini); } return; }
    if (page != P_OPTIONS) return;
    int *v[] = {&opt_res, &opt_aspect, &opt_window, &opt_filter, &opt_aa, &opt_pgxp, &opt_dist, &opt_detail, &opt_buttons, &opt_vsync, &opt_fast_loading, &opt_intro};
    int m[] = {5, 3, 3, 3, 3, 2, 3, 3, 5, 2, 2, 3};
    if (sel < O_BACK) { *v[sel] = (*v[sel] + (dir > 0 ? 1 : m[sel] - 1)) % m[sel]; save_settings(); }
}
static void back(void) {
    if (page == P_OPTIONS || page == P_INSTALL || page == P_CONTROLS || page == P_ACH) { sel = page == P_OPTIONS ? 1 : page == P_CONTROLS ? 2 : page == P_ACH ? 3 : 4; page = P_MAIN; }
}
static void edit_keys(void) {
    wchar_t runtime[32768], p[32768]; runtime_dir(runtime); ensure(runtime); join(p, runtime, L"keybinds.ini");
    if (opt_keys != 2) write_keybinds(runtime, 1);
    opt_keys = 2; save_settings();
    ShellExecuteW(NULL, L"open", L"notepad.exe", p, NULL, SW_SHOWNORMAL);
}
static void report_problem(void);
static void activate(void) {
    switch (page) {
    case P_IMPORT: if (sel == 0) find_game(); else if (sel == 1) choose_folder(); else PostQuitMessage(0); break;
    case P_SETUP: if (!busy) { refresh_install_state(); page = installed ? P_MAIN : P_IMPORT; sel = 0; } break;
    case P_MAIN:
        if (sel == 0) play(); else if (sel == 1) { load_settings(); page = P_OPTIONS; sel = 0; }
        else if (sel == 2) { page = P_CONTROLS; sel = 0; } else if (sel == 3) { ach_load(); page = P_ACH; sel = 0; ach_top = 0; }
        else if (sel == 4) { page = P_INSTALL; sel = 0; } else PostQuitMessage(0); break;
    case P_ACH: if (sel == ACH_SHOWN) change(1); else if (sel > ACH_SHOWN) back(); break;
    case P_CONTROLS: if (sel == 6) back(); else if (sel == 1) edit_keys(); else change(1); break;
    case P_OPTIONS: if (sel == O_BACK) back(); else change(1); break;
    case P_INSTALL:
        if (sel == 0) start_setup(1);
        else if (sel == 1) find_game();
        else if (sel == 2) ShellExecuteW(NULL, L"open", store, NULL, NULL, SW_SHOWNORMAL);
        else if (sel == 3) choose_folder();
        else if (sel == 4) { wchar_t p[32768]; join(p, store, L"build.log"); if (!exists(p)) join(p, store, L"setup.log"); ShellExecuteW(NULL, L"open", p, NULL, NULL, SW_SHOWNORMAL); }
        else if (sel == 5) report_problem();
        else if (sel == 6) change(1);
        else back();
        break;
    }
    InvalidateRect(mainwindow, NULL, FALSE);
}

/* ---- Look ------------------------------------------------------------------------------------
 * Project Kida's look is the sunken city: a deep-sea gradient lit from above, slow light shafts
 * swaying through the water, motes drifting up, and a carved ring of glyphs turning behind the
 * menu. Panels are dark glass edged in old gold with bright corner fittings; the selection is a
 * glowing crystal bar with a gem that glides between rows. Left: the page's menu; right: a panel
 * about the selected row (its choices as chips you can click, what it does, the install status).
 * The logo (logo.png, resource 2, the only picture) sits top left in a soft glow, with a shine now
 * and then. Everything else is drawn by code into a 32-bit DIB. */
static int W_, H_; static uint32_t *px, *bg; static HBITMAP dib; static HDC memdc; static float S = 1.f; static int OX, OY;
static int row_y[16], row_h, row_x0, row_x1, nrows;
static RECT chip_rc[8]; static int chip_n, chip_row = -1;   /* the panel's choice chips, for the mouse */
#define RGBX(r, g, b) (((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))
#define VX(v) (OX + (int)((v) * S))
#define VY(v) (OY + (int)((v) * S))
#define VS(v) ((int)((v) * S + .5f))
static const uint32_t DEEP = RGBX(3, 12, 24), SEA = RGBX(10, 50, 70), GLASS = RGBX(5, 24, 38), WHITE = RGBX(238, 249, 252),
    BODY = RGBX(190, 222, 230), AQUA = RGBX(140, 192, 204), MUTED = RGBX(92, 136, 150), CYAN = RGBX(76, 226, 255),
    CYAN_DK = RGBX(18, 122, 160), GOLD = RGBX(208, 170, 98), GOLD_HI = RGBX(255, 222, 156), WARN = RGBX(246, 184, 80);
static uint32_t mix(uint32_t a, uint32_t b, int t /*0..256*/) {
    if (t <= 0) return a; if (t >= 256) return b;
    int r = ((a >> 16 & 255) * (256 - t) + (b >> 16 & 255) * t) >> 8, g = ((a >> 8 & 255) * (256 - t) + (b >> 8 & 255) * t) >> 8, bb = ((a & 255) * (256 - t) + (b & 255) * t) >> 8;
    return RGBX(r, g, bb);
}
static COLORREF cref(uint32_t c) { return RGB(c >> 16 & 255, c >> 8 & 255, c & 255); }
static void blend_rect(int x, int y, int w, int h, uint32_t c, int a) {
    int x0 = x < 0 ? 0 : x, x1 = x + w > W_ ? W_ : x + w;
    for (int j = y < 0 ? 0 : y; j < y + h && j < H_; j++) { uint32_t *row = px + (size_t)j * W_; for (int i = x0; i < x1; i++) row[i] = a >= 256 ? c : mix(row[i], c, a); }
}
static void blend_px(int x, int y, uint32_t c, int a) { if (x >= 0 && y >= 0 && x < W_ && y < H_) px[(size_t)y * W_ + x] = mix(px[(size_t)y * W_ + x], c, a); }
static unsigned hash32(unsigned x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16; return x; }
/* Opacity a0 at the left edge to a1 at the right. */
static void hgrad(int x, int y, int w, int h, uint32_t c, int a0, int a1) {
    if (w <= 0) return;
    int x0 = x < 0 ? 0 : x, x1 = x + w > W_ ? W_ : x + w;
    for (int j = y < 0 ? 0 : y; j < y + h && j < H_; j++) { uint32_t *row = px + (size_t)j * W_;
        for (int i = x0; i < x1; i++) row[i] = mix(row[i], c, a0 + (a1 - a0) * (i - x) / w); }
}
static void hrule(int x, int y, int w, int h, uint32_t c, int a) { hgrad(x, y, w / 2, h, c, 0, a); hgrad(x + w / 2, y, w - w / 2, h, c, a, 0); }   /* fades at both ends */
static void frame_rect(int x, int y, int w, int h, int t, uint32_t c, int a) {
    blend_rect(x, y, w, t, c, a); blend_rect(x, y + h - t, w, t, c, a); blend_rect(x, y + t, t, h - 2 * t, c, a); blend_rect(x + w - t, y + t, t, h - 2 * t, c, a);
}
/* A soft elliptical light. */
static void glow(float cx, float cy, float rx, float ry, uint32_t c, int a) {
    if (rx < 1 || ry < 1 || a <= 0) return;
    int y0 = (int)(cy - ry), y1 = (int)(cy + ry) + 1, x0 = (int)(cx - rx), x1 = (int)(cx + rx) + 1;
    if (y0 < 0) y0 = 0; if (x0 < 0) x0 = 0; if (y1 > H_) y1 = H_; if (x1 > W_) x1 = W_;
    float ix = 1.f / (rx * rx), iy = 1.f / (ry * ry);
    for (int y = y0; y < y1; y++) { uint32_t *row = px + (size_t)y * W_; float dy2 = (y - cy) * (y - cy) * iy;
        for (int x = x0; x < x1; x++) { float q = 1.f - (x - cx) * (x - cx) * ix - dy2; if (q > 0) row[x] = mix(row[x], c, (int)(a * q * q)); } }
}
/* A soft halo r wide around the outside of a rectangle. */
static void rect_glow(int x, int y, int w, int h, int r, uint32_t c, int a) {
    if (r < 1) return;
    for (int j = y - r; j < y + h + r; j++) { if (j < 0 || j >= H_) continue; int dy = j < y ? y - j : j >= y + h ? j - (y + h - 1) : 0;
        uint32_t *row = px + (size_t)j * W_;
        for (int i = x - r; i < x + w + r; i++) {
            int dx = i < x ? x - i : i >= x + w ? i - (x + w - 1) : 0;
            if (!dx && !dy) { i = x + w - 1; continue; }
            if (i < 0 || i >= W_) continue;
            float d = sqrtf((float)(dx * dx + dy * dy)) / r; if (d < 1) row[i] = mix(row[i], c, (int)(a * (1 - d) * (1 - d)));
        } }
}
static void disc_fill(float cx, float cy, float r, uint32_t c, int a) {
    for (int y = (int)(cy - r - 1); y <= (int)(cy + r + 1); y++) for (int x = (int)(cx - r - 1); x <= (int)(cx + r + 1); x++) {
        float d = sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy)), k = r + .5f - d;   /* soft edge */
        if (k > 0) blend_px(x, y, c, k >= 1 ? a : (int)(a * k));
    }
}
static void ring(float cx, float cy, float r, float w, uint32_t c, int a) {
    for (int y = (int)(cy - r - w); y <= (int)(cy + r + w); y++) for (int x = (int)(cx - r - w); x <= (int)(cx + r + w); x++) {
        float d = fabsf(sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy)) - r), k = w / 2 + .5f - d;
        if (k > 0) blend_px(x, y, c, k >= 1 ? a : (int)(a * k));
    }
}
/* A gem: filled when t is 0, else an outline t wide. */
static void diamond(float cx, float cy, float r, float t, uint32_t c, int a) {
    for (int y = (int)(cy - r - 2); y <= (int)(cy + r + 2); y++) for (int x = (int)(cx - r - 2); x <= (int)(cx + r + 2); x++) {
        float d = (fabsf(x - cx) + fabsf(y - cy)) * .7071f, rr = r * .7071f, k = t > 0 ? t / 2 + .5f - fabsf(d - (rr - t / 2)) : rr + .5f - d;
        if (k > 0) blend_px(x, y, c, k >= 1 ? a : (int)(a * k));
    }
}
static void seg(float x0, float y0, float x1, float y1, float w, uint32_t c, int a) {
    float len = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)); int n = (int)len + 1;
    if (w <= 1.2f) { for (int s = 0; s <= n; s++) blend_px((int)(x0 + (x1 - x0) * s / n + .5f), (int)(y0 + (y1 - y0) * s / n + .5f), c, a); return; }
    for (int s = 0; s <= n; s += 1) disc_fill(x0 + (x1 - x0) * s / n, y0 + (y1 - y0) * s / n, w / 2, c, a / 2);
}
/* A dark glass panel edged in gold, with bright corner fittings and a halo. */
static void panel(int x, int y, int w, int h, int halo, int fill) {
    if (halo) rect_glow(x, y, w, h, VS(26), CYAN_DK, halo);
    blend_rect(x, y, w, h, GLASS, fill);
    int sh = VS(70); for (int j = 0; j < sh && j < h; j++) blend_rect(x, y + j, w, 1, CYAN_DK, 34 * (sh - j) / sh);   /* light from above */
    frame_rect(x, y, w, h, 1, GOLD, 110);
    hrule(x, y, w, 1, CYAN, 230);
    int L = VS(18), t = VS(2) > 1 ? VS(2) : 1;
    blend_rect(x - t, y - t, L, t, GOLD_HI, 256); blend_rect(x - t, y - t, t, L, GOLD_HI, 256);
    blend_rect(x + w - L + t, y - t, L, t, GOLD_HI, 256); blend_rect(x + w, y - t, t, L, GOLD_HI, 256);
    blend_rect(x - t, y + h, L, t, GOLD_HI, 256); blend_rect(x - t, y + h - L + t, t, L, GOLD_HI, 256);
    blend_rect(x + w - L + t, y + h, L, t, GOLD_HI, 256); blend_rect(x + w, y + h - L + t, t, L, GOLD_HI, 256);
}

/* ---- Text --------------------------------------------------------------------------------- */
static HFONT F_row, F_row_s, F_val, F_title, F_head, F_body, F_small, F_key, F_big, F_tab;
static HFONT mkfont(const wchar_t *face, int size, int weight) {
    return CreateFontW(-size, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
}
static void make_fonts(void) {
    HFONT *all[] = {&F_row, &F_row_s, &F_val, &F_title, &F_head, &F_body, &F_small, &F_key, &F_big, &F_tab};
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) if (*all[i]) { DeleteObject(*all[i]); *all[i] = NULL; }
    const wchar_t *serif = L"Palatino Linotype";
    F_row = mkfont(serif, VS(21), FW_BOLD); F_row_s = mkfont(serif, VS(17), FW_BOLD);
    F_val = mkfont(L"Segoe UI", VS(15), FW_SEMIBOLD); F_title = mkfont(serif, VS(30), FW_BOLD);
    F_head = mkfont(serif, VS(12), FW_BOLD); F_body = mkfont(L"Segoe UI", VS(15), FW_NORMAL);
    F_small = mkfont(L"Segoe UI", VS(13), FW_NORMAL); F_key = mkfont(L"Segoe UI", VS(12), FW_BOLD);
    F_big = mkfont(serif, VS(60), FW_BOLD); F_tab = mkfont(serif, VS(15), FW_BOLD);
}
static void txt_x(const wchar_t *s, int x0, int y0, int x1, int y1, HFONT f, uint32_t c, UINT fmt, int extra) {
    RECT r = {x0, y0, x1, y1}; HGDIOBJ o = SelectObject(memdc, f); SetTextColor(memdc, cref(c)); SetBkMode(memdc, TRANSPARENT);
    SetTextCharacterExtra(memdc, extra); DrawTextW(memdc, s, -1, &r, fmt | DT_NOPREFIX); SetTextCharacterExtra(memdc, 0); SelectObject(memdc, o);
}
static void txt(const wchar_t *s, int x0, int y0, int x1, int y1, HFONT f, uint32_t c, UINT fmt) { txt_x(s, x0, y0, x1, y1, f, c, fmt, 0); }
static int txt_h(const wchar_t *s, int w, HFONT f) {   /* height of word-wrapped text w wide */
    RECT r = {0, 0, w, 0}; HGDIOBJ o = SelectObject(memdc, f); DrawTextW(memdc, s, -1, &r, DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX); SelectObject(memdc, o); return r.bottom;
}
static int txt_wx(const wchar_t *s, HFONT f, int extra) {
    SIZE z = {0, 0}; HGDIOBJ o = SelectObject(memdc, f); SetTextCharacterExtra(memdc, extra);
    GetTextExtentPoint32W(memdc, s, (int)wcslen(s), &z); SetTextCharacterExtra(memdc, 0); SelectObject(memdc, o); return z.cx;
}
static int txt_w(const wchar_t *s, HFONT f) { return txt_wx(s, f, 0); }
static void upper(wchar_t *d, const wchar_t *s, size_t cap) { size_t i = 0; for (; s[i] && i + 1 < cap; i++) d[i] = towupper(s[i]); d[i] = 0; }
/* A heading: a small gem, spaced gold capitals and a rule fading out to x1. */
static void heading(const wchar_t *s, int x, int y, int x1, uint32_t c) {
    int h = VS(20), e = VS(3), w = txt_wx(s, F_tab, e);
    diamond((float)x + VS(4), (float)y + h / 2.f, 5.f * S, 0, GOLD_HI, 256);
    txt_x(s, x + VS(18), y, x + VS(18) + w + VS(6), y + h, F_tab, c, DT_LEFT | DT_VCENTER | DT_SINGLELINE, e);
    int rx = x + VS(18) + w + VS(14); if (rx < x1) hgrad(rx, y + h / 2, x1 - rx, 1, GOLD, 150, 0);
}

/* ---- The logo: PNG resource 2, decoded once by WIC, scaled once per window size ------------- */
static uint32_t *logo_px, *logo_sc; static int logo_w, logo_h, lsw, lsh;
static void load_logo(void) {
    HRSRC r = FindResourceW(NULL, MAKEINTRESOURCEW(2), (LPCWSTR)RT_RCDATA); if (!r) return;
    HGLOBAL g = LoadResource(NULL, r); DWORD n = SizeofResource(NULL, r); void *data = g ? LockResource(g) : NULL; if (!data) return;
    IWICImagingFactory *f = NULL; IWICStream *st = NULL; IWICBitmapDecoder *dec = NULL; IWICBitmapFrameDecode *fr = NULL; IWICFormatConverter *cv = NULL;
    if (SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&f)) &&
        SUCCEEDED(IWICImagingFactory_CreateStream(f, &st)) && SUCCEEDED(IWICStream_InitializeFromMemory(st, data, n)) &&
        SUCCEEDED(IWICImagingFactory_CreateDecoderFromStream(f, (IStream *)st, NULL, WICDecodeMetadataCacheOnLoad, &dec)) &&
        SUCCEEDED(IWICBitmapDecoder_GetFrame(dec, 0, &fr)) && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(f, &cv)) &&
        SUCCEEDED(IWICFormatConverter_Initialize(cv, (IWICBitmapSource *)fr, &GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom))) {
        UINT w, h; IWICFormatConverter_GetSize(cv, &w, &h); uint32_t *buf = malloc((size_t)w * h * 4);
        if (buf && SUCCEEDED(IWICFormatConverter_CopyPixels(cv, NULL, w * 4, w * h * 4, (BYTE *)buf))) { logo_px = buf; logo_w = (int)w; logo_h = (int)h; } else free(buf);
    }
    if (cv) IWICFormatConverter_Release(cv); if (fr) IWICBitmapFrameDecode_Release(fr); if (dec) IWICBitmapDecoder_Release(dec);
    if (st) IWICStream_Release(st); if (f) IWICImagingFactory_Release(f);
}
static void scale_logo(int h) {   /* area-averaged, premultiplied */
    free(logo_sc); logo_sc = NULL; if (!logo_px || h < 4) return;
    lsh = h; lsw = h * logo_w / logo_h; logo_sc = malloc((size_t)lsw * lsh * 4); if (!logo_sc) return;
    for (int j = 0; j < lsh; j++) {
        int sy0 = j * logo_h / lsh, sy1 = (j + 1) * logo_h / lsh; if (sy1 <= sy0) sy1 = sy0 + 1;
        for (int i = 0; i < lsw; i++) {
            int sx0 = i * logo_w / lsw, sx1 = (i + 1) * logo_w / lsw; if (sx1 <= sx0) sx1 = sx0 + 1;
            unsigned a = 0, r = 0, g = 0, b = 0, c = 0;
            for (int v = sy0; v < sy1 && v < logo_h; v++) for (int u = sx0; u < sx1 && u < logo_w; u++) {
                uint32_t p = logo_px[v * logo_w + u]; a += p >> 24; r += p >> 16 & 255; g += p >> 8 & 255; b += p & 255; c++; }
            logo_sc[j * lsw + i] = c ? (a / c) << 24 | (r / c) << 16 | (g / c) << 8 | (b / c) : 0;
        }
    }
}
/* ga: 0..256 overall opacity; shine: position of the diagonal light band (-1: none). */
static void draw_logo(int x, int y, int ga, float shine) {
    if (!logo_sc) { txt(L"PROJECT KIDA", x, y, x + VS(400), y + lsh, F_title, WHITE, DT_LEFT | DT_VCENTER | DT_SINGLELINE); return; }
    int band = VS(22);
    for (int j = 0; j < lsh; j++) {
        int Y = y + j; if (Y < 0 || Y >= H_) continue;
        for (int i = 0; i < lsw; i++) {
            int X = x + i; if (X < 0 || X >= W_) continue;
            uint32_t s = logo_sc[j * lsw + i]; unsigned a = (s >> 24) * (unsigned)ga >> 8; if (!a) continue;
            uint32_t d = px[(size_t)Y * W_ + X]; unsigned ia = 255 - a, k = (unsigned)ga;
            unsigned r = ((s >> 16 & 255) * k >> 8) + ((d >> 16 & 255) * ia) / 255, g = ((s >> 8 & 255) * k >> 8) + ((d >> 8 & 255) * ia) / 255, b = ((s & 255) * k >> 8) + ((d & 255) * ia) / 255;
            uint32_t o = RGBX(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b);
            if (shine >= 0 && (s >> 24) > 200) {
                float dd = fabsf(i + j * .55f - shine); if (dd < band) o = mix(o, RGBX(255, 255, 255), (int)((1 - dd / band) * 150));
            }
            px[(size_t)Y * W_ + X] = o;
        }
    }
}

/* ---- The water: made once per size (gradient, light, vignette, the ring's carved circles); the
 * light shafts, the turning glyph ring and the drifting motes are drawn each frame. */
#define RING_X 236
#define RING_Y 384
#define RING_R 212
static void make_background(void) {
    free(bg); bg = malloc((size_t)W_ * H_ * 4); if (!bg) return;
    for (int y = 0; y < H_; y++) {
        float f = (float)y / H_; uint32_t base = mix(SEA, DEEP, (int)(256 * powf(f, .75f)));
        for (int x = 0; x < W_; x++) {
            float dx = (x - W_ * .5f) / (W_ * .5f), dy = (y - H_ * .45f) / (H_ * .7f); int v = (int)((dx * dx * .5f + dy * dy * .4f) * 110);
            uint32_t c = mix(base, RGBX(0, 4, 10), v);
            int n = (int)(hash32((unsigned)(x * 7919 + y * 104729)) & 3) - 1;   /* dither: no banding */
            int r = (c >> 16 & 255) + n, g = (c >> 8 & 255) + n, b = (c & 255) + n;
            bg[(size_t)y * W_ + x] = RGBX(r < 0 ? 0 : r, g < 0 ? 0 : g, b < 0 ? 0 : b);
        }
    }
    uint32_t *keep = px; px = bg;
    glow(W_ * .3f, -H_ * .12f, W_ * .75f, H_ * .8f, RGBX(60, 170, 200), 60);   /* the surface, far above */
    glow(W_ * .9f, H_ * 1.08f, W_ * .55f, H_ * .45f, RGBX(10, 90, 120), 46);
    float cx = (float)VX(RING_X), cy = (float)VY(RING_Y), R = RING_R * S;
    ring(cx, cy, R, 1.6f * S, CYAN, 30); ring(cx, cy, R * .885f, 1.f * S, CYAN, 22);
    ring(cx, cy, R * .64f, 1.2f * S, CYAN, 20); ring(cx, cy, R * .6f, .8f * S, CYAN, 14); ring(cx, cy, R * .24f, 1.f * S, CYAN, 16);
    px = keep;
}
static void light_shafts(double t) {
    static const float bx[] = {.12f, .3f, .47f, .66f, .86f}, sl[] = {.3f, .2f, .1f, .02f, -.08f}, wd[] = {46, 80, 34, 60, 40};
    for (int b = 0; b < 5; b++) {
        float pulse = .5f + .5f * sinf((float)(t * (.21 + b * .06) + b * 1.9)), sway = sinf((float)(t * .17 + b * 2.3)) * 18 * S;
        int ylim = H_ * 4 / 5;
        for (int y = 0; y < ylim; y++) {
            float fall = 1.f - (float)y / ylim; fall *= fall;
            int a = (int)(34 * pulse * fall + .5f); if (a <= 0) continue;
            float c = bx[b] * W_ + sl[b] * y + sway * y / ylim, hw = (wd[b] * .5f + y * .1f) * S;
            int x0 = (int)(c - hw), x1 = (int)(c + hw); if (x0 < 0) x0 = 0; if (x1 > W_) x1 = W_;
            uint32_t *row = px + (size_t)y * W_; float ih = 1.f / hw;
            for (int x = x0; x < x1; x++) { float p = 1.f - fabsf(x - c) * ih; if (p > 0) row[x] = mix(row[x], RGBX(130, 232, 255), (int)(a * p)); }
        }
    }
}
static void glyph_ring(double t) {
    float cx = (float)VX(RING_X), cy = (float)VY(RING_Y), R = RING_R * S, rot = (float)(t * 6.2831853 / 260.0), w = S > 1.4f ? 1.6f * S : 1.f;
    for (int k = 0; k < 72; k++) {
        float a = rot + k * 0.0872665f, c = cosf(a), s = sinf(a); int major = k % 6 == 0;
        float r0 = R * (major ? .9f : .93f), r1 = R * .965f;
        seg(cx + c * r0, cy + s * r0, cx + c * r1, cy + s * r1, w, CYAN, major ? 70 : 38);
    }
    for (int k = 0; k < 12; k++) {   /* twelve marks between the rings, turning the other way */
        float a = -rot * 1.7f + k * 0.5235988f, c = cosf(a), s = sinf(a), x = cx + c * R * .76f, y = cy + s * R * .76f;
        switch (k % 4) {
            case 0: diamond(x, y, 8 * S, 1.3f * S, CYAN, 70); disc_fill(x, y, 1.6f * S, CYAN, 90); break;
            case 1: ring(x, y, 5.5f * S, 1.2f * S, CYAN, 60); break;
            case 2: for (int d = -1; d <= 1; d++) disc_fill(x - s * d * 6 * S, y + c * d * 6 * S, 1.7f * S, CYAN, 70); break;
            default: seg(x - c * 7 * S, y - s * 7 * S, x + c * 7 * S, y + s * 7 * S, w, CYAN, 70); seg(x - s * 4 * S, y + c * 4 * S, x + s * 4 * S, y - c * 4 * S, w, CYAN, 70); break;
        }
    }
    for (int k = 0; k < 8; k++) {   /* the inner star */
        float a = rot * 2.f + k * 0.785398f;
        seg(cx + cosf(a) * R * .28f, cy + sinf(a) * R * .28f, cx + cosf(a) * R * .58f, cy + sinf(a) * R * .58f, w, CYAN, k & 1 ? 22 : 36);
    }
}
static void motes(double t) {
    for (int i = 0; i < 44; i++) {
        unsigned h = hash32((unsigned)i * 2654435761u + 7u);
        float sp = (7 + (h & 15)) * S, span = H_ + 40.f;
        float x = (h >> 8 & 1023) / 1023.f * W_ + sinf((float)t * (.25f + (h >> 4 & 7) * .05f) + i) * 14 * S;
        float y = H_ + 20 - fmodf((float)t * sp + (h >> 18 & 1023) / 1023.f * span, span);
        float r = (.7f + (h >> 28) * .14f) * S; int a = 70 + (int)(h >> 20 & 63);
        float fade = y < H_ * .15f ? y / (H_ * .15f) : 1.f; if (fade <= 0) continue;
        glow(x, y, r * 5, r * 5, CYAN, (int)(a * fade / 3)); disc_fill(x, y, r, RGBX(210, 248, 255), (int)(a * fade));
    }
}

/* ---- Animation clock ---------------------------------------------------------------------- */
static double t_app0 = -1, t_page0, t_notice0, t_last, sel_anim = -1, row_focus[16];
static int anim_page = -1, still; static unsigned anim_notice;
static double ease(double x) { if (x <= 0) return 0; if (x >= 1) return 1; x = 1 - x; return 1 - x * x * x; }
static double clock_s(void) { return still ? 1000.0 : (double)GetTickCount64() / 1000.0; }

/* ---- The panel's words -------------------------------------------------------------------- */
static const wchar_t *page_titles[P_COUNT] = {L"GET STARTED", L"SETTING UP", L"MAIN MENU", L"OPTIONS", L"GAME INSTALLATION", L"CONTROLS", L"ACHIEVEMENTS"};
static const wchar_t *onoff_names[] = {L"Off", L"On"};
/* The value row under the cursor: its variable, its choices. */
static int value_row(int **v, const wchar_t *const **names, int *count) {
    static int *const vars[] = {&opt_res, &opt_aspect, &opt_window, &opt_filter, &opt_aa, &opt_pgxp, &opt_dist, &opt_detail, &opt_buttons, &opt_vsync, &opt_fast_loading, &opt_intro};
    static const wchar_t *const *const nm[] = {res_names, aspect_names, window_names, filter_names, aa_names, onoff_names, dist_names, detail_names, button_names, onoff_names, onoff_names, intro_names};
    static const int cnt[] = {5, 3, 3, 3, 3, 2, 3, 3, 5, 2, 2, 3};
    if (page == P_OPTIONS && sel >= 0 && sel < O_BACK) { *v = vars[sel]; *names = nm[sel]; *count = cnt[sel]; return 1; }
    if (page == P_CONTROLS && sel == 0) { *v = &opt_keys; *names = keys_names; *count = 3; return 1; }
    if (page == P_CONTROLS && sel == 2) { *v = &opt_mouse; *names = onoff_names; *count = 2; return 1; }
    if (page == P_CONTROLS && (sel == 3 || sel == 4)) { *v = sel == 3 ? &opt_inv_camx : &opt_inv_camy; *names = invert_names; *count = 2; return 1; }
    if (page == P_CONTROLS && sel == 5) { *v = &opt_inv_aimy; *names = invert_names; *count = 2; return 1; }
    if (page == P_INSTALL && sel == 6) { *v = &opt_update; *names = onoff_names; *count = 2; return 1; }
    if (page == P_ACH && sel == ACH_SHOWN) { *v = &opt_ach_popups; *names = onoff_names; *count = 2; return 1; }
    return 0;
}
static const wchar_t *card_body(void) {
    static wchar_t b[600];
    if (page == P_MAIN) switch (sel) {
        case 0: return installed ? L"Atlantis: The Lost Empire, built for this PC from your own disc." : L"Your native game isn't built yet: choose Game installation, then Rebuild game.";
        case 1: return L"Picture, widescreen, draw distance and loading. The same PC options are in the game too: Options, then PC Options.";
        case 2: return L"Keyboard layout and keys. Controllers work as soon as they're connected; the game shows their own buttons.";
        case 3: { int e, t, c; ach_totals(&e, &t, &c);
            swprintf(b, 600, L"%d of %d earned, %d of %d points.\n\nFinish each level, find the hidden green crystals and extra lives: a card shows in the game as each one is earned.", c, AT_A_COUNT, e, t); return b; }
        case 4: return L"Rebuild the game, change the disc, move the game folder, open the logs or save a problem report.";
        case 5: return L"Close the launcher. Your settings are saved.";
    }
    if ((page == P_OPTIONS && sel == O_BACK) || (page == P_CONTROLS && sel == 6) || (page == P_INSTALL && sel == 7) || (page == P_ACH && sel > ACH_SHOWN)) return L"Back to the main menu.";
    if (page == P_ACH && sel == ACH_SHOWN) return opt_ach_popups ? L"A card shows at the top left of the game's picture for a few seconds as each achievement is earned."
                                                                 : L"Achievements are still earned and kept, without a card in the game.";
    if (page == P_ACH) { MultiByteToWideChar(CP_UTF8, 0, at_achievements[ach_top + sel].desc, -1, b, 600); return b; }
    if (page == P_INSTALL && sel == 2) return L"Opens the game folder: your saves, settings and logs are there.";
    if (page == P_INSTALL && sel == 4) return L"Opens the log of the last setup or rebuild.";
    if (page == P_IMPORT && sel == 2) return L"Close the launcher.";
    const wchar_t *h = help_for();
    if (h && page == P_OPTIONS && (sel == O_RES || sel == O_ASPECT)) {
        HMONITOR m = MonitorFromWindow(mainwindow, MONITOR_DEFAULTTOPRIMARY); MONITORINFO mi; memset(&mi, 0, sizeof mi); mi.cbSize = sizeof mi;
        if (m && GetMonitorInfoW(m, &mi)) { swprintf(b, 600, L"%ls\n\nYour screen: %ld × %ld.", h, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top); return b; }
    }
    return h ? h : L"";
}

/* ---- One frame ---------------------------------------------------------------------------- */
static void render(void) {
    if (!px) return;
    double t = clock_s(); if (t_app0 < 0) t_app0 = still ? 0 : t;
    double dt = t - t_last; if (dt < 0 || dt > .1) dt = .1; t_last = t;
    if (page != anim_page) { anim_page = page; t_page0 = still ? 0 : t; sel_anim = -1; memset(row_focus, 0, sizeof row_focus); }
    if (notice_serial != anim_notice) { anim_notice = notice_serial; t_notice0 = still ? 0 : t; }
    if (bg) memcpy(px, bg, (size_t)W_ * H_ * 4);
    light_shafts(t); glyph_ring(t); motes(t);

    /* footer band */
    int fh = VS(40), fy = H_ - fh;
    blend_rect(0, fy, W_, fh, DEEP, 200); hrule(0, fy, W_, 1, GOLD, 190); diamond(W_ / 2.f, (float)fy, 4.f * S, 0, GOLD_HI, 256);

    /* the logo in a soft light: slides in at start, a shine every few seconds */
    double le = ease((t - t_app0) / .8); float phase = (float)fmod(t - t_app0 + 4.5, 7.0);
    float shine = phase < 1.f ? phase * (lsw + lsh * .55f + 2 * VS(22)) - VS(22) : -1.f;
    int lx = VX(30), ly = VY(14) + (int)((1 - le) * VS(16));
    glow(lx + lsw * .45f, ly + lsh * .52f, lsw * .7f, lsh * 1.05f, CYAN_DK, (int)(le * 70));
    draw_logo(lx, ly, (int)(le * 256), shine);

    /* status: a pulsing gem and spaced capitals, top right */
    const wchar_t *st; uint32_t sc; wchar_t stb[64];
    if (game_process) { st = L"PLAYING"; sc = CYAN; }
    else if (busy == 1) { swprintf(stb, 64, L"COPYING DISC  %d%%", build_percent < 0 ? 0 : build_percent); st = stb; sc = WARN; }
    else if (busy == 2) { swprintf(stb, 64, L"BUILDING  %d%%", build_percent < 0 ? 0 : build_percent); st = stb; sc = WARN; }
    else if (busy == 3) { st = L"MOVING"; sc = WARN; }
    else if (installed) { st = L"READY TO PLAY"; sc = CYAN; }
    else if (disc_present) { st = L"NOT BUILT YET"; sc = WARN; }
    else { st = L"DISC NEEDED"; sc = WARN; }
    {
        int e = VS(3), tw = txt_wx(st, F_tab, e), x1 = VX(962), tx = x1 - tw, cyy = VY(56);
        float gx = (float)(tx - VS(22)); double ph = fmod(t, 2.2) / 2.2;
        glow(gx, (float)cyy, 22 * S, 22 * S, sc, 90);
        diamond(gx, (float)cyy, (float)(7 * S + ph * 12 * S), 1.2f * S, sc, (int)((1 - ph) * 170));
        diamond(gx, (float)cyy, 6.5f * S, 0, sc, 256); diamond(gx - 1.5f * S, (float)cyy - 1.5f * S, 2.2f * S, 0, WHITE, 200);
        txt_x(st, tx, cyy - VS(12), x1 + VS(4), cyy + VS(12), F_tab, sc, DT_LEFT | DT_VCENTER | DT_SINGLELINE, e);
        hgrad(tx - VS(40), cyy + VS(16), x1 - tx + VS(40), 1, GOLD, 0, 140);
    }

    /* page title */
    double pe = ease((t - t_page0) / .4); int pdx = (int)((1 - pe) * -VS(16));
    heading(page_titles[page], VX(40) + pdx, VY(126), VX(444), mix(DEEP, GOLD_HI, (int)(pe * 256)));

    /* menu: a crystal bar with a gem glides to the selected row */
    Row r[16]; nrows = rows(r);
    int small = nrows > 8, step = nrows > 11 ? 32 : small ? 35 : nrows > 5 ? 45 : 54, bh = VS(step - 8);
    int mx = VX(40), mw = VS(404), top = VY(160);
    HFONT rf = small ? F_row_s : F_row; int rex = small ? VS(1) : VS(3); row_h = VS(step); row_x0 = mx; row_x1 = mx + mw;
    int waiting = page == P_SETUP && busy;
    double target = top + sel * row_h; if (sel_anim < 0) sel_anim = target; else sel_anim += (target - sel_anim) * (1 - exp(-dt * 16));
    if (!waiting) {
        double he = ease((t - t_page0 - .1) / .35); int by = (int)sel_anim + (row_h - bh) / 2, ba = (int)(he * 256);
        glow(mx + mw * .25f, by + bh / 2.f, mw * .5f, bh * 1.1f, CYAN_DK, ba * 70 >> 8);
        hgrad(mx, by, mw, bh, CYAN_DK, ba * 150 >> 8, 0);
        hgrad(mx, by, mw, 1, CYAN, ba * 230 >> 8, 0); hgrad(mx, by + bh - 1, mw, 1, CYAN, ba * 150 >> 8, 0);
        blend_rect(mx, by, VS(3), bh, CYAN, ba);
        float gp = (float)fmod(t - t_app0, 3.4) / 1.6f;   /* a glint runs along the bar now and then */
        if (gp < 1) glow(mx + gp * mw, (float)by, VS(46), VS(3), WHITE, (int)(ba * (1 - gp) * .7f));
        float gx = (float)(mx + VS(18)), gy = by + bh / 2.f;
        glow(gx, gy, 16 * S, 16 * S, CYAN, ba * 150 >> 8);
        diamond(gx, gy, 6.5f * S, 0, CYAN, ba); diamond(gx - 1.4f * S, gy - 1.4f * S, 2.2f * S, 0, WHITE, ba * 220 >> 8);
    }
    for (int i = 0; i < nrows; i++) {
        int ry = top + i * row_h; row_y[i] = ry;
        double e = ease((t - t_page0 - i * .045) / .34); int dx = (int)((1 - e) * -VS(36));
        row_focus[i] += ((i == sel && !waiting) - row_focus[i]) * (1 - exp(-dt * 14));
        int on = i == sel && !waiting, lx2 = mx + VS(36) + (int)(row_focus[i] * VS(6)) + dx;
        uint32_t c = waiting ? MUTED : mix(row_dim[i] ? MUTED : AQUA, WHITE, (int)(row_focus[i] * 256)); c = mix(DEEP, c, (int)(e * 256));
        if (!on) diamond((float)(mx + VS(18) + dx), ry + row_h / 2.f, 2.2f * S, 0, GOLD, (int)(e * 120));
        wchar_t lab[96]; if (small) wcsncpy(lab, r[i].label, 95), lab[95] = 0; else upper(lab, r[i].label, 96);
        txt_x(lab, lx2, ry, mx + mw, ry + row_h, rf, c, DT_LEFT | DT_VCENTER | DT_SINGLELINE, rex);
        if (r[i].value) {
            int vr = mx + mw - VS(12) + dx; uint32_t vc = mix(DEEP, MUTED, (int)(e * 256));
            if (folder_row(i)) {
                txt(r[i].value, lx2 + txt_wx(lab, rf, rex) + VS(18), ry, vr, ry + row_h, F_val, on ? AQUA : vc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_PATH_ELLIPSIS);
            } else if (ach_row(i)) {   /* points: gold once earned */
                txt(r[i].value, mx + VS(180) + dx, ry, vr, ry + row_h, F_val, mix(DEEP, row_dim[i] ? (on ? AQUA : MUTED) : GOLD_HI, (int)(e * 256)), DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            } else if (on) {
                wchar_t v[96]; swprintf(v, 96, L"‹   %ls   ›", r[i].value);
                txt(v, mx + VS(150), ry, vr, ry + row_h, F_val, GOLD_HI, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            } else txt(r[i].value, mx + VS(180) + dx, ry, vr, ry + row_h, F_val, mix(DEEP, AQUA, (int)(e * 200)), DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
    }

    /* the panel */
    double ce = ease((t - t_page0 - .06) / .42);
    int cx = VX(494) + (int)((1 - ce) * VS(40)), cy = VY(126), cw = VS(468), ch = VS(434);
    panel(cx, cy, cw, ch, (int)(ce * 90), (int)(110 + ce * 110));
    int x0 = cx + VS(30), x1 = cx + cw - VS(30), y = cy + VS(28);
    wchar_t title[96];
    if (page == P_SETUP) wcscpy(title, busy == 1 ? L"COPYING YOUR DISC" : busy == 3 ? L"MOVING YOUR GAME" : busy == 2 ? L"BUILDING YOUR GAME" : L"SETUP");
    else if (page == P_IMPORT && sel == 0) wcscpy(title, L"WELCOME");
    else if (nrows) upper(title, r[sel < nrows ? sel : 0].label, 96); else title[0] = 0;
    heading(title, x0 - VS(4), y, x1, GOLD_HI);
    y += VS(50);
    chip_n = 0; chip_row = -1;
    int *v; const wchar_t *const *names; int count;
    if (page == P_SETUP) {
        int p = build_percent < 0 ? 0 : build_percent > 100 ? 100 : build_percent; wchar_t pc[16]; swprintf(pc, 16, L"%d%%", p);
        txt(pc, x0, y, x1, y + VS(76), F_big, WHITE, DT_LEFT | DT_VCENTER | DT_SINGLELINE); y += VS(90);
        int bw = x1 - x0, bh2 = VS(8);
        blend_rect(x0, y, bw, bh2, DEEP, 210); frame_rect(x0 - 1, y - 1, bw + 2, bh2 + 2, 1, GOLD, 100);
        int fw = bw * p / 100;
        if (fw > 0) {
            blend_rect(x0, y, fw, bh2, CYAN_DK, 256); hgrad(x0, y, fw, bh2, CYAN, 40, 256);
            glow((float)(x0 + fw), y + bh2 / 2.f, 30 * S, 12 * S, CYAN, 140);
            if (busy) { float g = (float)fmod(t * .7, 1.5); if (g < 1) { int gx = x0 + (int)(g * fw), gw = VS(50);
                for (int i = -gw; i < gw; i++) if (gx + i >= x0 && gx + i < x0 + fw) blend_rect(gx + i, y, 1, bh2, WHITE, 120 * (gw - abs(i)) / gw); } }
        }
        y += bh2 + VS(28);
        const wchar_t *s = status_text[0] ? status_text : L"";
        txt(s, x0, y, x1, cy + ch - VS(60), F_body, BODY, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS);
        txt(busy ? L"Keep this window open. Later rebuilds are much quicker." : L"Choose Continue.", x0, cy + ch - VS(54), x1, cy + ch - VS(22), F_small, MUTED, DT_LEFT | DT_BOTTOM | DT_SINGLELINE);
    } else if (page == P_IMPORT && sel == 0) {
        static const wchar_t *steps[] = {L"Pick the .cue of your own disc of Atlantis: The Lost Empire (Europe, SCES-03533).",
                                         L"It's checked and copied into your game folder.",
                                         L"Your native game is built on this PC. The first time takes a while; nothing of the game is downloaded."};
        for (int i = 0; i < 3; i++) {
            double se = ease((t - t_page0 - .25 - i * .12) / .4); int sdx = (int)((1 - se) * VS(20)), sa = (int)(se * 256);
            wchar_t n[4]; swprintf(n, 4, L"%d", i + 1);
            float gx = (float)(x0 + VS(16) + sdx), gy = (float)(y + VS(15));
            glow(gx, gy, 22 * S, 22 * S, CYAN_DK, sa * 80 >> 8);
            diamond(gx, gy, 17 * S, 1.4f * S, GOLD, sa);
            txt(n, (int)gx - VS(12), (int)gy - VS(12), (int)gx + VS(12), (int)gy + VS(12), F_tab, mix(DEEP, GOLD_HI, sa), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            int hh = txt_h(steps[i], x1 - x0 - VS(52), F_body);
            txt(steps[i], x0 + VS(52) + sdx, y + VS(4), x1, y + VS(4) + hh + 2, F_body, mix(DEEP, BODY, sa), DT_LEFT | DT_WORDBREAK);
            y += (hh > VS(34) ? hh : VS(34)) + VS(26);
        }
    } else if (value_row(&v, &names, &count)) {
        txt(names[*v], x0, y, x1, y + VS(44), F_title, WHITE, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        y += VS(58);
        int cxp = x0, chh = VS(30); chip_row = sel;
        for (int i = 0; i < count && i < 8; i++) {
            int w = txt_w(names[i], F_val) + VS(28);
            if (cxp + w > x1) { cxp = x0; y += chh + VS(12); }
            int cur = i == *v;
            if (cur) { rect_glow(cxp, y, w, chh, VS(12), CYAN, 70); blend_rect(cxp, y, w, chh, CYAN_DK, 170); frame_rect(cxp, y, w, chh, 1, CYAN, 256); }
            else { blend_rect(cxp, y, w, chh, DEEP, 110); frame_rect(cxp, y, w, chh, 1, AQUA, 70); }
            txt(names[i], cxp, y, cxp + w, y + chh, F_val, cur ? WHITE : AQUA, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SetRect(&chip_rc[chip_n++], cxp, y, cxp + w, y + chh);
            cxp += w + VS(10);
        }
        y += chh + VS(26);
        txt(card_body(), x0, y, x1, cy + ch - VS(16), F_body, BODY, DT_LEFT | DT_WORDBREAK);
    } else {
        const wchar_t *b = card_body(); int hh = txt_h(b, x1 - x0, F_body);
        txt(b, x0, y, x1, y + hh + 2, F_body, BODY, DT_LEFT | DT_WORDBREAK); y += hh + VS(28);
        if (page == P_MAIN && sel == 0 && installed) {   /* what Play starts with, and the install's state */
            const wchar_t *k[4] = {L"RESOLUTION", L"SCREEN", L"SMOOTHING", L"LOADING"};
            const wchar_t *val[4] = {res_names[opt_res], aspect_names[opt_aspect], aa_names[opt_aa], opt_fast_loading ? L"Fast" : L"Original"};
            int colw = (x1 - x0) / 2;
            for (int i = 0; i < 4; i++) {
                int gx = x0 + (i % 2) * colw, gy = y + (i / 2) * VS(54);
                blend_rect(gx, gy + VS(4), VS(2), VS(38), i % 2 ? GOLD : CYAN, 220);
                txt_x(k[i], gx + VS(14), gy + VS(2), gx + colw, gy + VS(18), F_head, GOLD, DT_LEFT | DT_TOP | DT_SINGLELINE, VS(2));
                txt(val[i], gx + VS(14), gy + VS(18), gx + colw - VS(8), gy + VS(44), F_val, WHITE, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
            y += 2 * VS(54) + VS(12);
            hrule(x0, y, x1 - x0, 1, GOLD, 120); y += VS(16);
            const wchar_t *chk[3] = {L"Your disc: Europe, SCES-03533, verified", has_audio ? L"CD audio track installed" : L"No CD audio track (Change game disc to add it)", L"Native game built on this PC"};
            for (int i = 0; i < 3; i++) {
                int ok = i != 1 || has_audio; float dx = (float)(x0 + VS(9)), dy = (float)(y + VS(11));
                diamond(dx, dy, 9.f * S, 0, ok ? CYAN : WARN, 230);
                txt(ok ? L"✓" : L"!", (int)dx - VS(8), (int)dy - VS(9), (int)dx + VS(8), (int)dy + VS(9), F_key, DEEP, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                txt(chk[i], x0 + VS(28), y, x1, y + VS(22), F_small, BODY, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                y += VS(26);
            }
        }
        if (ach_row(sel) && ach_top + sel < AT_A_COUNT) {   /* earned when, or how far along; then the totals */
            int i = ach_top + sel, goal = at_achievements[i].progress_goal; wchar_t line[160], pts[32];
            swprintf(pts, 32, L"%ls   ·   %d POINTS", ach_time[i] ? L"EARNED" : L"NOT YET EARNED", at_achievements[i].points);
            txt_x(pts, x0, y, x1, y + VS(18), F_head, ach_time[i] ? GOLD_HI : GOLD, DT_LEFT | DT_TOP | DT_SINGLELINE, VS(2)); y += VS(26);
            if (ach_time[i]) {
                time_t tt = (time_t)ach_time[i]; struct tm *tm = localtime(&tt); line[0] = 0;
                if (tm) wcsftime(line, 160, L"%#d %B %Y", tm);
                txt(line, x0, y, x1, y + VS(28), F_val, WHITE, DT_LEFT | DT_VCENTER | DT_SINGLELINE); y += VS(40);
            } else if (goal) {
                int have = __builtin_popcount(ach_green); if (have > goal) have = goal;
                swprintf(line, 160, L"%d of %d green crystals", have, goal);
                txt(line, x0, y, x1, y + VS(28), F_val, WHITE, DT_LEFT | DT_VCENTER | DT_SINGLELINE); y += VS(34);
                int bw = x1 - x0, bh2 = VS(6), fw = bw * have / goal;
                blend_rect(x0, y, bw, bh2, DEEP, 210); frame_rect(x0 - 1, y - 1, bw + 2, bh2 + 2, 1, GOLD, 100);
                if (fw > 0) { blend_rect(x0, y, fw, bh2, CYAN_DK, 256); hgrad(x0, y, fw, bh2, CYAN, 40, 256); }
                y += bh2 + VS(22);
            } else y += VS(8);
            int e, tot, c; ach_totals(&e, &tot, &c);
            hrule(x0, y, x1 - x0, 1, GOLD, 120); y += VS(14);
            swprintf(line, 160, L"%d of %d earned   ·   %d of %d points", c, AT_A_COUNT, e, tot);
            txt(line, x0, y, x1, y + VS(22), F_small, BODY, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
    }
    /* a message: a gold-edged slip that rises at the panel's foot */
    if (status_text[0] && page != P_SETUP) {
        double ne = ease((t - t_notice0) / .35); int nw = x1 - x0 + VS(20), nh = txt_h(status_text, nw - VS(32), F_small) + VS(20);
        int nx = x0 - VS(10), ny = cy + ch - VS(18) - nh + (int)((1 - ne) * VS(20)), na = (int)(ne * 256);
        rect_glow(nx, ny, nw, nh, VS(14), GOLD, na * 50 >> 8);
        blend_rect(nx, ny, nw, nh, RGBX(28, 24, 14), na * 236 >> 8); frame_rect(nx, ny, nw, nh, 1, GOLD, na * 170 >> 8);
        blend_rect(nx, ny, VS(3), nh, GOLD_HI, na);
        txt(status_text, nx + VS(18), ny + VS(10), nx + nw - VS(10), ny + nh, F_small, mix(DEEP, RGBX(252, 238, 206), na), DT_LEFT | DT_WORDBREAK);
    }

    /* footer keys (right) and words (left) */
    static const wchar_t *k_all[][2] = {{L"Esc", L"Back"}, {L"Enter", L"Choose"}, {L"← →", L"Change"}, {L"↑ ↓", L"Move"}};
    static const int k_page[P_COUNT][4] = {{1, 3, -1}, {1, -1}, {1, 3, -1}, {0, 1, 2, 3}, {0, 1, 3, -1}, {0, 1, 2, 3}, {0, 1, 2, 3}};
    int kx = W_ - VS(24);
    for (int i = 0; i < 4 && k_page[page][i] >= 0; i++) {
        if (i && !k_page[page][i]) break;
        const wchar_t *const *k = k_all[k_page[page][i]];
        int lw = txt_w(k[1], F_small); kx -= lw; txt(k[1], kx, fy, kx + lw + 2, H_, F_small, AQUA, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        int kw = txt_w(k[0], F_key) + VS(14), kh = VS(20), ky = fy + (fh - kh) / 2; kx -= kw + VS(8);
        blend_rect(kx, ky, kw, kh, SEA, 200); frame_rect(kx, ky, kw, kh, 1, AQUA, 120);
        txt(k[0], kx, ky, kx + kw, ky + kh, F_key, WHITE, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        kx -= VS(22);
    }
    txt(L"v" AT_VERSION L"   ·   unofficial native port   ·   your own disc required", VS(30), fy, kx, H_, F_small, MUTED, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}
static void resize_buffers(int w, int h) {
    if (w < 64 || h < 64) return;
    if (dib) DeleteObject(dib); if (!memdc) memdc = CreateCompatibleDC(NULL);
    BITMAPINFO bi = {0}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    dib = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0); SelectObject(memdc, dib); W_ = w; H_ = h;
    S = h / 640.f; if (w / 1000.f < S) S = w / 1000.f;
    OX = (int)((w - 1000 * S) / 2); OY = (int)((h - 640 * S) / 2);
    make_background(); make_fonts(); scale_logo(VS(96));
}

/* ---- Input ------------------------------------------------------------------ */
static void key(int vk) {
    int n = nrows ? nrows : 1; unsigned before = notice_serial;
    if (page == P_ACH && vk == VK_DOWN && sel == ACH_SHOWN - 1 && ach_top + ACH_SHOWN < AT_A_COUNT) ach_top++;   /* scroll */
    else if (page == P_ACH && vk == VK_UP && sel == 0 && ach_top > 0) ach_top--;
    else if (page == P_ACH && vk == VK_UP && sel == 0) { ach_top = AT_A_COUNT - ACH_SHOWN; sel = n - 1; }   /* wrap to Back */
    else if (page == P_ACH && vk == VK_DOWN && sel == n - 1) { ach_top = 0; sel = 0; }
    else if (vk == VK_UP) sel = (sel + n - 1) % n; else if (vk == VK_DOWN) sel = (sel + 1) % n;
    else if (vk == VK_LEFT) change(-1); else if (vk == VK_RIGHT) change(1);
    else if (vk == VK_RETURN || vk == VK_SPACE) activate(); else if (vk == VK_ESCAPE || vk == VK_BACK) back();
    if (notice_serial == before) status_text[0] = 0;
    InvalidateRect(mainwindow, NULL, FALSE);
}
typedef struct { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; } XS;
static DWORD (WINAPI *xinput_get)(DWORD, XS *);
static void pad_poll(void) {
    static WORD last; static DWORD next; if (!xinput_get) return;
    XS s; WORD b = 0;
    for (DWORD i = 0; i < 4; i++) if (!xinput_get(i, &s)) { b |= s.buttons; if (s.ly > 16000) b |= 1; if (s.ly < -16000) b |= 2; if (s.lx < -16000) b |= 4; if (s.lx > 16000) b |= 8; }
    WORD pressed = b & ~last; DWORD now = GetTickCount();
    if ((b & 15) && (b & 15) == (last & 15) && now >= next) { pressed |= b & 15; next = now + 110; } else if (pressed & 15) next = now + 380;
    last = b; if (GetForegroundWindow() != mainwindow) return;
    if (pressed & 1) key(VK_UP); if (pressed & 2) key(VK_DOWN); if (pressed & 4) key(VK_LEFT); if (pressed & 8) key(VK_RIGHT);
    if (pressed & 0x1000) key(VK_RETURN); if (pressed & 0x2000) key(VK_ESCAPE);
}
static void poll_work(void) {
    if (busy) {
        DWORD code = STILL_ACTIVE; GetExitCodeThread(worker, &code);
        wchar_t p[32768]; join(p, store, L"build-status.txt"); FILE *f = busy == 2 ? _wfopen(p, L"rb") : NULL;
        if (f) { char t[600] = {0}; fread(t, 1, sizeof t - 1, f); char *g = strstr(t, "progress="); if (g) build_percent = atoi(g + 9);
            char *nl = strchr(t, '\n'); if (nl) *nl = 0; wchar_t w[600]; MultiByteToWideChar(CP_UTF8, 0, t, -1, w, 600); if (w[0]) notice(w); fclose(f); }
        if (busy == 3 && code == STILL_ACTIVE) { wchar_t m[200]; swprintf(m, 200, L"Moving your game: %d%% - keep this window open", build_percent < 0 ? 0 : build_percent); notice(m); }
        if (code != STILL_ACTIVE) {
            CloseHandle(worker); worker = NULL; LONG was = busy; busy = 0;
            if (was == 3) {
                if (code) { notice(L"The game could not be copied to the new folder (is the drive full, or a file in use?). It stays where it was."); page = P_INSTALL; sel = 3; }
                else { wcscpy(store, move_to); store_changed(); wchar_t m[600]; swprintf(m, 600, L"Your game is now in %ls.", store); notice(m); }
            }
            else if (was == 1) { if (code) { notice(L"The disc image could not be copied into the game folder. Is the drive full?"); refresh_install_state(); page = P_IMPORT; } else start_setup(0); }
            else { refresh_install_state(); build_percent = code ? build_percent : 100;
                if (code || !installed) { if (!status_text[0] || !wcsstr(status_text, L"FAILED")) notice(L"Setup stopped. Choose Game installation > Open setup log to see why, then Rebuild game."); }
                else notice(L"Your native game is ready. Choose Continue, then Play."); }
        }
        InvalidateRect(mainwindow, NULL, FALSE);
    }
    if (game_process) { DWORD c; if (GetExitCodeProcess(game_process, &c) && c != STILL_ACTIVE) { CloseHandle(game_process); game_process = NULL; ShowWindow(mainwindow, SW_RESTORE); SetForegroundWindow(mainwindow); status_text[0] = 0;
        load_settings();   /* the game's PC OPTIONS may have changed them */
        if (c != 0) { game_crashed = 1; page = P_INSTALL; sel = 5; wchar_t m[200]; swprintf(m, 200, L"The game stopped unexpectedly (code 0x%08lX). Choose Report a problem to save a report for us.", (unsigned long)c); notice(m); }
        InvalidateRect(mainwindow, NULL, FALSE); } }
}

/* ---- Automatic updates (GitHub releases) -----------------------------------------------------
 * At start a background thread asks GitHub for the latest release (User-Agent only, no personal
 * data). A newer one is downloaded to <store>\update, checked against the SHA-256 digest GitHub
 * lists for it, unpacked to a staging folder there and, once the launcher is idle (no setup, no
 * game, no dialog), swapped into the app folder: the running exe is renamed to
 * ProjectKida.old.exe (deleted on the next start), the shipped folders and files are replaced,
 * and the new launcher starts with the same arguments plus --updated-from <old version>. Any
 * failure leaves the current install as it was. The store, saves and launcher.ini are never
 * touched. A development folder (.git or .kida-dev next to the exe) is checked, never replaced.
 * (Up to 0.9.3 a .gitignore counted too, and the release zips had one, so no install ever updated.)
 * Off: launcher.ini [options] auto_update=0, or --no-update.
 * On start, if local-build.json's build_id differs from tools\install_game.py's BUILD_ID, the
 * game is rebuilt (start_setup(1)), after the update check so an update doesn't rebuild twice.
 * Tests, no window; results go to <store>\update.log (or --log <file>):
 *   --check-update [--stage]                     latest version and URL; --stage also downloads,
 *                                                verifies and unpacks it (exit 0 current, 2 newer, 1 failed)
 *   --apply-update-from <zip> [--app-dir <dir>]  apply a local release zip (exit 0 applied, 3 not newer, 1 failed)
 * KIDA_UPDATE_TEST_VERSION=<x.y.z> stands in for AT_VERSION in every comparison (tests). */
#include <stdarg.h>
/* The release repository on GitHub. */
#define UPD_REPO "Hotwire114/project-kida"
static const wchar_t *upd_items[] = {L"tools", L"source", L"recipe", L"licences", L"docs", L"achievements-list.json", L"README.md", L"LICENSE", L"Build-Launcher.ps1"};
#define UPD_NITEMS (int)(sizeof upd_items / sizeof *upd_items)
static wchar_t upd_log_path[32768], upd_root[32768];
static volatile LONG upd_state;       /* 0 off, 1 checking, 2 downloading, 3 staged, 4 nothing to do, 5 applying, 6 restarting */
static char upd_version[32];
static int upd_rebuild_pending, upd_old_left, upd_shown, upd_installed_at_start, upd_dev;
static DWORD upd_start_tick;
static int upd_argc; static wchar_t **upd_argv;

static void upd_log(const char *fmt, ...) {
    static int opened; if (!upd_log_path[0]) join(upd_log_path, store, L"update.log");
    FILE *f = _wfopen(upd_log_path, opened ? L"ab" : L"wb"); opened = 1; if (!f) return;
    SYSTEMTIME t; GetLocalTime(&t); fprintf(f, "%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
    va_list a; va_start(a, fmt); vfprintf(f, fmt, a); va_end(a); fputs("\r\n", f); fclose(f);
}
static const char *upd_current(void) {
    static char v[32]; const wchar_t *e = _wgetenv(L"KIDA_UPDATE_TEST_VERSION");
    if (e && *e) { WideCharToMultiByte(CP_UTF8, 0, e, -1, v, sizeof v, NULL, NULL); return v; }
    return AT_VERSION;
}
/* Numeric, part by part ("1.10.0" > "1.9.2"); a leading v and anything after the digits are ignored. */
static int upd_compare(const char *a, const char *b) {
    if (*a == 'v' || *a == 'V') a++; if (*b == 'v' || *b == 'V') b++;
    for (int i = 0; i < 4; i++) {
        unsigned long x = 0, y = 0;
        while (*a >= '0' && *a <= '9') x = x * 10 + (unsigned long)(*a++ - '0');
        while (*b >= '0' && *b <= '9') y = y * 10 + (unsigned long)(*b++ - '0');
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++; if (*b == '.') b++;
    }
    return 0;
}
static int upd_isdir(const wchar_t *p) { DWORD a = GetFileAttributesW(p); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
static void upd_remove(const wchar_t *p) {
    DWORD a = GetFileAttributesW(p); if (a == INVALID_FILE_ATTRIBUTES) return;
    if (a & FILE_ATTRIBUTE_DIRECTORY) remove_tree(p); else { SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL); DeleteFileW(p); }
}
static char *upd_read(const wchar_t *p, size_t cap, size_t *len) {
    FILE *f = _wfopen(p, L"rb"); if (!f) return NULL; char *t = malloc(cap + 1); size_t n = t ? fread(t, 1, cap, f) : 0; fclose(f);
    if (t) t[n] = 0; if (len) *len = n; return t;
}
/* Minimal JSON scan: the string value of "key" between from and end; *at gets the key's position. */
static const char *upd_json_str(const char *from, const char *end, const char *key, char *out, size_t cap, const char **at) {
    char want[64]; snprintf(want, sizeof want, "\"%s\"", key); size_t wl = strlen(want);
    for (const char *p = strstr(from, want); p && p < end; p = strstr(p + 1, want)) {
        const char *q = p + wl; while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if (*q != ':') continue; q++; while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if (*q != '"') continue; q++;
        size_t n = 0; while (q[n] && q[n] != '"' && q[n] != '\\') n++;
        if (q[n] != '"' || n >= cap) continue;
        memcpy(out, q, n); out[n] = 0; if (at) *at = p; return q + n;
    }
    return NULL;
}
/* HTTPS GET with the updater's User-Agent. api: short timeouts and GitHub's JSON Accept header;
 * the body is returned in *buf. Otherwise it is written to the file out. */
static int upd_http(const char *url, int api, const wchar_t *out, char **buf, size_t *len) {
    wchar_t wurl[2048], host[256], pathq[2048]; MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 2048);
    URL_COMPONENTS u; memset(&u, 0, sizeof u); u.dwStructSize = sizeof u; u.lpszHostName = host; u.dwHostNameLength = 256; u.lpszUrlPath = pathq; u.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(wurl, 0, 0, &u) || u.nScheme != INTERNET_SCHEME_HTTPS) return 0;
    int ok = 0; DWORD code = 0; HINTERNET s = WinHttpOpen(L"ProjectKida-updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0), c = NULL, r = NULL;
    if (!s) s = WinHttpOpen(L"ProjectKida-updater", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (s) { if (api) WinHttpSetTimeouts(s, 5000, 5000, 5000, 8000); else WinHttpSetTimeouts(s, 10000, 10000, 15000, 60000); c = WinHttpConnect(s, host, u.nPort, 0); }
    if (c) r = WinHttpOpenRequest(c, L"GET", pathq, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (r && WinHttpSendRequest(r, api ? L"Accept: application/vnd.github+json\r\n" : WINHTTP_NO_ADDITIONAL_HEADERS, api ? (DWORD)-1L : 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, NULL)) {
        DWORD cl = sizeof code; WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &cl, WINHTTP_NO_HEADER_INDEX);
        if (code == 200 && buf) {
            size_t cap = 1 << 16, n = 0; char *b = malloc(cap + 1); DWORD got; ok = b != NULL;
            while (ok && WinHttpReadData(r, b + n, (DWORD)(cap - n), &got) && got) { n += got;
                if (n == cap) { char *g = cap < (4u << 20) ? realloc(b, cap * 2 + 1) : NULL; if (!g) ok = 0; else { b = g; cap *= 2; } } }
            if (ok) { b[n] = 0; *buf = b; if (len) *len = n; } else free(b);
        } else if (code == 200) {
            HANDLE f = CreateFileW(out, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (f != INVALID_HANDLE_VALUE) { static char chunk[1 << 16]; DWORD got, wrote; ok = 1;
                while (WinHttpReadData(r, chunk, sizeof chunk, &got)) { if (!got) break; if (!WriteFile(f, chunk, got, &wrote, NULL) || wrote != got) { ok = 0; break; } }
                CloseHandle(f); if (!ok) DeleteFileW(out); }
        }
    }
    if (!ok) upd_log("http: %s -> %s (status %lu, error %lu)", api ? "GitHub API" : "download", code ? "refused" : "no answer", (unsigned long)code, (unsigned long)GetLastError());
    if (r) WinHttpCloseHandle(r); if (c) WinHttpCloseHandle(c); if (s) WinHttpCloseHandle(s); return ok;
}
/* Latest release: 1 newer than this launcher, 0 not newer, -1 the check failed. */
static int upd_check(char *ver, size_t vcap, char *url, size_t ucap, char *digest, size_t dcap) {
    char *json = NULL; size_t n = 0; ver[0] = url[0] = digest[0] = 0;
    if (!upd_http("https://api.github.com/repos/" UPD_REPO "/releases/latest", 1, NULL, &json, &n)) { upd_log("check: GitHub could not be reached (offline or rate-limited)"); return -1; }
    const char *end = json + n, *at = NULL, *p = strstr(json, "\"assets\""), *e; int found = 0;
    if (!upd_json_str(json, end, "tag_name", ver, vcap, NULL)) { free(json); upd_log("check: the answer has no tag_name"); return -1; }
    while (p && (e = upd_json_str(p, end, "browser_download_url", url, ucap, &at))) {
        size_t k = strlen(url);
        if (k > 4 && !_stricmp(url + k - 4, ".zip")) { char d[100];
            if (upd_json_str(p, at, "digest", d, sizeof d, NULL) && !strncmp(d, "sha256:", 7) && strlen(d + 7) == 64 && dcap > 64) strcpy(digest, d + 7);
            found = 1; break; }
        p = e;
    }
    free(json);
    if (ver[0] == 'v' || ver[0] == 'V') memmove(ver, ver + 1, strlen(ver));
    if (!found) { url[0] = 0; upd_log("check: latest is %s, but it has no .zip asset", ver); return -1; }
    if (strncmp(url, "https://github.com/" UPD_REPO "/releases/download/", strlen("https://github.com/" UPD_REPO "/releases/download/"))) {
        upd_log("check: the asset URL is not this project's release download: %s", url); return -1; }
    int newer = upd_compare(ver, upd_current()) > 0;
    upd_log("check: current %s, latest %s, %s; zip %s; sha256 %s", upd_current(), ver, newer ? "NEWER" : "not newer", url, digest[0] ? digest : "(none listed)");
    return newer;
}
/* AT_VERSION of a staged release, read from its source\launcher.c. */
static int upd_staged_version(const wchar_t *root, char *out, size_t cap) {
    wchar_t p[32768]; join(p, root, L"source\\launcher.c"); char *t = upd_read(p, 1 << 20, NULL), *q; int ok = 0;
    if (t && (q = strstr(t, "#define AT_VERSION \""))) { q += 20; size_t n = 0; while (q[n] && q[n] != '"') n++; if (q[n] == '"' && n && n < cap) { memcpy(out, q, n); out[n] = 0; ok = 1; } }
    free(t); return ok;
}
/* Unpacks a release zip to <store>\update\staging and finds its root (the folder holding
 * ProjectKida.exe, also when the zip wraps everything in one folder). */
static int upd_unpack(const wchar_t *zip, wchar_t *root) {
    wchar_t stage[32768], p[32768]; join(stage, store, L"update\\staging"); if (upd_isdir(stage)) remove_tree(stage); ensure(stage);
    char why[300]; if (!zip_extract(zip, stage, NULL, why, sizeof why)) { upd_log("unpack: %s", why); return 0; }
    wcscpy(root, stage); join(p, root, L"ProjectKida.exe");
    if (!exists(p)) { WIN32_FIND_DATAW d; wchar_t pat[32768]; join(pat, stage, L"*"); HANDLE h = FindFirstFileW(pat, &d); int dirs = 0;
        if (h != INVALID_HANDLE_VALUE) { do if ((d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && wcscmp(d.cFileName, L".") && wcscmp(d.cFileName, L"..")) { dirs++; join(root, stage, d.cFileName); } while (FindNextFileW(h, &d)); FindClose(h); }
        if (dirs != 1) wcscpy(root, stage); join(p, root, L"ProjectKida.exe"); }
    char mz[2] = {0}; FILE *f = _wfopen(p, L"rb"); if (f) { fread(mz, 1, 2, f); fclose(f); }
    wchar_t a[32768], b[32768]; join(a, root, L"tools\\setup_game.py"); join(b, root, L"tools\\install_game.py");
    if (mz[0] != 'M' || mz[1] != 'Z' || !exists(a) || !exists(b)) { upd_log("unpack: the zip is not a Project Kida release (no ProjectKida.exe or tools)"); return 0; }
    return 1;
}
static int upd_copy_tree(const wchar_t *src, const wchar_t *dst) {
    if (!CreateDirectoryW(dst, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    WIN32_FIND_DATAW d; wchar_t pat[32768], s[32768], t[32768]; join(pat, src, L"*"); HANDLE h = FindFirstFileW(pat, &d); int ok = 1;
    if (h == INVALID_HANDLE_VALUE) return 1;
    do { if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")) continue; join(s, src, d.cFileName); join(t, dst, d.cFileName);
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? upd_copy_tree(s, t) : CopyFileW(s, t, FALSE))) ok = 0; } while (ok && FindNextFileW(h, &d));
    FindClose(h); return ok;
}
/* Same volume: a rename. The store may be on another drive than the app: then a copy. */
static int upd_move(const wchar_t *src, const wchar_t *dst) {
    if (MoveFileExW(src, dst, MOVEFILE_COPY_ALLOWED)) return 1;
    return upd_isdir(src) && upd_copy_tree(src, dst);
}
static int upd_is_dev(const wchar_t *app) { wchar_t p[32768], q[32768]; join(p, app, L".git"); join(q, app, L".kida-dev"); return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES || exists(q); }
/* Start of every run: delete *.old.exe left by an update, put back anything an interrupted
 * update set aside. Returns how many old exes could not be deleted yet (still running). */
static int upd_cleanup(const wchar_t *app) {
    wchar_t pat[32768], p[32768], a[32768]; int left = 0; WIN32_FIND_DATAW d; join(pat, app, L"*.old.exe"); HANDLE h = FindFirstFileW(pat, &d);
    if (h != INVALID_HANDLE_VALUE) { do { join(p, app, d.cFileName); SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL);
        if (DeleteFileW(p)) upd_log("cleanup: deleted %ls", d.cFileName); else left++; } while (FindNextFileW(h, &d)); FindClose(h); }
    for (int i = 0; i < UPD_NITEMS; i++) { join(a, app, upd_items[i]); swprintf(p, 32768, L"%ls.update-old", a);
        if (GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES) continue;
        if (GetFileAttributesW(a) == INVALID_FILE_ATTRIBUTES) { MoveFileW(p, a); upd_log("cleanup: restored %ls from an interrupted update", upd_items[i]); }
        else { upd_remove(p); upd_log("cleanup: removed %ls.update-old", upd_items[i]); } }
    return left;
}
/* Swaps a staged release into app. All or nothing: on any failure everything is put back. */
static int upd_apply(const wchar_t *root, const wchar_t *app) {
    wchar_t s[32768], a[32768], b[32768], exe[32768], oldexe[32768]; int moved[UPD_NITEMS] = {0}, tried[UPD_NITEMS] = {0}, exe_moved = 0, exe_tried = 0, i;
    if (upd_is_dev(app)) { upd_log("apply: %ls is a development folder (.git/.kida-dev); not replacing it", app); return 0; }
    join(a, app, L".update-probe"); HANDLE h = CreateFileW(a, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (h == INVALID_HANDLE_VALUE) { upd_log("apply: the app folder is not writable"); return 0; } CloseHandle(h);
    for (i = 0; i < UPD_NITEMS; i++) {          /* 1: set the old files aside (renames in the app folder) */
        join(s, root, upd_items[i]); join(a, app, upd_items[i]); swprintf(b, 32768, L"%ls.update-old", a);
        if (GetFileAttributesW(s) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(a) == INVALID_FILE_ATTRIBUTES) continue;
        upd_remove(b); if (!MoveFileW(a, b)) { upd_log("apply: %ls is in use (error %lu)", upd_items[i], (unsigned long)GetLastError()); goto undo; } moved[i] = 1;
    }
    join(exe, app, L"ProjectKida.exe"); join(oldexe, app, L"ProjectKida.old.exe");
    if (exists(oldexe)) { SetFileAttributesW(oldexe, FILE_ATTRIBUTE_NORMAL); if (!DeleteFileW(oldexe)) swprintf(oldexe, 32768, L"%ls\\ProjectKida.%lu.old.exe", app, (unsigned long)GetTickCount()); }
    if (exists(exe)) { if (!MoveFileW(exe, oldexe)) { upd_log("apply: the launcher could not be renamed (error %lu)", (unsigned long)GetLastError()); goto undo; } exe_moved = 1; }
    for (i = 0; i < UPD_NITEMS; i++) {          /* 2: put the new ones in */
        join(s, root, upd_items[i]); join(a, app, upd_items[i]); if (GetFileAttributesW(s) == INVALID_FILE_ATTRIBUTES) continue;
        tried[i] = 1; if (!upd_move(s, a)) { upd_log("apply: %ls could not be put in place (error %lu)", upd_items[i], (unsigned long)GetLastError()); goto undo; }
    }
    join(s, root, L"ProjectKida.exe"); exe_tried = 1;
    if (!upd_move(s, exe)) { upd_log("apply: the new launcher could not be put in place (error %lu)", (unsigned long)GetLastError()); goto undo; }
    for (i = 0; i < UPD_NITEMS; i++) if (moved[i]) { join(a, app, upd_items[i]); swprintf(b, 32768, L"%ls.update-old", a); upd_remove(b); }   /* 3: done */
    upd_log("apply: replaced the launcher and its files in %ls", app);
    return 1;
undo:
    for (i = 0; i < UPD_NITEMS; i++) { join(a, app, upd_items[i]); swprintf(b, 32768, L"%ls.update-old", a);
        if (tried[i] || moved[i]) upd_remove(a); if (moved[i]) MoveFileW(b, a); }
    if (exe_tried) DeleteFileW(exe);
    if (exe_moved) MoveFileW(oldexe, exe);
    upd_log("apply: undone; the current install is unchanged");
    return 0;
}
/* Appends one argument, quoted the way CommandLineToArgvW reads it back. */
static void upd_arg(wchar_t *cmd, size_t cap, const wchar_t *arg) {
    size_t n = wcslen(cmd); if (n + 4 + 2 * wcslen(arg) >= cap) return; wchar_t *o = cmd + n; *o++ = L' ';
    if (*arg && !wcspbrk(arg, L" \t\"")) { wcscpy(o, arg); return; }
    *o++ = L'"';
    for (const wchar_t *p = arg;; p++) { size_t bs = 0; while (*p == L'\\') { bs++; p++; }
        if (!*p) { while (bs--) { *o++ = L'\\'; *o++ = L'\\'; } break; }
        if (*p == L'"') { for (size_t k = 0; k < bs * 2 + 1; k++) *o++ = L'\\'; } else while (bs--) *o++ = L'\\';
        *o++ = *p; }
    *o++ = L'"'; *o = 0;
}
static void upd_command(wchar_t *cmd, size_t cap, const wchar_t *app, const char *from) {
    swprintf(cmd, cap, L"\"%ls\\ProjectKida.exe\"", app);
    for (int i = 1; i < upd_argc; i++) {
        if (!wcscmp(upd_argv[i], L"--updated-from")) { i++; continue; }
        if (!wcscmp(upd_argv[i], L"--play") && upd_installed_at_start) continue;   /* the game was already started once */
        upd_arg(cmd, cap, upd_argv[i]);
    }
    wchar_t w[32]; MultiByteToWideChar(CP_UTF8, 0, from, -1, w, 32); upd_arg(cmd, cap, L"--updated-from"); upd_arg(cmd, cap, w);
}
static unsigned __stdcall upd_worker(void *arg) {
    (void)arg; char ver[32], url[1024], digest[80], staged[32];
    int newer = upd_check(ver, sizeof ver, url, sizeof url, digest, sizeof digest);
    if (newer == 1 && upd_dev) { upd_log("update: this is a development folder; not downloading"); newer = 0; }
    if (newer != 1) { InterlockedExchange(&upd_state, 4); return 0; }
    strcpy(upd_version, ver); InterlockedExchange(&upd_state, 2);
    wchar_t dir[32768], zip[32768]; join(dir, store, L"update"); ensure(dir); join(zip, dir, L"release.zip");
    char hex[65]; unsigned long long bytes = 0; int ok = upd_http(url, 0, zip, NULL, NULL);
    if (ok && digest[0] && !(file_sha256(zip, hex, &bytes) && !_stricmp(hex, digest))) { upd_log("update: the download failed its SHA-256 check"); ok = 0; }
    if (ok) ok = upd_unpack(zip, upd_root);
    if (ok && upd_staged_version(upd_root, staged, sizeof staged) && upd_compare(staged, upd_current()) <= 0) { upd_log("update: the release's launcher says %s, not newer; skipped", staged); ok = 0; }
    if (!ok) { remove_tree(dir); InterlockedExchange(&upd_state, 4); return 0; }
    upd_log("update: v%s downloaded and unpacked; applying when the launcher is idle", ver);
    InterlockedExchange(&upd_state, 3); return 0;
}
static int upd_needs_rebuild(void) {
    wchar_t p[32768]; char have[64] = "", want[64] = ""; size_t n = 0; char *t;
    join(p, store, L"local-build.json"); if ((t = upd_read(p, 1 << 16, &n))) { upd_json_str(t, t + n, "build_id", have, sizeof have, NULL); free(t); }
    join(p, appdir, L"tools\\install_game.py");
    if ((t = upd_read(p, 1 << 20, NULL))) { for (char *q = strstr(t, "BUILD_ID"); q; q = strstr(q + 1, "BUILD_ID")) {
            if (q != t && q[-1] != '\n') continue; char *v = q + 8; while (*v == ' ') v++; if (*v++ != '=') continue; while (*v == ' ') v++;
            char quote = *v++; if (quote != '\'' && quote != '"') continue; size_t k = 0; while (v[k] && v[k] != quote && v[k] != '\n') k++;
            if (v[k] == quote && k < sizeof want) { memcpy(want, v, k); want[k] = 0; } break; }
        free(t); }
    if (!have[0] || !want[0] || !strcmp(have, want)) return 0;
    upd_log("rebuild: the installed game is build %s, this version needs %s", have, want); return 1;
}
static void upd_rebuild(void) {
    upd_rebuild_pending = 0; start_setup(1); if (busy != 2) return;
    setup_status("Rebuilding your game for v" AT_VERSION ": this version changes the game.");
    notice(L"Rebuilding your game for v" AT_VERSION L": this version changes the game. This takes a few minutes.");
}
/* Startup hook (before the window): cleanup, and the headless test switches. -1: carry on. */
static int upd_cli(int argc, wchar_t **argv) {
    const wchar_t *from = NULL; wchar_t app[32768]; int check = 0, stage = 0; wcscpy(app, appdir);
    for (int i = 1; i < argc; i++) {
        if (!wcscmp(argv[i], L"--check-update")) check = 1; else if (!wcscmp(argv[i], L"--stage")) stage = 1;
        if (i + 1 >= argc) continue;
        if (!wcscmp(argv[i], L"--log")) GetFullPathNameW(argv[i + 1], 32768, upd_log_path, NULL);
        else if (!wcscmp(argv[i], L"--apply-update-from")) from = argv[i + 1];
        else if (!wcscmp(argv[i], L"--app-dir")) { GetFullPathNameW(argv[i + 1], 32768, app, NULL); size_t k = wcslen(app); while (k > 3 && app[k - 1] == L'\\') app[--k] = 0; }
    }
    wchar_t dir[32768]; join(dir, store, L"update");
    if (from) {
        wchar_t zip[32768], cmd[65536]; char staged[32]; GetFullPathNameW(from, 32768, zip, NULL);
        upd_log("apply-update-from %ls into %ls (current version %s)", zip, app, upd_current());
        upd_cleanup(app); if (upd_isdir(dir)) remove_tree(dir);
        if (!upd_unpack(zip, upd_root)) { remove_tree(dir); upd_log("result: FAILED (unpack)"); return 1; }
        if (!upd_staged_version(upd_root, staged, sizeof staged)) { remove_tree(dir); upd_log("result: FAILED (no AT_VERSION in source\\launcher.c)"); return 1; }
        if (upd_compare(staged, upd_current()) <= 0) { remove_tree(dir); upd_log("result: NOT NEWER (zip %s, current %s); nothing changed", staged, upd_current()); return 3; }
        int ok = upd_apply(upd_root, app); remove_tree(dir);
        if (ok) { upd_argc = argc; upd_argv = argv; upd_command(cmd, 65536, app, upd_current()); upd_log("result: APPLIED v%s; a launcher would now restart as: %ls", staged, cmd); }
        else upd_log("result: FAILED (apply)");
        return ok ? 0 : 1;
    }
    if (check) {
        char ver[32], url[1024], digest[80]; int newer = upd_check(ver, sizeof ver, url, sizeof url, digest, sizeof digest);
        if (newer >= 0) upd_log("latest: %s %s", ver, url);
        if (newer >= 0 && stage) {
            wchar_t zip[32768]; char hex[65] = "", staged[32] = "?"; unsigned long long bytes = 0; ensure(dir); join(zip, dir, L"release.zip");
            int ok = upd_http(url, 0, zip, NULL, NULL) && file_sha256(zip, hex, &bytes);
            upd_log("stage: download %s, %llu bytes, sha256 %s (%s)", ok ? "ok" : "FAILED", bytes, hex, !digest[0] ? "no digest listed" : !_stricmp(hex, digest) ? "matches" : "MISMATCH");
            if (ok && digest[0] && _stricmp(hex, digest)) ok = 0;
            if (ok) { ok = upd_unpack(zip, upd_root); if (ok) upd_staged_version(upd_root, staged, sizeof staged); upd_log("stage: unpack %s; its launcher is v%s", ok ? "ok" : "FAILED", staged); }
            remove_tree(dir); if (!ok) return 1;
        }
        return newer < 0 ? 1 : newer ? 2 : 0;
    }
    upd_old_left = upd_cleanup(appdir);
    return -1;
}
/* Startup hook (window shown): the rebuild check and the background update check. */
static void upd_begin(int argc, wchar_t **argv) {
    upd_argc = argc; upd_argv = argv; upd_installed_at_start = installed; upd_start_tick = GetTickCount(); upd_dev = upd_is_dev(appdir);
    wchar_t v[16], dir[32768]; int on = 1, updated = 0; GetPrivateProfileStringW(L"options", L"auto_update", L"", v, 16, ini);
    if (!v[0]) WritePrivateProfileStringW(L"options", L"auto_update", L"1", ini); else on = _wtoi(v) != 0;
    for (int i = 1; i < argc; i++) { if (!wcscmp(argv[i], L"--no-update")) on = 0; if (!wcscmp(argv[i], L"--updated-from")) updated = 1; }
    join(dir, store, L"update"); if (upd_isdir(dir)) remove_tree(dir);
    if (updated) { on = 0; notice(L"Updated to v" AT_VERSION L"."); }   /* never update twice in a row */
    if (!updated) upd_old_left = 0;
    upd_log("launcher v%s: auto update %s%s", AT_VERSION, on ? "on" : "off", upd_dev ? " (development folder: check only)" : "");
    if (installed && upd_needs_rebuild()) { if (on) upd_rebuild_pending = 1; else upd_rebuild(); }
    if (on) { upd_state = 1; uintptr_t t = _beginthreadex(NULL, 0, upd_worker, NULL, 0, NULL); if (t) CloseHandle((HANDLE)t); else upd_state = 4; }
}
/* Starts the new launcher off the UI thread: antivirus can hold a fresh exe's first start for many seconds. */
static wchar_t upd_cmd[65536]; static volatile LONG upd_launched;   /* 1 started, 2 failed */
static unsigned __stdcall upd_relaunch(void *arg) {
    (void)arg; STARTUPINFOW si = {0}; PROCESS_INFORMATION pi = {0}; si.cb = sizeof si;
    BOOL ok = CreateProcessW(NULL, upd_cmd, NULL, NULL, FALSE, 0, NULL, appdir, &si, &pi);
    if (ok) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); upd_log("update: restarted as %ls", upd_cmd); }
    else upd_log("update: installed, but the new launcher could not start (error %lu)", (unsigned long)GetLastError());
    InterlockedExchange(&upd_launched, ok ? 1 : 2); return 0;
}
/* Timer hook (every 500 ms). */
static void upd_poll(void) {
    if (upd_old_left && upd_old_left < 40) { upd_old_left++; if (!upd_cleanup(appdir)) upd_old_left = 0; }   /* the old launcher is still closing */
    LONG st = upd_state; wchar_t m[96], w[32]; MultiByteToWideChar(CP_UTF8, 0, upd_version, -1, w, 32);
    if (upd_rebuild_pending && !busy && !game_process && (st == 0 || st == 4 || ((st == 1 || st == 2) && GetTickCount() - upd_start_tick > 20000))) upd_rebuild();
    if (st == 2 && !upd_shown && !busy) { swprintf(m, 96, L"Updating to v%ls…", w); notice(m); upd_shown = 1; }
    if (st == 6) {   /* restarting */
        if (upd_launched == 1) DestroyWindow(mainwindow);
        else if (upd_launched == 2) { swprintf(m, 96, L"Updated to v%ls. Restart the launcher to use it.", w); notice(m); upd_state = 4; }
        return;
    }
    if (st != 3 || busy || game_process || !IsWindowEnabled(mainwindow)) return;
    upd_state = 5;
    swprintf(m, 96, L"Updating to v%ls…", w); notice(m); UpdateWindow(mainwindow);
    int ok = upd_apply(upd_root, appdir); wchar_t dir[32768]; join(dir, store, L"update"); remove_tree(dir);
    if (!ok) { status_text[0] = 0; InvalidateRect(mainwindow, NULL, FALSE); upd_state = 4; return; }   /* a pending rebuild starts on the next tick */
    upd_command(upd_cmd, 65536, appdir, AT_VERSION); upd_state = 6;
    uintptr_t t = _beginthreadex(NULL, 0, upd_relaunch, NULL, 0, NULL); if (t) CloseHandle((HANDLE)t); else upd_relaunch(NULL);
}


static LRESULT CALLBACK wndproc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_SIZE: resize_buffers(LOWORD(lp), HIWORD(lp)); InvalidateRect(w, NULL, FALSE); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(w, &ps); render(); BitBlt(dc, 0, 0, W_, H_, memdc, 0, 0, SRCCOPY); EndPaint(w, &ps); return 0; }
    case WM_KEYDOWN: key((int)wp); return 0;
    case WM_TIMER: if (wp == 1) pad_poll(); else if (wp == 3) { if (!IsIconic(w)) InvalidateRect(w, NULL, FALSE); } else { poll_work(); upd_poll(); } return 0;
    case WM_MOUSEMOVE: { int y = (short)HIWORD(lp), x = (short)LOWORD(lp); for (int i = 0; i < nrows; i++) if (x >= row_x0 && x < row_x1 && y >= row_y[i] && y < row_y[i] + row_h && sel != i && page != P_SETUP) { sel = i; InvalidateRect(w, NULL, FALSE); } return 0; }
    case WM_LBUTTONUP: case WM_RBUTTONUP: {
        int y = (short)HIWORD(lp), x = (short)LOWORD(lp);
        if (m == WM_RBUTTONUP) { back(); InvalidateRect(w, NULL, FALSE); return 0; }
        int *v; const wchar_t *const *names; int count; POINT pt = {x, y};
        if (chip_row == sel && value_row(&v, &names, &count))   /* a choice chip on the card */
            for (int i = 0; i < chip_n; i++) if (PtInRect(&chip_rc[i], pt)) { for (int k = 0; k < count && *v != i; k++) change(1); status_text[0] = 0; InvalidateRect(w, NULL, FALSE); return 0; }
        for (int i = 0; i < nrows; i++) if (x >= row_x0 && x < row_x1 && y >= row_y[i] && y < row_y[i] + row_h) {
            unsigned before = notice_serial; sel = i; Row r[16]; rows(r); if (r[i].value && !folder_row(i)) change(1); else activate(); if (notice_serial == before) status_text[0] = 0; InvalidateRect(w, NULL, FALSE); }
        return 0; }
    case WM_MOUSEWHEEL: key(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? VK_UP : VK_DOWN); return 0;
    case WM_ACTIVATE: if (LOWORD(wp) != WA_INACTIVE && !game_process && !busy) { load_settings(); ach_load(); InvalidateRect(w, NULL, FALSE); } return 0;
    case WM_GETMINMAXINFO: { MINMAXINFO *mm = (MINMAXINFO *)lp; mm->ptMinTrackSize.x = 760; mm->ptMinTrackSize.y = 500; return 0; }
    case WM_CLOSE: if (busy == 3 && MessageBoxW(w, L"Your game is still being moved. Close anyway? It stays in its old folder.", APP_TITLE, MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
        if (busy == 2 && MessageBoxW(w, L"Your game is still being built. Close anyway? The build continues next time.", APP_TITLE, MB_YESNO | MB_ICONQUESTION) != IDYES) return 0; DestroyWindow(w); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

/* Report a problem: a ZIP (report_zip.h) with a picture of the launcher, the recent logs and the
 * settings, written to the game folder's reports\ and copied to the Desktop. */
static void report_problem(void) {
    wchar_t bmp[32768], out[32768]; join(bmp, store, L"report-launcher.bmp");
    render(); Image im = {(unsigned)W_, (unsigned)H_, px}; int have_pic = px && save_bmp(bmp, &im);
    char context[1024];
    snprintf(context, sizeof context, "Launcher %s\r\nInstalled: %d  Disc present: %d  CD audio track: %d  Last game exit was an error: %d\r\n"
             "Options: resolution=%d aspect=%d window=%d filter=%d aa=%d draw_distance=%d detail=%d buttons=%d vsync=%d fast_loading=%d keyboard=%d precise_3d=%d intro_skip=%d mouse=%d invert_camera_x=%d invert_camera_y=%d invert_aim_y=%d achievement_popups=%d\r\n",
             AT_VERSION, installed, disc_present, has_audio, game_crashed, opt_res, opt_aspect, opt_window, opt_filter, opt_aa, opt_dist, opt_detail,
             opt_buttons, opt_vsync, opt_fast_loading, opt_keys, opt_pgxp, opt_intro, opt_mouse, opt_inv_camx, opt_inv_camy, opt_inv_aimy, opt_ach_popups);
    if (!rr_report_write(store, "launcher", have_pic ? bmp : NULL, "", context, out, 32768)) { DeleteFileW(bmp); notice(L"The report could not be written. Is the drive full?"); return; }
    DeleteFileW(bmp);
    wchar_t desk[MAX_PATH], copy[32768]; const wchar_t *shown = out;
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desk))) {
        join(copy, desk, PathFindFileNameW(out)); if (CopyFileW(out, copy, FALSE)) shown = copy; }
    wchar_t args[33000]; swprintf(args, 33000, L"/select,\"%ls\"", shown); ShellExecuteW(NULL, L"open", L"explorer.exe", args, NULL, SW_SHOWNORMAL);
    wchar_t m[600]; swprintf(m, 600, L"Report saved: %ls. Attach it to your bug report.", PathFindFileNameW(shown)); notice(m);
}
static int render_preview(int pg, const wchar_t *out) {
    page = pg; sel = _wtoi(_wgetenv(L"AT_PREVIEW_SEL") ? _wgetenv(L"AT_PREVIEW_SEL") : L"0"); installed = pg != P_IMPORT; has_audio = 1; still = 1;
    const wchar_t *sz = _wgetenv(L"AT_PREVIEW_SIZE"); int pw = 1000, ph = 640; if (sz) swscanf(sz, L"%dx%d", &pw, &ph);
    load_logo(); resize_buffers(pw, ph);
    if (_wgetenv(L"AT_PREVIEW_NOTE")) notice(_wgetenv(L"AT_PREVIEW_NOTE"));
    ach_load(); if (_wgetenv(L"AT_PREVIEW_TOP")) ach_top = _wtoi(_wgetenv(L"AT_PREVIEW_TOP"));
    if (pg == P_SETUP) { busy = 2; build_percent = 42; notice(L"Building your native game: 42% - keep this window open"); }
    render(); Image im = {(unsigned)W_, (unsigned)H_, px}; return save_bmp(out, &im) ? 0 : 1;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show) {
    (void)prev; (void)cmdline;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    GetModuleFileNameW(NULL, appdir, 32768); PathRemoveFileSpecW(appdir);
    int argc; wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    wchar_t local[MAX_PATH]; SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, local); join(default_store, local, L"ProjectKida");
    wcscpy(store, default_store);
    { wchar_t chosen_dir[32768]; if (read_folder_choice(chosen_dir)) { wcscpy(store, chosen_dir); store_missing = !is_dir(store); } }   /* Install folder / Game folder */
    for (int i = 1; i < argc - 1; i++) if (!wcscmp(argv[i], L"--data-root")) { wcscpy(store, argv[i + 1]); store_missing = 0; }
    if (!store_missing) ensure(store);
    join(ini, store, L"launcher.ini"); load_settings(); refresh_install_state();
    { int r = upd_cli(argc, argv); if (r >= 0) return r; }   /* automatic updates: cleanup, headless test switches */
    for (int i = 1; i < argc - 2; i++) if (!wcscmp(argv[i], L"--render-preview")) return render_preview(_wtoi(argv[i + 1]), argv[i + 2]);
    /* --test-import <file>: the disc check and copy without a window; result in <game folder>\test-import.txt (tests). */
    for (int i = 1; i < argc - 1; i++) if (!wcscmp(argv[i], L"--test-import")) {
        Source s; memset(&s, 0, sizeof s); unsigned r = 2; error_text[0] = 0;
        if (resolve_source(argv[i + 1], &s) && validate_disc(s.data)) { chosen = s; r = copy_worker(NULL); }
        wchar_t p[32768]; join(p, store, L"test-import.txt"); FILE *f = _wfopen(p, L"wb");
        if (f) { fprintf(f, "result=%u audio=%d data_len=%llu audio_off=%llu audio_len=%llu error=%s\n", r, s.audio[0] != 0, s.data_len, s.audio_off, s.audio_len, error_text); fclose(f); }
        return (int)r;
    }
    load_logo(); page = installed ? P_MAIN : P_IMPORT;
    if (store_missing) { wchar_t m[600]; swprintf(m, 600, L"Your game folder %ls can't be found. Connect its drive and restart, or choose Install folder.", store); notice(m); }
    if (!installed && disc_present) { page = P_INSTALL; notice(L"Your disc is installed but the native game isn't built yet: choose Rebuild game."); }
    HMODULE xi = LoadLibraryW(L"xinput1_4.dll"); if (!xi) xi = LoadLibraryW(L"xinput9_1_0.dll");
    if (xi) xinput_get = (DWORD (WINAPI *)(DWORD, XS *))(void *)GetProcAddress(xi, "XInputGetState");
    WNDCLASSW wc = {0}; wc.lpfnWndProc = wndproc; wc.hInstance = inst; wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.lpszClassName = L"ProjectKidaLauncher";
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1)); RegisterClassW(&wc);
    UINT dpi = GetDpiForSystem(); int w = MulDiv(1000, dpi, 96), h = MulDiv(640, dpi, 96);
    RECT rc = {0, 0, w, h}; AdjustWindowRectExForDpi(&rc, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
    mainwindow = CreateWindowW(wc.lpszClassName, APP_TITLE, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top, NULL, NULL, inst, NULL);
    BOOL dark = TRUE; DwmSetWindowAttribute(mainwindow, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    COLORREF cap = RGB(10, 50, 70); DwmSetWindowAttribute(mainwindow, 35 /* DWMWA_CAPTION_COLOR */, &cap, sizeof cap);
    ShowWindow(mainwindow, show); SetTimer(mainwindow, 1, 30, NULL); SetTimer(mainwindow, 2, 500, NULL); SetTimer(mainwindow, 3, 15, NULL);
    upd_begin(argc, argv);   /* rebuild after an update, background update check */
    /* --import <file>: import that disc image straight away (tests). */
    for (int i = 1; i < argc - 1; i++) if (!wcscmp(argv[i], L"--import")) import_disc(argv[i + 1]);
    /* --play: start the game straight away (tests, desktop shortcuts). */
    for (int i = 1; i < argc; i++) if (!wcscmp(argv[i], L"--play") && installed) play();
    /* --setup: run first-time setup for a folder that already holds the disc image (tests). */
    for (int i = 1; i < argc; i++) if (!wcscmp(argv[i], L"--setup") && disc_present && !installed) start_setup(0);
    MSG msg; while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return 0;
}
