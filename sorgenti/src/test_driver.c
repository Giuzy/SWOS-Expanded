/* Universal diagnostic test driver — see include/test_driver.h.
 * Nothing here runs unless SWOS_TEST_DRIVER is set. Keys are injected with
 * SDL_PushEvent, the same queue the real keyboard uses, so every menu and the
 * match loop receive ordinary SDL_KEYDOWN/SDL_KEYUP events. */
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "test_driver.h"
#include "platform_sdl.h"
#include "swos_io.h"

enum { TD_WAIT = 0, TD_KEY, TD_SHOT, TD_QUIT };
typedef struct TdStep {
    int type;
    unsigned delay_ms;
    char arg[64];
} TdStep;

#define TD_MAX_STEPS 512
#define TD_KEY_HOLD_MS 90

static int s_active = 0;
static TdStep s_steps[TD_MAX_STEPS];
static int s_nsteps = 0, s_step = 0;
static unsigned s_step_at = 0, s_release_at = 0;
static SDL_Scancode s_release_sc = SDL_SCANCODE_UNKNOWN;
static int s_log = 0;

static char *td_trim(char *s)
{
    char *e;
    while (*s && isspace((unsigned char)*s)) ++s;
    e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) --e;
    *e = 0;
    return s;
}

static int td_parse(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[256];
    unsigned pending_wait = 0;
    if (!f) {
        fprintf(stderr, "[test-driver] cannot open scenario %s\n", path);
        return 0;
    }
    while (fgets(line, sizeof line, f) && s_nsteps < TD_MAX_STEPS) {
        char *p = line, *hash = strchr(line, '#');
        TdStep *st;
        if (hash) *hash = 0;
        p = td_trim(p);
        if (!*p) continue;
        st = &s_steps[s_nsteps];
        memset(st, 0, sizeof *st);
        st->delay_ms = pending_wait;
        pending_wait = 0;
        if (!strncmp(p, "wait", 4) && isspace((unsigned char)p[4])) {
            pending_wait = (unsigned)strtoul(td_trim(p + 4), NULL, 10);
            continue;                       /* the delay belongs to the next real step */
        } else if (!strncmp(p, "key", 3) && isspace((unsigned char)p[3])) {
            st->type = TD_KEY;
            snprintf(st->arg, sizeof st->arg, "%s", td_trim(p + 3));
        } else if (!strncmp(p, "shot", 4) && isspace((unsigned char)p[4])) {
            st->type = TD_SHOT;
            snprintf(st->arg, sizeof st->arg, "%s", td_trim(p + 4));
        } else if (!strcmp(p, "quit")) {
            st->type = TD_QUIT;
        } else {
            fprintf(stderr, "[test-driver] unknown instruction: %s\n", p);
            continue;
        }
        ++s_nsteps;
    }
    fclose(f);
    /* a trailing "wait" delays nothing: drop it */
    (void)pending_wait;
    return s_nsteps > 0;
}

void TestDriver_Init(void)
{
    const char *scenario = getenv("SWOS_TEST_DRIVER");
    const char *save_dir;
    if (!scenario || !*scenario) return;
    save_dir = getenv("SWOS_TEST_SAVE_DIR");
    if (save_dir && *save_dir) swos_set_save_dir(save_dir);
    s_log = getenv("SWOS_TEST_TRACE") != NULL;
    if (!td_parse(scenario)) {
        fprintf(stderr, "[test-driver] scenario empty or unreadable: %s\n", scenario);
        return;
    }
    s_active = 1;
    fprintf(stderr, "[test-driver] active: %s (%d steps), save=%s shots=%s\n",
            scenario, s_nsteps, swos_save_dir(), getenv("SWOS_TEST_SHOT_DIR"));
}

int TestDriver_Active(void) { return s_active; }

static int td_ieq(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        ++a; ++b;
    }
    return *a == 0 && *b == 0;
}

static SDL_Scancode td_scancode(const char *name)
{
    SDL_Scancode sc = SDL_GetScancodeFromName(name);
    if (sc != SDL_SCANCODE_UNKNOWN) return sc;
    if (td_ieq(name, "enter") || td_ieq(name, "return")) return SDL_SCANCODE_RETURN;
    if (td_ieq(name, "esc")) return SDL_SCANCODE_ESCAPE;
    if (td_ieq(name, "space")) return SDL_SCANCODE_SPACE;
    if (td_ieq(name, "up")) return SDL_SCANCODE_UP;
    if (td_ieq(name, "down")) return SDL_SCANCODE_DOWN;
    if (td_ieq(name, "left")) return SDL_SCANCODE_LEFT;
    if (td_ieq(name, "right")) return SDL_SCANCODE_RIGHT;
    if (td_ieq(name, "tab")) return SDL_SCANCODE_TAB;
    return SDL_SCANCODE_UNKNOWN;
}

static void td_push_key(SDL_Scancode sc, int down)
{
    SDL_Event ev;
    SDL_Window *win = SDL_GetKeyboardFocus();
    memset(&ev, 0, sizeof ev);
    ev.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    ev.key.timestamp = SDL_GetTicks();
    ev.key.windowID = win ? SDL_GetWindowID(win) : 0;
    ev.key.state = down ? SDL_PRESSED : SDL_RELEASED;
    ev.key.repeat = 0;
    ev.key.keysym.scancode = sc;
    ev.key.keysym.sym = SDL_GetKeyFromScancode(sc);
    ev.key.keysym.mod = KMOD_NONE;
    if (SDL_PushEvent(&ev) < 0 && s_log)
        fprintf(stderr, "[test-driver] SDL_PushEvent failed: %s\n", SDL_GetError());
}

void TestDriver_Pump(void)
{
    unsigned now;
    if (!s_active) return;
    now = SDL_GetTicks();
    if (s_release_sc != SDL_SCANCODE_UNKNOWN && now >= s_release_at) {
        td_push_key(s_release_sc, 0);
        s_release_sc = SDL_SCANCODE_UNKNOWN;
    }
    if (s_step >= s_nsteps) { s_active = 0; return; }
    if (now - s_step_at < s_steps[s_step].delay_ms) return;
    {
        TdStep *st = &s_steps[s_step];
        s_step_at = now;
        switch (st->type) {
        case TD_KEY: {
            SDL_Scancode sc = td_scancode(st->arg);
            if (sc == SDL_SCANCODE_UNKNOWN) {
                fprintf(stderr, "[test-driver] unknown key '%s'\n", st->arg);
            } else {
                td_push_key(sc, 1);
                s_release_sc = sc;
                s_release_at = now + TD_KEY_HOLD_MS;
            }
            if (s_log) fprintf(stderr, "[test-driver] key %s (%d)\n", st->arg, (int)sc);
            break;
        }
        case TD_SHOT:
            if (s_log) fprintf(stderr, "[test-driver] shot %s\n", st->arg);
            Platform_TestScreenshot(st->arg);
            break;
        case TD_QUIT:
            if (s_log) fprintf(stderr, "[test-driver] quit\n");
            s_active = 0;
            Platform_RequestQuit();
            return;
        default:
            break;
        }
        ++s_step;
    }
}
