/* Project Kida: achievements reported to RecompLauncher. LGPL-2.1-or-later. Original author code, written
 * from the channel's documentation (github.com/elripalda/RecompAchievements, docs/SPEC.md, "The channel").
 *
 * RecompLauncher starts Project Kida with RL_SESSION = \\.\pipe\RecompLauncher-<session>; our launcher
 * hands it on to the game. Each side writes one JSON object per line. The game says hello, then sends the
 * achievements by their ids (at_achievements.h), which are the event names in achievements-list.json.
 *
 * A thread of its own does the talking: the game only adds a line to the queue, so a slow or closed launcher
 * never holds up a frame. Lines wait, in order, until they are sent; a lost pipe is looked for every 2 s. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <windows.h>
#include "at_recomplauncher.h"

#define PIPE_PREFIX "\\\\.\\pipe\\RecompLauncher-"
#define LINES 256
#define LINE_LEN 160

static char session[260], version[32];
static int on;
static CRITICAL_SECTION lock;
static HANDLE wake;
static char lines[LINES][LINE_LEN];
static unsigned head, count;               /* under lock */
static uint32_t frame;                     /* game thread */
static volatile LONG quiet;

static void put(const char *line) {
    EnterCriticalSection(&lock);
    if (count < LINES) snprintf(lines[(head + count++) % LINES], LINE_LEN, "%s", line);
    LeaveCriticalSection(&lock);
    SetEvent(wake);
}
static int send_text(HANDLE p, const char *s) {
    DWORD n = 0, len = (DWORD)strlen(s);
    return WriteFile(p, s, len, &n, NULL) && n == len;
}
/* What the launcher says: only "quiet" matters here (it also sends the list, which the game does not need).
 * Lines can be long; the start of each is enough to tell its kind. */
static int read_text(HANDLE p) {
    static char start[64]; static unsigned at;
    DWORD ready = 0;
    if (!PeekNamedPipe(p, NULL, 0, NULL, &ready, NULL)) { at = 0; return 0; }
    while (ready) {
        char b[4096]; DWORD n = 0;
        if (!ReadFile(p, b, ready < sizeof b ? ready : (DWORD)sizeof b, &n, NULL) || !n) { at = 0; return 0; }
        for (DWORD i = 0; i < n; i++) {
            if (b[i] == '\n') {
                start[at] = 0; at = 0;
                if (strstr(start, "\"quiet\"")) InterlockedExchange(&quiet, 1);
            } else if (b[i] != ' ' && at < sizeof start - 1) start[at++] = b[i];
        }
        ready -= n;
    }
    return 1;
}
static DWORD WINAPI talk(LPVOID unused) {
    (void)unused;
    HANDLE p = INVALID_HANDLE_VALUE;
    for (;;) {
        if (p == INVALID_HANDLE_VALUE) {
            /* The launcher may identify the game's user, not act as them. */
            p = CreateFileA(session, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
            if (p == INVALID_HANDLE_VALUE) { Sleep(GetLastError() == ERROR_PIPE_BUSY ? 100 : 2000); continue; }
            char hello[LINE_LEN];
            snprintf(hello, sizeof hello, "{\"t\":\"hello\",\"sdk\":1,\"console\":\"psx\",\"memory\":false,\"game\":\"project-kida\"%s%s%s}\n",
                     version[0] ? ",\"version\":\"" : "", version, version[0] ? "\"" : "");
            if (!send_text(p, hello)) { CloseHandle(p); p = INVALID_HANDLE_VALUE; Sleep(2000); continue; }
            fprintf(stdout, "atlantis: connected to RecompLauncher\n"); fflush(stdout);
        }
        int ok = read_text(p);
        while (ok) {
            char line[LINE_LEN]; int have;
            EnterCriticalSection(&lock); have = count > 0; if (have) memcpy(line, lines[head], LINE_LEN); LeaveCriticalSection(&lock);
            if (!have) break;
            ok = send_text(p, line);
            if (ok) { EnterCriticalSection(&lock); head = (head + 1) % LINES; count--; LeaveCriticalSection(&lock); }
        }
        if (!ok) {   /* gone: the line not sent goes again on the next connection */
            CloseHandle(p); p = INVALID_HANDLE_VALUE; InterlockedExchange(&quiet, 0);
            fprintf(stdout, "atlantis: RecompLauncher closed the connection\n"); fflush(stdout);
            Sleep(2000); continue;
        }
        WaitForSingleObject(wake, 250);
    }
}
void at_rl_start(void) {
    static int done;
    if (done) return;
    done = 1;
    const char *s = getenv("RL_SESSION"), *v = getenv("ATLANTIS_VERSION");
    if (!s || strncmp(s, PIPE_PREFIX, sizeof PIPE_PREFIX - 1) || strlen(s) >= sizeof session) return;
    strcpy(session, s);
    if (v && strlen(v) < sizeof version && strspn(v, "0123456789.") == strlen(v)) strcpy(version, v);
    InitializeCriticalSection(&lock);
    wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE t = wake ? CreateThread(NULL, 0, talk, NULL, 0, NULL) : NULL;
    if (t) { CloseHandle(t); on = 1; }
}
void at_rl_frame(void) { frame++; }
void at_rl_event(const char *id, int earlier) {
    if (!on) return;
    char l[LINE_LEN]; snprintf(l, sizeof l, "{\"t\":\"event\",\"name\":\"%s\",\"frame\":%u%s}\n", id, frame, earlier ? ",\"earlier\":true" : ""); put(l);
}
void at_rl_save_loaded(void) {
    if (!on) return;
    char l[LINE_LEN]; snprintf(l, sizeof l, "{\"t\":\"save_loaded\",\"frame\":%u}\n", frame); put(l);
}
void at_rl_casual(const char *reason) {
    if (!on) return;
    char l[LINE_LEN]; snprintf(l, sizeof l, "{\"t\":\"casual\",\"reason\":\"%s\"}\n", reason); put(l);
}
int at_rl_quiet(void) { return on && quiet; }
