/* Project Kida (Atlantis Recomp): the game window's shape. LGPL-2.1-or-later. Original author code. */
#include <SDL3/SDL.h>

static SDL_Window *at_game_window() {
    int n = 0; SDL_Window **list = SDL_GetWindows(&n);
    SDL_Window *w = (list && n > 0) ? list[0] : nullptr;
    SDL_free(list);
    return w;
}

/* Widescreen reshapes the window (1280 wide, height from the aspect) while it is a plain window. */
extern "C" void at_window_fit_aspect(int n, int d) {
    SDL_Window *w = at_game_window(); if (!w || n <= 0 || d <= 0) return;
    if (SDL_GetWindowFlags(w) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED)) return;
    SDL_SetWindowSize(w, 1280, 1280 * d / n);
}

/* ---- Mouse for the menus (at_pcmenu.c), as Shaolin Recomp ------------------------------------
 * An SDL event watch (runs where SDL pumps events) gathers the pointer, clicks and wheel; the pad
 * hook reads them once a frame. The pointer shows when the mouse moves and hides again on a key or
 * controller press in fullscreen, so it never sits over the game while playing with a pad. */
#include <atomic>
static std::atomic<int> m_x{-1}, m_y{-1}, m_moved{0}, m_left{0}, m_right{0}, m_wheel{0}, m_watch{0};
static bool mouse_watch(void *, SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_MOUSE_MOTION:
        m_x = (int)e->motion.x; m_y = (int)e->motion.y; m_moved = 1;
        if (!SDL_CursorVisible()) SDL_ShowCursor();
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        m_x = (int)e->button.x; m_y = (int)e->button.y;
        if (e->button.button == SDL_BUTTON_LEFT) m_left++;
        else if (e->button.button == SDL_BUTTON_RIGHT) m_right++;
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        m_wheel += e->wheel.y > 0 ? 1 : e->wheel.y < 0 ? -1 : 0;
        break;
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
        SDL_Window *w = at_game_window();
        if (w && (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN) && SDL_CursorVisible()) SDL_HideCursor();
        break;
    }
    default: break;
    }
    return true;
}
/* Pointer in the window's 4:3 picture as 0..1 fractions (the menus are drawn 4:3, centred), the
 * clicks and wheel steps since the last call. Returns 0 when the pointer is outside it. */
extern "C" int at_mouse_poll(double *fx, double *fy, int *moved, int *left, int *right, int *wheel) {
    if (!m_watch.exchange(1)) SDL_AddEventWatch(mouse_watch, nullptr);
    *moved = m_moved.exchange(0); *left = m_left.exchange(0); *right = m_right.exchange(0); *wheel = m_wheel.exchange(0);
    SDL_Window *w = at_game_window(); int ww = 0, wh = 0;
    if (!w || m_x < 0) return 0;
    SDL_GetWindowSize(w, &ww, &wh);
    if (ww <= 0 || wh <= 0) return 0;
    const double pw = ww * 3 > wh * 4 ? wh * 4.0 / 3.0 : ww, ph = ww * 3 > wh * 4 ? wh : ww * 3.0 / 4.0;
    *fx = (m_x - (ww - pw) / 2) / pw; *fy = (m_y - (wh - ph) / 2) / ph;
    return *fx >= 0 && *fx < 1 && *fy >= 0 && *fy < 1;
}
