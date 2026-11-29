/* QSO-Zero - uConsole display and keyboard: a full-screen SDL2 window.
 *
 * Built instead of fb.c + input.c with `make PLATFORM=uconsole`; it provides
 * the same fb_*() and input_*() functions, so the rest of the app is the same
 * code as on the Cardputer Zero. The desktop (Wayland or X11) draws the window,
 * rotates the panel and handles any external monitor, so there is no
 * framebuffer or HDMI handling here.
 *
 * libSDL2 is loaded at run time (dlopen), like libssl in net/uplink.c, so
 * building needs no SDL headers. It's an ordinary desktop window - title bar
 * with minimize, maximize and close, resizable, mouse cursor shown - that
 * opens maximized; F11 switches to full screen and back. The 640x360 large
 * layout is scaled to fit (2x on the uConsole's 1280x720 panel in full screen;
 * smoothly when the window isn't a whole multiple). Keys from SDL key / text
 * events become the same keyev_t the evdev reader produces: arrows, PgUp/PgDn,
 * Enter, Tab, Backspace, ctrl+letter, typed characters, and ESC = back.
 * Closing the window (the X) exits; there is no hold-ESC-to-exit here. */
#include "fb.h"
#include "input.h"
#include "sdlwin.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "core/log.h"
#include "views.h"

/* ------------------------------------------------------------------ */
/* the parts of the SDL2 ABI used here (SDL2 2.0.5 or newer)           */
/* ------------------------------------------------------------------ */

#define SDL_INIT_VIDEO 0x20u
#define SDL_WINDOWPOS_UNDEFINED 0x1FFF0000
#define SDL_WINDOW_FULLSCREEN_DESKTOP 0x1001u
#define SDL_WINDOW_SHOWN 0x4u
#define SDL_WINDOW_RESIZABLE 0x20u
#define SDL_WINDOW_MAXIMIZED 0x80u
#define SDL_PIXELFORMAT_RGB565 0x15151002u
#define SDL_TEXTUREACCESS_STREAMING 1

static struct {
    void *h;
    int (*Init)(uint32_t);
    void (*Quit)(void);
    const char *(*GetError)(void);
    int (*SetHint)(const char *, const char *);
    void *(*CreateWindow)(const char *, int, int, int, int, uint32_t);
    void (*DestroyWindow)(void *);
    void *(*CreateRenderer)(void *, int, uint32_t);
    void (*DestroyRenderer)(void *);
    int (*RenderSetLogicalSize)(void *, int, int);
    int (*RenderSetIntegerScale)(void *, int);
    void *(*CreateTexture)(void *, uint32_t, int, int, int);
    void (*DestroyTexture)(void *);
    int (*UpdateTexture)(void *, const void *, const void *, int);
    int (*SetRenderDrawColor)(void *, uint8_t, uint8_t, uint8_t, uint8_t);
    int (*RenderClear)(void *);
    int (*RenderCopy)(void *, void *, const void *, const void *);
    void (*RenderPresent)(void *);
    int (*WaitEventTimeout)(void *, int);
    int (*PollEvent)(void *);
    void (*StartTextInput)(void);
    int (*ShowCursor)(int);
    void (*GetWindowSize)(void *, int *, int *);
    int (*PushEvent)(void *);
    int (*SetWindowFullscreen)(void *, uint32_t);
    uint32_t (*GetWindowFlags)(void *);
    void (*SetWindowMinimumSize)(void *, int, int);
    int (*GetRendererOutputSize)(void *, int *, int *);
    int (*SetTextureScaleMode)(void *, int);       /* SDL 2.0.12+, optional */
} S;

static void *g_win, *g_ren, *g_tex;
static int g_tw, g_th;

static int sdl_load(void)
{
    if (S.h) return 0;
    const char *libs[] = {"libSDL2-2.0.so.0", "libSDL2-2.0.so", "libSDL2.so"};
    for (int i = 0; i < 3 && !S.h; ++i) S.h = dlopen(libs[i], RTLD_NOW);
    if (!S.h) { qlog("display", "SDL2 not found (sudo apt install libsdl2-2.0-0): %s", dlerror()); return -1; }
#define SYM(f) if (!(*(void **)&S.f = dlsym(S.h, "SDL_" #f))) { qlog("display", "SDL2 lacks SDL_%s", #f); return -1; }
    SYM(Init) SYM(Quit) SYM(GetError) SYM(SetHint) SYM(CreateWindow) SYM(DestroyWindow) SYM(CreateRenderer)
    SYM(DestroyRenderer) SYM(RenderSetLogicalSize) SYM(RenderSetIntegerScale) SYM(CreateTexture) SYM(DestroyTexture)
    SYM(UpdateTexture) SYM(SetRenderDrawColor) SYM(RenderClear) SYM(RenderCopy) SYM(RenderPresent)
    SYM(WaitEventTimeout) SYM(PollEvent) SYM(StartTextInput) SYM(ShowCursor) SYM(GetWindowSize) SYM(PushEvent)
    SYM(SetWindowFullscreen) SYM(GetWindowFlags) SYM(SetWindowMinimumSize) SYM(GetRendererOutputSize)
#undef SYM
    *(void **)&S.SetTextureScaleMode = dlsym(S.h, "SDL_SetTextureScaleMode");
    return 0;
}

/* ------------------------------------------------------------------ */
/* display: same functions as fb.c                                      */
/* ------------------------------------------------------------------ */

int fb_hdmi_connected(void) { return 0; }        /* the desktop handles external monitors */

int fb_open(fb_t *fb, const char *want)
{
    (void)want;
    memset(fb, 0, sizeof *fb);
    fb->fd = -1;
    if (sdl_load()) return -1;
    S.SetHint("SDL_RENDER_SCALE_QUALITY", "0");      /* crisp pixels when scaled */
    S.SetHint("SDL_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR", "0");
    if (S.Init(SDL_INIT_VIDEO)) { qlog("display", "SDL_Init: %s", S.GetError()); return -1; }
    /* a normal window with the desktop's title bar (minimize / maximize /
     * close), opened maximized; QSOZERO_FULLSCREEN=1 starts in full screen */
    uint32_t fl = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
    if (getenv("QSOZERO_FULLSCREEN")) fl |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    else if (!getenv("QSOZERO_WINDOWED")) fl |= SDL_WINDOW_MAXIMIZED;
    g_win = S.CreateWindow("QSO-Zero", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 2 * LARGE_W, 2 * LARGE_H, fl);
    if (!g_win) { qlog("display", "SDL window: %s", S.GetError()); S.Quit(); return -1; }
    g_ren = S.CreateRenderer(g_win, -1, 0);
    if (!g_ren) { qlog("display", "SDL renderer: %s", S.GetError()); S.DestroyWindow(g_win); S.Quit(); return -1; }
    S.RenderSetLogicalSize(g_ren, LARGE_W, LARGE_H);   /* letterboxed, any size */
    S.RenderSetIntegerScale(g_ren, 0);
    S.SetWindowMinimumSize(g_win, LARGE_W, LARGE_H);
    S.ShowCursor(1);                                    /* the mouse works the title bar */
    S.StartTextInput();
    int w = 0, h = 0;
    S.GetWindowSize(g_win, &w, &h);
    fb->w = w > 0 ? w : 2 * LARGE_W;
    fb->h = h > 0 ? h : 2 * LARGE_H;
    if (fb->w < LARGE_W) fb->w = LARGE_W;               /* always the large layout */
    fb->bpp = 16;
    fb->mem = (uint8_t *)g_win;                         /* non-NULL: open */
    snprintf(fb->path, sizeof fb->path, "SDL window");
    qlog("display", "SDL window %dx%d, layout %dx%d", w, h, LARGE_W, LARGE_H);
    return 0;
}

void fb_close(fb_t *fb)
{
    if (g_tex) S.DestroyTexture(g_tex);
    if (g_ren) S.DestroyRenderer(g_ren);
    if (g_win) S.DestroyWindow(g_win);
    if (g_win) S.Quit();
    g_tex = g_ren = g_win = NULL;
    fb->mem = NULL;
}

void fb_present(fb_t *fb, const surface_t *s)
{
    if (!fb->mem || !g_ren) return;
    if (!g_tex || g_tw != s->w || g_th != s->h) {
        if (g_tex) S.DestroyTexture(g_tex);
        g_tex = S.CreateTexture(g_ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, s->w, s->h);
        g_tw = s->w;
        g_th = s->h;
        if (!g_tex) { qlog("display", "SDL texture: %s", S.GetError()); return; }
        if (s->w != LARGE_W || s->h != LARGE_H) S.RenderSetLogicalSize(g_ren, s->w, s->h);
    }
    if (S.SetTextureScaleMode) {                         /* crisp at 2x, 3x ..., smooth in between */
        int ow = 0, oh = 0;
        S.GetRendererOutputSize(g_ren, &ow, &oh);
        int whole = ow > 0 && oh > 0 && ((ow * s->h <= oh * s->w) ? ow % s->w == 0 : oh % s->h == 0);
        S.SetTextureScaleMode(g_tex, whole ? 0 : 1);     /* 0 nearest, 1 linear */
    }
    S.UpdateTexture(g_tex, NULL, s->px, s->w * 2);
    S.SetRenderDrawColor(g_ren, 0, 0, 0, 255);
    S.RenderClear(g_ren);
    S.RenderCopy(g_ren, g_tex, NULL, NULL);
    S.RenderPresent(g_ren);
}

/* ------------------------------------------------------------------ */
/* keyboard: same functions as input.c                                  */
/* ------------------------------------------------------------------ */

/* SDL_Event offsets (SDL2 ABI) */
#define EV_QUIT 0x100u
#define EV_WINDOW 0x200u
#define EV_KEYDOWN 0x300u
#define EV_KEYUP 0x301u
#define EV_TEXT 0x303u
#define EV_MOUSEDOWN 0x401u
#define EV_WHEEL 0x403u
#define K_SDL(x) (0x40000000 | (x))

static int g_redraw, g_toggle_fs;

static int mods_of(uint16_t m)
{
    return ((m & 0x0003) ? MOD_SHIFT : 0) | ((m & 0x00C0) ? MOD_CTRL : 0) | ((m & 0x0300) ? MOD_ALT : 0);
}

int sdlwin_translate(const uint8_t *e, keyev_t *ev, int *quit)
{
    uint32_t type;
    memcpy(&type, e, 4);
    *ev = (keyev_t){0};
    if (type == EV_QUIT) { *quit = 1; return 0; }
    if (type == EV_WINDOW) { g_redraw = 1; return 0; }
    if (type == EV_TEXT) {                               /* typed characters, already in the keyboard's layout */
        const char *t = (const char *)e + 12;
        if ((unsigned char)t[0] < 0x20 || (unsigned char)t[0] > 0x7E || t[1]) return 0;   /* ASCII, one at a time */
        ev->key = K_CHAR;
        ev->ch = t[0];
        return 1;
    }
    if (type == EV_MOUSEDOWN) {                          /* already in layout coordinates (logical size) */
        int32_t x, y;
        memcpy(&x, e + 20, 4);
        memcpy(&y, e + 24, 4);
        if (e[16] != 1) return 0;                        /* left button only */
        *ev = (keyev_t){.key = K_CLICK, .x = x, .y = y, .clicks = e[18]};
        return 1;
    }
    if (type == EV_WHEEL) {                              /* scroll the decode list */
        int32_t wy;
        memcpy(&wy, e + 20, 4);
        if (!wy) return 0;
        ev->key = wy > 0 ? K_UP : K_DOWN;
        return 1;
    }
    if (type != EV_KEYDOWN && type != EV_KEYUP) return 0;
    int32_t sym;
    uint16_t mod;
    memcpy(&sym, e + 20, 4);
    memcpy(&mod, e + 24, 2);
    int repeat = e[13], mods = mods_of(mod);
    if (type == EV_KEYUP) return 0;
    if (sym == 27) {                                     /* ESC = back (the window's X exits) */
        if (repeat) return 0;
        *ev = (keyev_t){.key = K_ESC, .mods = mods};
        return 1;
    }
    if (sym == K_SDL(0x44)) { g_toggle_fs = 1; return 0; }   /* F11: full screen <-> window */
    ev->mods = mods;
    switch (sym) {
    case 13: case K_SDL(0x58): ev->key = K_ENTER; return 1;
    case 8: ev->key = K_BKSP; return 1;
    case 9: ev->key = K_TAB; return 1;
    case 127: ev->key = K_DEL; return 1;
    case K_SDL(0x52): ev->key = K_UP; return 1;
    case K_SDL(0x51): ev->key = K_DOWN; return 1;
    case K_SDL(0x50): ev->key = K_LEFT; return 1;
    case K_SDL(0x4F): ev->key = K_RIGHT; return 1;
    case K_SDL(0x4B): ev->key = K_PGUP; return 1;
    case K_SDL(0x4E): ev->key = K_PGDN; return 1;
    case K_SDL(0x4A): ev->key = K_HOME; return 1;
    case K_SDL(0x4D): ev->key = K_END; return 1;
    case K_SDL(0x3A): ev->key = K_F1; return 1;
    case K_SDL(0x3B): ev->key = K_F2; return 1;
    }
    /* ctrl+letter (ctrl+Q, ctrl+X, ...): no text event comes for these */
    if ((mods & MOD_CTRL) && sym >= 'a' && sym <= 'z') { ev->key = K_CHAR; ev->ch = sym; return 1; }
    return 0;                                            /* printable keys arrive as text events */
}

int input_open(const char *dev) { (void)dev; return g_win ? 0 : -1; }
void input_close(void) {}
int input_load_keymap(const char *path) { (void)path; return 0; }
int input_keymap_from_file(void) { return 0; }
int input_device_count(void) { return g_win ? 1 : 0; }
const char *input_device_name(int i) { (void)i; return "SDL window keyboard"; }
int input_device_builtin(int i) { (void)i; return 0; }
void input_set_builtin(int i, int on) { (void)i; (void)on; }

int sdlwin_take_redraw(void) { int r = g_redraw; g_redraw = 0; return r; }

static volatile int g_quit_req;
int sdlwin_quit_requested(void) { return g_quit_req; }

int input_poll(keyev_t *ev, int timeout_ms)
{
    if (!g_win) { struct timespec ts = {0, timeout_ms * 1000000L}; nanosleep(&ts, NULL); return 0; }
    uint8_t e[64];
    int got = S.WaitEventTimeout(e, timeout_ms);
    while (got) {
        int quit = 0;
        int r = sdlwin_translate(e, ev, &quit);
        if (g_toggle_fs) {                               /* F11 */
            g_toggle_fs = 0;
            int fs = (S.GetWindowFlags(g_win) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP;
            S.SetWindowFullscreen(g_win, fs ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
            qlog("display", "%s", fs ? "window (F11)" : "full screen (F11)");
            g_redraw = 1;
        }
        if (r) return 1;
        if (quit) {                                      /* window closed, or SIGTERM / SIGINT (SDL turns them into quit) */
            if (g_quit_req) return 0;                    /* already said: once is enough */
            g_quit_req = 1;
            qlog("exit", "window closed (or the desktop asked QSO-Zero to quit)");
            *ev = (keyev_t){.key = K_ESC_HOLD};
            return 1;
        }
        got = S.PollEvent(e);
    }
    return 0;
}

/* tests: queue a raw SDL event as if it came from the desktop */
int sdlwin_push(const uint8_t *e) { return g_win && S.PushEvent((void *)e) == 1 ? 0 : -1; }
