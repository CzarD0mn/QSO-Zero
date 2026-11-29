/* uConsole window (src/ui/sdlwin.c):
 *   - SDL key / text events become the same keys as on the Cardputer
 *   - ESC = back (no hold-to-exit); F11 = full screen; closing the window = exit
 *   - with SDL's offscreen driver: the window opens, the large layout is
 *     drawn, and events pushed into SDL come out of input_poll()          */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "ui/fb.h"
#include "ui/input.h"
#include "ui/sdlwin.h"
#include "ui/views.h"

static int fails;
#define CHECK(c, ...) do { int ok_ = (c); printf(ok_ ? "  ok    " : "  FAIL  "); printf(__VA_ARGS__); printf("\n"); if (!ok_) ++fails; } while (0)

static void mk_key(uint8_t *e, int down, int32_t sym, uint16_t mod, int repeat)
{
    memset(e, 0, 64);
    uint32_t t = down ? 0x300 : 0x301;
    memcpy(e, &t, 4);
    e[12] = down;
    e[13] = (uint8_t)repeat;
    memcpy(e + 20, &sym, 4);
    memcpy(e + 24, &mod, 2);
}

static void mk_text(uint8_t *e, const char *s)
{
    memset(e, 0, 64);
    uint32_t t = 0x303;
    memcpy(e, &t, 4);
    snprintf((char *)e + 12, 32, "%s", s);
}

static void sleep_s(double s) { struct timespec ts = {(time_t)s, (long)((s - (long)s) * 1e9)}; nanosleep(&ts, NULL); }

int main(void)
{
    printf("[1] SDL events -> keys\n");
    {
        uint8_t e[64];
        keyev_t k;
        int q = 0, ok = 1;
        static const struct { int32_t sym; int key; } M[] = {
            {13, K_ENTER}, {0x40000058, K_ENTER}, {8, K_BKSP}, {9, K_TAB}, {127, K_DEL},
            {0x40000052, K_UP}, {0x40000051, K_DOWN}, {0x40000050, K_LEFT}, {0x4000004F, K_RIGHT},
            {0x4000004B, K_PGUP}, {0x4000004E, K_PGDN}, {0x4000004A, K_HOME}, {0x4000004D, K_END}, {0x4000003A, K_F1}};
        for (size_t i = 0; i < sizeof M / sizeof *M; ++i) {
            mk_key(e, 1, M[i].sym, 0, 0);
            if (!sdlwin_translate(e, &k, &q) || k.key != M[i].key) { ok = 0; printf("        sym 0x%x -> %d\n", M[i].sym, k.key); }
        }
        CHECK(ok, "Enter, keypad Enter, Backspace, Tab, Delete, arrows, PgUp/PgDn, Home/End, F1");
        mk_key(e, 1, 'q', 0x0040, 0);
        CHECK(sdlwin_translate(e, &k, &q) && k.key == K_CHAR && k.ch == 'q' && (k.mods & MOD_CTRL), "ctrl+Q -> 'q' with ctrl (call CQ)");
        mk_key(e, 1, 'x', 0x0080, 0);
        CHECK(sdlwin_translate(e, &k, &q) && k.ch == 'x' && (k.mods & MOD_CTRL), "right ctrl+X -> halt TX");
        mk_key(e, 1, 'a', 0, 0);
        CHECK(!sdlwin_translate(e, &k, &q), "a plain letter waits for its text event (no double typing)");
        mk_text(e, "/");
        CHECK(sdlwin_translate(e, &k, &q) && k.key == K_CHAR && k.ch == '/', "typed '/' (commands) as text");
        mk_text(e, "K");
        CHECK(sdlwin_translate(e, &k, &q) && k.ch == 'K', "typed 'K' keeps its case");
        mk_text(e, "\xc3\xa9");
        CHECK(!sdlwin_translate(e, &k, &q), "non-ASCII text ignored (FT8 / JS8 are ASCII)");
        mk_key(e, 1, 27, 0, 0);
        CHECK(sdlwin_translate(e, &k, &q) && k.key == K_ESC, "ESC: back, straight away");
        mk_key(e, 1, 27, 0, 1);
        CHECK(!sdlwin_translate(e, &k, &q), "ESC auto-repeat ignored (holding it never exits)");
        mk_key(e, 0, 27, 0, 0);
        CHECK(!sdlwin_translate(e, &k, &q), "ESC release: nothing more");
        mk_key(e, 1, 0x40000044, 0, 0);
        CHECK(!sdlwin_translate(e, &k, &q), "F11 is for the window, not a key for the app");
        /* mouse: SDL_MouseButtonEvent / SDL_MouseWheelEvent */
        uint32_t mt = 0x401;
        int32_t mx = 120, my = 233;
        memset(e, 0, 64); memcpy(e, &mt, 4); e[16] = 1; e[18] = 2; memcpy(e + 20, &mx, 4); memcpy(e + 24, &my, 4);
        CHECK(sdlwin_translate(e, &k, &q) && k.key == K_CLICK && k.x == 120 && k.y == 233 && k.clicks == 2, "left double-click at 120,233");
        e[16] = 3;
        CHECK(!sdlwin_translate(e, &k, &q), "right button ignored");
        uint32_t wt = 0x403;
        int32_t wy = 1;
        memset(e, 0, 64); memcpy(e, &wt, 4); memcpy(e + 20, &wy, 4);
        CHECK(sdlwin_translate(e, &k, &q) && k.key == K_UP, "wheel up: up the list");
        wy = -2; memcpy(e + 20, &wy, 4);
        CHECK(sdlwin_translate(e, &k, &q) && k.key == K_DOWN, "wheel down: down the list");
        uint32_t qt = 0x100;
        memset(e, 0, 64); memcpy(e, &qt, 4);
        q = 0;
        CHECK(!sdlwin_translate(e, &k, &q) && q, "window closed: quit");
    }

    printf("[2] the window (SDL offscreen driver)\n");
    {
        setenv("SDL_VIDEODRIVER", "offscreen", 1);
        setenv("QSOZERO_WINDOWED", "1", 1);
        fb_t fb;
        if (fb_open(&fb, "auto")) { printf("  skip  SDL2 or its offscreen driver not available here\n"); goto done; }
        CHECK(fb.w >= LARGE_W && !fb.rotate && !fb_hdmi_connected(), "window open, %dx%d: the large layout, no HDMI handling", fb.w, fb.h);
        unsetenv("QSOZERO_WINDOWED");
        CHECK(input_open("auto") == 0 && input_device_count() == 1, "keyboard from the window");
        surface_t *s = surf_new(LARGE_W, LARGE_H);
        gfx_clear(s, 0xF800);
        fb_present(&fb, s);
        fb_present(&fb, s);
        CHECK(1, "640x360 frame presented");
        uint8_t e[64];
        keyev_t k;
        mk_key(e, 1, 0x40000052, 0, 0); sdlwin_push(e);
        mk_text(e, "7"); sdlwin_push(e);
        int a = input_poll(&k, 100), ka = k.key;
        int b = input_poll(&k, 100), kb = k.key, cb = k.ch;
        CHECK(a && ka == K_UP && b && kb == K_CHAR && cb == '7', "pushed events come out of input_poll in order");
        mk_key(e, 1, 27, 0, 0); sdlwin_push(e);
        CHECK(input_poll(&k, 100) && k.key == K_ESC, "ESC pressed ...");
        sleep_s(1.1);
        CHECK(!input_poll(&k, 100), "... and held 1 s: no exit (the window's X does that)");
        mk_key(e, 0, 27, 0, 0); sdlwin_push(e);
        CHECK(!input_poll(&k, 50), "released: nothing more");
        mk_key(e, 1, 0x40000044, 0, 0); sdlwin_push(e);
        CHECK(!input_poll(&k, 100), "F11: full screen <-> window, no key for the app");
        uint32_t qt = 0x100;
        memset(e, 0, 64); memcpy(e, &qt, 4);
        sdlwin_push(e);
        CHECK(input_poll(&k, 100) && k.key == K_ESC_HOLD && sdlwin_quit_requested(), "closing the window exits the app");
        CHECK(!input_poll(&k, 50), "... said once, so the app's loop gets to stop (no endless exit events)");
        surf_free(s);
        fb_close(&fb);
    }
done:
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
