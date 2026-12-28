/*
 * platform_sdl.c -- SDL2 host implementation.
 *
 * Owns the SDL window, renderer, framebuffer texture, and the per-frame
 * 8bpp-chunky → ARGB8888 palette lookup.
 *
 * Bitplane-to-chunky conversion happens at load time (see
 * `LoadOverlayToFrontbuffer` in frontend.c and `blitDispatch` in
 * image_cmd.c) so the per-frame work here is just one palette lookup
 * per pixel into the streaming SDL texture.
 */

#include <stdint.h>
#include "project_identity.h"
#include "platform_sdl.h"
#include "swos_io.h"
#include "test_driver.h"
#include "crt_effects.h"   /* CRT mask / vignette / curved corners */
#include "display.h"
#include "game_types.h"
#include "dos_mode.h"        /* gDosGraphics */
#include "dos_gameplay.h"    /* DosGameplay_TargetFps — 70 (DOS) vs 50 (Amiga) */
#include "dos_graphics.h"    /* DosGfx_BuildPalette */
#include "build_info.h"      /* the commit, in the window title */
#include "world.h"
#include "world_cups.h"
#include "expanded_debug.h"
#include "expanded_ce_engine.h"
#include "expanded_universal_live.h"
#include "expanded_universal_car.h"
#include "save_format_json.h" /* F12 disk preflight and last real SAVE/LOAD */
#include "expanded_quick_match.h"
#include "expanded_world_live.h"
#include "expanded_midseason_join.h"
#include "expanded_new_career.h"
#include "expanded_world_map.h"
#include "expanded_title_overlay.h" /* independent PNG title and button sprites */
#include "expanded_title_layout.h"

#include <SDL.h>
#include <stdio.h>
#ifdef SWOS_WASM_BUILD
#include <emscripten.h>      /* emscripten_sleep — the ASYNCIFY yield point */
#include <emscripten/html5.h>   /* emscripten_date_now */
#include <errno.h>
#include <time.h>
#endif
#include <stdlib.h>
#include <string.h>
#include "expanded_loading_01071.h"

#ifdef SWOS_WASM_BUILD
/* SDL_GetTicks has to be monotonic in the browser too. SDL asks clock_gettime for
 * CLOCK_MONOTONIC_RAW (4); Emscripten's accepts only the WASI clocks 0-3 and answers
 * EINVAL, so SDL silently fell back to gettimeofday -- the WALL clock, which steps (NTP,
 * sleep and wake; under WSL2, all the time). One step back made the unsigned "since the
 * last progress" of a live match wrap, and its "nothing confirmed for 10 s" watchdog
 * ended a match that had just finished (a browser host against a browser on the Mac, at
 * frame 600 of 600). So the browser's clock_gettime serves the raw monotonic clock from
 * the same source as the monotonic one -- as WASI does every clock but realtime. A strong
 * definition, over musl's weak alias, so SDL's prebuilt port gets it too. */
int clock_gettime(clockid_t clk, struct timespec *ts)
{
    double ms;
    if (!ts) {
        errno = EFAULT;
        return -1;
    }
    if (clk == CLOCK_REALTIME)
        ms = emscripten_date_now();
    else if (clk >= 0)
        ms = emscripten_get_now();
    else {
        errno = EINVAL;
        return -1;
    }
    ts->tv_sec  = (time_t)(ms / 1000.0);
    ts->tv_nsec = (long)((ms - (double)ts->tv_sec * 1000.0) * 1000000.0);
    return 0;
}
#endif

/* Desktops that take a window's icon from the program: Linux (X11, Wayland) and the like.
 * The Windows builds get SWOS.ico from their resource (SWOS.rc) and the macOS app its
 * SWOS.icns, both at every size; the web and Switch builds have no window icon. */
#if !defined(_WIN32) && !defined(__CYGWIN__) && !defined(__APPLE__) && \
    !defined(SWOS_WASM_BUILD) && !defined(SWOS_SWITCH_BUILD)
#define SWOS_SET_WINDOW_ICON 1
#include "swos_window_icon.h"   /* generated from SWOS.svg by scripts/generate_icons.py */
#endif

/* The window title names the build and the platform it was built for; both come
 * from build_info.c, which is the only place either is decided. This file used
 * to detect the architecture itself for the title -- two detectors that could
 * drift apart, for one string. */

/* ---- Forward decls from audio_sdl.c / input_sdl.c ----------------- */
int  AudioSDL_Init(int mono);
void AudioSDL_Shutdown(void);
void AudioSDL_Tick(void);
void AudioSDL_PauseAndClear(void);

int  InputSDL_Init(void);
void InputSDL_Shutdown(void);
void InputSDL_HandleEvent(const SDL_Event *e);
void InputSDL_PostFrame(void);
void InputSDL_ClearKeyState(void);

/* ---- Game-side globals we read each frame --------------------------
 * The displayed image lives in `frontbufferBase` (or `Alt` after a
 * swap) as 8bpp chunky pixels — 1 byte per pixel = palette index, row
 * stride = SCREEN_WIDTH. `frontbufferBasePtr` is the live pointer to
 * the buffer the game last drew into. */
extern volatile uintptr_t _frontbufferBasePtr;
extern volatile uintptr_t _frontbufferBaseAltPtr;
extern volatile uint16_t _gTextInputActive;   /* input_text.c: a name is being typed */
extern uint8_t  _frontbufferBase[];
extern uint8_t  _frontbufferBaseAlt[];
extern uint8_t  _frontbufferMaskBuffer[];
extern uint16_t _cameraXMod320;
extern uint16_t _cameraYMod320;
extern uint16_t _useAltBaseFlag;
extern uint16_t _usePlaneOffsetFlag;

/* The copperlist holds the live palette in Amiga 0xRGB nibbles. We
 * snapshot it into a 256-entry RGBA palette each frame. */
extern uint8_t _copperListBuffer[];

/* _quitToDos lives in platform_amiga_stubs.c */
extern uint16_t _quitToDos;

/* The first approved loading frame is presented during Platform_Init.
 * Its implementation follows later in this source file. */
int Platform_ExpandedSplashSet(int percent);

/* ---- SDL state ----------------------------------------------------- */
static SDL_Window   *s_window;
static SDL_Renderer *s_renderer;
#ifndef SWOS_WASM_BUILD
/* Keep the native window hidden until its first complete frame is submitted. */
static int s_startup_window_shown;
/* A missing loading asset must not leave the hidden startup window stuck. */
static int s_startup_splash_unavailable;
#endif
/* Expanded startup: complete stadium background + independent progress UI.
 * The background remains intact if the bar coordinates change. */
static SDL_Texture *s_expandedSplashBg;
static SDL_Texture *s_expandedSplashTitle;
static SDL_Texture *s_expandedSplashCaption;
static int s_expandedSplashActive;
static int s_expandedSplashPct;
static Uint32 s_expandedSplashStartMs; /* temporary 5-second screenshot hold */

/* The approved Expanded menu artwork is 320x256, while the original Amiga
 * display is 336x272. In stretch/fullscreen mode present only the artwork's
 * true rectangle across the entire output; otherwise the 16px right/bottom
 * margin reveals the old map/crest background. This is PRESENTATION-ONLY:
 * menu hitboxes, framebuffer, save data and match camera are untouched. */
static volatile int s_menu_art_fullscreen;
static int s_stretch;
/* Always use the modern title when the original packed main menu is
 * active; the packed menu remains a callback store, not visible artwork. */
static int expanded_title_main_active(void)
{
    extern volatile uintptr_t _currentMenuPtr;
    extern uint8_t _swosMainMenu[];
    /* Always present the modern title; never fall back to the legacy packed menu artwork
     * whatever video resolution or missing SWOS.ini. */
    return _currentMenuPtr==(uintptr_t)_swosMainMenu;
}
/* The user has disabled in-game mouse controls globally.
 * Keep the ABI for title/new-career callers, but report no pointer event;
 * keyboard and controller still drive the original actions. */
int Platform_TitleMouseState(int *x,int *y,int *moved,int *click)
{
    if(x)*x=0;
    if(y)*y=0;
    if(moved)*moved=0;
    if(click)*click=0;
    return 0;
}
int Platform_NewCareerMouseState(int *x,int *y,int *moved,int *click)
{
    if(x)*x=0;
    if(y)*y=0;
    if(moved)*moved=0;
    if(click)*click=0;
    return 0;
}
void Platform_SetMenuArtFullscreen(int enabled)
{
    s_menu_art_fullscreen = enabled != 0;
}
/* No mouse hover may modify game menu selection or UI focus.
 * These entrypoints remain as harmless legacy ABI consumers. */
void Platform_SquadMouseTracking(int enabled)
{
    (void)enabled;
    SDL_EventState(SDL_MOUSEMOTION,SDL_DISABLE);
}
int Platform_SquadPointerMovedRow(void) { return -1; }
int Platform_BusinessPointerOverStaff(void) { return 0; }

/* A small RING of streaming textures. We upload into a DIFFERENT one each frame so
 * we never lock/refill the texture the GPU is still sampling from a recent frame.
 * That per-frame resource contention is what stalls SDL's D3D11 texture-upload
 * path (~45 ms/frame) when the frames are too cheap to hide it (arcade replays);
 * separating the CPU's upload target from the GPU's read target keeps the pipeline
 * flowing. Ring depth 4 stays a frame clear of D3D11's default 3-frame latency
 * queue. Harmless on OpenGL (which never stalled). */
#define PLATFORM_TEX_RING 4
/* The streaming texture is TALLER than the screen. Rows [0, _screen_height)
 * are the frame; the rows below are a scratch strip carrying the HUD overlay,
 * so the HUD ships to the GPU inside the SAME upload as the world and is then
 * drawn from the SAME texture. See present_frame_copy: one upload, two draws.
 * Worst case the HUD covers the whole screen (the result/scoreboard overlay),
 * hence a full second screen's worth. */
#define PLATFORM_TEX_H  (PLATFORM_SCREEN_H * 2)
static SDL_Texture  *s_textures[PLATFORM_TEX_RING];  /* RGBA8888 streaming, _screen_width x 272 */
static int           s_tex_idx;
/* Cached-RAM staging buffer: ALL per-pixel work (8bpp→RGBA, overlay blend) happens
 * here, then one SDL_UpdateTexture uploads it. Writing/reading SDL_LockTexture's
 * mapped memory directly is ~100× slower on D3D11 (write-combined/uncached), which
 * made the render 43 ms/frame; normal RAM makes it ~sub-ms. Sized _screen_width×272. */
static uint32_t     *s_frame_rgba;

/* ---- HUD layer ------------------------------------------------------------
 * Screen-pinned sprites (the clock, the controlled-player name, team names,
 * score digits, the scoreboard grid) are positioned as `Render_CameraX() + K`
 * so DrawSprites subtracts the camera and they land at a fixed spot. They must
 * NOT ride the sub-pixel scroll shift, or they wobble by up to a source pixel
 * every frame — a tester saw the clock and player name flickering as soon as
 * subpixel_scroll went in.
 *
 * They cannot be compensated at their draw site: sprite coordinates are
 * integers and the shift is a fraction. So they are diverted into their own
 * 8bpp layer (sprites.c routes any sprite with z >= HUD_LAYER_Z_MIN here by
 * pointing _frontbufferBasePtr at it) and presented UNSHIFTED on top of the
 * shifted world.
 *
 * Only the dirty rect is converted and uploaded. The HUD is a small corner
 * block; a full second 336x272 upload every frame is exactly the kind of cost
 * that made the D3D path crawl before the single-bulk-upload rework. */
static int           s_subpixel_scroll = 1;   /* [video] subpixel_scroll — see present_frame_copy */

Uint64 Platform_NowMs(void);           /* defined below; used by the freshness stamp */
static uint8_t      *s_hud_layer;      /* 8bpp, same geometry as the frontbuffer */
static int           s_hud_x0, s_hud_y0, s_hud_x1, s_hud_y1;  /* x1/y1 exclusive */
/* Where this frame's HUD ended up in the texture's scratch strip, and where it
 * belongs on screen. w == 0 means "nothing to draw". Set by compose_hud_strip. */
static int           s_hud_strip_w, s_hud_strip_h, s_hud_dst_x, s_hud_dst_y;
static Uint64        s_hud_stamp;      /* freshness — menus never draw the HUD */

/* NULL when the layer is inactive: with subpixel_scroll off there is no shift
 * to escape, so the HUD stays in the main framebuffer exactly as before. */
uint8_t *Platform_HudLayerBuffer(void)
{
    return s_subpixel_scroll ? s_hud_layer : NULL;
}

/* Called once per frame before the sprites are drawn. Clears only what was
 * dirtied last frame. */
void Platform_HudLayerReset(void)
{
    if (!s_hud_layer) return;
    if (s_hud_x1 > s_hud_x0 && s_hud_y1 > s_hud_y0) {
        for (int y = s_hud_y0; y < s_hud_y1; y++)
            SDL_memset(s_hud_layer + (size_t)y * _screen_width + s_hud_x0, 0,
                       (size_t)(s_hud_x1 - s_hud_x0));
    }
    s_hud_x0 = s_hud_y0 = 0x7FFF;
    s_hud_x1 = s_hud_y1 = 0;
}

/* Union a drawn sprite into the dirty rect — its EXACT box.
 *
 * DrawSpriteClipped and DrawSprite_entry2 both hand (d1,d2) straight to
 * blitChunkySprite, which uses them as the top-left corner, so no padding is
 * needed. This used to pad by the sprite's size on every side "in case" the
 * coordinates were a hotspot: nine times the area, which for the wide
 * scoreboard-grid sprites (168 px) ballooned the rect to nearly the whole
 * screen and turned the overlay's small sub-rect upload into a near-full-frame
 * one every frame. That is exactly the per-frame GPU cost this layer was
 * designed to avoid. One pixel of slack absorbs any off-by-one in the blit's
 * own clipping. */
void Platform_HudLayerMark(int x, int y, int w, int h)
{
    if (!s_hud_layer || w <= 0 || h <= 0) return;
    int x0 = x - 1, y0 = y - 1, x1 = x + w + 1, y1 = y + h + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > _screen_width) x1 = _screen_width;
    if (y1 > _screen_height) y1 = _screen_height;
    if (x0 < s_hud_x0) s_hud_x0 = x0;
    if (y0 < s_hud_y0) s_hud_y0 = y0;
    if (x1 > s_hud_x1) s_hud_x1 = x1;
    if (y1 > s_hud_y1) s_hud_y1 = y1;
    s_hud_stamp = Platform_NowMs();
}

/* The match is paused: the frame on screen is shown again and again and nothing draws, so
 * both 100 ms freshness rules below would take its HUD (the clock, the team names, the
 * score) and its sub-pixel scroll away a moment after P (report 0043). The pause loop
 * (pauseSpinWaitOneTick) calls this before each present to keep them, as drawn. Menus
 * never pause, so they still decay out there. */
void Platform_KeepFrameFresh(void)
{
    extern void Render_KeepScrollSubpixel(void);
    if (s_hud_stamp)
        s_hud_stamp = Platform_NowMs();
    Render_KeepScrollSubpixel();
}

/* Is there a HUD layer worth presenting this frame? Same 100 ms freshness rule
 * as the scroll residual: menus never draw these sprites, so they decay out
 * instead of leaving a stale clock floating over the frontend. */
static int hud_layer_pending(void)
{
    return s_hud_layer && s_subpixel_scroll && s_hud_stamp &&
           (Platform_NowMs() - s_hud_stamp) <= 100 &&
           s_hud_x1 > s_hud_x0 && s_hud_y1 > s_hud_y0;
}

/* ---- Two-pass scaling -----------------------------------------------------
 * A fullscreen scale is almost never a whole number: 1080/272 = 3.97, so a
 * plain nearest copy gives some source pixels 4 output pixels and their
 * neighbours 3. That unevenness is what a tester sees as wobbly text, shirt
 * numbers and clock digits, and it has been there since the first commit --
 * SDL_RenderSetLogicalSize's scaling policy has never changed.
 *
 * The error is one SOURCE pixel wide, so the fix is to make the source denser
 * before the fractional part of the scale happens:
 *
 *   pass 1  frame -> s_scale_target at a WHOLE number N, NEAREST.  Every source
 *           pixel becomes an exact NxN block, so this pass adds no error.
 *   pass 2  s_scale_target -> the screen, LINEAR.  The leftover fraction
 *           (e.g. 3.97/4 = 0.99) is resampled from an already N-times-dense
 *           image, so the residual is a fraction of a source pixel instead of
 *           a whole one.
 *
 * swos-2020 does the same thing (src/video/render.cpp: the streaming texture is
 * created at kVgaWidth * getFilterScalerSize(), and getScreenEnhancment() flips
 * SDL_HINT_RENDER_SCALE_QUALITY to "best") -- but it runs the pre-scale on the
 * CPU into a streaming texture, which multiplies the per-frame UPLOAD by N².
 * That is the regression 3b1c76f just removed, so ours is a render target: the
 * upload is untouched and pass 1 is one GPU blit.
 *
 * No bars, no cropped rows, and it costs nothing at a whole-number scale --
 * scale_pass_factor() returns 0 there and the old single copy runs unchanged,
 * which is every windowed scale. */
static int           s_scaling_smooth = 1;  /* [video] scaling = smooth | sharp */
static SDL_Texture  *s_scale_target;        /* NULL until a fractional scale needs it */
static int           s_scale_n;             /* the N s_scale_target was built at */
static int           s_scale_targets_ok = 1;/* cleared if the backend can't render to a texture */
static int           s_scale_logged;        /* log the chosen factor once, for triage */
static SDL_Color     s_palette[256];
static SDL_mutex    *s_render_mtx;       /* serializes Platform_RenderFrame calls */

static Uint64        s_perf_freq;
static Uint64        s_next_frame_perf;  /* high-res counter for 50 Hz pacing */
/* How many frames late the limiter will still catch up on, by running frames back to
 * back, before it drops the rest: one -- a burst of frames after a hitch only looks
 * worse. (A live match caught up on its whole prediction window, the host's CATCH UP
 * switch, fd911618; removed 2026-10-30: it caused netplay problems.) */
static const int     s_catchup_frames = 1;
static int           s_display_hz;       /* monitor refresh, 0 = unknown. See the pacing note in Platform_VBlank. */
static double        k_frame_secs = 1.0 / 50.0;  /* refreshed per frame from the
                                                  * active game style (DOS 70 / Amiga 50) */
/* `s_last_main_render_ms` is the SDL_GetTicks() value of the last
 * render driven by Platform_VBlank (main/game thread). The SDL timer
 * callback uses this to skip its own render when the main thread is
 * already presenting complete frames — if the timer renders while the
 * main thread is mid-draw (between DrawChunkyPitch and DrawSprites),
 * the partial frontbuffer gets presented and sprites flicker in/out
 * underneath the freshly-redrawn pitch. The timer is only the primary
 * renderer during loader/intro code that spins on currentGameTick
 * without calling WaitForVSync. */
static volatile Uint32 s_last_main_render_ms;

/* Screenshot triggers:
 *   - F11 / PrintScreen — set s_screenshot_request from
 *     pump_events_any_thread on KEYDOWN. F12 now toggles the temporary world
 *     debug text, and F9 captures final presented output including that text.
 *   - Env var SWOS_SCREENSHOT_INTERVAL=N — write every Nth rendered frame
 *     to swos_shotNNN.png, capped at 200 files. Useful when no hotkey
 *     reaches the app (in-match focus, screen recorder grabbing all
 *     function keys, headless test runs).
 * In all cases the request is processed inside Platform_RenderFrame while
 * the render mutex is held, so the captured ARGB buffer is consistent. */
static volatile int s_screenshot_request;
/* One F12 read-only OG dashboard; no obsolete F12+C / F10 subpages. */
static volatile int s_world_debug_visible;
static SDL_atomic_t s_debug_strength_visible={1},s_debug_strength_board;
static SDL_atomic_t s_debug_strength_xy[2],s_debug_strength_value[2];
enum { STRENGTH_ON_MENU, STRENGTH_DURING_MATCH, STRENGTH_WAITING_FOR_MENU };
static SDL_atomic_t s_strength_transition;

void Platform_SetStadiumIntroVisible(int visible)
{
    SDL_AtomicSet(&s_debug_strength_board, 0);
    SDL_AtomicSet(&s_strength_transition,
                  visible ? STRENGTH_DURING_MATCH : STRENGTH_WAITING_FOR_MENU);
}

void Platform_StrengthMenuFrameDrawn(void)
{
    /* Restoring a menu pointer does not replace the last pitch frame. */
    SDL_AtomicCAS(&s_strength_transition, STRENGTH_WAITING_FOR_MENU, STRENGTH_ON_MENU);
}
void Platform_DebugStrengthPublish(unsigned board,int x1,int y1,int v1,int x2,int y2,int v2)
{
    SDL_AtomicSet(&s_debug_strength_board,0);
    if (board < 1u || board > 4u || SDL_AtomicGet(&s_strength_transition)) return;
    const int x[2]={x1,x2},y[2]={y1,y2},v[2]={v1,v2};
    for(unsigned i=0;i<2u;++i){
        const int ok=x[i]>0 && x[i]<512 && y[i]>0 && y[i]<512;
        SDL_AtomicSet(&s_debug_strength_xy[i],ok?(x[i]|(y[i]<<9)):0);
        SDL_AtomicSet(&s_debug_strength_value[i],v[i]);
    }
    SDL_AtomicSet(&s_debug_strength_board,(int)board);
}
/* F12+9 timing page, F12+0 original OG health page. */
static volatile int s_world_perf_page;
/* Do not mix timing samples from the two careers when switching worlds
 * without restarting. The boot and SDL render samples use the world
 * active at the moment they are observed. */
static ExpandedPerfSample s_world_perf[2][EXP_PERF_COUNT];
static unsigned perf_world_index(void)
{
    return World_Current()==WORLD_9697?0u:1u;
}
void Expanded_Perf_Record(unsigned key,double elapsed_ms)
{
    if(key>=EXP_PERF_COUNT || elapsed_ms<0.0)return;
    ExpandedPerfSample *s=&s_world_perf[perf_world_index()][key];
    if(s->count!=UINT32_MAX)++s->count;
    s->last_ms=elapsed_ms;
    s->total_ms+=elapsed_ms;
    if(elapsed_ms>s->worst_ms)s->worst_ms=elapsed_ms;
}
void Expanded_Perf_Read(ExpandedPerfSample out[EXP_PERF_COUNT])
{
    if(out)memcpy(out,s_world_perf[perf_world_index()],
                  sizeof s_world_perf[0]);
}
/* Scoped universal CPU fixture. Only the original OG match sets this;
 * no listener input, GPU frame present or real-time pacing for CPU games. */
extern int ExpandedUniversal_NativeCpuSilent(void);

/* Debug-only fast real match: every original game frame runs normally at
 * four times the wall-clock rate. No result teleport or changed physics. */
static volatile int s_debug_match_fast;
static int s_debug_fast_frame;
static volatile int s_debug_quick_end_requested;
/* Events are read in SDL's pump; the actual OG ESC exit must run on the
 * game-loop thread, never from the event/timer callback. */
int Platform_DebugTakeQuickMatchEnd(void) {
    if(!s_debug_quick_end_requested) return 0;
    s_debug_quick_end_requested=0;
    return 1;
}
static int debug_match_factor(void) {
    extern volatile uint16_t _playGame, _playHighlightFlag;
    extern uint16_t _gameType;
    return (s_debug_match_fast && _playGame && !_playHighlightFlag &&
            _gameType==4) ? 4 : 1;
}
static volatile int s_debug_capture_request;

/* A screenshot at the next full render (the career autopilot's test
 * switch SWOS_GOLDEN_SHOT_COMP, career_autopilot.c). */
void Platform_RequestScreenshot(void)
{
    s_screenshot_request = 1;
}
static int          s_screenshot_index;
static int          s_screenshot_interval;   /* 0 = disabled, N>0 = every N frames */
static int          s_present_capture;       /* 0 = disabled, N>0 = every N frames (see capture_presented_frame) */
static int          s_present_capture_from;  /* ... starting at this presented frame */
static int          s_present_stats;         /* SWOS_PRESENT_STATS=1 — report the present path's own cost */
static Uint64       s_present_ticks;
static int          s_present_frames;
static int          s_screenshot_auto_count; /* number written by interval mode */

/* Arcade coin/service input (MAME keys 5/6/F2). Edge-counted in the event pump,
 * drained by Platform_ArcadeInput. Only consumed when _gArcadeMode is set. */
static volatile int s_arcade_coin1;
static volatile int s_arcade_coin2;
static volatile int s_arcade_service;
static volatile int s_arcade_start1;   /* P1 start button */
static volatile int s_arcade_start2;   /* P2 start button */

/* Resolved cabinet key bindings — set from opts at Platform_Init via
 * SDL_GetKeyFromName; defaults are the MAME layout (5/6 coin, 1/2 start, F2 svc). */
static SDL_Keycode s_arcade_key_p1_credit = SDLK_5;
static SDL_Keycode s_arcade_key_p2_credit = SDLK_6;
static SDL_Keycode s_arcade_key_p1_start  = SDLK_1;
static SDL_Keycode s_arcade_key_p2_start  = SDLK_2;
static SDL_Keycode s_arcade_key_service   = SDLK_F2;

static void arcade_resolve_key(SDL_Keycode *dst, const char *name)
{
    if (name && name[0]) {
        SDL_Keycode k = SDL_GetKeyFromName(name);
        if (k != SDLK_UNKNOWN) *dst = k;
    }
}

void Platform_ArcadeInput(int *coin1, int *coin2, int *service,
                          int *start1, int *start2)
{
    if (coin1)   { *coin1   = s_arcade_coin1;   s_arcade_coin1   = 0; }
    if (coin2)   { *coin2   = s_arcade_coin2;   s_arcade_coin2   = 0; }
    if (service) { *service = s_arcade_service; s_arcade_service = 0; }
    if (start1)  { *start1  = s_arcade_start1;  s_arcade_start1  = 0; }
    if (start2)  { *start2  = s_arcade_start2;  s_arcade_start2  = 0; }
}

/* DEBUG: F10 key for the arcade — returns 1 once per press (edge-triggered). Polled
 * from Arcade_MatchTick (in-match: jump to the name-entry flow) and from
 * Arcade_DrawAttractOverlay (attract: step the screen cycler). The keyboard state is
 * refreshed by the event pump in Platform_VBlank. SDL-only. */
int Platform_ArcadeDebugWin(void)
{
    static int prev = 0;
    const Uint8 *ks = SDL_GetKeyboardState(NULL);
    int now  = ks ? ks[SDL_SCANCODE_F10] : 0;
    int edge = now && !prev;
    prev = now;
    return edge;
}

/* Load an indexed (8bpp paletted) BMP — the arcade FLAGS, WINNERS and SVCFONT sheets.
 * Copies up to out_cap index bytes into out8 (row-packed at width *outW) and the
 * 256-entry palette as ARGB8888 into outPal. Returns 0 on success. SDL-only. */
int Platform_LoadIndexedBMP(const char *path, uint8_t *out8, int out_cap,
                            uint32_t *outPal, int *outW, int *outH)
{
    SDL_Surface *s = SDL_LoadBMP(path);
    if (!s) { fprintf(stderr, "[arcade] SDL_LoadBMP(%s): %s\n", path, SDL_GetError()); return 1; }

    int rc = 1;
    if (s->format->BytesPerPixel == 1 && s->format->palette &&
        s->w * s->h <= out_cap) {
        for (int y = 0; y < s->h; y++)
            memcpy(out8 + (size_t)y * s->w,
                   (const uint8_t *)s->pixels + (size_t)y * s->pitch, s->w);
        int n = s->format->palette->ncolors;
        for (int i = 0; i < 256; i++) {
            if (i < n) {
                SDL_Color c = s->format->palette->colors[i];
                outPal[i] = ((uint32_t)0xFFu << 24) | ((uint32_t)c.r << 16) |
                            ((uint32_t)c.g << 8) | (uint32_t)c.b;
            } else {
                outPal[i] = 0xFF000000u;
            }
        }
        if (outW) *outW = s->w;
        if (outH) *outH = s->h;
        rc = 0;
    } else {
        fprintf(stderr, "[arcade] %s not an indexed BMP that fits (bpp=%d %dx%d)\n",
                path, s->format->BytesPerPixel, s->w, s->h);
    }
    SDL_FreeSurface(s);
    return rc;
}

/* Headless smoke-test: dump every Nth converted frame to /tmp as a PPM. */
static int           s_dump_frames;
static int           s_frame_count;

/* Renderer mode chosen at Platform_Init. The SDL_AddTimer worker only
 * issues a fallback Platform_RenderFrame when the renderer is software —
 * hardware (D3D / GL / Metal) contexts are thread-bound. */
static int           s_renderer_is_hw;
static int           s_vsync_enabled;

/* Harness TURBO (env SWOS_HARNESS_TURBO, read once in Platform_Init): when
 * set, the inferior runs frames CPU-bound instead of paced to a 50 Hz wall
 * clock. The gdb test harness drives the game frame-by-frame via `continue`,
 * so per-frame real-time waits are pure overhead — and under WSL2/gdb the
 * timer thread starves, ballooning those waits from tens-of-ms to 10–120 s
 * per cont (driver then over-runs its timeout and false-reports "stuck").
 * Turbo removes every wall-clock wait (Platform_VBlank pacing, the
 * RunInt3HandlerThrottled throttle, the 20 ms timer interval) so a cont is
 * bound by CPU work, not by a clock the scheduler stretches. No effect on
 * normal play (default off). SDL-only file; nothing to back-port to Amiga. */
static int           s_harness_turbo;

/* Set once the rollback rig's match starts (Platform_QuiesceTimerThread): the timer
 * worker stops running the ISR, the audio tick and the fallback render, so every write
 * to game memory comes from the game loop, once per frame (docs/ROLLBACK.md). */
static volatile int  s_timer_quiesced;

/* ---- VBlank tick driver ------------------------------------------- *
 * The Amiga VBlank ISR (Int3TimerHandler) was responsible for bumping
 * `currentGameTick` once per frame. The game polls that counter in
 * busy-wait loops (delay_ticks, asset-retry loops, ...). Since we do
 * not run the ISR on SDL, those busy-waits would spin forever.
 *
 * We register an SDL_AddTimer callback that ticks the counter at 50 Hz,
 * matching the PAL VBlank rate SWOS was designed for. The timer runs
 * on SDL's own thread, so the busy-wait loops in the game code see
 * the value change. */
extern volatile uint16_t _currentGameTick;
extern void _Int3TimerHandler(void);   /* the real Amiga VBlank ISR body */

static void pump_quit_only(void);      /* defined below; used by tick_timer_cb */
/* Compact pixel-style match confirmation, over the frozen match frame. */
extern int InputSDL_ExitConfirmOpen(void);
extern int InputSDL_ExitConfirmChoice(void);
static void confirm_text(int x,int y,int scale,const char *str,SDL_Color ink) {
    /* Five-column uppercase bitmap glyphs: only characters used by this dialog. */
    static const struct {char c; unsigned char rows[7];} font[]={
      {'A',{14,17,17,31,17,17,17}}, {'B',{30,17,17,30,17,17,30}},
      {'C',{14,17,16,16,16,17,14}}, {'D',{30,17,17,17,17,17,30}},
      {'E',{31,16,16,30,16,16,31}}, {'I',{31,4,4,4,4,4,31}},
      {'K',{17,18,20,24,20,18,17}}, {'N',{17,25,21,21,19,17,17}},
      {'O',{14,17,17,17,17,17,14}}, {'T',{31,4,4,4,4,4,4}},
      {'U',{17,17,17,17,17,17,14}}, {'W',{17,17,17,21,21,21,10}},
      {'X',{17,17,10,4,10,17,17}}, {'Y',{17,17,10,4,4,4,4}},
      {'0',{14,17,19,21,25,17,14}}, {'1',{4,12,4,4,4,4,14}},
      {'2',{14,17,1,2,4,8,31}}, {'3',{30,1,1,14,1,1,30}},
      {'4',{2,6,10,18,31,2,2}}, {'5',{31,16,30,1,1,17,14}},
      {'6',{6,8,16,30,17,17,14}}, {'7',{31,1,2,4,8,8,8}},
      {'8',{14,17,17,14,17,17,14}}, {'9',{14,17,17,15,1,2,12}},
      {'F',{31,16,16,30,16,16,16}}, {'G',{14,17,16,23,17,17,15}},
      {'H',{17,17,17,31,17,17,17}}, {'J',{7,2,2,2,18,18,12}},
      {'L',{16,16,16,16,16,16,31}}, {'M',{17,27,21,21,17,17,17}},
      {'P',{30,17,17,30,16,16,16}}, {'Q',{14,17,17,17,21,18,13}},
      {'R',{30,17,17,30,20,18,17}}, {'S',{15,16,16,14,1,1,30}},
      {'V',{17,17,17,17,17,10,4}}, {'Z',{31,1,2,4,8,16,31}},
      {'-',{0,0,0,31,0,0,0}}, {'>',{16,8,4,2,4,8,16}}, {'%',{17,2,4,8,17,0,0}}, {'?',{14,17,1,2,4,0,4}}, {' ',{0,0,0,0,0,0,0}}};
    SDL_SetRenderDrawColor(s_renderer,ink.r,ink.g,ink.b,255);
    for(const char *p=str;*p;p++,x+=6*scale) {
        const unsigned char *bits=font[sizeof(font)/sizeof(font[0])-1].rows;
        for(unsigned k=0;k<sizeof(font)/sizeof(font[0]);k++) if(font[k].c==*p){bits=font[k].rows;break;}
        for(int r=0;r<7;r++)for(int c=0;c<5;c++)if(bits[r]&(1u<<(4-c))) {
            SDL_Rect pixel={x+c*scale,y+r*scale,scale,scale};
            SDL_RenderFillRect(s_renderer,&pixel);
        }
    }
}

/* Approved image panels are drawn in logical pixels over the live pitch.
 * Only the image panel is shipped, not the grass from the concept previews. */
static SDL_Texture *s_match_exit_art=NULL,*s_match_stats_art=NULL;
/* Source-only crop: exclude grass/brown margins around the approved EXIT panel.
 * The BMP itself remains unchanged. Cached once when that texture is loaded. */
static SDL_Rect s_match_exit_crop={0,0,0,0};
static void match_exit_find_panel(SDL_Surface *source) {
    SDL_Surface *rgba=SDL_ConvertSurfaceFormat(source,SDL_PIXELFORMAT_ARGB8888,0);
    s_match_exit_crop=(SDL_Rect){0,0,0,0};
    if(!rgba) return;
    int left=rgba->w,top=rgba->h,right=-1,bottom=-1;
    if(SDL_LockSurface(rgba)==0) {
        for(int y=0;y<rgba->h;y++) {
            const Uint32 *row=(const Uint32 *)((const Uint8 *)rgba->pixels+y*rgba->pitch);
            for(int x=0;x<rgba->w;x++) {
                Uint8 r,g,b;
                SDL_GetRGB(row[x],rgba->format,&r,&g,&b);
                /* Cyan/ice-blue outline of the panel, not its brown/green
                 * exterior. Find its actual bounds instead of hardcoding
                 * a percentage that depends on the source illustration. */
                if(r>=70 && g>=155 && b>=205 && b>=g && g>r+20) {
                    if(x<left)left=x;
                    if(x>right)right=x;
                    if(y<top)top=y;
                    if(y>bottom)bottom=y;
                }
            }
        }
        SDL_UnlockSurface(rgba);
    }
    if(right-left>rgba->w/3 && bottom-top>rgba->h/5) {
        /* Preserve a thin dark outer edge of the approved frame. */
        left=left>2?left-2:0;
        top=top>2?top-2:0;
        right=right+2<rgba->w?right+2:rgba->w-1;
        bottom=bottom+2<rgba->h?bottom+2:rgba->h-1;
        s_match_exit_crop=(SDL_Rect){left,top,right-left+1,bottom-top+1};
    }
    SDL_FreeSurface(rgba);
}
static SDL_Texture *match_ui_texture(SDL_Texture **slot,const char *path) {
    if(!*slot) {
        SDL_Surface *surface=SDL_LoadBMP(path);
        if(surface) {
            if(slot==&s_match_exit_art) match_exit_find_panel(surface);
            *slot=SDL_CreateTextureFromSurface(s_renderer,surface);
            SDL_FreeSurface(surface);
        } else fprintf(stderr,"[match-ui] missing %s: %s\n",path,SDL_GetError());
    }
    return *slot;
}
static void match_ui_number(int cx,int y,int n,int scale) {
    char buf[20];SDL_Color white={250,250,250,255};
    snprintf(buf,sizeof buf,"%d",n);
    int len=(int)strlen(buf);confirm_text(cx-len*3*scale,y,scale,buf,white);
}
static void match_ui_text(int cx,int y,const char *str,int scale,int maxChars) {
    char buf[64];size_t i;
    if(!str)return;
    for(i=0;i<(size_t)maxChars && i<sizeof(buf)-1 && str[i];i++) {
        char c=str[i];buf[i]=(c>='a'&&c<='z')?(char)(c-32):c;
    }
    buf[i]=0;
    SDL_Color white={250,250,250,255};
    confirm_text(cx-(int)i*3*scale,y,scale,buf,white);
}
/* Match stats names attach to the real SCORE glyph edges, never to a
 * fixed centre. Every letter advances 6 native pixels and paints 5.
 * edge = last painted name pixel (left team), or first (right team). */
static void match_ui_team_at_edge(int edge,int y,const char *str,
                                  int rightAligned,int maxChars) {
    char buf[16];int n=0;
    if(!str || maxChars<=0) return;
    while(n<maxChars && n<14 && str[n]) {
        char c=str[n];
        buf[n]=(c>='a'&&c<='z')?(char)(c-32):c;
        ++n;
    }
    if(!n) return;
    buf[n]=0;
    SDL_Color white={250,250,250,255};
    confirm_text(rightAligned?edge-(n*6-2):edge,y,1,buf,white);
}
extern uint16_t _showingUserStats;
extern uint16_t _statsTeam1Goals,_statsTeam2Goals;
extern TeamGeneralInfo _topTeamData,_bottomTeamData;
extern TeamGame _topTeamInGame,_bottomTeamInGame;
extern uint8_t _expandedCurrentForm,_expandedTeamMorale;
static void match_mood_face(int cx,int cy,int value) {
    SDL_Rect r={cx-4,cy-4,9,9};
    SDL_SetRenderDrawColor(s_renderer,value>=60?241:255,value>=40?210:110,44,255);
    SDL_RenderFillRect(s_renderer,&r);
    SDL_SetRenderDrawColor(s_renderer,14,28,64,255);
    SDL_Rect eye1={cx-2,cy-1,1,1},eye2={cx+2,cy-1,1,1};
    SDL_RenderFillRect(s_renderer,&eye1);SDL_RenderFillRect(s_renderer,&eye2);
    SDL_Rect mouth={cx-2,cy+2,5,1};
    SDL_RenderFillRect(s_renderer,&mouth);
    if(value<40){SDL_Rect frown={cx,cy+1,1,1};SDL_RenderFillRect(s_renderer,&frown);}
}
static void draw_approved_match_stats(void) {
    if(!_showingUserStats || InputSDL_ExitConfirmOpen()) return;
    SDL_Texture *tex=match_ui_texture(&s_match_stats_art,"data/expanded/match_stats_ui.bmp");
    if(!tex)return;
    const int w=240,h=174,x=(_screen_width-w)/2,y=(_screen_height-h)/2;
    SDL_Rect dest={x,y,w,h};SDL_RenderCopy(s_renderer,tex,NULL,&dest);
    TeamGeneralInfo *a=&_topTeamData,*b=&_bottomTeamData;
    if(a->inGameTeamPtr!=&_topTeamInGame){TeamGeneralInfo *tmp=a;a=b;b=tmp;}
    TeamStatisticsData *t=a->teamStatsPtr,*u=b->teamStatsPtr;
    if(!t||!u)return;
    /* Team box interior is y+30..44. The 7px native overlay font starts
     * at y+34 so names and scores share its exact vertical centre. */
    const int teamY=y+34;
    /* The centre scoreboard is authoritative: use its actual glyph
     * edges and leave exactly 10 native pixels to the name on each side.
     * Names align by their LAST/first painted pixels, not their centres.
     * The 12px panel margins are kept clear for unusually long names. */
    char leftScore[20],rightScore[20];
    snprintf(leftScore,sizeof leftScore,"%u",(unsigned)_statsTeam1Goals);
    snprintf(rightScore,sizeof rightScore,"%u",(unsigned)_statsTeam2Goals);
    const int scoreLeftEdge=x+111-(int)strlen(leftScore)*3;
    const int scoreRightEdge=x+129+(int)strlen(rightScore)*3-2;
    const int leftNameEnd=scoreLeftEdge-10;
    const int rightNameStart=scoreRightEdge+10;
    int leftMax=(leftNameEnd-(x+12)+2)/6;
    int rightMax=((x+228)-rightNameStart+2)/6;
    if(leftMax>14)leftMax=14;
    if(rightMax>14)rightMax=14;
    match_ui_team_at_edge(leftNameEnd,teamY,(const char*)_topTeamInGame.teamName,1,leftMax);
    match_ui_team_at_edge(rightNameStart,teamY,(const char*)_bottomTeamInGame.teamName,0,rightMax);
    match_ui_number(x+111,teamY,(int)_statsTeam1Goals,1);
    match_ui_text(x+120,teamY,"-",1,1);
    match_ui_number(x+129,teamY,(int)_statsTeam2Goals,1);
    static const char *labels[8]={
        "GOALS","POSSESSION","SHOTS","ON TARGET",
        "CORNERS","FOULS CONCEDED","YELLOW CARDS","RED CARDS"
    };
    int left[8]={_statsTeam1Goals,0,t->goalAttempts,t->onTarget,t->cornersWon,t->foulsConceded,t->bookings,t->sendingsOff};
    int right[8]={_statsTeam2Goals,0,u->goalAttempts,u->onTarget,u->cornersWon,u->foulsConceded,u->bookings,u->sendingsOff};
    unsigned sum=(unsigned)t->ballPossession+(unsigned)u->ballPossession;
    left[1]=sum?100u*(unsigned)t->ballPossession/sum:0;
    right[1]=sum?100-left[1]:0;
    for(int i=0;i<8;i++) {
        /* Approved BMP dividers at y+51,61,...,131: centre the 7px
         * labels and values between lines without changing columns. */
        int yy=y+53+i*10;
        match_ui_text(x+120,yy,labels[i],1,19);
        match_ui_number(x+31,yy,left[i],1);
        match_ui_number(x+209,yy,right[i],1);
        if(i==1) {
            match_ui_text(x+45,yy+1,"%",1,1);
            match_ui_text(x+223,yy+1,"%",1,1);
        }
    }
    /* Align FORM/MORALE numbers with the statistic columns above.
     * Managed team values are shared with VIEW SQUAD. The opponent values
     * are temporary display placeholders until opponent mood is simulated. */
    /* FORM interior y+138..150 and MORALE y+152..164: vertical centres
     * are y+144 and y+158, shared by labels, figures and 9px faces. */
    const int formY=y+141, moraleY=y+155;
    const unsigned opponentForm=58, opponentMorale=72;
    match_ui_text(x+120,formY,"FORM",1,8);
    match_ui_text(x+120,moraleY,"MORALE",1,8);
    match_ui_number(x+31,formY,(int)_expandedCurrentForm,1);
    match_ui_number(x+31,moraleY,(int)_expandedTeamMorale,1);
    match_mood_face(x+69,formY+3,_expandedCurrentForm);
    match_mood_face(x+69,moraleY+3,_expandedTeamMorale);
    match_ui_number(x+209,formY,(int)opponentForm,1);
    match_ui_number(x+209,moraleY,(int)opponentMorale,1);
    match_mood_face(x+171,formY+3,opponentForm);
    match_mood_face(x+171,moraleY+3,opponentMorale);
    /* Missing details vs quick result: names/types of cards, injuries and
     * substitutions from the 50 Hz capture (goals are already in the score). */
    {
        const ExpandedQuickMatchRecord *rec=ExpandedQuickCE_50HzCurrent();
        if(rec && rec->valid && rec->nevents) {
            unsigned idx[EXP_QM_MAX_EVENTS],n=0u,i;
            int used[2]={0,0};
            /* interleave both sides in chronological order, cap 2x5 lines */
            for(i=0u;i<rec->nevents && i<EXP_QM_MAX_EVENTS;++i)
                if(rec->ev[i].type!=EXP_QM_EV_GOAL)idx[n++]=i;
            for(i=1u;i<n;++i){unsigned v2=idx[i],j=i;
                while(j>0u && rec->ev[idx[j-1u]].minute>rec->ev[v2].minute){idx[j]=idx[j-1u];--j;}
                idx[j]=v2;}
            for(i=0u;i<n;++i) {
                const ExpQuickEvent *e=&rec->ev[idx[i]];
                int sd=e->side?1:0;
                if(used[sd]>=5)continue;
                char ln[48];
                switch(e->type) {
                case EXP_QM_EV_YELLOW: snprintf(ln,sizeof ln,"%u' %.13s (Y)",(unsigned)e->minute,e->name);break;
                case EXP_QM_EV_RED: snprintf(ln,sizeof ln,"%u' %.13s (R)",(unsigned)e->minute,e->name);break;
                case EXP_QM_EV_RED2: snprintf(ln,sizeof ln,"%u' %.13s (R2)",(unsigned)e->minute,e->name);break;
                case EXP_QM_EV_INJURY: snprintf(ln,sizeof ln,"%u' %.13s (INJ)",(unsigned)e->minute,e->name);break;
                default: snprintf(ln,sizeof ln,"%u' %.8s>%.8s",(unsigned)e->minute,e->name,e->sub_name);break;
                }
                if(y+h+2+used[sd]*8+7 < _screen_height)
                    match_ui_text(sd?x+122:x+4,y+h+2+used[sd]*8,ln,1,20);
                ++used[sd];
            }
        }
    }
}
static void draw_exit_confirmation(void) {
    if(!InputSDL_ExitConfirmOpen()) return;
    int ow=_screen_width,oh=_screen_height;
    if(ow<=0||oh<=0)return;
    SDL_SetRenderDrawBlendMode(s_renderer,SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(s_renderer,0,0,0,110);
    SDL_Rect shade={0,0,ow,oh};SDL_RenderFillRect(s_renderer,&shade);
    SDL_SetRenderDrawBlendMode(s_renderer,SDL_BLENDMODE_NONE);

    /* Compact the entire approved panel, including its built-in buttons. */
    const int w=160,h=68,x=(ow-w)/2,y=(oh-h)/2;
    SDL_Texture *tex=match_ui_texture(&s_match_exit_art,"data/expanded/match_exit_ui.bmp");
    if(tex) {
        SDL_Rect dest={x,y,w,h};
        /* Render only the cyan-framed panel; do not stretch the brown
         * source margins over the underlying pitch. */
        const SDL_Rect *crop=s_match_exit_crop.w>0?&s_match_exit_crop:NULL;
        SDL_RenderCopy(s_renderer,tex,crop,&dest);
    } else {
        SDL_SetRenderDrawColor(s_renderer,7,28,93,255);
        SDL_Rect panel={x,y,w,h};SDL_RenderFillRect(s_renderer,&panel);
        SDL_SetRenderDrawColor(s_renderer,125,199,251,255);
        SDL_RenderDrawRect(s_renderer,&panel);
        SDL_Color yellow={255,232,28,255};
        confirm_text(x+46,y+7,1,"EXIT MATCH",yellow);
    }

    /* The BMP already paints both button outlines. Add exactly ONE thin
     * yellow highlight around the selected button; leave the other alone.
     * The short corner diagonals follow the rounded button silhouette. */
    int selected=InputSDL_ExitConfirmChoice();
    int bx=x+(selected==0?6:82),by=y+50,bw=72,bh=13;
    SDL_SetRenderDrawColor(s_renderer,255,230,0,255);
    SDL_RenderDrawLine(s_renderer,bx+2,by,bx+bw-3,by);
    SDL_RenderDrawLine(s_renderer,bx+2,by+bh-1,bx+bw-3,by+bh-1);
    SDL_RenderDrawLine(s_renderer,bx,by+2,bx,by+bh-3);
    SDL_RenderDrawLine(s_renderer,bx+bw-1,by+2,bx+bw-1,by+bh-3);
    SDL_RenderDrawPoint(s_renderer,bx+1,by+1);
    SDL_RenderDrawPoint(s_renderer,bx+bw-2,by+1);
    SDL_RenderDrawPoint(s_renderer,bx+1,by+bh-2);
    SDL_RenderDrawPoint(s_renderer,bx+bw-2,by+bh-2);
}

static void render_frame_impl(int pump_full);   /* below; pump_full=0 on the SDL timer thread */

static SDL_TimerID s_tick_timer;
static SDL_mutex  *s_isr_mtx;          /* serialises _Int3TimerHandler */
static Uint32      s_last_isr_ms;      /* last ISR fire time, for throttle */

/* Active host pacing rate (Hz). Normally the gameplay-mode target
 * (DosGameplay_TargetFps: 70 DOS / 50 Amiga). BUT while a LOADED replay is
 * playing (_playHighlightFlag), pace at the replay's OWN recorded framerate
 * (_replayPlaybackFps) so a DOS RPL always plays at 70 Hz and a native Amiga
 * .HIL at 50 Hz, independent of the current gameplay setting. The in-match
 * instant replay (PlayInstantReplayLoop) does NOT set _playHighlightFlag, so it
 * correctly stays on the gameplay rate — it was recorded at that rate. Every
 * per-frame pacing site below reads this so the main frame clock, the worker
 * tick, and the ISR throttle all agree during replay playback. */
static int Platform_ActivePacingFps(void)
{
    extern volatile uint16_t _playHighlightFlag;
    extern int _replayPlaybackFps;
    if (_playHighlightFlag != 0 && _replayPlaybackFps > 0)
        return _replayPlaybackFps;
    return DosGameplay_TargetFps()*debug_match_factor();
}

/* Run the Amiga Level-3 VBlank ISR body, throttled to ~50 Hz max and
 * guarded by a mutex so callers from different threads serialise. The
 * Amiga IRQ was hardware-preemptive at 50 Hz; on SDL we approximate that
 * by calling this from BOTH the SDL_Timer worker thread (every 20 ms by
 * default) AND from Platform_VBlank on the main thread (so any
 * WaitForVSync also drives the ISR). Whichever thread fires first wins
 * for that 20 ms window; the other call returns immediately via the
 * throttle. This guarantees fade ticks, currentGameTick, and audio
 * housekeeping make progress even when one thread is starved (most
 * commonly the SDL_Timer thread on WSL2, where main-thread spin loops
 * can monopolise CPU). */
void RunInt3HandlerThrottled(void)
{
    /* Turbo collapses the 18 ms throttle to 0 so currentGameTick advances on
     * every call — tick-counting waits (fades, holds, the loader-intro
     * timeout) drain at CPU speed and stop depending on the starved timer
     * thread. The loop that calls this exits as soon as the tick advances, so
     * it runs once or twice, not unbounded. */
    /* Throttle just under one frame interval: 18 ms @ 50 Hz, ~12 ms @ 70 Hz (DOS
     * or a 70 Hz replay). */
    const int hz=Platform_ActivePacingFps();
    const Uint32 thr = (s_harness_turbo ||
        ExpandedUniversal_NativeCpuSilent()) ? 0u :
        (Uint32)((1000 / hz)>2 ? (1000 / hz)-2 : 0);
    Uint32 now = SDL_GetTicks();
    /* Cheap pre-check before the lock — most calls will be too soon. */
    if (now - s_last_isr_ms < thr) return;
    if (!s_isr_mtx) return;            /* not initialised yet */
    if (SDL_TryLockMutex(s_isr_mtx) != 0) return;  /* other thread already in */
    /* Re-check after lock acquired (the other thread may have just run it). */
    now = SDL_GetTicks();
    if (now - s_last_isr_ms >= thr) {
        s_last_isr_ms = now;
        _Int3TimerHandler();
    }
    SDL_UnlockMutex(s_isr_mtx);
}

void Platform_QuiesceTimerThread(void)
{
    s_timer_quiesced = 1;
    /* Wait out a callback that was already running: the ISR holds s_isr_mtx, the
     * rest of the callback is bounded well inside the delay. */
    if (s_isr_mtx) {
        SDL_LockMutex(s_isr_mtx);
        SDL_UnlockMutex(s_isr_mtx);
    }
    SDL_Delay(100);
}

/* A live netplay match hands the machine back to the menus when it ends
 * (src/netplay_match.c, liveEnd): the ISR, the audio tick and the fallback render go
 * back to the timer worker. The rollback rig and the corpus runs never call it. */
void Platform_ResumeTimerThread(void)
{
    s_timer_quiesced = 0;
}

static Uint32 SDLCALL tick_timer_cb(Uint32 interval, void *param)
{
    (void)param;
    if (s_timer_quiesced)
        return interval;
    /* The original Amiga Int3 (Level-3 VBlank) ISR did all per-frame
     * housekeeping: bump currentGameTick / currentTick, run fade ticks,
     * pump audio, do buffer swap if waitingInterrupt was set, etc.
     * On the SDL host we run it from the SDL_Timer thread at 50 Hz, with
     * Platform_VBlank on the main thread also driving it as a fallback
     * for when the timer thread gets starved (common on WSL2). */
    /* During universal CPU games only the main thread's original VBlank
     * advances the 50 Hz ISR exactly once per simulated frame. A timer
     * worker tick here could otherwise add non-deterministic extra ticks. */
    if(!ExpandedUniversal_NativeCpuSilent())
        RunInt3HandlerThrottled();

    /* Pump audio production from the worker thread regardless of
     * renderer mode. With --vsync=on the main thread can occasionally
     * spend longer than one game frame inside SDL_RenderPresent (the
     * irreducible 50→60 pulldown jitter on a 60 Hz monitor); without an
     * independent producer the audio queue would drain during those
     * long presents and you'd hear short pauses in the music. The
     * queue-fill check inside AudioSDL_Tick is mutex-guarded so
     * main + worker calling it concurrently doesn't double-advance the
     * RJP1 song state. */
    AudioSDL_Tick();

    /* The loader-intro path waits on `currentGameTick` rather than
     * `WaitForVSync`, so the main thread never reaches our render
     * hook. Drive a render directly from the timer thread only when
     * the main thread hasn't rendered recently — otherwise we race
     * the main thread's pitch/sprite draw and present a torn frame
     * (you see pitch tiles mid-update stomping over sprites).
     *
     * Regardless of whether we render, *always* pump SDL events here:
     * otherwise SDL_QUIT from the window's X button sits in the queue
     * until main happens to call Platform_RenderFrame again, which can
     * take many frames if main is mid-draw or blocked. Decoupling the
     * pump from the render means the X button responds within 20 ms. */
    Uint32 now_ms = SDL_GetTicks();
    Uint32 since  = now_ms - s_last_main_render_ms;
    /* Only software renderers tolerate render calls from this worker
     * thread. Hardware (D3D / OpenGL / Metal) contexts are bound to the
     * creating thread and silently drop or corrupt cross-thread calls;
     * for hardware mode the loader-intro path is the cost — the screen
     * may briefly look frozen during big asset decompresses, but that
     * is purely cosmetic. */
    if (!s_renderer_is_hw &&
        (s_last_main_render_ms == 0 || since > 60)) {
        /* Worker-thread render: pump_full=0 — do NOT call SDL_PollEvent/SDL_PumpEvents here.
         * Those pull from the OS window message queue and are main-thread-only on Windows;
         * doing them from this worker deadlocks the main thread. QUIT/WINDOW are drained via
         * pump_quit_only (SDL_PeepEvents, thread-safe) inside render_frame_impl. */
        render_frame_impl(0);
    } else {
        pump_quit_only();
    }

    /* Turbo: fire as fast as SDL allows (1 ms) so the loader-intro path — a
     * pure spin on currentGameTick that never calls Platform_VBlank, advanced
     * ONLY from this thread — drains in a fraction of a second instead of
     * ~1–2 min. With the RunInt3HandlerThrottled throttle also at 0, every
     * fire advances the tick. */
    /* Re-arm at the active rate so a DOS-gameplay toggle — or a loaded replay's
     * own framerate — re-paces the worker tick: 1000/70 ≈ 14 ms (DOS / 70 Hz
     * replay) or 1000/50 = 20 ms (Amiga). */
    (void)interval;
    return s_harness_turbo ? (Uint32)1 : (Uint32)(1000 / Platform_ActivePacingFps());
}

extern void Platform_RewireCustom(void);
extern void Platform_PreArmIsrGlobals(void);

/* ---- Lifecycle ----------------------------------------------------- */
/* Persisted across the run so Alt+Enter / +/- keys can read them. */
static int                    s_win_scale_current = 1;   /* clamp 1..4 */
/* The client area [video] resolution=WxH asked for, 0 when it said 'auto'.
 * Kept so leaving fullscreen restores the size the file named: the restore used
 * to always recompute it from the scale, so an Alt-Tab round trip silently threw
 * the setting away and the window came back a different size than it started
 * (reported 2026-09-22). Pressing +/- is a deliberate override and clears it. */
static int s_pinned_w, s_pinned_h;

static PlatformFullscreenMode s_fullscreen_mode   = PLATFORM_FULLSCREEN_NONE;
/* Keep the real decorated, maximized development window when returning
 * from desktop fullscreen through the title icon or Alt+Enter. */
static int s_window_was_maximized_before_fullscreen;

/* [video] widescreen = stretch: the original picture -- 336 wide the Amiga way, 320 the
 * DOS way -- pulled out to fill the display, instead of letterboxed (false) or widened to
 * show more pitch (true). SDL's logical size keeps the picture's shape, so for stretch it
 * is replaced by a per-axis scale from the picture to the window, worked out every frame:
 * SDL re-applies a logical size across window changes by itself, but not a scale. */
/* s_stretch is declared with the menu presentation state above so mouse
 * hover can use the same output-to-artwork transform as the renderer. */

static void apply_picture_scaling(void)
{
    int ow = 0, oh = 0;
    if (!s_renderer)
        return;
    if (!s_stretch) {
        SDL_RenderSetLogicalSize(s_renderer, _screen_width, _screen_height);
        return;
    }
    SDL_RenderSetLogicalSize(s_renderer, 0, 0);
    if (SDL_GetRendererOutputSize(s_renderer, &ow, &oh) == 0 && ow > 0 && oh > 0)
        SDL_RenderSetScale(s_renderer, (float)ow / (float)_screen_width,
                                       (float)oh / (float)_screen_height);
}

int Platform_Init(const PlatformInitOptions *opts)
{
    int win_scale = opts ? opts->win_scale : 1;
    PlatformFullscreenMode fs_mode =
        opts ? opts->fullscreen : PLATFORM_FULLSCREEN_NONE;
    /* The development launcher requests a DECORATED maximized window even
     * when SWOS.ini remembers desktop fullscreen from a release run. */
    const char *dev_maximized = getenv("SWOS_EXPANDED_DEV_MAXIMIZED");
    const int dev_window = dev_maximized && strcmp(dev_maximized, "1") == 0;
    if (dev_window) fs_mode = PLATFORM_FULLSCREEN_NONE;
    PlatformRendererMode renderer_mode =
        opts ? opts->renderer : PLATFORM_RENDERER_ACCEL;
    int vsync = opts ? opts->vsync : 0;

    if (win_scale < 1) win_scale = 1;
    if (win_scale > 4) win_scale = 4;

    /* Which monitor to open on ([video] screen=N, 0 = primary). */
    int screen = opts ? opts->screen : 0;
    if (screen < 0) screen = 0;
#ifndef SWOS_WASM_BUILD
    /* Clamp the display index to a real one, then shrink win_scale so the
     * windowed size fits that monitor's USABLE bounds (desktop minus the
     * taskbar/dock). Without this the fixed default (WIN_SCALE=3 →
     * _screen_width*3 × 272*3) overflows a laptop/small screen — the "window is
     * bigger than my monitor" report. Windowed only; fullscreen covers the
     * display regardless. The user can still scale up with +/- to what fits. */
    {
        int nd = SDL_GetNumVideoDisplays();
        if (nd < 1) nd = 1;
        if (screen >= nd) screen = 0;
        if (fs_mode == PLATFORM_FULLSCREEN_NONE) {
            SDL_Rect ub;
            if (SDL_GetDisplayUsableBounds(screen, &ub) == 0 && ub.w > 0 && ub.h > 0) {
                while (win_scale > 1 &&
                       ((int)_screen_width * win_scale > ub.w ||
                        _screen_height * win_scale > ub.h)) {
                    win_scale--;
                }
            }
        }
    }
#endif
#ifdef SWOS_WASM_BUILD
    /* Web: fullscreen is browser-managed (F11) — SDL desktop-fullscreen at boot
     * is user-gesture-gated and would stretch the canvas — so force windowed
     * mode regardless of SWOS.ini. win_scale + vsync come from SWOS.ini (main.c
     * defaults: native scale, vsync off — the canvas CSS upscales to the
     * viewport, and we pace via emscripten_sleep). */
    fs_mode = PLATFORM_FULLSCREEN_NONE;
#endif
    s_win_scale_current = win_scale;

    if (opts) {
        arcade_resolve_key(&s_arcade_key_p1_credit, opts->arcade_key_p1_credit);
        arcade_resolve_key(&s_arcade_key_p2_credit, opts->arcade_key_p2_credit);
        arcade_resolve_key(&s_arcade_key_p1_start,  opts->arcade_key_p1_start);
        arcade_resolve_key(&s_arcade_key_p2_start,  opts->arcade_key_p2_start);
        arcade_resolve_key(&s_arcade_key_service,   opts->arcade_key_service);
    }
    s_fullscreen_mode   = fs_mode;
    /* A session launched fullscreen has no prior SDL_WINDOW_MAXIMIZED flag.
     * On the first window toggle, restore a full work-area window instead
     * of the tiny internal SWOS pixel-scale client rectangle. */
    s_window_was_maximized_before_fullscreen =
        (fs_mode != PLATFORM_FULLSCREEN_NONE);
    /* Repoint `custom` at our stub storage *before* the tick timer
     * starts -- the first VBlank ISR firing reads custom->intreqr. */
    Platform_RewireCustom();
    Platform_PreArmIsrGlobals();

    /* SDL_WINDOW_RESIZABLE: lets the user resize/maximise the desktop window (content
     * is letterboxed by SDL_RenderSetLogicalSize below), and on macOS it's what enables
     * the green title-bar zoom/fullscreen button (greyed out without it).
     * NOT on WASM: emscripten's SDL2 sizes the <canvas> element to the SDL window when
     * it's resizable, which overrides the shell.html responsive CSS (height:100vh /
     * object-fit:contain) and pins the canvas to a small fixed size letterboxed in the
     * page. On the web the page CSS owns the canvas display size, so leave it off. */
    Uint32 wflags = SDL_WINDOW_HIDDEN;
#ifndef SWOS_WASM_BUILD
    wflags |= SDL_WINDOW_RESIZABLE;
#else
    /* Browser canvas must remain visible; ShowWindow is desktop-only. */
    wflags = SDL_WINDOW_SHOWN;
#endif
    if (fs_mode == PLATFORM_FULLSCREEN_DESKTOP) {
        /* Borderless window sized to the desktop, no display-mode
         * change. SDL_RenderSetLogicalSize letterboxes 336x272 inside
         * whatever resolution the desktop is at. Fast to toggle. On
         * Windows XP the taskbar can occasionally show through above
         * a borderless window — use --fullscreen=exclusive there. */
        wflags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    } else if (fs_mode == PLATFORM_FULLSCREEN_EXCLUSIVE) {
        /* True fullscreen with display-mode change. Always covers the
         * taskbar (even XP). Slower toggle, may flicker on multi-monitor
         * rigs, and the desktop resolution is restored on exit. */
        wflags |= SDL_WINDOW_FULLSCREEN;
    }

    /* Open (and, for fullscreen, cover) the requested monitor. CENTERED_DISPLAY
     * places the window on display `screen`; on WASM SDL only has display 0. */
    /* The build goes in the title bar as well as on the main menu: a windowed
     * screenshot then carries it even when the shot crops to the game area. */
    static char s_title[96];
    snprintf(s_title, sizeof s_title, PROJECT_NAME " %s (%s)", Build_Id(), Build_Platform());

    /* [video] resolution=WxH IS THE CLIENT AREA, when one is named.
     *
     * It used to set only the render ASPECT, so "resolution=320x200, scale=1" opened a
     * 436x272 window -- the number in the file appeared nowhere on screen, which is what a
     * tester reported. A resolution the game never shows you is a strange thing to ask a
     * player to set, so now it is exactly the size of the client rect and `scale` applies
     * only to 'auto'. The render is letterboxed inside it by SDL_RenderSetLogicalSize,
     * which is already how fullscreen works. */
    int client_w = (int)_screen_width * win_scale;
    int client_h = _screen_height * win_scale;
    int pinned = 0;
    s_pinned_w = s_pinned_h = 0;
    if (opts && opts->res_w > 0 && opts->res_h > 0 && fs_mode == PLATFORM_FULLSCREEN_NONE) {
        client_w = opts->res_w;
        client_h = opts->res_h;
        pinned = 1;
        s_pinned_w = client_w;
        s_pinned_h = client_h;
        /* A client area SMALLER than the picture shrinks it to fit, which is
         * almost never what was meant: "resolution=320x200" reads like "run at
         * the DOS size" but the picture is 336x272, so it comes out at 0.73x --
         * blurry, non-integer, and smaller than 1:1 (reported 2026-09-22). Say
         * so, and name the setting that does what they wanted. */
        if (client_w < (int)_screen_width || client_h < _screen_height)
            fprintf(stderr,
                "[video] %dx%d is smaller than the %dx%d picture, so it is being shrunk "
                "to fit (%.2fx). For a crisp window use 'resolution=auto' with 'scale=N'; "
                "the picture is always %d lines tall -- the render SIZE is not settable\n",
                client_w, client_h, (int)_screen_width, _screen_height,
                (double)client_w / (double)_screen_width < (double)client_h / (double)_screen_height
                    ? (double)client_w / (double)_screen_width
                    : (double)client_h / (double)_screen_height,
                _screen_height);
#ifndef SWOS_WASM_BUILD
        /* A window bigger than the monitor is not a setting, it is a mistake nobody can
         * undo from inside the game -- the title bar ends up off-screen. Clamp to the
         * usable area, keeping the shape asked for. */
        {
            SDL_Rect ub;
            if (SDL_GetDisplayUsableBounds(screen, &ub) == 0 && ub.w > 0 && ub.h > 0 &&
                (client_w > ub.w || client_h > ub.h)) {
                int fit_w = ub.w, fit_h = (int)((long)ub.w * client_h / client_w);
                if (fit_h > ub.h) { fit_h = ub.h; fit_w = (int)((long)ub.h * client_w / client_h); }
                fprintf(stderr, "[video] %dx%d does not fit this display, using %dx%d\n",
                        client_w, client_h, fit_w, fit_h);
                client_w = fit_w; client_h = fit_h;
                s_pinned_w = client_w; s_pinned_h = client_h;
            }
        }
#endif
    }
    s_window = SDL_CreateWindow(
        s_title,
        SDL_WINDOWPOS_CENTERED_DISPLAY(screen),
        SDL_WINDOWPOS_CENTERED_DISPLAY(screen),
        client_w, client_h,
        wflags);
    if (!s_window) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return -1;
    }
#ifdef SWOS_SET_WINDOW_ICON
    {
        SDL_Surface *icon = SDL_CreateRGBSurfaceWithFormatFrom(
            (void *)k_swosWindowIcon, SWOS_WINDOW_ICON_SIZE, SWOS_WINDOW_ICON_SIZE, 32,
            SWOS_WINDOW_ICON_SIZE * 4, SDL_PIXELFORMAT_RGBA32);
        if (icon) {
            SDL_SetWindowIcon(s_window, icon);
            SDL_FreeSurface(icon);
        }
    }
#endif

#ifndef SWOS_WASM_BUILD
    /* Post-creation window fit (windowed only). The pre-creation scale clamp
     * uses SDL_GetDisplayUsableBounds, which can under-shrink (DPI virtualization
     * on Windows, work-area quirks) and CANNOT account for the title bar — that's
     * added by the OS OUTSIDE the client rect. CENTERED_DISPLAY then centers the
     * CLIENT rect, so a tall window pushes its title bar above the screen top:
     * "the window opens inside the screen but I can't see the close/maximize
     * buttons" (16" laptop, 1920x1080). Redo the fit with the REAL decorated
     * geometry: shrink the integer scale until the framed window fits the usable
     * area, then move it so the whole frame — title bar included — is on-screen. */
    if (fs_mode == PLATFORM_FULLSCREEN_NONE) {
        int disp = SDL_GetWindowDisplayIndex(s_window);
        if (disp < 0) disp = screen;
        SDL_Rect ub, db;
        int have_ub = (SDL_GetDisplayUsableBounds(disp, &ub) == 0 && ub.w > 0 && ub.h > 0);
        int have_db = (SDL_GetDisplayBounds(disp, &db) == 0 && db.w > 0 && db.h > 0);
        if (!have_ub && have_db) { ub = db; have_ub = 1; }   /* usable query failed */
        if (have_ub && have_db) {
            /* Never trust usable bounds bigger than the physical display — some
             * multi-monitor drivers return the whole virtual desktop for a single
             * display index, which is why the tester's 4x (1936x1088) window was
             * NOT shrunk below his 1920x1080 panel. Cap to the display's real
             * size/origin so the fit reflects the monitor the window is on. */
            if (ub.w > db.w) ub.w = db.w;
            if (ub.h > db.h) ub.h = db.h;
            if (ub.x < db.x) ub.x = db.x;
            if (ub.y < db.y) ub.y = db.y;
        }
        if (have_ub) {
            /* Border thicknesses; bt = title-bar height. 0 if unsupported. */
            int bt = 0, bl = 0, bb = 0, br = 0;
            SDL_GetWindowBordersSize(s_window, &bt, &bl, &bb, &br);

            /* Shrink until the DECORATED window fits the usable area. A PINNED client
             * size is left alone: the player asked for that many pixels, and shrinking it
             * to an integer multiple of the render size is exactly what this change is
             * undoing. It still gets moved on-screen below. */
            if (!pinned) {
                while (win_scale > 1 &&
                       ((int)_screen_width * win_scale + bl + br > ub.w ||
                        _screen_height * win_scale + bt + bb > ub.h)) {
                    win_scale--;
                }
                SDL_SetWindowSize(s_window,
                                  _screen_width * win_scale,
                                  _screen_height * win_scale);
            }
            s_win_scale_current = win_scale;

            /* Reposition so the full frame (client + borders) sits inside the
             * usable bounds; guarantee the title bar is never above the top. */
            int wx, wy, ww, wh;
            SDL_GetWindowPosition(s_window, &wx, &wy);
            SDL_GetWindowSize(s_window, &ww, &wh);
            int outerW = ww + bl + br, outerH = wh + bt + bb;
            if (wx - bl < ub.x)                    wx = ub.x + bl;
            if (wy - bt < ub.y)                    wy = ub.y + bt;
            if (wx - bl + outerW > ub.x + ub.w)    wx = ub.x + ub.w - outerW + bl;
            if (wy - bt + outerH > ub.y + ub.h)    wy = ub.y + ub.h - outerH + bt;
            if (wx - bl < ub.x)                    wx = ub.x + bl;   /* re-pin if too wide */
            if (wy - bt < ub.y)                    wy = ub.y + bt;   /* title bar on-screen */
            SDL_SetWindowPosition(s_window, wx, wy);
        }

        /* Diagnostic: the actual window geometry + the monitor it fits, so a
         * tester's SWOS.log tells us whether the fit worked (and DPI is sane). */
        {
            int wx = 0, wy = 0, ww = 0, wh = 0;
            SDL_GetWindowPosition(s_window, &wx, &wy);
            SDL_GetWindowSize(s_window, &ww, &wh);
            SDL_Rect ub2 = { 0, 0, 0, 0 };
            SDL_GetDisplayUsableBounds(disp, &ub2);
            fprintf(stderr,
                    "[video] window %dx%d @%d,%d scale=%d display=%d usable=%dx%d\n",
                    ww, wh, wx, wy, s_win_scale_current, disp, ub2.w, ub2.h);
        }
    }
#endif

#ifndef SWOS_WASM_BUILD
    /* SWOS Expanded development launcher: use a real maximized desktop
     * window (title bar + taskbar remain available), NOT desktop fullscreen.
     * This opt-in is deliberately absent from release builds/launchers. */
    if (fs_mode == PLATFORM_FULLSCREEN_NONE) {
        if (dev_window) {
            SDL_MaximizeWindow(s_window);
            fprintf(stderr, "[video] development window: maximized, not fullscreen\n");
        }
    }
#endif

    /* Renderer choice. Hardware (accelerated) is the default — vsync
     * gives a 50 Hz monitor user free perfect pacing. Software is
     * available as an opt-in for hosts where the hardware backend
     * misbehaves; it permits cross-thread RenderFrame calls from the
     * SDL_AddTimer worker (used as a fallback during loader-intro
     * spins). */
    Uint32 rflags;
    if (renderer_mode == PLATFORM_RENDERER_SOFTWARE) {
        rflags = SDL_RENDERER_SOFTWARE;
        s_renderer_is_hw = 0;
        s_vsync_enabled  = 0;            /* software ignores PRESENTVSYNC */
    } else {
        rflags = SDL_RENDERER_ACCELERATED;
        if (vsync) rflags |= SDL_RENDERER_PRESENTVSYNC;
        s_renderer_is_hw = 1;
        s_vsync_enabled  = vsync;
    }

    /* Optional accel-backend override ([video] render_driver). SDL_CreateRenderer
     * with index -1 picks the first driver matching SDL_HINT_RENDER_DRIVER; unset
     * = SDL's platform default (D3D11 on Windows). On Windows the D3D11 backend
     * serialises presents on CPU-idle frames, so cheap-per-frame content like the
     * arcade attract replays crawls even though live play is fine — "opengl" sides
     * around it. The env var SDL_RENDER_DRIVER overrides this too. */
    if (opts && opts->render_driver[0] &&
        SDL_strcasecmp(opts->render_driver, "auto") != 0) {
        SDL_SetHint(SDL_HINT_RENDER_DRIVER, opts->render_driver);
        fprintf(stderr, "[render] requested driver '%s' via [video] render_driver\n",
                opts->render_driver);
    }

    s_renderer = SDL_CreateRenderer(s_window, -1, rflags);
    if (!s_renderer) {
        /* Fall back to software if the requested mode failed. */
        fprintf(stderr,
            "SDL_CreateRenderer (%s%s) failed: %s — falling back to software\n",
            renderer_mode == PLATFORM_RENDERER_ACCEL ? "accel" : "software",
            (renderer_mode == PLATFORM_RENDERER_ACCEL && vsync) ? "+vsync" : "",
            SDL_GetError());
        s_renderer = SDL_CreateRenderer(s_window, -1, SDL_RENDERER_SOFTWARE);
        s_renderer_is_hw = 0;
        s_vsync_enabled  = 0;
    }
    if (!s_renderer) {
        fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
        return -1;
    }

    s_subpixel_scroll = opts ? opts->subpixel_scroll : 1;
    s_scaling_smooth  = opts ? opts->scaling_smooth  : 1;
    {
        CrtEffectsConfig cfx;
        cfx.mask          = opts ? (CrtMaskKind)opts->crt_mask : CRT_MASK_OFF;
        cfx.mask_strength = opts ? opts->crt_mask_strength : 0;
        cfx.vignette      = opts ? opts->crt_vignette : 0;
        cfx.corners       = opts ? opts->crt_corners : 0;
        CrtEffects_Configure(&cfx);
    }

    /* Report what we actually GOT, not what we asked for. Ruff n Tumble's loop
     * does the same (SDL_SetRenderVSync then SDL_GetRenderVSync to confirm, and
     * it warns when vsync is unavailable) and it is the right instinct: a
     * requested PRESENTVSYNC can be silently dropped by the driver or overridden
     * in the GPU control panel, and without this line a tester report saying
     * "vsync on, still stutters" is unfalsifiable.
     *
     * The refresh rate matters just as much for triage. Our pacing rate is 50 Hz
     * (70 in DOS mode); if the panel divides evenly (100/150/200/300 Hz at 50)
     * every game frame gets a whole number of refreshes and pacing is exact, so
     * any remaining unevenness is NOT a pacing problem and must be chased
     * elsewhere — see present_frame_copy and docs/AMIGA_60.md. */
    {
        SDL_RendererInfo info;
        if (SDL_GetRendererInfo(s_renderer, &info) == 0) {
            int got_vsync = (info.flags & SDL_RENDERER_PRESENTVSYNC) ? 1 : 0;
            /* Pass 1 renders into a texture. The software renderer and a few
             * exotic backends can't, so ask before relying on it rather than
             * failing per-frame. */
            s_scale_targets_ok = (info.flags & SDL_RENDERER_TARGETTEXTURE) ? 1 : 0;
            fprintf(stderr, "[render] driver=%s flags=0x%x hw=%d vsync: requested=%s actual=%s\n",
                    info.name ? info.name : "?", info.flags, s_renderer_is_hw,
                    s_vsync_enabled ? "on" : "off",
                    got_vsync ? "on" : "off");
            /* Only BELIEVE the flag on a hardware renderer. The software
             * renderer reports PRESENTVSYNC (flags 0xd) while doing nothing of
             * the sort, which is why the branch above deliberately forces
             * s_vsync_enabled = 0 for it — don't let the readback undo that. */
            if (s_renderer_is_hw) {
                if (s_vsync_enabled && !got_vsync)
                    fprintf(stderr, "[render] WARNING: vsync requested but the renderer did "
                                    "not enable it — frames are paced by the timer only\n");
                s_vsync_enabled = got_vsync;
            }
        }
        SDL_DisplayMode dm;
        if (SDL_GetCurrentDisplayMode(screen, &dm) == 0 && dm.refresh_rate > 0) {
            s_display_hz = dm.refresh_rate;
            int fps = Platform_ActivePacingFps();
            fprintf(stderr, "[render] display=%d %dx%d @%dHz, game paces at %dHz%s\n",
                    screen, dm.w, dm.h, dm.refresh_rate, fps,
                    (fps > 0 && dm.refresh_rate % fps == 0)
                        ? " (exact multiple — pacing is exact)"
                        : " (not a multiple — some pulldown judder is inherent)");
        }
        fprintf(stderr, "[render] scaling=%s%s | subpixel_scroll=%s | pacing: %s\n",
                s_scaling_smooth ? "smooth" : "sharp",
                !s_scaling_smooth ? ""
                    : !s_renderer_is_hw   ? " (inactive — hardware renderer only)"
                    : !s_scale_targets_ok ? " (inactive — backend has no render-to-texture)"
                    : "",
                s_subpixel_scroll ? "on" : "off",
                (s_vsync_enabled && s_display_hz > 0 &&
                 s_display_hz == Platform_ActivePacingFps())
                    ? "vsync alone (timer disabled — rates match)"
                    : "software timer");

#ifndef SWOS_WASM_BUILD   /* the browser paces a WASM frame; SDL_Delay there only busy-waits */
        /* What a 1 ms sleep really costs on this machine. The software timer
         * sleeps to within 2 ms of each deadline, so anything much over 2 ms
         * here makes vsync-off pacing uneven -- 15.6 is Windows' default tick,
         * i.e. the timer-resolution request did not take. Five samples, ~5 ms. */
        Uint64 t0 = SDL_GetPerformanceCounter(), worst = 0;
        for (int32_t i = 0; i < 5; i++) {
            SDL_Delay(1);
            Uint64 t1 = SDL_GetPerformanceCounter();
            if (t1 - t0 > worst) worst = t1 - t0;
            t0 = t1;
        }
        fprintf(stderr, "[render] SDL_Delay(1) sleeps up to %.1f ms\n",
                (double)worst * 1000.0 / (double)SDL_GetPerformanceFrequency());
#endif
    }

    /* HUD layer + its conversion scratch. Allocation failure is not fatal:
     * Platform_HudLayerBuffer() then returns NULL and the HUD simply stays in
     * the main framebuffer, i.e. today's behaviour with a wobble. */
    s_hud_layer = (uint8_t *)SDL_calloc(1, (size_t)_screen_width * PLATFORM_SCREEN_H);
    if (!s_hud_layer)
        fprintf(stderr, "[render] HUD layer alloc failed — the HUD will ride the "
                        "sub-pixel shift (harmless, slightly jittery)\n");
    Platform_HudLayerReset();

    /* No separate HUD texture: the overlay rides in the scratch strip of the
     * frame texture and is drawn from it. See PLATFORM_TEX_H / compose_hud_strip. */
    fprintf(stderr, "[render] hud_layer=%s\n", s_hud_layer ? "on" : "off (no buffer)");

    /* The picture's own size, both runtime (display.h): what gets letterboxed
     * into whatever client area the window has -- or stretched over it. */
    s_stretch = opts && opts->widescreen == 2;
    apply_picture_scaling();
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    /* Defer expensive Title PNG decoding and alpha-focus generation until
     * AFTER the first loading image is visible. This prevents a multi-second
     * black start on Windows while preparing high-resolution UI sprites. */
    SDL_EventState(SDL_MOUSEMOTION, SDL_DISABLE);

    s_tex_idx = 0;
    for (int ti = 0; ti < PLATFORM_TEX_RING; ti++) {
        s_textures[ti] = SDL_CreateTexture(
            s_renderer,
            SDL_PIXELFORMAT_ARGB8888,
            SDL_TEXTUREACCESS_STREAMING,
            _screen_width, PLATFORM_TEX_H);
        if (!s_textures[ti]) {
            fprintf(stderr, "SDL_CreateTexture[%d]: %s\n", ti, SDL_GetError());
            return -1;
        }
        (void)0;
    }
    s_frame_rgba = (uint32_t *)SDL_malloc((size_t)_screen_width * PLATFORM_TEX_H * 4);
    if (!s_frame_rgba) {
        fprintf(stderr, "frame buffer alloc failed (%d x %d)\n", _screen_width, PLATFORM_SCREEN_H);
        return -1;
    }

    /* Bring up the audio + input subsystems. Failures here are non-fatal —
     * we'd still rather see graphics than nothing. */
    (void)AudioSDL_Init(opts ? opts->audio_mono : 1);
    (void)InputSDL_Init();

    /* Bump the OS timer resolution so SDL_Delay() doesn't oversleep.
     * Windows' default scheduler tick is 15.6 ms, which means a 20 ms
     * sleep often becomes 30+ ms — making the 50 Hz pacing loop alternate
     * between 20 ms and 30 ms frames and producing the "choppy / uneven
     * framerate" testers report. SDL_HINT_TIMER_RESOLUTION asks a real SDL2
     * for `timeBeginPeriod(1)`, but it is a no-op under sdl2-compat (what
     * Cygwin ships), so main() already made that call itself —
     * Platform_RaiseTimerResolution, src/platform_timer.c. The hint stays for
     * a native SDL2 build and is harmless everywhere else. */
    SDL_SetHint(SDL_HINT_TIMER_RESOLUTION, "1");

    s_perf_freq = SDL_GetPerformanceFrequency();
    s_next_frame_perf = SDL_GetPerformanceCounter();

    s_render_mtx = SDL_CreateMutex();
    s_isr_mtx    = SDL_CreateMutex();
    s_dump_frames = (getenv("SWOS_DUMP_FRAMES") != NULL);

    s_harness_turbo = (getenv("SWOS_HARNESS_TURBO") != NULL);
    /* Harness fast-boot: skip the (slow) loader intro under the harness too. */
    { extern volatile uint8_t _skipLoaderIntro; if (s_harness_turbo) _skipLoaderIntro = 1; }
    if (s_harness_turbo)
        fprintf(stderr,
            "[harness] TURBO: 50 Hz pacing + ISR throttle + 20 ms timer "
            "disabled — frames run CPU-bound for the gdb harness (no "
            "wall-clock waits to balloon under WSL2/gdb starvation)\n");

    {
        const char *si = getenv("SWOS_SCREENSHOT_INTERVAL");
        if (si && *si) {
            int n = atoi(si);
            if (n > 0) {
                s_screenshot_interval = n;
                fprintf(stderr,
                    "[screenshot] interval mode: writing every %d frame(s) "
                    "(swos_shotNNN.png), capped at 200 files\n", n);
            }
        }
    }
    s_present_stats = (getenv("SWOS_PRESENT_STATS") != NULL);
    {
        const char *pc = getenv("SWOS_PRESENT_CAPTURE");
        const char *from = getenv("SWOS_PRESENT_CAPTURE_FROM");
        if (from && *from)
            s_present_capture_from = atoi(from);
        if (pc && *pc) {
            int n = atoi(pc);
            if (n > 0) {
                s_present_capture = n;
                fprintf(stderr,
                    "[present] capture mode: reading back the PRESENTED output every "
                    "%d frame(s) (swos_presentNNN.png), capped at 60 files\n", n);
            }
        }
    }
    fprintf(stderr,
        "[screenshot] F9 = final PNG incl. single-page F12 OG dashboard; F12 = toggle; "
        "F11/PrintScreen = legacy screenshot. "
        "(env SWOS_SCREENSHOT_INTERVAL=N for auto-capture every N frames, "
        "SWOS_PRESENT_CAPTURE=N for the presented output)\n");

    /* 20 ms = 50 Hz, the PAL VBlank rate the game expects. */
#ifndef SWOS_WASM_BUILD
    /* Single-threaded on WASM: Platform_VBlank already pumps the ISR + render +
     * audio every frame, so this fallback timer is redundant (and pthreads on
     * wasm need SharedArrayBuffer/COOP+COEP — avoided entirely). */
    SDL_InitSubSystem(SDL_INIT_TIMER);
    s_tick_timer = SDL_AddTimer((Uint32)(1000 / Platform_ActivePacingFps()), tick_timer_cb, NULL);
#endif

    /* Renderer, frame textures and locks are now valid. Present the approved
     * loading image at 0% before any costly modern Title sprite preparation.
     * mainC will still own the subsequent real loading milestones. */
    (void)Platform_ExpandedSplashSet(0);
    {
        Uint32 title_start_ms = SDL_GetTicks();
        (void)Expanded_TitleOverlay_Initialize(s_renderer);
        fprintf(stderr, "[boot] Title PNG preparation after splash: %u ms\n",
                (unsigned)(SDL_GetTicks() - title_start_ms));
    }

    return 0;
}

void Platform_Shutdown(void)
{
    if (s_tick_timer) { SDL_RemoveTimer(s_tick_timer); s_tick_timer = 0; }
    if (s_render_mtx) { SDL_DestroyMutex(s_render_mtx); s_render_mtx = NULL; }
    if (s_isr_mtx)    { SDL_DestroyMutex(s_isr_mtx);    s_isr_mtx    = NULL; }
    InputSDL_Shutdown();
    AudioSDL_Shutdown();
    Expanded_WorldMap_Destroy();
    Expanded_NewCareer_Destroy();
    Expanded_TitleOverlay_Destroy();

    for (int ti = 0; ti < PLATFORM_TEX_RING; ti++)
        if (s_textures[ti]) { SDL_DestroyTexture(s_textures[ti]); s_textures[ti] = NULL; }
    if (s_scale_target) { SDL_DestroyTexture(s_scale_target); s_scale_target = NULL; s_scale_n = 0; }
    CrtEffects_Shutdown();
    if (s_frame_rgba) { SDL_free(s_frame_rgba); s_frame_rgba = NULL; }
    if (s_hud_layer)  { SDL_free(s_hud_layer);  s_hud_layer  = NULL; }
    if (s_expandedSplashBg) {SDL_DestroyTexture(s_expandedSplashBg);s_expandedSplashBg=NULL;}
    ExpandedLoading71_Destroy();
    if (s_expandedSplashTitle) {SDL_DestroyTexture(s_expandedSplashTitle);s_expandedSplashTitle=NULL;}
    if (s_expandedSplashCaption) {SDL_DestroyTexture(s_expandedSplashCaption);s_expandedSplashCaption=NULL;}
    if (s_match_exit_art) { SDL_DestroyTexture(s_match_exit_art); s_match_exit_art=NULL; }
    if (s_match_stats_art) { SDL_DestroyTexture(s_match_stats_art); s_match_stats_art=NULL; }
    if (s_renderer) { SDL_DestroyRenderer(s_renderer); s_renderer = NULL; }
    if (s_window)   { SDL_DestroyWindow(s_window);     s_window = NULL; }
}

void Platform_ToggleFullscreen(void)
{
    if (!s_window) return;
    Uint32 flags=SDL_GetWindowFlags(s_window);
    int currently_fullscreen=(flags &
        (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0;

    if (currently_fullscreen) {
        if (SDL_SetWindowFullscreen(s_window,0) != 0) {
            fprintf(stderr,"[video] fullscreen exit failed: %s\n",SDL_GetError());
            return;
        }
        /* Restore a genuine decorated, maximized window in development;
         * a regular user window retains the existing pinned/scale rules.
         * This applies to BOTH Alt+Enter and the new Title icon. */
        if (s_window_was_maximized_before_fullscreen ||
            (getenv("SWOS_EXPANDED_DEV_MAXIMIZED") &&
             strcmp(getenv("SWOS_EXPANDED_DEV_MAXIMIZED"),"1")==0)) {
            /* SDL can restore the old client size when leaving fullscreen.
             * Always reapply the decorated, maximized work-area geometry. */
            SDL_SetWindowBordered(s_window,SDL_TRUE);
            SDL_MaximizeWindow(s_window);
        } else if (s_pinned_w>0 && s_pinned_h>0) {
            SDL_SetWindowSize(s_window,s_pinned_w,s_pinned_h);
        } else {
            SDL_SetWindowSize(s_window,
                _screen_width * s_win_scale_current,
                _screen_height * s_win_scale_current);
        }
        SDL_ShowCursor(SDL_ENABLE);
    } else {
        /* Fullscreen desktop on windowed launch; release keeps its
         * selected desktop/exclusive flavour. */
        const Uint32 fs_flag=(s_fullscreen_mode==PLATFORM_FULLSCREEN_EXCLUSIVE) ?
            SDL_WINDOW_FULLSCREEN : SDL_WINDOW_FULLSCREEN_DESKTOP;
        s_window_was_maximized_before_fullscreen =
            (flags & SDL_WINDOW_MAXIMIZED) != 0 ||
            (getenv("SWOS_EXPANDED_DEV_MAXIMIZED") &&
             strcmp(getenv("SWOS_EXPANDED_DEV_MAXIMIZED"),"1")==0);
        if (SDL_SetWindowFullscreen(s_window,fs_flag) != 0) {
            fprintf(stderr,"[video] fullscreen entry failed: %s\n",SDL_GetError());
            return;
        }
        SDL_ShowCursor(SDL_DISABLE);
    }
}

int Platform_GetWindowScale(void)
{
    return s_win_scale_current;
}

PlatformFullscreenMode Platform_GetFullscreenMode(void)
{
    /* Return the *current* mode, not the launch one — Alt+Enter at
     * runtime can land us in fullscreen even if we launched windowed,
     * and we want SWOS.ini to remember that. The mode value reflects
     * the SDL window flags right now. */
    if (s_window) {
        Uint32 flags = SDL_GetWindowFlags(s_window);
        if (flags & SDL_WINDOW_FULLSCREEN) {
            /* Distinguish DESKTOP (FULLSCREEN_DESKTOP includes FULLSCREEN
             * bit) from EXCLUSIVE (FULLSCREEN bit set, DESKTOP bit not). */
            if ((flags & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP)
                return PLATFORM_FULLSCREEN_DESKTOP;
            return PLATFORM_FULLSCREEN_EXCLUSIVE;
        }
    }
    return PLATFORM_FULLSCREEN_NONE;
}

void Platform_ViewChanged(void)
{
    if (!s_renderer) return;
    apply_picture_scaling();

    /* Follow DOS/menu view changes only in ordinary, non-maximized windows.
     * In development the window is a REAL maximized, decorated Windows
     * window: SDL_SetWindowSize on this path can unmaximize it at kick-off
     * (or when returning to menus), shrinking it back to the SWOS pixel
     * scale. Keep its desktop work-area size; the renderer's logical size
     * was already updated by apply_picture_scaling() above.
     *
     * Preserve the existing rescale behaviour for normal windowed users.
     * Also preserve fullscreen and explicitly pinned client resolutions. */
    if (!s_window || s_pinned_w > 0) return;
    {
        Uint32 flags = SDL_GetWindowFlags(s_window);
        if (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP |
                     SDL_WINDOW_MAXIMIZED)) return;
        SDL_SetWindowSize(s_window,
                          _screen_width  * s_win_scale_current,
                          _screen_height * s_win_scale_current);
    }
}

void Platform_SetWindowScale(int scale)
{
    if (!s_window) return;
    if (scale < 1) scale = 1;
    if (scale > 4) scale = 4;
    s_win_scale_current = scale;
    /* Choosing a scale by hand overrides whatever [video] resolution pinned, and
     * keeps it overridden for the rest of the session -- otherwise the next
     * fullscreen round trip would undo what the player just pressed. */
    s_pinned_w = s_pinned_h = 0;
    /* Only resize when actually windowed — fullscreen ignores the size
     * (SDL_RenderSetLogicalSize handles letterboxing for us). */
    Uint32 flags = SDL_GetWindowFlags(s_window);
    if ((flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) == 0) {
        SDL_SetWindowSize(s_window,
            _screen_width * scale,
            _screen_height * scale);
        /* Re-centre on the desktop after a size change so a 4× window
         * doesn't end up clipped against the bottom-right of the screen. */
        SDL_SetWindowPosition(s_window,
            SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    }
}

/* ---- Palette refresh ---------------------------------------------- */
/* The Amiga copper list contains "MOVE COLORxx, value" pairs. The value is
 * either 0x0RGB (OCS, 12-bit) or split high/low across two MOVE pairs (AGA).
 * For now we extract OCS-style. AGA support comes when we wire up the
 * copperlist offsets COP_PAL_B*_C*_OFF. */
/* The palette entry nearest an RGB colour, in the palette last shown: for a debugging
 * overlay drawn into the 8bpp frame (the playback page's prediction lines, replay_v2.c).
 * Entry 0 is left out -- it is the colour nothing is drawn with. */
uint8_t Platform_NearestColour(uint8_t r, uint8_t g, uint8_t b)
{
    int32_t i, best = 1, bestD = 0x7FFFFFFF;
    for (i = 1; i < 256; i++) {
        int32_t dr = s_palette[i].r - r, dg = s_palette[i].g - g, db = s_palette[i].b - b;
        int32_t d = dr * dr + dg * dg + db * db;
        if (d < bestD) {
            bestD = d;
            best = i;
        }
    }
    return (uint8_t)best;
}

static void refresh_palette_from_copper(void)
{
    /* DOS graphics use the full 256-colour DOS palette, but ONLY during a
     * match. The intro, title and menu screens are still Amiga graphics and
     * need their normal Amiga (copper) palette — otherwise they render with the
     * wrong colours (olive backgrounds etc.). playGame is set at kickoff and
     * cleared when the match ends; playHighlightFlag does the same for HIL
     * highlight playback, which renders the in-match pitch/players but never
     * sets playGame. Either flag means the DOS pitch is on screen, so we must
     * use the DOS palette. (DOS menu backgrounds are a separate follow-up.) */
    extern volatile uint16_t _playGame, _playHighlightFlag;
    extern int32_t Pitch_DrawnThisMatch(void);
    extern void    Pitch_ResetDrawn(void);

    /* ... and only once the pitch is actually ON SCREEN, which is later than
     * "a match has started": _playGame is set on the first line of
     * StartMatchSequence, while the frontbuffer still holds the pre-match team
     * line-up that InitGameSaveTeams has yet to fade out. Without this the
     * line-up is displayed through the DOS PITCH palette for those frames --
     * the "distorted VS background for a frame or two" (reported 2026-09-22).
     * The highlights path avoids the same trap by setting its flag after the
     * fade (game_loop.c, ViewHighLightsMain); the live-match path cannot,
     * because _playGame means other things to the game logic, so the display
     * asks the pitch instead. */
    if (!_playGame && !_playHighlightFlag)
        Pitch_ResetDrawn();
    /* SWOS_VSDEBUG=1 counts the frames this gate saves. It is how the bug was
     * proved and is the cheapest regression check for it: on the rig path it
     * reports 1, and through the real menus one per frame of the VS fade. */
    {
        static int32_t dbg = -1, n;
        if (dbg < 0) dbg = getenv("SWOS_VSDEBUG") != NULL;
        if (dbg && _gDosGraphics && (_playGame || _playHighlightFlag)
            && !Pitch_DrawnThisMatch() && ++n <= 20)
            fprintf(stderr, "[vsdebug] blocked the DOS pitch palette before the pitch "
                            "was on screen (#%d)\n", n);
    }
    if (_gDosGraphics && (_playGame || _playHighlightFlag) && Pitch_DrawnThisMatch()) {
        /* The pitch-condition overlay keys off the low byte of
         * pitchNumberAndType (the high byte is which pitch graphic). */
        extern uint16_t _pitchNumberAndType;
        uint8_t rgb[768];
        DosGfx_BuildPalette((int)(_pitchNumberAndType & 0xFF), rgb);
        /* Apply the current fade level so fades work on the DOS palette like the
         * copper path does (g_fadeLevel: 0x80 bright .. 0 black; rgb*level/0x80).
         * DosGfx_BuildPalette rebuilds full-bright RGB each frame, so without
         * this scaling fade in/out had no visible effect on DOS pitches. */
        extern int g_fadeLevel;
        int fl = g_fadeLevel;
        if (fl < 0) fl = 0; else if (fl > 0x80) fl = 0x80;
        for (int i = 0; i < 256; ++i) {
            s_palette[i].r = (uint8_t)((rgb[i * 3 + 0] * fl) >> 7);
            s_palette[i].g = (uint8_t)((rgb[i * 3 + 1] * fl) >> 7);
            s_palette[i].b = (uint8_t)((rgb[i * 3 + 2] * fl) >> 7);
            s_palette[i].a = 255;
        }
        return;
    }
#ifdef AGA
    /* AGA: 256 colours across 8 banks of 32. WriteCopperPalette wrote each
     * bank's 32 value words starting at COP_PAL_Bx_C0_VAL_OFF with a 4-byte
     * stride (copper reg+val pairs), exactly like the OCS block below but for
     * 8 banks. Each value is a 12-bit 0x0RGB word; expand each nibble to 8-bit
     * (*17 maps 0xF→255). Fades are already baked into these copper values. */
    static const uint32_t aga_bank_val_off[8] = {
        COP_PAL_B0_C0_VAL_OFF, COP_PAL_B1_C0_VAL_OFF,
        COP_PAL_B2_C0_VAL_OFF, COP_PAL_B3_C0_VAL_OFF,
        COP_PAL_B4_C0_VAL_OFF, COP_PAL_B5_C0_VAL_OFF,
        COP_PAL_B6_C0_VAL_OFF, COP_PAL_B7_C0_VAL_OFF
    };
    for (int bank = 0; bank < 8; ++bank) {
        const uint8_t *base = _copperListBuffer + aga_bank_val_off[bank];
        for (int j = 0; j < 32; ++j) {
            uint16_t v = *(const uint16_t *)(base + j * 4);
            int idx = bank * 32 + j;
            s_palette[idx].r = (uint8_t)(((v >> 8) & 0x0F) * 17);
            s_palette[idx].g = (uint8_t)(((v >> 4) & 0x0F) * 17);
            s_palette[idx].b = (uint8_t)(((v >> 0) & 0x0F) * 17);
            s_palette[idx].a = 255;
        }
    }
#else
    /* OCS: two palette blocks of 16 colours immediately at known offsets.
     * Each MOVE pair is 4 bytes [reg_word][value_word], we want value_word. */
    const uint16_t *cop = (const uint16_t *)_copperListBuffer;
    /* Bank 0 starts at COP_PAL_B0_C0_VAL_OFF (0x72). Each entry is 4 bytes. */
    const uint16_t *bank0 = (const uint16_t *)(_copperListBuffer + 0x72);
    for (int i = 0; i < 16; ++i) {
        uint16_t v = bank0[i * 2];          /* skip the [reg] word */
        uint8_t  r = (uint8_t)(((v >> 8) & 0x0F) * 17);
        uint8_t  g = (uint8_t)(((v >> 4) & 0x0F) * 17);
        uint8_t  b = (uint8_t)(((v >> 0) & 0x0F) * 17);
        s_palette[i].r = r;
        s_palette[i].g = g;
        s_palette[i].b = b;
        s_palette[i].a = 255;
    }
    (void)cop;
#endif
}

/* ---- 8bpp chunky → RGBA ------------------------------------------- */
/* The frontbuffer is now 1 byte per pixel (palette index). Each frame
 * we walk SCREEN_WIDTH x SCREEN_HEIGHT bytes and look each one up in
 * the current palette to write an ARGB8888 pixel into the streaming
 * SDL texture. Same shape as swos-port-c's `updateScreen`. */
static void chunky_to_rgba(uint32_t *dst, int dst_pitch_pixels)
{
    /* Double-buffer semantics — read the *completed* frame, not the
     * one the game is currently drawing into.
     *
     * `SwapBuffersAndCameraViewState()` runs at each VBlank and flips
     * the two pointers: post-swap, `frontbufferBasePtr` is the next
     * draw target (main thread is about to fill it), and
     * `frontbufferBaseAltPtr` is the just-finished frame. Reading
     * `frontbufferBasePtr` means we're reading the buffer main is
     * writing into — any async timer render or even a slow main-path
     * render will catch it half-complete and tear sprites. Reading
     * `frontbufferBaseAltPtr` gives us a stable completed frame and
     * also eliminates the 1-frame lag that the pre-swap ↔ post-swap
     * pointer aliasing hid. `useAltBaseFlag` inverts this when the
     * game code wants to display the drawing target directly (used by
     * transient overlay paths). */
    const uint8_t *fb;
    if (_usePlaneOffsetFlag != 0)
        fb = _frontbufferMaskBuffer;
    else if (_useAltBaseFlag != 0)
        fb = (const uint8_t *)(uintptr_t)_frontbufferBasePtr;
    else
        fb = (const uint8_t *)(uintptr_t)_frontbufferBaseAltPtr;
    if (!fb) return;

    /* Originally applied the Amiga copper Y offset:
     *     fb += cameraYMod320 * FRONTBUFFER_ROW_STRIDE_BYTES;
     * That simulates the Amiga's bitplane-base-pointer vertical scroll,
     * which the match code uses alongside incremental scroll-blits into
     * the wrap region (lines 200–272 of the 273-line frontbuffer).
     *
     * On SDL we now redraw the entire visible pitch to lines 0–199
     * each frame from the chunky tile bank (pitch.c:DrawChunkyPitch),
     * so applying cameraYMod320 here compounds two different scroll
     * schemes and produces "two pitch views stitched vertically"
     * flicker. Always read from line 0 on SDL; cameraYMod320 is
     * irrelevant to the chunky frontbuffer. */
    (void)_cameraYMod320;

    for (int y = 0; y < _screen_height; ++y) {
        const uint8_t *line = fb + (size_t)y * FRONTBUFFER_ROW_STRIDE_BYTES;
        uint32_t      *out  = dst + (size_t)y * dst_pitch_pixels;
        for (int x = 0; x < _screen_width; ++x) {
            SDL_Color c = s_palette[line[x]];
            out[x] = ((uint32_t)0xFFu << 24) |
                     ((uint32_t)c.r  << 16) |
                     ((uint32_t)c.g  <<  8) |
                     ((uint32_t)c.b  <<  0);
        }
    }
    /* The 8-bit title buffer is never presented by the modern Title UI.
     * Other OpenSWOS menus and the match renderer remain unchanged. */
}

/* Optional debug dump: every N frames write the converted chunky
 * frame to /tmp/swos_frame_NNNN.ppm. Enabled when the env var
 * SWOS_DUMP_FRAMES is set. Useful for headless smoke-testing. */
static int bytes_nonzero(const uint8_t *p, int n)
{
    int k = 0;
    for (int i = 0; i < n; ++i) if (p[i]) ++k;
    return k;
}

/* Legacy framebuffer screenshot writer (F11 / PrintScreen). Called from
 * Platform_RenderFrame while the
 * render mutex is held, so the ARGB buffer is guaranteed consistent.
 * Writes to `swos_shotNNN.png` in the current working directory.
 * PNG (via stb_image_write) is used rather than BMP so review tools
 * can read the file directly without an external converter step. */
extern int stbi_write_png(char const *filename, int w, int h, int comp,
                          const void *data, int stride_in_bytes);

static void write_screenshot(const uint32_t *argb)
{
    /* stb_image_write wants RGBA byte order in memory. Our ARGB8888 SDL
     * buffer stores pixels as 0xAARRGGBB uint32, which on LE is bytes
     * BB,GG,RR,AA — i.e. BGRA in memory. Convert to RGBA before write. */
    const int N = _screen_width * _screen_height;
    uint8_t *rgba = (uint8_t *)malloc((size_t)N * 4);
    if (!rgba) {
        fprintf(stderr, "[screenshot] malloc failed\n");
        return;
    }
    for (int i = 0; i < N; ++i) {
        uint32_t p = argb[i];
        rgba[i * 4 + 0] = (uint8_t)(p >> 16); /* R */
        rgba[i * 4 + 1] = (uint8_t)(p >>  8); /* G */
        rgba[i * 4 + 2] = (uint8_t)(p >>  0); /* B */
        rgba[i * 4 + 3] = 0xFF;               /* A (opaque) */
    }
    char path[64];
    snprintf(path, sizeof(path), "swos_shot%03d.png", s_screenshot_index++);
    if (stbi_write_png(path, _screen_width, _screen_height, 4,
                       rgba, _screen_width * 4))
        fprintf(stderr, "[screenshot] wrote %s\n", path);
    else
        fprintf(stderr, "[screenshot] stbi_write_png %s failed\n", path);
    free(rgba);
}

/* Capture what is actually PRESENTED — not what was drawn into the framebuffer.
 *
 * write_screenshot() reads `fb`, which is UPSTREAM of present_frame_copy, so it
 * cannot see the scale, the sub-pixel shift, the HUD strip or the two-pass
 * path. That blind spot is not hypothetical: a framebuffer screenshot looked
 * perfect while the GPU was drawing nothing at all (11d4918, HUD layer never
 * presented). This reads the render output itself, after every draw and before
 * the swap, so it is the only capture that can verify a present-path change.
 *
 * SWOS_PRESENT_CAPTURE=N writes every Nth frame to swos_presentNNN.png at the
 * OUTPUT resolution (letterbox bars included). */
static void capture_presented_frame(void)
{
    static int mod, count, presented;
    if (s_present_capture <= 0 || count >= 60) return;
    /* SWOS_PRESENT_CAPTURE_FROM=F: start at the F-th presented frame, so the 60 files
     * can be spent late in a run (after a match, say) rather than on the boot. */
    if (++presented < s_present_capture_from) return;
    if (++mod < s_present_capture) return;
    mod = 0;

    int ow = 0, oh = 0;
    if (SDL_GetRendererOutputSize(s_renderer, &ow, &oh) != 0 || ow <= 0 || oh <= 0)
        return;

    /* ABGR8888 is 0xAABBGGRR, i.e. R,G,B,A byte order on a little-endian host —
     * exactly what stb_image_write wants, so no conversion pass. */
    uint8_t *px = (uint8_t *)malloc((size_t)ow * oh * 4);
    if (!px) return;
    if (SDL_RenderReadPixels(s_renderer, NULL, SDL_PIXELFORMAT_ABGR8888, px, ow * 4) == 0) {
        char path[64];
        snprintf(path, sizeof path, "swos_present%03d.png", count++);
        if (stbi_write_png(path, ow, oh, 4, px, ow * 4))
            fprintf(stderr, "[present] wrote %s (%dx%d — the presented pixels)\n", path, ow, oh);
        else
            fprintf(stderr, "[present] stbi_write_png %s failed\n", path);
    } else {
        fprintf(stderr, "[present] SDL_RenderReadPixels failed: %s\n", SDL_GetError());
        s_present_capture = 0;
    }
    free(px);
}

/* F9 screenshots are taken from the final SDL render target after drawing
 * all menu and diagnostic overlays. The legacy swos_shot path remains for
 * PrintScreen/F11, so existing automation is unaffected. */
static void capture_debug_presented_png(void)
{
    int w=0,h=0;
    if (SDL_GetRendererOutputSize(s_renderer,&w,&h)!=0 || w<=0 || h<=0)
        return;
    if ((size_t)w > SIZE_MAX / (size_t)h / 4u) return;
    uint8_t *pixels=(uint8_t*)malloc((size_t)w*(size_t)h*4u);
    if (!pixels) return;
    if (SDL_RenderReadPixels(s_renderer,NULL,SDL_PIXELFORMAT_ABGR8888,
                             pixels,w*4)==0) {
        char filename[64];
        snprintf(filename,sizeof filename,"swos_debug%03d.png",s_screenshot_index++);
        if (stbi_write_png(filename,w,h,4,pixels,w*4))
            fprintf(stderr,"[world-debug] PNG %s (%dx%d)\n",filename,w,h);
        else
            fprintf(stderr,"[world-debug] PNG write failed: %s\n",filename);
    } else {
        fprintf(stderr,"[world-debug] SDL_RenderReadPixels failed: %s\n",SDL_GetError());
    }
    free(pixels);
}

/* Test driver screenshot: the presented frame, taken under the render mutex so
 * it is safe from the main thread and the timer thread alike. */
int Platform_TestScreenshot(const char *name)
{
    int w = 0, h = 0, ok = 0;
    uint8_t *px;
    char path[768];
    const char *dir = getenv("SWOS_TEST_SHOT_DIR");
    if (!s_renderer) return 0;
    SDL_LockMutex(s_render_mtx);
    if (SDL_GetRendererOutputSize(s_renderer, &w, &h) != 0 || w <= 0 || h <= 0 ||
        (size_t)w > SIZE_MAX / (size_t)h / 4u) {
        SDL_UnlockMutex(s_render_mtx);
        return 0;
    }
    px = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
    if (!px) { SDL_UnlockMutex(s_render_mtx); return 0; }
    ok = SDL_RenderReadPixels(s_renderer, NULL, SDL_PIXELFORMAT_ABGR8888, px, w * 4) == 0;
    SDL_UnlockMutex(s_render_mtx);
    if (ok) {
        if (!dir || !*dir) dir = swos_save_dir();
        snprintf(path, sizeof path, "%s/%s.png", dir, name);
        ok = stbi_write_png(path, w, h, 4, px, w * 4);
        fprintf(stderr, "[test-driver] %s %s (%dx%d)\n", ok ? "shot" : "SHOT FAILED", path, w, h);
    } else {
        fprintf(stderr, "[test-driver] SDL_RenderReadPixels failed: %s\n", SDL_GetError());
    }
    free(px);
    return ok;
}

static void maybe_dump_frame(const uint32_t *argb)
{
    if (!s_dump_frames) return;
    int n = s_frame_count++;
    if ((n & 0x0F) != 0) return;            /* every 16th frame */
    if (n > 16 * 24) return;                 /* cap at ~24 dumps */
    char path[64];
    snprintf(path, sizeof(path), "/tmp/swos_frame_%04d.ppm", n);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", _screen_width, _screen_height);
    for (int i = 0; i < _screen_width * _screen_height; ++i) {
        uint32_t p = argb[i];
        uint8_t rgb[3] = { (uint8_t)(p >> 16), (uint8_t)(p >> 8), (uint8_t)p };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);

    /* Single-line summary: count distinct colors on a mid-screen row. */
    int d = 0;
    uint32_t seen[16] = {0}; int sn = 0;
    const uint32_t *mid = argb + (_screen_height / 2) * _screen_width;
    for (int i = 0; i < _screen_width; ++i) {
        uint32_t p = mid[i] & 0xFFFFFF;
        int found = 0;
        for (int j = 0; j < sn; ++j) if (seen[j] == p) { found = 1; break; }
        if (!found && sn < 16) { seen[sn++] = p; ++d; }
    }
    fprintf(stderr, "[dump] frame=%d mid-row-distinct=%d\n", n, d);
}

/* ---- Per-frame pump (no pacing). May be called from any thread.
 * The s_render_mtx serializes the renderer + texture access between
 * the game (main) thread and the SDL_AddTimer thread. */
/* Drain SDL's event queue. Called from both the main thread (via
 * Platform_VBlank from WaitForVSync) AND the SDL_Timer thread. The
 * loader-intro spin loops on currentGameTick and never touches
 * WaitForVSync, so main-thread-only polling misses the X-button
 * SDL_QUIT during the intro. In practice SDL_PollEvent is safe to
 * call from multiple threads: the queue is internally locked, events
 * are consumed by whichever pump grabs them first, and Platform_RequestQuit
 * is safe from any thread. */
/* Keys already down during a busy CE advance must not replay through OS repeats. */
static uint8_t s_forward_suppressed_repeat[SDL_NUM_SCANCODES];
static void pump_events_any_thread(void)
{
    SDL_Event ev;
    TestDriver_Pump();               /* no-op unless SWOS_TEST_DRIVER is set */
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
        case SDL_QUIT:
            Platform_RequestQuit();
            /* Hide the window immediately so the main-menu unwind
             * after a mid-match X-press happens off-screen instead
             * of flashing the menu UI for a frame or two. The audio
             * gate in TryPlayMusic stops the menu music from
             * starting; this kills the visual half. */
            if (s_window) SDL_HideWindow(s_window);
            /* Pause + clear audio at the driver. SDL queues ~80-250 ms
             * of samples ahead of the playback cursor, so without this
             * the crowd chant or whatever's playing leaks past the X
             * click while the game loop unwinds. */
            AudioSDL_PauseAndClear();
            break;
        case SDL_WINDOWEVENT:
            if (ev.window.event == SDL_WINDOWEVENT_CLOSE) {
                Platform_RequestQuit();
                if (s_window) SDL_HideWindow(s_window);
                AudioSDL_PauseAndClear();
            } else if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                /* Alt-Tab takes focus before SDL delivers KEYUP for the
                 * Alt that triggered the switch — so without clearing
                 * here our keyState[AKEY_LALT] / keyBuffer FIFO entry
                 * stay "pressed" indefinitely. On focus return the
                 * loader-intro key-skip and the menu fire-poll see that
                 * stuck press and (a) skip the intro and (b) fire the
                 * highlighted menu entry. Drop everything; new presses
                 * after focus returns will repopulate via KEYDOWN. */
                InputSDL_ClearKeyState();
            } else if (ev.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                /* Defence-in-depth: also clear on regain in case any
                 * KEYDOWN slipped in between FOCUS_LOST and the actual
                 * loss of input focus. Cheap to do. */
                InputSDL_ClearKeyState();
            }
            break;
        case SDL_KEYDOWN:
            if((unsigned)ev.key.keysym.scancode<SDL_NUM_SCANCODES){
                const unsigned sc=(unsigned)ev.key.keysym.scancode;
                if(ev.key.repeat && s_forward_suppressed_repeat[sc])continue;
                if(!ev.key.repeat)s_forward_suppressed_repeat[sc]=0;
            }
            /* ESC at the top-level main menu quits the game; everywhere
             * else it stays passed through to the menu/game-loop layer
             * (in-game pause/end-match menu, sub-menus' EXIT, etc.). */
            if (ev.key.repeat == 0 && ev.key.keysym.sym == SDLK_ESCAPE) {
                if (expanded_title_main_active()) {
                    /* BACK in CLASSIC MODES; EXIT in the first level. */
                    Expanded_TitleMenu_QueueBack();
                    continue;
                }
            }
            if (ev.key.repeat == 0 && ev.key.keysym.sym == SDLK_F12) {
                s_world_debug_visible = !s_world_debug_visible;
                continue;
            }
            if (ev.key.repeat == 0 && ev.key.keysym.sym == SDLK_F9) {
                /* Capture final renderer output, including the diagnostic.
                 * Old framebuffer shots cannot capture SDL overlay layers. */
                s_debug_capture_request = 1;
                continue;
            }
            if (ev.key.repeat == 0 && s_world_debug_visible) {
                SDL_Keycode code = ev.key.keysym.sym;
                if (code == SDLK_h) {
                    s_world_perf_page=2;
                    continue;
                }
                if (code == SDLK_9 || code == SDLK_KP_9) {
                    s_world_perf_page=1;
                    continue;
                }
                if (code == SDLK_0 || code == SDLK_KP_0) {
                    s_world_perf_page=0;
                    continue;
                }
                if (code == SDLK_s) {
                    SDL_AtomicSet(&s_debug_strength_visible,!SDL_AtomicGet(&s_debug_strength_visible));
                    continue;
                }
                if (code == SDLK_o) {
                    /* One-shot +7 civil days: event pump only ARMS,
                     * never generates a club, OG match or offer here. */
                    (void)ExpandedDebug_OfferWeekToggle();
                    continue;
                }
                if (code == SDLK_7 || code == SDLK_KP_7) {
                    /* Arm, don't mutate modal menus inside SDL_PollEvent.
                     * Next UNEMPLOYED/FORWARD TIME uses the same world tick. */
                    extern void Expanded_DebugArmFiveYearUnemployment(void);
                    Expanded_DebugArmFiveYearUnemployment();
                    continue;
                }
                if (code == SDLK_8 || code == SDLK_KP_8) {
                    /* 70 genuine OG season transitions on the next
                     * UNEMPLOYED/FORWARD TIME, never in the event pump. */
                    extern void Expanded_DebugArmSeventyYearOG(void);
                    Expanded_DebugArmSeventyYearOG();
                    continue;
                }
                if (code == SDLK_n && expanded_title_main_active()) {
                    extern void Expanded_TitleMenu_QueueNewCareerDebug(void);
                    Expanded_TitleMenu_QueueNewCareerDebug();
                    continue;
                }
                if (code == SDLK_1 || code == SDLK_KP_1) {
                    ExpandedDebug_ToggleWin();
                    continue;
                }
                if (code == SDLK_2 || code == SDLK_KP_2) {
                    ExpandedDebug_ToggleLose();
                    continue;
                }
                if (code == SDLK_3 || code == SDLK_KP_3) {
                    ExpandedDebug_ToggleSack();
                    continue;
                }
                if (code == SDLK_4 || code == SDLK_KP_4) {
                    ExpandedDebug_ToggleDraw();
                    continue;
                }
                if (code == SDLK_6 || code == SDLK_KP_6) {
                    extern volatile uint16_t _playGame;
                    extern uint16_t _gameType;
                    const int mode=ExpandedDebug_ResultMode();
                    if(_playGame && _gameType==4 &&
                       (mode==1 || mode==2 || mode==4)) {
                        s_debug_quick_end_requested=1;
                        s_debug_match_fast=0;
                        fprintf(stderr,"[match-debug] quick finish requested "
                          "via native ESC; selected result mode=%d\n",mode);
                    } else
                        fprintf(stderr,"[match-debug] quick finish requires "
                          "a career match plus F12+1 WIN / 2 LOSE / 4 DRAW\n");
                    continue;
                }
                if (code == SDLK_5 || code == SDLK_KP_5) {
                    extern volatile uint16_t _playGame;
                    extern uint16_t _gameType;
                    if (_playGame && _gameType==4) {
                        s_debug_match_fast=!s_debug_match_fast;
                        s_debug_fast_frame=0;
                        fprintf(stderr,"[match-debug] real frame pacing x%d\n",
                                s_debug_match_fast?4:1);
                    }
                    continue;
                }
            }
            if (ev.key.repeat == 0 &&
                (ev.key.keysym.sym == SDLK_F11 ||
                 ev.key.keysym.sym == SDLK_PRINTSCREEN)) {
                s_screenshot_request = 1;
            }
            /* Alt+Enter: toggle fullscreen. Swallow the event so it
             * doesn't also reach the menu input layer as ENTER (which
             * would fire the currently-selected button). */
            if (ev.key.repeat == 0 &&
                (ev.key.keysym.sym == SDLK_RETURN ||
                 ev.key.keysym.sym == SDLK_KP_ENTER) &&
                (ev.key.keysym.mod & KMOD_ALT)) {
                Platform_ToggleFullscreen();
                continue;
            }
            /* +/- keys: cycle the windowed scale 1..4. Both the typing-
             * row keys and the keypad ones work. SDLK_EQUALS is the
             * same physical key as SDLK_PLUS on most layouts (US),
             * so we accept either. Swallowed so they don't reach the
             * menu/game layer. No-op while fullscreen (the runtime
             * scaler ignores the size change). Not while a name is being
             * typed: '-' is a letter there. */
            if (ev.key.repeat == 0 && !_gTextInputActive &&
                (ev.key.keysym.sym == SDLK_EQUALS ||
                 ev.key.keysym.sym == SDLK_PLUS   ||
                 ev.key.keysym.sym == SDLK_KP_PLUS)) {
                Platform_SetWindowScale(s_win_scale_current + 1);
                continue;
            }
            if (ev.key.repeat == 0 && !_gTextInputActive &&
                (ev.key.keysym.sym == SDLK_MINUS ||
                 ev.key.keysym.sym == SDLK_KP_MINUS)) {
                Platform_SetWindowScale(s_win_scale_current - 1);
                continue;
            }
            /* Arcade cabinet inputs (MAME convention): 5 = coin P1, 6 = coin P2,
             * F2 = service, 1 = P1 start, 2 = P2 start. Only when arcade mode is
             * on; swallowed so they don't also reach the game/menu layer. */
            {
                extern int _gArcadeMode;
                if (ev.key.repeat == 0 && _gArcadeMode) {
                    SDL_Keycode k = ev.key.keysym.sym;
                    if (k == s_arcade_key_p1_credit) { s_arcade_coin1++;   continue; }
                    if (k == s_arcade_key_p2_credit) { s_arcade_coin2++;   continue; }
                    if (k == s_arcade_key_service)   { s_arcade_service++; continue; }
                    if (k == s_arcade_key_p1_start)  { s_arcade_start1++;  continue; }
                    if (k == s_arcade_key_p2_start)  { s_arcade_start2++;  continue; }
                }
            }
            /* fallthrough */
        case SDL_KEYUP:
        case SDL_TEXTINPUT:             /* (a password's characters: InputSDL_RawText) */
        case SDL_CONTROLLERBUTTONDOWN:
            if(ev.type==SDL_CONTROLLERBUTTONDOWN && Expanded_NewCareer_InputActive() && ev.cbutton.button==SDL_CONTROLLER_BUTTON_B) {
                Expanded_NewCareer_Back();continue;
            }
            if (ev.type==SDL_CONTROLLERBUTTONDOWN &&
                expanded_title_main_active() &&
                ev.cbutton.button==SDL_CONTROLLER_BUTTON_B) {
                if (Expanded_TitleMenu_Level() == 1) Expanded_TitleMenu_QueueBack();
                continue;
            }
            /* fallthrough */
        case SDL_CONTROLLERBUTTONUP:
        case SDL_CONTROLLERAXISMOTION:
        case SDL_CONTROLLERDEVICEADDED:
        case SDL_CONTROLLERDEVICEREMOVED:
        case SDL_JOYDEVICEADDED:
        case SDL_JOYDEVICEREMOVED:
            InputSDL_HandleEvent(&ev);
            break;
        /* Mouse never dispatches a game action (including title, editor,
         * right-click BACK and all overlays). SDL window CLOSE/FOCUS events
         * above are OS controls and remain enabled. */
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
        case SDL_MOUSEMOTION:
        case SDL_MOUSEWHEEL:
            break;
        default:
            break;
        }
    }
    InputSDL_PostFrame();
}

/* Lightweight pump used by the tick timer when the main thread is
 * rendering — only services window/quit events and hotkeys. Leaves game
 * input (keydown/keyup into keyState + InputSDL_PostFrame) to the main
 * thread so the 50 Hz timer thread doesn't race with it. */
static void pump_quit_only(void)
{
    SDL_Event ev;
    while (SDL_PeepEvents(&ev, 1, SDL_GETEVENT,
                          SDL_QUIT, SDL_QUIT) > 0) {
        Platform_RequestQuit();
        AudioSDL_PauseAndClear();
    }
    while (SDL_PeepEvents(&ev, 1, SDL_GETEVENT,
                          SDL_WINDOWEVENT, SDL_WINDOWEVENT) > 0) {
        if (ev.window.event == SDL_WINDOWEVENT_CLOSE)
            Platform_RequestQuit();
    }
}

/* ---- Sub-pixel scroll presentation ---------------------------------------
 * The game draws at the INTEGER camera position, so a true scroll velocity of
 * 1.5 px/frame renders as an alternating 1,2,1,2 px step (38% of consecutive
 * moving frames change step size — measured on the corpus). Shifting the
 * finished frame by the fractional remainder makes that motion continuous.
 * Everything on screen is drawn relative to the camera, so ONE uniform shift
 * is correct for the whole scene; camera.c publishes the residual.
 *
 * TWO things this must not break:
 *
 * 1. ONE upload, ONE main copy. A previous release tanked on Windows/D3D
 *    because of how the frame reached the GPU; the fix was the single bulk
 *    SDL_UpdateTexture from cached RAM above. This adds no upload and no
 *    per-pixel work — just a float dest rect on the same copy.
 *
 * 2. NO BLUR. We render nearest-neighbour (SDL_HINT_RENDER_SCALE_QUALITY "0")
 *    and a fractional dest under nearest would either snap back to whole
 *    source pixels or, with linear filtering, smear the pixel art. So the
 *    shift is QUANTISED TO WHOLE OUTPUT PIXELS: at integer scale N we get
 *    N steps per source pixel, exactly representable, still crisp. On a 4-5x
 *    window that is a 4-5x finer scroll than today for free.
 *
 * The shift uncovers a sliver at the trailing edge (< 1 source pixel wide).
 * It is filled by re-copying the edge column/row into it — clamp-to-edge, and
 * visually indistinguishable from the neighbouring pixels. Stretching the main
 * rect instead would make nearest duplicate an interior column whose position
 * moves with the fraction, i.e. a shimmer. */
/* camera.c, SDL-only — declared here rather than pulling in game_types.h,
 * which this file deliberately does not include. */
extern int Render_ScrollSubpixel(uint16_t *fx, uint16_t *fy);

/* Compose this frame's HUD into the texture's scratch strip, in the SAME cached
 * RAM buffer the world was just converted into, so it goes to the GPU in the one
 * upload below. Palette index 0 becomes alpha 0, which is what keeps this a real
 * overlay rather than a box stamped on the pitch.
 *
 * ONE UPLOAD is the rule here. Per-pixel work belongs in cached RAM and the frame
 * reaches the GPU in a single SDL_UpdateTexture -- writing the mapped texture
 * directly is ~100x slower on D3D11 and once cost 43 ms/frame (see s_frame_rgba).
 * An overlay in its own texture meant a second upload every frame; folding it into
 * the strip keeps the upload count at one and costs only the extra rows it uses.
 *
 * Returns the number of scratch rows used, so the upload can cover exactly
 * PLATFORM_SCREEN_H + that and no more. */
static int compose_hud_strip(uint32_t *fb, int fbpx)
{
    s_hud_strip_w = s_hud_strip_h = 0;
    if (!hud_layer_pending()) return 0;

    const int x0 = s_hud_x0, y0 = s_hud_y0;
    const int rw = s_hud_x1 - x0, rh = s_hud_y1 - y0;
    if (rw <= 0 || rh <= 0 || rh > PLATFORM_SCREEN_H || rw > fbpx) return 0;

    for (int y = 0; y < rh; y++) {
        const uint8_t *src = s_hud_layer + (size_t)(y0 + y) * _screen_width + x0;
        uint32_t      *dst = fb + (size_t)(PLATFORM_SCREEN_H + y) * fbpx;
        for (int x = 0; x < rw; x++) {
            uint8_t ci = src[x];
            if (ci) {
                SDL_Color c = s_palette[ci];
                dst[x] = ((uint32_t)0xFFu << 24) | ((uint32_t)c.r << 16) |
                         ((uint32_t)c.g << 8)    | (uint32_t)c.b;
            } else {
                dst[x] = 0u;            /* index 0 = transparent */
            }
        }
    }
    s_hud_strip_w = rw; s_hud_strip_h = rh;
    s_hud_dst_x   = x0; s_hud_dst_y   = y0;
    return rh;
}

/* Draw the HUD strip back to its screen position, UNSHIFTED -- the whole point
 * of the layer. Same texture as the world, so no extra upload; blending is
 * enabled only for this draw so the opaque world copy stays on the fast path.
 *
 * `n` is the whole-number source->destination scale of whatever we are drawing
 * into: 1 when that is the screen (SDL's logical size does the scaling for us),
 * or the pre-scale factor when it is the two-pass render target. */
static void present_hud_strip(SDL_Texture *tex, int n)
{
    if (s_hud_strip_w <= 0) return;
    SDL_Rect src = { 0, PLATFORM_SCREEN_H, s_hud_strip_w, s_hud_strip_h };
    SDL_Rect dst = { s_hud_dst_x * n, s_hud_dst_y * n,
                     s_hud_strip_w * n, s_hud_strip_h * n };
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_RenderCopy(s_renderer, tex, &src, &dst);
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);
}

/* Draw the world -- shifted by the sub-pixel remainder -- and then the HUD on
 * top of it, unshifted, into whatever is currently the render target.
 *
 * `n` is that target's whole-number scale (1 = straight to the screen). qx/qy
 * are the shift ALREADY quantised, in the destination's own units. */
static void draw_world_and_hud(SDL_Texture *tex, int n, float qx, float qy)
{
    const float w = (float)(_screen_width * n);
    const float h = (float)(_screen_height * n);

    /* The texture is TALLER than the screen (PLATFORM_TEX_H) -- the rows below
     * hold the HUD scratch strip -- so every world draw must name the visible
     * region explicitly. A NULL src would stretch the strip into the picture. */
    const SDL_Rect worldSrc = { 0, 0, _screen_width, _screen_height };

    /* The new Title is RGB/RGBA directly on SDL2 and NEVER composites the
     * old menu or backdrop. This branch precedes native menu presentation
     * and applies even when widescreen stretch was not selected. */
    if(Expanded_WorldMap_DrawRoot(s_renderer,w,h))return;
    if (Expanded_NewCareer_Active()) {
        Expanded_NewCareer_Draw(s_renderer,w,h);return;
    }
    if (expanded_title_main_active()) {
        Expanded_TitleOverlay_Draw(s_renderer,w,h);
        return;
    }

    /* 0.10.24: fill the entire 4K/16:9 screen with the APPROVED 320x256
     * Expanded artwork, not the unrelated 336x272 SWOS map/crest underneath.
     * Do it at presentation time, so all native drawing, selection outlines,
     * joypad navigation and partial redraws keep their original coordinates.
     * The match renderer is unaffected (GameLoop resets this flag). */
    if (s_stretch && s_menu_art_fullscreen && _screen_width == 336 &&
        _screen_height == 272) {
        const SDL_Rect menuSrc = { 0, 0, 320, 256 };
        if (n == 1)
            SDL_RenderCopy(s_renderer, tex, &menuSrc, NULL);
        else {
            SDL_FRect menuDst = { 0.0f, 0.0f, w, h };
            SDL_RenderCopyF(s_renderer, tex, &menuSrc, &menuDst);
        }
        Expanded_NewCareer_DrawNationalityFlags(s_renderer,w/320.f,h/256.f);
        Expanded_NationRanking_DrawShiny(s_renderer,w/320.f,h/256.f);
        Expanded_RegionMap_DrawNativeFlags(s_renderer,w/320.f,h/256.f);
        return; /* no old HUD or scrolling fringe over menu artwork */
    }

    if (qx == 0.0f && qy == 0.0f) {
        if (n == 1) {
            SDL_RenderCopy(s_renderer, tex, &worldSrc, NULL);   /* unchanged fast path */
        } else {
            SDL_FRect d = { 0.0f, 0.0f, w, h };
            SDL_RenderCopyF(s_renderer, tex, &worldSrc, &d);
        }
        present_hud_strip(tex, n);
        Expanded_NewCareer_DrawNationalityFlags(s_renderer,(float)n,(float)n);
        Expanded_NationRanking_DrawShiny(s_renderer,(float)n,(float)n);
        Expanded_RegionMap_DrawNativeFlags(s_renderer,(float)n,(float)n);
        return;
    }

    /* The frame was drawn at floor(camera); the true camera is that much
     * further along, so the picture belongs that much further BACK. */
    SDL_FRect dst = { -qx, -qy, w, h };
    SDL_RenderCopyF(s_renderer, tex, &worldSrc, &dst);

    if (qx > 0.0f) {                    /* right sliver: clamp the last column */
        SDL_Rect  src = { _screen_width - 1, 0, 1, _screen_height };
        SDL_FRect d   = { w - qx, -qy, qx, h + qy };
        SDL_RenderCopyF(s_renderer, tex, &src, &d);
    }
    if (qy > 0.0f) {                    /* bottom sliver: clamp the last row */
        SDL_Rect  src = { 0, _screen_height - 1, _screen_width, 1 };
        SDL_FRect d   = { -qx, h - qy, w + qx, qy };
        SDL_RenderCopyF(s_renderer, tex, &src, &d);
    }

    /* The HUD goes on LAST and UNSHIFTED -- the whole point of the layer. */
    present_hud_strip(tex, n);
}

/* The whole number to pre-multiply the frame by before the final resample, or
 * 0 to skip the two-pass path entirely. See the s_scale_target comment block.
 *
 * 0 when the output is already a whole multiple of the logical size, which is
 * every windowed scale -- nearest is exact there and the extra pass would only
 * cost a blit. Rounding to NEAREST rather than up keeps the leftover fraction
 * as close to 1:1 as possible (5.29 -> 5 resamples by 1.06, not 6 -> 0.88). */
static int scale_pass_factor(void)
{
    if (!s_scaling_smooth || !s_scale_targets_ok) return 0;

    /* HARDWARE ONLY. On a GPU pass 1 is one blit the driver runs asynchronously.
     * On the software renderer it is real CPU work in the calling thread, and
     * measured here it costs 2.0 ms/frame at 3440x1440 against 0.006 ms for the
     * single copy (SDL defers the single copy to RenderPresent; a render target
     * cannot be deferred) — 10% of a 20 ms frame before pass 2's linear resample
     * is even counted. The software renderer is the fallback for hosts where the
     * hardware path already misbehaves; it does not get to pay for this. */
    if (!s_renderer_is_hw) return 0;

    float sx = 1.0f, sy = 1.0f;
    SDL_RenderGetScale(s_renderer, &sx, &sy);

    /* Below 1.5x there is not enough output resolution for the pre-scale to
     * buy anything, and at 1x it would only blur. */
    if (sx < 1.5f || sy < 1.5f) return 0;

    /* Already whole on both axes? Then the plain copy is already exact. */
    if (SDL_fabsf(sx - SDL_floorf(sx + 0.5f)) < 0.001f &&
        SDL_fabsf(sy - SDL_floorf(sy + 0.5f)) < 0.001f) return 0;

    float s = (sx > sy) ? sx : sy;
    int   n = (int)SDL_floorf(s + 0.5f);
    if (n < 2) n = 2;
    if (n > 8) n = 8;                   /* 8x of 672x272 is a 46 MB target; enough */
    return n;
}

/* The pass-1 target at factor `n`, rebuilt when `n` changes (a resize or a
 * fullscreen toggle moves the output scale). NULL disables the two-pass path
 * for the rest of the run -- a backend that cannot give us one now will not
 * start being able to. */
static SDL_Texture *scale_target_for(int n)
{
    /* ...or when the PICTURE changes size: a DOS-view match is 320x200 where the menus
     * are 336x272. Keyed on the factor alone, a window where both round to the same
     * one (640x480 stretched: 1.9 and 2.4) kept the menus' target -- the match was
     * drawn into its top-left corner, with the last menu still showing around it
     * (ReportBot 0029's follow-up). */
    static int target_w, target_h;
    if (s_scale_target && s_scale_n == n &&
        target_w == _screen_width && target_h == _screen_height) return s_scale_target;

    if (s_scale_target) {
        SDL_DestroyTexture(s_scale_target);
        s_scale_target = NULL;
        s_scale_n      = 0;
    }

    SDL_Texture *t = SDL_CreateTexture(s_renderer, SDL_PIXELFORMAT_ARGB8888,
                                       SDL_TEXTUREACCESS_TARGET,
                                       _screen_width * n, _screen_height * n);
    if (!t) {
        fprintf(stderr, "[render] scaling=smooth: %dx%d render target failed (%s) "
                        "— falling back to the single nearest copy\n",
                _screen_width * n, _screen_height * n, SDL_GetError());
        s_scale_targets_ok = 0;
        return NULL;
    }
    /* LINEAR is the whole point: pass 2 resamples the leftover fraction. The
     * frame textures stay NEAREST -- pass 1 hits them at exactly n, so nearest
     * is not an approximation there, it is the correct answer. */
    SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);

    s_scale_target = t;
    s_scale_n      = n;
    target_w       = _screen_width;
    target_h       = _screen_height;
    if (!s_scale_logged) {
        float sx = 1.0f, sy = 1.0f;
        SDL_RenderGetScale(s_renderer, &sx, &sy);
        fprintf(stderr, "[render] scaling=smooth: output scale %.3fx%.3f is not whole — "
                        "pre-scaling %dx (target %dx%d), then resampling %.3f\n",
                sx, sy, n, _screen_width * n, _screen_height * n, sx / (float)n);
        s_scale_logged = 1;
    }
    return t;
}

static void present_frame_copy(SDL_Texture *tex)
{
    uint16_t fx = 0, fy = 0;
    int shift = s_subpixel_scroll && Render_ScrollSubpixel(&fx, &fy) && (fx || fy);

    int          n  = scale_pass_factor();
    SDL_Texture *rt = n ? scale_target_for(n) : NULL;

    if (rt && SDL_SetRenderTarget(s_renderer, rt) == 0) {
        /* Pass 1. The shift quantises to whole TARGET pixels, i.e. 1/n of a
         * source pixel -- finer than the old floor(outputScale) steps, and
         * exact rather than a fraction that has to survive another scale. */
        float qx = 0.0f, qy = 0.0f;
        if (shift) {
            qx = SDL_floorf((float)fx / 65536.0f * (float)n + 0.5f);
            qy = SDL_floorf((float)fy / 65536.0f * (float)n + 0.5f);
        }
        draw_world_and_hud(tex, n, qx, qy);

        /* Pass 2. Back on the screen SDL restores the logical size it saved
         * when we set the target, so the aspect and letterbox behave exactly
         * as they did before this path existed. */
        SDL_SetRenderTarget(s_renderer, NULL);
        SDL_RenderCopy(s_renderer, rt, NULL, NULL);
        return;
    }
    if (rt) SDL_SetRenderTarget(s_renderer, NULL);   /* the set failed — undo it */

    /* Single-pass: the original path, unchanged.
     *
     * Below 2x there is NO sub-pixel resolution -- the quantiser could only
     * return 0 or a whole pixel, which does not smooth anything. It merely
     * rounds the camera instead of flooring it, and rounding shifts the phase
     * of the 1,2,1,2 pattern without making it any more even, while still
     * costing the trailing-edge sliver. So leave 1x completely alone. */
    float sx = 1.0f, sy = 1.0f, qx = 0.0f, qy = 0.0f;
    SDL_RenderGetScale(s_renderer, &sx, &sy);
    if (shift) {
        if (sx >= 2.0f) qx = SDL_floorf((float)fx / 65536.0f * sx + 0.5f) / sx;
        if (sy >= 2.0f) qy = SDL_floorf((float)fy / 65536.0f * sy + 0.5f) / sy;
    }
    draw_world_and_hud(tex, 1, qx, qy);
}

/* Screenshots and frame dumps read the FRAMEBUFFER, which no longer contains
 * the HUD — it lives in the overlay and is composited by the GPU at present
 * time. Paste it back into a throwaway copy so a capture still looks like the
 * screen. A copy, not fb itself: compositing in place would put the HUD in the
 * world texture as well, and it would then be drawn twice — once shifted,
 * once not — as a ghost. Captures are rare, so the allocation is free.
 * Returns fb unchanged when there is nothing to composite; free via
 * screenshot_frame_release. */
static uint32_t *screenshot_frame_with_hud(uint32_t *fb)
{
    if (!hud_layer_pending()) return fb;
    /* Only the visible frame, not the scratch strip below it. */
    size_t n = (size_t)_screen_width * _screen_height;
    uint32_t *tmp = (uint32_t *)SDL_malloc(n * 4);
    if (!tmp) return fb;                       /* capture without the HUD */
    SDL_memcpy(tmp, fb, n * 4);
    for (int y = s_hud_y0; y < s_hud_y1; y++) {
        const uint8_t *src = s_hud_layer + (size_t)y * _screen_width;
        uint32_t      *dst = tmp + (size_t)y * _screen_width;
        for (int x = s_hud_x0; x < s_hud_x1; x++) {
            uint8_t ci = src[x];
            if (!ci) continue;
            SDL_Color c = s_palette[ci];
            dst[x] = ((uint32_t)0xFFu << 24) | ((uint32_t)c.r << 16) |
                     ((uint32_t)c.g << 8)    | (uint32_t)c.b;
        }
    }
    return tmp;
}

static void screenshot_frame_release(uint32_t *shot, uint32_t *fb)
{
    if (shot != fb) SDL_free(shot);
}

/* A compact 5x7 glyph set for the overlay. No SDL_ttf dependency and no
 * embedded text in the background image. Draws in native logical coords. */
static const uint8_t splash_glyphs[][7]={
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, /* 0 */
    {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, /* 1 */
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, /* 2 */
    {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}, /* 3 */
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, /* 4 */
    {0x1F,0x10,0x10,0x1E,0x01,0x01,0x1E}, /* 5 */
    {0x0E,0x10,0x10,0x1E,0x11,0x11,0x0E}, /* 6 */
    {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, /* 7 */
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, /* 8 */
    {0x0E,0x11,0x11,0x0F,0x01,0x01,0x0E}, /* 9 */
    {0x11,0x13,0x02,0x04,0x08,0x19,0x11}, /* % */
    {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, /* A */
    {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, /* L */
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, /* O */
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, /* G */
    {0x11,0x19,0x15,0x15,0x13,0x11,0x11}, /* N */
    {0x1F,0x04,0x04,0x04,0x04,0x04,0x1F}, /* I */
    {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}, /* D */
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}, /* . */
    {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, /* P */
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, /* U */
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, /* S */
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, /* E */
    {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, /* T */
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, /* C */
    {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, /* R */
    {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, /* H */
    {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}, /* : */
    {0x01,0x02,0x02,0x04,0x08,0x08,0x10}, /* / */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* space */
    {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, /* B */
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, /* M */
    {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, /* X */
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, /* F */
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, /* K */
    {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, /* V */
    {0x11,0x11,0x11,0x15,0x15,0x15,0x0A}, /* W */
    {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, /* Y */
    {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, /* Z */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}, /* _ */
    {0x10,0x08,0x04,0x02,0x04,0x08,0x10}, /* > */
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, /* Q */
    {0x07,0x02,0x02,0x02,0x12,0x12,0x0C}, /* J */
    {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, /* + */
    {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, /* ( */
    {0x08,0x04,0x02,0x02,0x02,0x04,0x08}, /* ) */
};
static int splash_glyph_index(char c)
{
    if(c>='0' && c<='9')return c-'0';
    switch(c){case '%':return 10;case 'A':return 11;case 'L':return 12;case 'O':return 13;
      case 'G':return 14;case 'N':return 15;case 'I':return 16;
      case 'D':return 17;case '.':return 18;case 'P':return 19;case 'U':return 20;
      case 'S':return 21;case 'E':return 22;case 'T':return 23;case 'C':return 24;
      case 'R':return 25;case 'H':return 26;case ':':return 27;case '/':return 28;
      case ' ':return 29;case 'B':return 30;case 'M':return 31;case 'X':return 32;
      case 'F':return 33;case 'K':return 34;case 'V':return 35;
      case 'W':return 36;case 'Y':return 37;case 'Z':return 38;
      case '_':return 39;case '>':return 40;case 'Q':return 41;
      case 'J':return 42;case '+':return 43;case '(':return 44;
      case ')':return 45;
      default:return -1;}
}
static void splash_text(int x,int y,const char *txt)
{
    SDL_SetRenderDrawColor(s_renderer,255,255,255,255);
    for(const char *p=txt;*p;p++,x+=7) {
        int g=splash_glyph_index(*p);
        if(g<0)continue;
        for(int row=0;row<7;row++)for(int col=0;col<5;col++)
            if(splash_glyphs[g][row]&(1u<<(4-col))) {
                SDL_Rect dot={x+col,y+row,1,1};SDL_RenderFillRect(s_renderer,&dot);
            }
    }
}
/* RGB-tinted pixel diagnostic; keep the approved loading text unchanged. */
static void splash_text_tinted(int x,int y,const char *txt,
                               Uint8 red,Uint8 green,Uint8 blue)
{
    SDL_SetRenderDrawColor(s_renderer,red,green,blue,255);
    for(const char *p=txt;*p;p++,x+=7) {
        int g=splash_glyph_index(*p);
        if (g<0) {
            if (*p=='-') {
                SDL_Rect dash={x+1,y+3,4,1};
                SDL_RenderFillRect(s_renderer,&dash);
            }
            continue;
        }
        for(int row=0;row<7;row++)for(int col=0;col<5;col++)
            if(splash_glyphs[g][row]&(1u<<(4-col))) {
                SDL_Rect dot={x+col,y+row,1,1};
                SDL_RenderFillRect(s_renderer,&dot);
            }
    }
}
/* Renderer only reads the atomic, game-thread-published diagnostic. No OG calls. */
static void draw_og_strength_overlay(void)
{
    extern volatile uintptr_t _currentMenuPtr;
    extern uint8_t _diyLeagueTournamentMenu[],_diyCupMenu[],_playMatchMenu[],_editTacticsMenu[];
    extern volatile uint16_t _playGame, _playHighlightFlag;
    if (_playGame || _playHighlightFlag || s_expandedSplashActive ||
        SDL_AtomicGet(&s_strength_transition)) return;
    const int board=SDL_AtomicGet(&s_debug_strength_board);
    if(!SDL_AtomicGet(&s_debug_strength_visible) || s_world_debug_visible ||
       !s_renderer || (board<1 || board>4) ||
       _currentMenuPtr!=(uintptr_t)(board==1?_diyLeagueTournamentMenu:board==2?_diyCupMenu:board==3?_playMatchMenu:_editTacticsMenu))return;
    for(unsigned i=0;i<2u;++i){
        const int xy=SDL_AtomicGet(&s_debug_strength_xy[i]);
        const int v=SDL_AtomicGet(&s_debug_strength_value[i]);
        char s[8];int x=xy&511,y=(xy>>9)&511;
        if(!xy)continue;
        if(s_stretch && s_menu_art_fullscreen && _screen_width==336 && _screen_height==272){
            x=x*336/320;y=y*272/256;
        }
        if(v<0)snprintf(s,sizeof s,"--");
        else if(v>=1000){unsigned xv=(unsigned)(v-1000);snprintf(s,sizeof s,"%u/%u",(xv>>8)&255u,xv&255u);}
        else snprintf(s,sizeof s,"%u",(unsigned)v);
        x-=(int)(strlen(s)*7u-2u)/2;
        if(x>=0 && x+7*(int)strlen(s)<_screen_width && y>=0 && y+7<_screen_height)
            splash_text_tinted(x,y,s,255,230,90);
    }
}
/* During the historical catch-up, hide native standings as they are
 * recalculated. We are still running the original competition handlers
 * underneath; render a stable, opaque progress view at PRESENT time only.
 * F12 diagnostics remain drawn above this mask. No new frontend assets. */
/* Only one static status frame is presented for the entire catch-up.
 * The original menu callbacks still update the software state, but SDL
 * does not upload or present every intermediate league table. */
static int s_catchup_static_presented;
static Uint32 s_catchup_started_ms;
static uint32_t s_catchup_hidden_frames,s_catchup_duration_ms;
uint32_t Platform_CatchupHiddenFrames(void) {return s_catchup_hidden_frames;}
uint32_t Platform_CatchupDurationMs(void) {return s_catchup_duration_ms;}
static void draw_midseason_catchup_overlay(void)
{
    if (!Expanded_MidseasonJoin_Active() || !s_renderer) return;
    int oldw=0,oldh=0;
    float oldsx=1.0f,oldsy=1.0f;
    SDL_Rect oldvp;
    SDL_BlendMode oldblend;
    SDL_RenderGetLogicalSize(s_renderer,&oldw,&oldh);
    SDL_RenderGetScale(s_renderer,&oldsx,&oldsy);
    SDL_RenderGetViewport(s_renderer,&oldvp);
    SDL_GetRenderDrawBlendMode(s_renderer,&oldblend);

    SDL_RenderSetLogicalSize(s_renderer,960,540);
    SDL_SetRenderDrawBlendMode(s_renderer,SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(s_renderer,8,18,28,255);
    SDL_Rect full={0,0,960,540};
    SDL_RenderFillRect(s_renderer,&full);
    splash_text(360,221,"SIMULATING SEASON");
    splash_text(337,242,"BEFORE YOUR CONTRACT");
    char line[100];
    snprintf(line,sizeof line,"NEXT PHASE %u  CONTRACT PHASE %u",
             (unsigned)Expanded_Career_NativeCalendarKey(),
             (unsigned)Expanded_MidseasonJoin_TargetPhase());
    splash_text(330,269,line);
    snprintf(line,sizeof line,"AUTO ACTIONS %lu  CPU %lu",
             (unsigned long)Expanded_MidseasonJoin_Actions(),
             (unsigned long)Expanded_MidseasonJoin_ForcedSimulations());
    splash_text(355,289,line);

    SDL_RenderSetLogicalSize(s_renderer,oldw,oldh);
    if (!oldw || !oldh) SDL_RenderSetScale(s_renderer,oldsx,oldsy);
    SDL_RenderSetViewport(s_renderer,&oldvp);
    SDL_SetRenderDrawBlendMode(s_renderer,oldblend);
}
/* Optional single-page F12 world snapshot into SWOS.log.
 * With AVVIA_DIAGNOSTICA.bat, a stable OG ratio can be checked before/after
 * FORWARD TIME or CONTINUE by opening F12. The screen redraws every frame;
 * only the log snapshot is throttled to at most once every five seconds.
 * No additional data-inspector submenu or gameplay mutation here. */
static int s_diag_f12_enabled=-1;
static char s_diag_f12_buffer[16384];
static size_t s_diag_f12_length;
static unsigned s_diag_f12_sequence;
static Uint32 s_diag_f12_last_ms;
static uint32_t s_diag_f12_last_hash;
static char s_diag_f12_last_page[16]="";
static void diag_f12_begin(void) {
    if(s_diag_f12_enabled<0) {
        const char *flag=getenv("SWOS_DIAGNOSTIC_CAPTURE");
        s_diag_f12_enabled=(flag && flag[0]=='1');
    }
    s_diag_f12_length=0;
    s_diag_f12_buffer[0]=0;
}
static void diag_f12_line(int x,int y,const char *msg,Uint8 r,Uint8 g,Uint8 b) {
    splash_text_tinted(x,y,msg,r,g,b);
    if(!s_diag_f12_enabled || !msg) return;
    const size_t n=strlen(msg);
    if(n>1024u || s_diag_f12_length+n+32u>=sizeof(s_diag_f12_buffer))
        return;
    const int wrote=snprintf(s_diag_f12_buffer+s_diag_f12_length,
            sizeof(s_diag_f12_buffer)-s_diag_f12_length,
            "xy=%d,%d %s\n",x,y,msg);
    if(wrote>0 && (size_t)wrote<
                 sizeof(s_diag_f12_buffer)-s_diag_f12_length)
        s_diag_f12_length+=(size_t)wrote;
}
static void diag_f12_end(const char *page) {
    if(!s_diag_f12_enabled || !page || !s_diag_f12_length) return;
    uint32_t digest=2166136261u;
    for(size_t i=0;i<s_diag_f12_length;++i)
        digest=(digest^(unsigned char)s_diag_f12_buffer[i])*16777619u;
    const Uint32 now=SDL_GetTicks();
    const int switched=strcmp(page,s_diag_f12_last_page)!=0;
    if(!switched && ((Uint32)(now-s_diag_f12_last_ms)<5000u ||
                     digest==s_diag_f12_last_hash)) return;
    s_diag_f12_last_ms=now;
    s_diag_f12_last_hash=digest;
    snprintf(s_diag_f12_last_page,sizeof(s_diag_f12_last_page),"%s",page);
    fprintf(stderr,"[f12-snapshot] page=%s sequence=%u bytes=%lu\n%s"
                   "[f12-snapshot-end] page=%s\n",
            page,++s_diag_f12_sequence,
            (unsigned long)s_diag_f12_length,s_diag_f12_buffer,page);
    fflush(stderr);
}
/* The one F12 dashboard never calls OG advancement. All rows are rebuilt
 * from the CURRENT world's resident states every rendered frame, including
 * after unemployment FORWARD TIME, an accepted contract and CAR restore.
 * The panel uses the existing 5x7 bitmap with a 7px character advance:
 * no new PNG/font dependency, no submenus and no second simulation. */
/* The old middle column repeated CURRENT coverage instead of explaining
 * whether the hire changed the resident world. Preserve exact PRE/POST hire
 * snapshots in a compact comparison, while the right side shows evidence-
 * scoped diagnostics. All 5x7 glyphs have a real 7px advance at 960x540. */
typedef struct {uint32_t defined,resident,phase,matches,issues;} F12Row;
typedef struct {uint32_t resident,games;} F12Totals;
enum {F12_ND=0,F12_OK=1,F12_BAD=2,F12_PARTIAL=3};
static void diag_f12_current(int y,const char *name,F12Row r)
{
    char line[100];
    snprintf(line,sizeof line,"%-12.12s %lu/%lu F%lu G%lu",name,
             (unsigned long)r.resident,(unsigned long)r.defined,
             (unsigned long)r.phase,(unsigned long)r.matches);
    const int state=!r.defined?F12_ND:
        (r.resident==r.defined && r.phase==r.defined && !r.issues)?
        F12_OK:F12_BAD;
    const Uint8 red=state==F12_OK?100u:state==F12_ND?162u:255u;
    const Uint8 green=state==F12_OK?232u:state==F12_ND?180u:140u;
    const Uint8 blue=state==F12_OK?145u:state==F12_ND?193u:118u;
    diag_f12_line(26,y,line,red,green,blue);
}
static uint32_t diag_f12_games(const ExpandedOGDashboard *d)
{
    uint32_t total=d->internationalMatches;
    for(unsigned k=0;k<EXP_OG_DEBUG_REGIONS;++k)
        total+=d->leagueMatches[k]+d->cupMatches[k];
    return total;
}
/* Four disjoint families, no double count of South American divisions
 * already counted as national leagues. All numbers are real OG counters. */
static F12Totals diag_f12_family(const ExpandedOGDashboard *d,unsigned kind)
{
    F12Totals t={0u,0u};
    if(kind==0u||kind==1u) {
        for(unsigned k=0;k<EXP_OG_DEBUG_REGIONS;++k) {
            t.resident+=kind==0u?d->leagueResident[k]:d->cupResident[k];
            t.games+=kind==0u?d->leagueMatches[k]:d->cupMatches[k];
        }
    } else if(kind==2u) {
        for(unsigned k=0;k<3u;++k) {
            t.resident+=d->uefaResident[k];
            t.games+=d->uefaMatches[k];
        }
    } else if(kind==3u) {
        t.resident=d->otherResident+d->statesResident+d->nationalResident;
        t.games=d->otherMatches+d->statesMatches+d->nationalMatches;
    }
    return t;
}
static void diag_f12_hire_family(int y,const char *name,
             const ExpandedOGDashboard *before,
             const ExpandedOGDashboard *after,unsigned kind)
{
    const F12Totals b=diag_f12_family(before,kind);
    const F12Totals a=diag_f12_family(after,kind);
    char line[128];
    snprintf(line,sizeof line,"%-10.10s R %lu>%lu  G %lu>%lu",name,
        (unsigned long)b.resident,(unsigned long)a.resident,
        (unsigned long)b.games,(unsigned long)a.games);
    const int regressed=a.resident<b.resident || a.games<b.games;
    diag_f12_line(395,y,line,regressed?255:100,
                  regressed?118:232,regressed?118:145);
}
static const char *diag_f12_verdict(int status)
{
    switch(status) {
    case F12_OK:return "OK";
    case F12_BAD:return "ERRORE";
    case F12_PARTIAL:return "PARZIALE";
    default:return "N/D";
    }
}
static void diag_f12_health(int y,const char *label,int status,
                            const char *description)
{
    char line[150];
    snprintf(line,sizeof line,"%-16.16s %-8.8s %.42s",
             label,diag_f12_verdict(status),
             description?description:"");
    const Uint8 r=status==F12_OK?100u:
        status==F12_BAD?255u:status==F12_PARTIAL?250u:162u;
    const Uint8 g=status==F12_OK?232u:
        status==F12_BAD?118u:status==F12_PARTIAL?194u:180u;
    const Uint8 b=status==F12_OK?145u:
        status==F12_BAD?118u:status==F12_PARTIAL?97u:193u;
    diag_f12_line(395,y,line,r,g,b);
}
/* Read-on-screen: a disk check every frame would load a large CAR at 50Hz.
 * Cache ONLY the developer's read-only probe, never the authoritative save
 * state. New world and 5-second TTL each require a fresh disk preflight.
 * 0=not found/unreadable; 1=valid schema+world+OG+civil checksum preflight;
 * 2=incompatible/corrupted; 3=non-JSON legacy, not verified as Expanded. */
static int s_f12DiskWorld=-1,s_f12DiskProbe;
static Uint32 s_f12DiskTime;
/* Cached on-disk bytes and REAL persisted fixture count, not RAM totals.
 * The preflight invokes no OG simulation and is refreshed at most every 5s. */
static uint64_t s_f12CarBytes,s_f12CarRawBytes,s_f12CarMatches;
static uint64_t s_f12ArchiveMatches,s_f12ArchiveEditions;
static int s_f12CarStatsReady,s_f12CarCompressed;
static int diag_f12_disk_probe(void)
{
    const int world=(int)World_Current();
    const Uint32 now=SDL_GetTicks();
    if(s_f12DiskWorld!=world ||
       (Uint32)(now-s_f12DiskTime)>=5000u) {
        const uint8_t *filename=(const uint8_t *)
            (World_Current()==WORLD_9697?"AUTO9697.CAR":"AUTO2627.CAR");
        const int fmt=SaveJson_FileIsJson(filename);
        s_f12DiskProbe=fmt<0?0:fmt==0?3:
                          SaveJson_CareerCompatible(filename)?1:2;
        s_f12CarStatsReady=s_f12DiskProbe==1 &&
            SaveJson_CareerDiskStats(filename,
               &s_f12CarBytes,&s_f12CarRawBytes,&s_f12CarMatches,
               &s_f12ArchiveMatches,&s_f12ArchiveEditions,
               &s_f12CarCompressed);
        if(!s_f12CarStatsReady)
            s_f12CarBytes=s_f12CarRawBytes=s_f12CarMatches=
                s_f12ArchiveMatches=s_f12ArchiveEditions=0u;
        s_f12DiskWorld=world;
        s_f12DiskTime=now;
    }
    return s_f12DiskProbe;
}
static void draw_world_debug_overlay(void)
{
    if(!s_world_debug_visible || !s_renderer)return;
    diag_f12_begin();
    int oldw=0,oldh=0;
    float oldsx=1.0f,oldsy=1.0f;
    SDL_Rect oldvp;
    SDL_BlendMode oldblend;
    SDL_RenderGetLogicalSize(s_renderer,&oldw,&oldh);
    SDL_RenderGetScale(s_renderer,&oldsx,&oldsy);
    SDL_RenderGetViewport(s_renderer,&oldvp);
    SDL_GetRenderDrawBlendMode(s_renderer,&oldblend);
    SDL_RenderSetLogicalSize(s_renderer,960,540);
    SDL_SetRenderDrawBlendMode(s_renderer,SDL_BLENDMODE_BLEND);
    /* F12 is a full diagnostic page, not a see-through HUD. Underlying
     * competition/menu labels must not overlap its rows. */
    SDL_SetRenderDrawColor(s_renderer,8,18,28,255);
    const SDL_Rect panel={12,12,936,516};
    SDL_RenderFillRect(s_renderer,&panel);
    SDL_SetRenderDrawColor(s_renderer,70,149,181,255);
    SDL_RenderDrawRect(s_renderer,&panel);
    if(s_world_perf_page!=2)
        SDL_RenderDrawLine(s_renderer,s_world_perf_page?476:378,103,
                           s_world_perf_page?476:378,515);

    char line[160];
    if(s_world_perf_page==2) {
        static const char *const legend[]={
            "F12     APRI / CHIUDI DEBUG",
            "F9      SCREENSHOT CON DEBUG",
            "F12+0   STATO OG / CE",
            "F12+9   PRESTAZIONI",
            "F12+H   LEGENDA COMANDI",
            "F12+S   FORZA SQUADRE ON / OFF",
            "F12+1   VITTORIA SEMPRE",
            "F12+2   SCONFITTA SEMPRE",
            "F12+4   PAREGGIO SEMPRE",
            "F12+3   ESONERO PROSSIMA PARTITA",
            "F12+O   OFFERTA DOPO 7 GIORNI",
            "F12+5   VELOCITA 4X (PARTITA CARRIERA)",
            "F12+6   FINE PARTITA (1 / 2 / 4 ATTIVO)",
            "F12+7   SALTO 5 ANNI (DISOCCUPATO)",
            "F12+8   STRESS 70 ANNI OG (DISOCCUPATO)",
            "F12+N   NUOVA CARRIERA (TITLE)"
        };
        diag_f12_line(26,25,"F12 / LEGENDA COMANDI",88,207,255);
        diag_f12_line(26,44,"APRI F12, POI PREMI IL TASTO INDICATO.",226,236,245);
        for(unsigned i=0;i<sizeof legend/sizeof legend[0];++i)
            diag_f12_line(26,72+(int)i*25,legend[i],226,236,245);
        diag_f12_line(26,509,"7/8: SOLO CARRIERE DI TEST. NON TUTTI I COMANDI VALIDI IN OGNI MODALITA.",255,194,97);
        diag_f12_end("F12_COMMANDS");
        goto finish;
    }
    if(s_world_perf_page==1) {
        static const char *const names[EXP_PERF_COUNT]={
            "OG WORLD TICK", "OG LEGHE", "OG COPPE", "OG INTERNAZ.",
            "OG ALTRO", "FORWARD DISOCC.", "FINISH SEASON",
            "ROLLOVER LEGACY", "SAVE CAR", "LOAD CAR", "BOOT 0-100",
            "FRAME RENDER"
        };
        ExpandedPerfSample samples[EXP_PERF_COUNT];
        Expanded_Perf_Read(samples);
        snprintf(line,sizeof line,"F12+9 / PRESTAZIONI %s (SOLO QUESTO MONDO)",
                 World_Tag());
        diag_f12_line(26,25,line,88,207,255);
        diag_f12_line(26,43,"F12+0 SALUTE  |  F12+H COMANDI  |  F12 CHIUDE",
                      226,236,245);
        diag_f12_line(26,66,"ULTIMO / MEDIA / PEGGIORE / TOTALE - SOLO OSSERVAZIONI",
                      162,180,193);
        diag_f12_line(26,83,"NON MISURA LA CORRETTEZZA DEL GAMEPLAY",162,180,193);
        for(unsigned i=0u;i<EXP_PERF_COUNT;++i) {
            const ExpandedPerfSample s=samples[i];
            const int x=i<6u?26:489;
            const int y=116+(int)(i%6u)*58;
            snprintf(line,sizeof line,"%s  N=%lu",names[i],
                     (unsigned long)s.count);
            diag_f12_line(x,y,line,88,207,255);
            if(s.count) {
                snprintf(line,sizeof line,"ULT %.1f  MED %.1f  MAX %.1f",
                         s.last_ms,s.total_ms/(double)s.count,s.worst_ms);
                diag_f12_line(x,y+17,line,226,236,245);
                snprintf(line,sizeof line,"TOT %.1f MS",s.total_ms);
                diag_f12_line(x,y+32,line,162,180,193);
            } else
                diag_f12_line(x,y+17,"N/D - NON ESEGUITO",162,180,193);
        }
        {
            ExpandedForwardDebug fd;
            ExpandedUniversalLive_LastForwardDebug(&fd);
            if(fd.valid) {
                snprintf(line,sizeof line,
                    "ULTIMO FORWARD: %lu MATCH IN %lu COMP | %llu MS TOTALI",
                    (unsigned long)fd.matches,(unsigned long)fd.competitions,
                    (unsigned long long)fd.elapsed_ms);
                diag_f12_line(26,418,line,100,232,145);
                snprintf(line,sizeof line,
                    "ISTANZE EDIZIONE CE: %lu TOTALI  DORMIENTI: %lu  TICK VISTE:%lu SALTATE:%lu FULL:%lu",
                    (unsigned long)fd.editions_total,(unsigned long)fd.editions_sleeping,
                    (unsigned long)fd.tick_seen,(unsigned long)fd.tick_skipped,
                    (unsigned long)fd.tick_fullscan);
                diag_f12_line(26,432,line,226,236,245);
                snprintf(line,sizeof line,
                    "FASI: TICK %llu MS (N=%lu MAX %llu) | CPU %llu MS (N=%lu) | PEEK %llu | SALVA %llu",
                    (unsigned long long)fd.tick_ms,(unsigned long)fd.tick_calls,
                    (unsigned long long)fd.tick_max_ms,
                    (unsigned long long)fd.cpu_ms,(unsigned long)fd.matches,
                    (unsigned long long)fd.peek_ms,
                    (unsigned long long)fd.flush_ms);
                diag_f12_line(26,446,line,162,193,226);
                if(fd.prof_n[EXP_MPF_ECONOMIC])
                    snprintf(line,sizeof line,
                        "MATCH US: ECON %.1f PREP %.1f OG %.1f WIT %.1f EXEC %.1f",
                        fd.prof_us[EXP_MPF_ECONOMIC],fd.prof_us[EXP_MPF_PREPARE],
                        fd.prof_us[EXP_MPF_OG],fd.prof_us[EXP_MPF_WITNESS],
                        fd.prof_us[EXP_MPF_EXECUTE]);
                else
                    snprintf(line,sizeof line,
                        "MATCH PROFILE: OFF (SWOS_MATCH_PROFILE=1 per i tempi per-partita)");
                diag_f12_line(26,460,line,162,180,193);
            } else {
                diag_f12_line(26,418,"ULTIMO FORWARD: N/D (nessun FORWARD in questa sessione)",
                              162,180,193);
            }
        }
        diag_f12_line(26,489,"TEMPI OG = SIMULAZIONE NATIVA, NON SECONDA CPU.",
                      162,180,193);
        diag_f12_line(26,509,"F12+9 TEMPI  /  F12+0 STATO  /  F9 SCREENSHOT",
                      162,180,193);
        diag_f12_end("F12_OG_PERF");
        goto finish;
    }
    diag_f12_line(26,25,"F12 / MONDO OG - COPERTURA E SALUTE",88,207,255);
    snprintf(line,sizeof line,"F12+S FORZA [%s]",SDL_AtomicGet(&s_debug_strength_visible)?"ON":"OFF");
    diag_f12_line(420,25,line,SDL_AtomicGet(&s_debug_strength_visible)?100:162,232,193);
    diag_f12_line(420,44,"F12+H COMANDI",88,207,255);
    /* F12+1/2/3 already work; reserve ONLY the far-right header
     * x=680..935 (960px logical). Never overlap the left title, world,
     * civil date, phase or the right-column audit beginning at y=109.
     * One line per flag, text length <= 25 glyphs at max 8px each. */
    const int debugResult=ExpandedDebug_ResultMode();
    snprintf(line,sizeof line,"F12+1 WIN ALWAYS [%s]",
             debugResult==1?"ON":"OFF");
    diag_f12_line(680,25,line,debugResult==1?100:162,
                  debugResult==1?232:180,debugResult==1?145:193);
    snprintf(line,sizeof line,"F12+2 LOSE ALWAYS [%s]",
             debugResult==2?"ON":"OFF");
    diag_f12_line(680,44,line,debugResult==2?100:162,
                  debugResult==2?232:180,debugResult==2?145:193);
    snprintf(line,sizeof line,"F12+3 SACK NEXT [%s]",
             ExpandedDebug_SackArmed()?"ARMED":"OFF");
    diag_f12_line(680,63,line,ExpandedDebug_SackArmed()?250:162,
                  ExpandedDebug_SackArmed()?194:180,
                  ExpandedDebug_SackArmed()?97:193);
    snprintf(line,sizeof line,"F12+O OFFER NEXT [%s]",
             ExpandedDebug_OfferWeekArmed()?"ON":"OFF");
    diag_f12_line(680,82,line,ExpandedDebug_OfferWeekArmed()?250:162,
                  ExpandedDebug_OfferWeekArmed()?194:180,
                  ExpandedDebug_OfferWeekArmed()?97:193);
    snprintf(line,sizeof line,"MONDO %s  BUILD %s",World_Tag(),
             SWOS_EXPANDED_VERSION);
    diag_f12_line(26,44,line,226,236,245);
    /* v342 (user 27/11/2026): in the CE world the OG world is never resident, so the OG
     * dashboard below has nothing to show. Read-only CE health page instead: CE civil
     * date, manager's next fixture, editions by state, blocked editions with their
     * reason, registry events (pending / held / played). No write, no clock move. */
    {
        extern int ExpandedUniversalLive_Active(void);
        extern int ExpandedUniversalLive_Today(ExpandedWorldDate *out);
        extern int ExpandedUniversalLive_ManagerNext(ExpandedWorldDate *due);
        if(ExpandedUniversalLive_Active()) {
            ExpandedUniversalRegistry *cr=ExpandedUniversal_CarRegistry();
            ExpandedWorldDate today={0},due={0};
            unsigned st[8]={0},blocked=0,i,shown=0,pend=0,held=0,done=0;
            int y=109;
            const int ms=ExpandedUniversalLive_ManagerNext(&due);
            (void)ExpandedUniversalLive_Today(&today);
            snprintf(line,sizeof line,"MONDO %s  BUILD %s  MOTORE CE",World_Tag(),SWOS_EXPANDED_VERSION);
            diag_f12_line(26,44,line,226,236,245);
            snprintf(line,sizeof line,"DATA CE %04u/%02u/%02u",(unsigned)today.year,
                     (unsigned)today.month,(unsigned)today.day);
            diag_f12_line(26,63,line,100,232,145);
            if(ms==2)snprintf(line,sizeof line,"MANAGER: PARTITA OGGI");
            else if(ms==1)snprintf(line,sizeof line,"MANAGER: PROSSIMA %02u/%02u/%04u",
                                   (unsigned)due.day,(unsigned)due.month,(unsigned)due.year);
            else if(ms==0)snprintf(line,sizeof line,"MANAGER: NESSUNA PARTITA IN PROGRAMMA");
            else snprintf(line,sizeof line,"MANAGER: CALENDARIO NON LEGGIBILE (%d)",ms);
            diag_f12_line(26,82,line,ms>0?100:255,ms>0?232:194,ms>0?145:97);
            for(i=0;i<ExpCe_EditionCount();++i){const ExpCeEdition *e=ExpCe_EditionAt(i);
                if(!e)continue;
                if(e->state<8u)++st[e->state];
                if(e->block)++blocked;}
            snprintf(line,sizeof line,"EDIZIONI CREATE %u  ISCRITTI %u  PROGR. %u",st[EXP_CE_ED_CREATED],
                     st[EXP_CE_ED_PARTICIPANTS],st[EXP_CE_ED_SCHEDULED]);
            diag_f12_line(26,y,line,226,236,245);y+=18;
            snprintf(line,sizeof line,"IN CORSO %u  FINITE %u  ARCHIVIATE %u",st[EXP_CE_ED_ACTIVE],
                     st[EXP_CE_ED_COMPLETED],st[EXP_CE_ED_ARCHIVED]);
            diag_f12_line(26,y,line,226,236,245);y+=18;
            if(cr) {
                for(i=0;i<cr->scheduler.count;++i){const int s2=cr->scheduler.events[i].state;
                    if(s2==EXP_EVENT_PENDING)++pend;else if(s2==EXP_EVENT_HELD)++held;else ++done;}
                snprintf(line,sizeof line,"PARTITE IN PROGRAMMA %u  IN ATTESA %u  GIOCATE %u",pend,held,done);
                diag_f12_line(26,y,line,held?255:226,held?194:236,held?97:245);y+=18;
            }
            snprintf(line,sizeof line,"EDIZIONI BLOCCATE %u",blocked);
            diag_f12_line(26,y,line,blocked?255:100,blocked?118:232,blocked?118:145);y+=20;
            for(i=0;i<ExpCe_EditionCount() && shown<22u;++i){
                const ExpCeEdition *e=ExpCe_EditionAt(i);
                const ExpCeDef *dd=e?ExpCe_Definition(e->def_id):NULL;
                if(!e || !e->block || e->block==EXP_CE_BLOCK_DATA_MISSING)continue;
                snprintf(line,sizeof line,"%.22s %u %s: %.40s",dd?dd->name:"?",(unsigned)e->year,
                         ExpCe_BlockName(e->block),e->why);
                diag_f12_line(26,y,line,255,194,97);y+=16;++shown;
            }
            if(!shown)diag_f12_line(26,y,"NESSUN BLOCCO (ESCLUSI DATI MANCANTI)",162,180,193);
            {
                extern const ExpandedQuickMatchRecord *ExpandedQuickCE_Last(void);
                const ExpandedQuickMatchRecord *qr=ExpandedQuickCE_Last();
                int qy=109;
                if(qr && qr->valid) {
                    diag_f12_line(395,qy,"ULTIMA PARTITA - QUICK CE NUOVO (DEBUG)",88,207,255);qy+=18;
                    snprintf(line,sizeof line,"%.16s %u - %u %.16s%s%s",
                        qr->home_name,(unsigned)qr->score_home,(unsigned)qr->score_away,
                        qr->away_name,(qr->flags&1u)?" ET":"",(qr->flags&2u)?" P":"");
                    diag_f12_line(395,qy,line,226,236,245);qy+=17;
                    if(qr->flags&2u) {
                        snprintf(line,sizeof line,"RIGORI %u - %u",(unsigned)qr->penalties_home,
                                 (unsigned)qr->penalties_away);
                        diag_f12_line(395,qy,line,226,236,245);qy+=17;
                    }
                    snprintf(line,sizeof line,"ATT H %.2f  A %.2f   DEF H %.2f  A %.2f",
                        qr->att_home,qr->att_away,qr->def_home,qr->def_away);
                    diag_f12_line(395,qy,line,226,236,245);qy+=17;
                    snprintf(line,sizeof line,"LAMBDA H %.2f  A %.2f  (90')",
                        qr->lam_home,qr->lam_away);
                    diag_f12_line(395,qy,line,226,236,245);qy+=17;
                    snprintf(line,sizeof line,"BOOST H %s %d%% [%d..%d]  A %s %d%% [%d..%d]",
                        qr->boost_active[0]?"ON":"--",(int)(int8_t)qr->boost_pct[0],
                        (int)qr->boost_lo[0],(int)qr->boost_hi[0],
                        qr->boost_active[1]?"ON":"--",(int)(int8_t)qr->boost_pct[1],
                        (int)qr->boost_lo[1],(int)qr->boost_hi[1]);
                    diag_f12_line(395,qy,line,226,236,245);qy+=17;
                    snprintf(line,sizeof line,"MOL %s   ARBITRO %u (x%.2f)   EVENTI %u   SIM %u US",
                        qr->mol_side<0?"NO":qr->mol_side==0?"H":"A",
                        (unsigned)qr->ref_profile+1u,(double)qr->ref_mult_x100/100.0,
                        (unsigned)qr->nevents,(unsigned)qr->sim_us);
                    diag_f12_line(395,qy,line,226,236,245);qy+=17;
                    {
                        unsigned qe;
                        for(qe=0u;qe<qr->nevents && qe<8u && qy<500;qe++) {
                            const ExpQuickEvent *ev=&qr->ev[qe];
                            const char *tn=ev->type==EXP_QM_EV_GOAL?"GOL":
                                ev->type==EXP_QM_EV_YELLOW?"GIALL":
                                ev->type==EXP_QM_EV_RED?"ROSSO":
                                ev->type==EXP_QM_EV_RED2?"ROSSO2":
                                ev->type==EXP_QM_EV_INJURY?"INFORT":"CAMBIO";
                            if(ev->type==EXP_QM_EV_SUB)
                                snprintf(line,sizeof line,"%u' %s %.10s > %.10s",
                                    (unsigned)ev->minute,tn,ev->name,ev->sub_name);
                            else
                                snprintf(line,sizeof line,"%u' %s %.14s %s",
                                    (unsigned)ev->minute,ev->side==0?"H":"A",ev->name,tn);
                            diag_f12_line(395,qy,line,162,193,226);qy+=15;
                        }
                    }
                } else {
                    diag_f12_line(395,qy,"ULTIMA PARTITA - N/D",162,180,193);
                }
            }
            diag_f12_line(26,509,"F12+1/2 RISULTATO MANAGER  F12+3 ESONERO  F12+O OFFERTA",162,180,193);
            diag_f12_end("F12_CE_HEALTH");
            goto finish;
        }
    }
    ExpandedOGDashboard d;
    Expanded_OGWorld_Dashboard(&d);
    ExpandedOGHireAudit hire;
    Expanded_OGWorld_DebugHireAudit(&hire);
    ExpandedOGIntegrityAudit health;
    Expanded_OGWorld_IntegrityAudit(&health);
    ExpandedLiveCalendarState date;
    const int calendar=ExpandedWorldLive_CalendarState(&date);
    uint32_t week=0u;
    int hasWeek=0;
    unsigned season=0u;
    if(calendar && date.today.year>=(date.today.month<7u?1u:0u)) {
        season=(unsigned)(date.today.year-(date.today.month<7u?1u:0u));
        const ExpandedWorldDate start={(uint16_t)season,7u,1u};
        hasWeek=ExpandedWorld_SeasonWeek(start,date.today,&week);
        if(hasWeek)
            snprintf(line,sizeof line,
                "DATA %04u/%02u/%02u  SETT %lu  STAGIONE OG %u",
                (unsigned)date.today.year,(unsigned)date.today.month,
                (unsigned)date.today.day,(unsigned long)week,
                (unsigned)d.worldYear);
        else
            snprintf(line,sizeof line,
                "DATA %04u/%02u/%02u  SETT N/D  STAGIONE OG %u",
                (unsigned)date.today.year,(unsigned)date.today.month,
                (unsigned)date.today.day,(unsigned)d.worldYear);
        const int dateOk=d.ready && season==d.worldYear && hasWeek;
        diag_f12_line(26,63,line,dateOk?100:255,
                      dateOk?232:118,dateOk?145:118);
    } else
        diag_f12_line(26,63,"DATA NON DISPONIBILE",255,118,118);
    if(!d.ready) {
        diag_f12_line(26,85,"OG NON RESIDENTE - AVVIA O RICARICA CARRIERA",
                      255,118,118);
        diag_f12_line(26,110,"NESSUNA VERIFICA ESEGUITA",162,180,193);
        diag_f12_end("F12_OG_HEALTH");
        goto finish;
    }
    snprintf(line,sizeof line,"FASE OG %s%u  (NON PROVA OGNI GARA)",
             d.phaseReady?"":"N/D ",(unsigned)d.nativePhase);
    diag_f12_line(26,82,line,d.phaseReady?88:255,
                  d.phaseReady?207:118,d.phaseReady?255:118);
    diag_f12_line(26,109,"ATTUALE R/DEF F G",88,207,255);
    static const char *const regions[EXP_OG_DEBUG_REGIONS]={
        "EUROPA","AFRICA","SUD AMERICA","NORD AMERICA","ASIA","OCEANIA"
    };
#define F12_LEAGUE(D,R) ((F12Row){(D).leagueExpected[R],(D).leagueResident[R],(D).leagueInPhase[R],(D).leagueMatches[R],(D).leagueIssues[R]})
#define F12_CUP(D,R) ((F12Row){(D).cupExpected[R],(D).cupResident[R],(D).cupInPhase[R],(D).cupMatches[R],0u})
#define F12_UEFA(D,K) ((F12Row){(D).uefaExpected?1u:0u,(D).uefaResident[K],(D).uefaInPhase[K],(D).uefaMatches[K],0u})
#define F12_OTHER(D) ((F12Row){(D).otherExpected,(D).otherResident,(D).otherInPhase,(D).otherMatches,0u})
#define F12_SOUTH(D) ((F12Row){(D).divisionsExpected[2],(D).divisionsResident[2],(D).divisionsInPhase[2],(D).leagueMatches[2],(D).leagueIssues[2]})
#define F12_STATES(D) ((F12Row){(D).statesExpected,(D).statesResident,(D).statesInPhase,(D).statesMatches,0u})
#define F12_NATIONS(D) ((F12Row){(D).nationalExpected,(D).nationalResident,(D).nationalAdvanced,(D).nationalMatches,0u})
    diag_f12_line(26,127,"LEGHE NAZIONALI - PAESI COMPLETI",226,236,245);
    for(unsigned r=0;r<EXP_OG_DEBUG_REGIONS;++r)
        diag_f12_current(142+(int)r*15,regions[r],F12_LEAGUE(d,r));
    diag_f12_line(26,235,"COPPE NAZIONALI - PAESI COMPLETI",226,236,245);
    for(unsigned r=0;r<EXP_OG_DEBUG_REGIONS;++r)
        diag_f12_current(250+(int)r*15,regions[r],F12_CUP(d,r));
    diag_f12_line(26,344,"COPPE EUROPEE OG",226,236,245);
    static const char *const modernUefa[3]={
        "CHAMPIONS","EUROPA L.","CONFERENCE"
    };
    static const char *const classicUefa[3]={
        "CHAMPIONS","COPPA COPPE","COPPA UEFA"
    };
    for(unsigned k=0;k<3u;++k)
        diag_f12_current(359+(int)k*15,
            (World_Current()==WORLD_9697?classicUefa:modernUefa)[k],
            F12_UEFA(d,k));
    diag_f12_line(26,404,"OTHER - COMPETIZIONI SEPARATE",226,236,245);
    diag_f12_current(419,World_Current()==WORLD_9697?
            "LIBERTAD.96":"ALTRE INT",F12_OTHER(d));
    diag_f12_current(434,"SUD AM. DIV.",F12_SOUTH(d));
    diag_f12_current(449,"BR STATI",F12_STATES(d));
    diag_f12_current(464,"NAZIONALI",F12_NATIONS(d));
#undef F12_LEAGUE
#undef F12_CUP
#undef F12_UEFA
#undef F12_OTHER
#undef F12_SOUTH
#undef F12_STATES
#undef F12_NATIONS
    snprintf(line,sizeof line,"CLASSIF. %lu OK  %lu ANOM",
             (unsigned long)d.resultsChecked,
             (unsigned long)d.resultsIssues);
    /* Previous x=26,y=479 was overpainted by the CAR size row.
     * Free right-column gap: hire summary y=237, health y=269. */
    diag_f12_line(395,252,line,d.resultsIssues?255:226,
                  d.resultsIssues?118:236,d.resultsIssues?118:245);
    /* Values are from the SAME saved CAR, never unsaved RAM.
     * Detail and archive sizes are the precise binary WIRE bytes before
     * hex/JSON/Zstd. Compressed bytes cannot be assigned to one section:
     * Zstd compresses the WHOLE file as a single frame. */
    if(diag_f12_disk_probe()==1 && s_f12CarStatsReady) {
        snprintf(line,sizeof line,s_f12CarCompressed?
            "CAR COMP %.2f MB / RAW %.2f MB":
            "CAR VECCHIO %.2f MB / RAW %.2f MB",
             (double)s_f12CarBytes/1000000.0,
             (double)s_f12CarRawBytes/1000000.0);
        diag_f12_line(26,479,line,100,232,145);
        snprintf(line,sizeof line,"DETT %llu GARE  %.1f KB DATI",
             (unsigned long long)s_f12CarMatches,
             (double)s_f12CarMatches*20.0/1000.0);
        diag_f12_line(26,494,line,226,236,245);
        snprintf(line,sizeof line,"ARCH %llu GARE/%llu ED  %.1f KB DATI",
             (unsigned long long)s_f12ArchiveMatches,
             (unsigned long long)s_f12ArchiveEditions,
             (double)s_f12ArchiveEditions*24.0/1000.0);
        diag_f12_line(26,509,line,226,236,245);
    } else {
        diag_f12_line(26,479,"CAR COMP N/D - SAVE NON VERIFICATO",162,180,193);
        diag_f12_line(26,494,"DETT GARE N/D - DIM. N/D",162,180,193);
        diag_f12_line(26,509,"ARCH GARE N/D - DIM. N/D",162,180,193);
    }

    /* Exactly at hire, not the later live view. Same-world/year is a hard
     * precondition; cross-season snapshots stay N/D, never green. */
    diag_f12_line(395,109,"ASSUNZIONE OG: PRIMA > DOPO",88,207,255);
    if(hire.beforeReady && hire.atHireReady && hire.hireDiff.comparable) {
        diag_f12_hire_family(126,"LEGHE",
                             &hire.before,&hire.atHire,0u);
        diag_f12_hire_family(141,"COPPE NAZ",
                             &hire.before,&hire.atHire,1u);
        diag_f12_hire_family(156,"COPPE UEFA",
                             &hire.before,&hire.atHire,2u);
        diag_f12_hire_family(171,"ALTRE",
                             &hire.before,&hire.atHire,3u);
        snprintf(line,sizeof line,
                 "GARE TOTALI %lu > %lu",
                 (unsigned long)diag_f12_games(&hire.before),
                 (unsigned long)diag_f12_games(&hire.atHire));
        diag_f12_line(395,186,line,226,236,245);
        snprintf(line,sizeof line,
                 "CONTESTI %u > %u  PERSI %lu NUOVI %lu",
                 (unsigned)hire.hireDiff.checked+
                    (unsigned)hire.hireDiff.missing,
                 (unsigned)hire.hireDiff.checked+
                    (unsigned)hire.hireDiff.appeared,
                 (unsigned long)hire.hireDiff.missing,
                 (unsigned long)hire.hireDiff.appeared);
        const int loss=hire.hireDiff.missing || hire.hireDiff.viewLost ||
            hire.hireDiff.matchesBack || hire.hireDiff.phaseBack ||
            hire.hireDiff.duplicates;
        diag_f12_line(395,201,line,loss?255:100,
                      loss?118:232,loss?118:145);
        snprintf(line,sizeof line,
                 "VIEW- %lu G- %lu F- %lu DUP %lu",
                 (unsigned long)hire.hireDiff.viewLost,
                 (unsigned long)hire.hireDiff.matchesBack,
                 (unsigned long)hire.hireDiff.phaseBack,
                 (unsigned long)hire.hireDiff.duplicates);
        diag_f12_line(395,216,line,loss?255:100,
                      loss?118:232,loss?118:145);
    } else {
        diag_f12_line(395,126,"PRIMA/DOPO N/D - INGAGGIO NON CONFRONTABILE",
                      162,180,193);
        diag_f12_line(395,141,"STESSO MONDO E ANNO OBBLIGATORI",162,180,193);
    }
    if(hire.diff.comparable) {
        snprintf(line,sizeof line,
                 "PRIMA > ORA: PERSI %lu G- %lu F- %lu",
                 (unsigned long)hire.diff.missing,
                 (unsigned long)hire.diff.matchesBack,
                 (unsigned long)hire.diff.phaseBack);
        const int problem=hire.diff.missing || hire.diff.matchesBack ||
            hire.diff.phaseBack || hire.diff.viewLost ||
            hire.diff.duplicates;
        diag_f12_line(395,237,line,problem?255:162,
                      problem?118:180,problem?118:193);
    } else
        diag_f12_line(395,237,"PRIMA > ORA: N/D - CAMBIO STAGIONE",
                      162,180,193);
    SDL_SetRenderDrawColor(s_renderer,70,149,181,255);
    SDL_RenderDrawLine(s_renderer,389,257,933,257);
    const int qualStatus=health.qualFail?F12_BAD:
        health.qualChecked && !health.qualUnknown?F12_OK:
        health.qualChecked?F12_PARTIAL:F12_ND;
    snprintf(line,sizeof line,"QUAL ID %lu/%lu  NON TESTATE %lu",
             (unsigned long)health.qualPass,
             (unsigned long)health.qualChecked,
             (unsigned long)health.qualUnknown);
    diag_f12_health(269,"CONTROLLI LIVE",qualStatus,line);

    uint32_t leagueExpected=0u,leagueResident=0u;
    uint32_t cupExpected=0u,cupResident=0u;
    for(unsigned k=0;k<EXP_OG_DEBUG_REGIONS;++k) {
        leagueExpected+=d.leagueExpected[k];
        leagueResident+=d.leagueResident[k];
        cupExpected+=d.cupExpected[k];
        cupResident+=d.cupResident[k];
    }
    snprintf(line,sizeof line,"LEGHE %lu/%lu",
             (unsigned long)leagueResident,(unsigned long)leagueExpected);
    ExpandedOGClubCalendarAudit clubcal={0};
    if(calendar)
        (void)Expanded_OGWorld_ClubCalendarAudit(
            (uint16_t)season,date.today,&clubcal);
    const int clubstate=clubcal.status;
    snprintf(line,sizeof line,"CUR %u/%u TARGET %u  PH %u>%u",
             (unsigned)clubcal.current_index,(unsigned)clubcal.total,
             (unsigned)clubcal.expected_index,
             (unsigned)clubcal.current_phase,
             (unsigned)clubcal.next_phase);
    diag_f12_health(283,"CALENDARIO CLUB",
        clubstate==EXP_OG_CLUB_CALENDAR_FUTURE?F12_OK:
        clubstate==EXP_OG_CLUB_CALENDAR_COMPLETE?F12_PARTIAL:
        clubstate==EXP_OG_CLUB_CALENDAR_ND?F12_ND:F12_BAD,
        clubstate==EXP_OG_CLUB_CALENDAR_COMPLETE?
            "FINITA - PROSSIMO FINISH SEASON":
        clubstate==EXP_OG_CLUB_CALENDAR_BEHIND?
            "CURSORE ARRETRATO RISPETTO A DATA":
        clubstate==EXP_OG_CLUB_CALENDAR_INVALID?
            "CACHE NON VALIDA / STATO NON VERIFICATO":
        clubstate==EXP_OG_CLUB_CALENDAR_ND?
            "NESSUN CLUB ATTIVO":line);
    diag_f12_health(293,"MONDO RESIDENTE",
        leagueExpected && leagueResident==leagueExpected?F12_OK:F12_PARTIAL,
        line);
    snprintf(line,sizeof line,"ANNO CIVILE %u / OG %u",
             season,(unsigned)d.worldYear);
    diag_f12_health(307,"DATA UNICA",
        calendar && hasWeek && season==d.worldYear?F12_OK:F12_BAD,line);
    snprintf(line,sizeof line,"EDIZIONE %u  QUALI NON IMPLICITE",
             (unsigned)d.worldYear);
    const int newSeason=d.worldYear>World_FirstYear();
    diag_f12_health(321,"CAMBIO STAGIONE",
        !newSeason?F12_ND:
        season==d.worldYear?(health.qualFail?F12_BAD:F12_PARTIAL):F12_BAD,
        line);
    snprintf(line,sizeof line,"OG YEAR %u  SOURCE %s",
             (unsigned)health.qualYear,
             health.qualSourceReady?"PRESENTE":"N/D");
    diag_f12_health(335,"QUAL SORGENTE",
        !newSeason?F12_ND:health.qualSourceInvalid?F12_BAD:
        health.qualSourceReady?F12_OK:
        health.unemployedQualErrors?F12_BAD:F12_PARTIAL,line);

    static const char *const modernQual[4]={
        "Q CHAMPIONS","Q EUROPA","Q CONFERENCE","Q LIBERTAD."
    };
    static const char *const classicQual[4]={
        "Q CHAMPIONS","Q COPPA COPPE","Q COPPA UEFA","Q LIBERTAD."
    };
    for(unsigned k=0;k<4u;++k) {
        snprintf(line,sizeof line,"SOURCE %u / RESID. %u",
                 (unsigned)health.qualSourceCount[k],
                 (unsigned)health.qualResidentCount[k]);
        diag_f12_health(349+(int)k*14,
             (World_Current()==WORLD_9697?classicQual:modernQual)[k],
             health.qualRouteStatus[k]==1u?F12_OK:
             health.qualRouteStatus[k]==2u?F12_BAD:F12_ND,line);
    }
    snprintf(line,sizeof line,"CUP %lu/%lu NON GEST. %lu ERR %lu",
             (unsigned long)cupResident,(unsigned long)cupExpected,
             (unsigned long)health.cupUnsupported,
             (unsigned long)health.cupFaults);
    diag_f12_health(405,"COPPE NAZ OG",
        health.cupFaults?F12_BAD:
        !cupExpected?F12_ND:cupResident==cupExpected?F12_OK:F12_PARTIAL,
        line);
    snprintf(line,sizeof line,"BLOCCO %u RIFIUTI %lu",
             (unsigned)health.bridgeBlocked,
             (unsigned long)health.bridgeRejections);
    diag_f12_health(419,"BRIDGE MANAGER",
        health.bridgeBlocked || health.bridgeRejections?F12_BAD:
        !d.ready || !Expanded_OGWorld_ClubBound()?F12_ND:F12_PARTIAL,
        line);
    snprintf(line,sizeof line,"GARE %lu ERR %lu PARTIAL %lu",
             (unsigned long)health.fixtureRecords,
             (unsigned long)health.fixtureIssues,
             (unsigned long)health.fixturePartial);
    diag_f12_health(433,"JOURNAL GARE",
        health.fixtureIssues?F12_BAD:
        health.fixturePartial?F12_PARTIAL:
        health.fixtureRecords?F12_OK:F12_ND,line);

    const int disk=diag_f12_disk_probe();
    diag_f12_health(447,"CAR PREFLIGHT",
        disk==1?F12_OK:disk==2?F12_BAD:
        disk==3?F12_PARTIAL:F12_ND,
        disk==1?"OG+SCHEMA+DATA LETTI, NON GAMEPLAY":
        disk==2?"INCOMPATIBILE O CHECKSUM ERRATO":
        disk==3?"LEGACY, NON VALIDATO COME EXPANDED":
                "SLOT ASSENTE O NON LEGGIBILE");
    int writeResult=0,loadResult=0;
    SaveJson_DebugCareerOperations(&writeResult,&loadResult);
    diag_f12_health(461,"ULTIMO SAVE",
        writeResult>0?F12_OK:writeResult<0?F12_BAD:F12_ND,
        writeResult>0?"SCRITTURA TERMINATA, NON ROUNDTRIP":
        writeResult<0?"SCRITTURA FALLITA":"NESSUNA CHIAMATA QUESTA SESSIONE");
    diag_f12_health(475,"ULTIMO LOAD",
        loadResult>0?F12_OK:loadResult<0?F12_BAD:F12_ND,
        loadResult>0?"RIPRISTINO RITORNATO OK, NON GAMEPLAY":
        loadResult<0?"RIPRISTINO FALLITO":"NESSUNA CHIAMATA QUESTA SESSIONE");
    snprintf(line,sizeof line,"CHECK %lu ANOM %lu - SOLO AGGREGATI",
             (unsigned long)d.resultsChecked,
             (unsigned long)d.resultsIssues);
    diag_f12_health(489,"CLASSIFICHE",
        d.resultsIssues?F12_BAD:d.resultsChecked?F12_OK:F12_ND,line);
    snprintf(line,sizeof line,"VER %lu RIAL %lu NON RISOLTI %lu",
             (unsigned long)health.managerPairChecked,
             (unsigned long)health.managerPairRepaired,
             (unsigned long)health.managerPairMismatched);
    diag_f12_health(503,"PAIR OG/CACHE",
        health.managerPairMismatched?F12_BAD:
        health.managerPairRepaired?F12_PARTIAL:
        health.managerPairChecked?F12_OK:F12_ND,line);
    diag_f12_line(395,519,"F12+9 TEMPI  /  F12+0 SALUTE. GAMEPLAY N/D.",
                  162,180,193);
    diag_f12_end("F12_OG_HEALTH");
finish:
    SDL_RenderSetLogicalSize(s_renderer,oldw,oldh);
    if(!oldw || !oldh)SDL_RenderSetScale(s_renderer,oldsx,oldsy);
    SDL_RenderSetViewport(s_renderer,&oldvp);
    SDL_SetRenderDrawBlendMode(s_renderer,oldblend);
}

static void expanded_splash_draw(void)
{
    ExpandedLoading71_Draw(s_renderer,s_expandedSplashBg,s_expandedSplashPct);
}
static SDL_Texture *expanded_splash_layer(const char *path)
{
    SDL_Surface *surf=SDL_LoadBMP(path);
    if(!surf)return NULL;
    SDL_SetColorKey(surf,SDL_TRUE,SDL_MapRGB(surf->format,255,0,255));
    SDL_Texture *texture=SDL_CreateTextureFromSurface(s_renderer,surf);
    SDL_FreeSurface(surf);
    if(texture)SDL_SetTextureScaleMode(texture,SDL_ScaleModeNearest);
    return texture;
}
/* Return 0 when the asset cannot be loaded, so boot may use original fallback. */
int Platform_ExpandedSplashSet(int percent)
{
    if(!s_renderer)return 0;
    if(!s_expandedSplashBg){
        s_expandedSplashBg=ExpandedLoading71_Init(s_renderer);
        if(!s_expandedSplashBg){
            fprintf(stderr,"[loading71] approved PNG background not available\n");
#ifndef SWOS_WASM_BUILD
            s_startup_splash_unavailable=1;
#endif
            Platform_RenderFrame();
            return 0;
        }
    }
    if(percent<0)percent=0;
    if(percent>100)percent=100;
    if(percent==0)s_expandedSplashStartMs=SDL_GetTicks();
    if(percent==100 && s_expandedSplashPct!=100 && s_expandedSplashStartMs)
        Expanded_Perf_Record(EXP_PERF_BOOT,
            (double)(Uint32)(SDL_GetTicks()-s_expandedSplashStartMs));
    s_expandedSplashPct=percent;
    s_expandedSplashActive=1;
    Platform_RenderFrame();
    return 1;
}
/* Temporary screenshot aid: do not fake the loading milestones. Once the
 * actual boot reaches 100%, hold that completed frame until the splash has
 * been visible for five seconds total. Keep pumping window events/rendering. */
void Platform_ExpandedSplashHoldMinimum(unsigned minimum_ms)
{
    if (!s_expandedSplashActive) return;
    while ((Uint32)(SDL_GetTicks() - s_expandedSplashStartMs) < minimum_ms) {
        Platform_RenderFrame();
        SDL_Delay(20);
    }
}
void Platform_ExpandedSplashClear(void)
{
    s_expandedSplashActive=0;
}

/* Draw this once. Explicitly clear the FULL output in device coordinates:
 * the normal menu viewport may cover less than the desktop output. */
/* Historical OG cup callbacks may still require a brief internal replay.
 * Do not flash the old full-screen loading/progress panel when the manager
 * takes a job: keep the previously presented menu frame stable, do the
 * original CPU bookkeeping headlessly, then present the new career state.
 * This is only a UI fix; removing replay requires real shared cup state. */
static void render_catchup_static_once(void)
{
    /* Intentionally no SDL_RenderPresent here. */
}

static void render_frame_impl(int pump_full)
{
    /* SDL_PollEvent -> SDL_PumpEvents pulls from the OS window message queue, which on
     * Windows MUST run on the window-owning (main) thread. The SDL_AddTimer worker calls
     * this as a software-renderer fallback (tick_timer_cb) when the main thread stalls
     * >60ms, so off the main thread we pass pump_full=0 and only drain already-queued
     * QUIT/WINDOW events (pump_quit_only / SDL_PeepEvents, thread-safe). Doing the full pump
     * from the worker deadlocks the main thread; an F12 screenshot (which holds s_render_mtx
     * across the blocking PNG file write, stalling main past 60ms) was the reliable trigger. */
    if (pump_full)
        pump_events_any_thread();
    else
        pump_quit_only();
#ifdef SWOS_WASM_BUILD
    /* The ONLY audio pump on WASM (no timer/worker thread), once per jittery
     * emscripten_sleep frame. AudioSDL_Tick mixes one 20 ms tick and early-
     * returns at target, and its silence-pad path is compiled out here — so call
     * it repeatedly to fill the queue to QUEUE_TARGET_MS with REAL audio. The
     * 16 cap (>QUEUE_TARGET_MS/20) bounds the work; extra calls just no-op. */
    for (int i = 0; i < 16; ++i) AudioSDL_Tick();
#else
    AudioSDL_Tick();
#endif

    /* The native year-end menu callbacks do more than draw: they sort
     * standings and apply qualification/mobility state. Keep executing
     * them, and keep pumping window/quit events above, but never present
     * the dozens of transient league/cup menus in Expanded CAREER.
     * The last stable frame stays visible until season processing ends. */
    {
        extern volatile uint16_t _seasonUpdateInProgress;
        extern uint16_t _gameType;
        static uint32_t hiddenSeasonFrames=0u;
        if(EXPANDED_WORLD_OG_ONLY && _gameType==4 &&
           _seasonUpdateInProgress) {
            if(pump_full && hiddenSeasonFrames<UINT32_MAX)
                ++hiddenSeasonFrames;
            return;
        }
        if(hiddenSeasonFrames) {
            fprintf(stderr,"[og-season-ui] HEADLESS_NATIVE_MENUS "
                "frames-withheld=%lu callbacks=EXECUTED "
                "render=SUPPRESSED\n",
                (unsigned long)hiddenSeasonFrames);
            hiddenSeasonFrames=0u;
        }
    }

    /* The historical competition callbacks are still synchronous, but
     * they do not require OpenGL/D3D present, texture upload, CRT effects,
     * or a fresh painted league table for every simulated match.
     * Keep pumping SDL window/quit events (done above). Draw one stable
     * progress card, then leave the GPU alone until the native fixture
     * cursor reaches the hiring date. SDL timer-thread fallback must also
     * honor this guard, otherwise it would reintroduce the flicker. */
    if (Expanded_MidseasonJoin_Active()) {
        if (pump_full) {
            if (!s_catchup_static_presented) {
                s_catchup_static_presented=1;
                s_catchup_started_ms=SDL_GetTicks();
                s_catchup_hidden_frames=0;
                render_catchup_static_once();
            }
            ++s_catchup_hidden_frames;
        }
        return;
    }
    if (s_catchup_static_presented) {
        s_catchup_duration_ms=SDL_GetTicks()-s_catchup_started_ms;
        s_catchup_static_presented=0;
        fprintf(stderr,"[midseason] SDL headless: skipped %lu presents in %lu ms\n",
                (unsigned long)s_catchup_hidden_frames,
                (unsigned long)s_catchup_duration_ms);
    }
    if (!s_renderer || !s_textures[0]) return;

    SDL_LockMutex(s_render_mtx);

    /* Upload into the next texture in the ring (not the one the GPU is still
     * sampling from a recent frame) — see the s_textures[] comment. */
    SDL_Texture *tex = s_textures[s_tex_idx];
    s_tex_idx = (s_tex_idx + 1) % PLATFORM_TEX_RING;

    /* Render the current Amiga framebuffer INTO CACHED RAM (s_frame_rgba), never
     * into the texture's mapped memory — that's the D3D11 write-combined trap. The
     * buffer is tightly packed so the row pitch in pixels is exactly _screen_width. */
    refresh_palette_from_copper();

    uint32_t *fb   = s_frame_rgba;
    const int fbpx = _screen_width;              /* row pitch, in pixels */

    /* Arcade flag-select / service screens render a full RGBA frame; when one is
     * active it replaces the normal 8bpp path. Otherwise convert the framebuffer
     * and (in attract) composite the logo/INSERT-COIN overlay. */
    int arcade_full = 0;
    { extern int _gArcadeMode;
      extern int Arcade_RenderFullScreen(uint32_t *, int, int, int);
      if (_gArcadeMode)
          arcade_full = Arcade_RenderFullScreen(fb, fbpx, _screen_width, _screen_height); }
    if (!arcade_full) {
        chunky_to_rgba(fb, fbpx);
        { extern int _gArcadeMode;
          extern void Arcade_CompositeOverlay(uint32_t *, int, int, int);
          if (_gArcadeMode)
              Arcade_CompositeOverlay(fb, fbpx, _screen_width, _screen_height); }
    }

    /* Legacy screenshots read the packed RAM buffer directly (always the right stride now,
     * so the old pitch-mismatch skip is gone). Only write that shot from the
     * main-thread render (pump_full); the timer-thread fallback would race the draw. */
    if (s_dump_frames) {
        uint32_t *shot = screenshot_frame_with_hud(fb);
        maybe_dump_frame(shot);
        screenshot_frame_release(shot, fb);
    }
    if (pump_full && s_screenshot_request) {
        uint32_t *shot = screenshot_frame_with_hud(fb);
        write_screenshot(shot);
        screenshot_frame_release(shot, fb);
        s_screenshot_request = 0;
    }
    if (s_screenshot_interval > 0) {
        static int frame_mod, presented, from = -1, cap = 200;
        /* SWOS_SCREENSHOT_FROM=N: start the interval shots at the N-th present, so the
         * 200 of them can cover one moment of a long replay (docs/NETPLAY_GHOSTING.md).
         * SWOS_SCREENSHOT_MAX=N raises the 200, e.g. to film a whole highlight. */
        if (from < 0) {
            const char *v = getenv("SWOS_SCREENSHOT_FROM");
            from = (v && v[0]) ? atoi(v) : 0;
            v = getenv("SWOS_SCREENSHOT_MAX");
            if (v && atoi(v) > 0) cap = atoi(v);
        }
        if (++presented < from)
            goto shots_done;
        if (++frame_mod >= s_screenshot_interval) {
            frame_mod = 0;
            if (s_screenshot_auto_count < cap) {
                uint32_t *shot = screenshot_frame_with_hud(fb);
                write_screenshot(shot);
                screenshot_frame_release(shot, fb);
                s_screenshot_auto_count++;
            } else if (s_screenshot_auto_count == cap) {
                fprintf(stderr,
                    "[screenshot] interval mode hit the %d-shot cap; disabling\n", cap);
                s_screenshot_interval = 0;
                s_screenshot_auto_count++;
            }
        }
    }
shots_done:

    /* Compose the HUD overlay into the scratch strip of the SAME buffer, then
     * hand frame + overlay to the GPU in ONE bulk upload from cached RAM. The
     * rect covers only the rows actually used, so a frame with a small HUD
     * uploads barely more than the screen itself. */
    {
        int stripRows = compose_hud_strip(fb, _screen_width);
        SDL_Rect up = { 0, 0, _screen_width, PLATFORM_SCREEN_H + stripRows };
        SDL_UpdateTexture(tex, &up, fb, _screen_width * 4);
    }

    if (s_stretch)
        apply_picture_scaling();       /* the window may have changed size */
    SDL_RenderClear(s_renderer);
    /* SWOS_PRESENT_STATS=1 reports what the present path costs. The draw calls
     * are what changed here (two-pass scaling adds a blit); RenderPresent is
     * deliberately excluded because on a vsynced hardware renderer it is mostly
     * the wait, which would drown the signal. On the software renderer the
     * pixels are pushed inside these calls, so this IS the cost there. */
    if (s_present_stats) {
        Uint64 t0 = SDL_GetPerformanceCounter();
        present_frame_copy(tex);
        s_present_ticks += SDL_GetPerformanceCounter() - t0;
        if (++s_present_frames >= 250) {
            fprintf(stderr, "[present] %.3f ms/frame in the present path (%d frames)\n",
                    1000.0 * (double)s_present_ticks / (double)s_perf_freq / s_present_frames,
                    s_present_frames);
            s_present_ticks = 0; s_present_frames = 0;
        }
    } else {
        present_frame_copy(tex);
    }
    /* CRT effects go on LAST, over the finished frame and its HUD, so the
     * grille and the glass edge sit on the picture rather than under it. */
    if (s_expandedSplashActive && s_expandedSplashBg)
        expanded_splash_draw();
    else
        CrtEffects_Apply(s_renderer);
    draw_approved_match_stats();
    draw_exit_confirmation();
    draw_midseason_catchup_overlay();
    draw_og_strength_overlay();
    draw_world_debug_overlay();
    if (pump_full && s_debug_capture_request) {
        capture_debug_presented_png();
        s_debug_capture_request=0;
    }
    capture_presented_frame();     /* after every draw, before the swap */
#ifndef SWOS_WASM_BUILD
    /* SDL_ShowWindow on Windows may invalidate the backbuffer last presented
     * while the window was hidden. Compose the approved splash first, then
     * reveal the window IMMEDIATELY BEFORE presenting that same frame.
     * Black bootstrap frames remain hidden. Keep the original fallbacks. */
    if (!s_startup_window_shown && s_window &&
        ((s_expandedSplashActive && s_expandedSplashBg) ||
         s_startup_splash_unavailable || expanded_title_main_active())) {
        SDL_ShowWindow(s_window);
        s_startup_window_shown = 1;
    }
#endif
    SDL_RenderPresent(s_renderer);

    SDL_UnlockMutex(s_render_mtx);
}

void Platform_RenderFrame(void)
{
    const Uint64 start=SDL_GetPerformanceCounter();
    render_frame_impl(1);   /* full event pump, excludes the native game tick */
    const Uint64 hz=SDL_GetPerformanceFrequency();
    if(hz)Expanded_Perf_Record(EXP_PERF_RENDER_FRAME,
        1000.0*(double)(SDL_GetPerformanceCounter()-start)/(double)hz);
}

/* ---- Full vblank: render + 50 Hz pacing ---------------------------
 * Called from WaitForVSync on the game/main thread. Pumps SDL events
 * here (main thread only) before rendering the frame. */
static void (*s_frame_hook)(void);

void Platform_SetFrameHook(void (*hook)(void))
{
    s_frame_hook = hook;
}

/* SWOS_KEY_SCRIPT="<frame>:<key> <frame>:<key> ..." (or comma-separated) -- press each key on that frame of
 * Platform_VBlank and release it three frames later. Key names are SDL's (Return,
 * Escape, Up, Down, Left, Right, Space ...). For driving a menu with nobody at the
 * keyboard: pair it with SWOS_PRESENT_CAPTURE to see what the keys did. Frame counts
 * depend on load times, so leave generous gaps. */
enum { kKeyScriptMax = 512 };
static struct { uint32_t frame; SDL_Keycode key; } s_key_script[kKeyScriptMax];
static int      s_key_script_len = -1;      /* -1 = not read yet */
static uint32_t s_key_script_frame;

static void push_key(SDL_Keycode key, int down)
{
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    ev.key.state = down ? SDL_PRESSED : SDL_RELEASED;
    ev.key.keysym.sym = key;
    ev.key.keysym.scancode = SDL_GetScancodeFromKey(key);
    SDL_PushEvent(&ev);
}

static void key_script_tick(void)
{
    if (s_key_script_len < 0) {
        const char *spec = getenv("SWOS_KEY_SCRIPT");
        s_key_script_len = 0;
        while (spec && *spec && s_key_script_len < kKeyScriptMax) {
            char name[32];
            unsigned frame;
            int used = 0;
            /* Entries are separated by spaces OR commas: a test harness that passes
             * environment through a word-split variable (relay_test.sh's HOST_ENV)
             * cannot carry spaces. */
            while (*spec == ',' || *spec == ' ')
                spec++;
            if (sscanf(spec, "%u:%31[^ ,]%n", &frame, name, &used) != 2 || used == 0)
                break;
            s_key_script[s_key_script_len].frame = frame;
            s_key_script[s_key_script_len].key   = SDL_GetKeyFromName(name);
            if (s_key_script[s_key_script_len].key == SDLK_UNKNOWN)
                fprintf(stderr, "[keys] SWOS_KEY_SCRIPT: unknown key '%s'\n", name);
            else
                s_key_script_len++;
            spec += used;
        }
        if (s_key_script_len > 0)
            fprintf(stderr, "[keys] SWOS_KEY_SCRIPT: %d key presses\n", s_key_script_len);
    }
    if (s_key_script_len == 0)
        return;
    for (int i = 0; i < s_key_script_len; i++) {
        if (s_key_script[i].frame == s_key_script_frame) {
            push_key(s_key_script[i].key, 1);
            fprintf(stderr, "[keys] frame %u: %s\n", (unsigned)s_key_script_frame,
                    SDL_GetKeyName(s_key_script[i].key));
        }
        if (s_key_script[i].frame + 3 == s_key_script_frame)
            push_key(s_key_script[i].key, 0);
    }
    s_key_script_frame++;
}

/* Progress remains visible in the OS window chrome while the original
 * 50 Hz CPU GameLoop runs without rendering. Never present a second frame,
 * consume UI input, advance the clock or change the OG simulation here.
 * Called on the main thread by the universal civil dispatcher only. */
/* OS service at CE transaction boundaries, main thread only. Do not run
 * the normal input dispatcher: it may arm debug actions or change menus.
 * The existing quit/window-only drain is also used by the timer thread. */
void Platform_UniversalCpuPump(void)
{
    if(!s_window)return;
    SDL_PumpEvents();
    pump_quit_only();
    /* Forward is synchronous; drain input instead of replaying a burst after
     * it returns. Preserve device/window/quit events and never pump menus. */
    SDL_FlushEvents(SDL_KEYDOWN,SDL_KEYUP);
    SDL_FlushEvent(SDL_TEXTINPUT);
    SDL_FlushEvents(SDL_JOYBUTTONDOWN,SDL_JOYBUTTONUP);
    SDL_FlushEvents(SDL_CONTROLLERBUTTONDOWN,SDL_CONTROLLERBUTTONUP);
    SDL_FlushEvents(SDL_MOUSEBUTTONDOWN,SDL_MOUSEBUTTONUP);
    int nkeys=0;
    const Uint8 *keys=SDL_GetKeyboardState(&nkeys);
    if(keys){
        const int n=nkeys<SDL_NUM_SCANCODES?nkeys:SDL_NUM_SCANCODES;
        for(int i=0;i<n;++i)s_forward_suppressed_repeat[i]=keys[i]!=0;
    }
    InputSDL_ClearKeyState();
    /* Original OG held-fire gate (also covers a held controller button). */
    { extern uint16_t _fireResetFlag; _fireResetFlag=1; }
}

void Platform_UniversalCpuProgress(uint32_t count)
{
    static char *saved_title;
    char title[112];
    if(!s_window)return;
    if(count) {
        if(!saved_title) {
            const char *current=SDL_GetWindowTitle(s_window);
            saved_title=SDL_strdup(current?current:"");
            if(!saved_title)return; /* presentation must never fail a fixture */
        }
        snprintf(title,sizeof title,
                 "SWOS Expanded - FORWARD TIME: CPU match %lu (OG quick result)",
                 (unsigned long)count);
        SDL_SetWindowTitle(s_window,title);
    } else if(saved_title) {
        SDL_SetWindowTitle(s_window,saved_title);
        SDL_free(saved_title);
        saved_title=NULL;
    }
}

int Platform_VBlank(void)
{
    /* Drive the Amiga Level-3 ISR from the main thread too, in case the
     * SDL_Timer worker thread is starved (common on WSL2 where main-
     * thread spin loops can monopolise CPU). The throttle inside the
     * wrapper means double-firing from both threads is harmless. */
    RunInt3HandlerThrottled();
    if (s_frame_hook)
        s_frame_hook();
    /* All physics/AI frames still run in the original GameLoop_Frame.
     * Only PRESENT and wall-time pacing are bypassed. Keep a sparse SDL
     * event pump so the Windows window remains responsive without giving
     * the CPU/CPU fixture to a human player. */
    if(ExpandedUniversal_NativeCpuSilent()) {
        static uint32_t silent_frames;
        s_last_main_render_ms=SDL_GetTicks();
        if((++silent_frames&63u)==0u)
            pump_events_any_thread();
        return _quitToDos?1:0;
    }
    return Platform_Present();
}

#ifdef SWOS_WASM_BUILD
/* Platform_DelayNextFrame's wait, for the browser's own pacing (Platform_Present). */
static double s_wasm_extra_ms;
#endif

void Platform_DelayNextFrame(uint32_t us)
{
#ifdef SWOS_WASM_BUILD
    /* The browser paces with its own deadline, below, not s_next_frame_perf: without
     * this a netplay time sync's "slow down a little" went nowhere, the browser that
     * ran ahead stayed ahead, and its peer rolled back (a clean two-browser match:
     * 31 rollbacks on one side, 1 on the other, 2 waits asked for and not taken). */
    s_wasm_extra_ms += us / 1000.0;
    return;
#endif
    if (s_vsync_enabled && s_display_hz > 0 && s_display_hz == Platform_ActivePacingFps()) {
        if (us >= 1000)
            SDL_Delay(us / 1000);
        return;
    }
    s_next_frame_perf += (Uint64)us * s_perf_freq / 1000000u;
}

/* Platform_VBlank without the VBlank interrupt: show the finished frame and pace. A
 * netplay match runs the interrupt inside its frame step instead, exactly once per
 * simulated frame (src/netplay_match.c). */
/* SWOS_PRESENT_STATS=1, the other half: how EVENLY frames are shown. The cost above
 * says whether a frame fits its budget; this says whether the frames arrive on a
 * steady beat, which is what a player sees as smooth or stuttering. Measured between
 * successive main-thread presents, against the rate the game is pacing at, so a
 * replay at its own recorded rate is judged against that rate. */
static void present_interval_stats(void)
{
    static Uint64 s_last, s_sum, s_min, s_max;
    static int32_t s_n, s_long, s_short;
    Uint64 now = SDL_GetPerformanceCounter();
    if (s_last) {
        Uint64 d = now - s_last;
        double period = (double)s_perf_freq / (double)Platform_ActivePacingFps();
        if (!s_n || d < s_min) s_min = d;
        if (d > s_max) s_max = d;
        s_sum += d;
        if ((double)d > period * 1.5) s_long++;
        if ((double)d < period * 0.5) s_short++;
        if (++s_n >= 250) {
            double ms = 1000.0 / (double)s_perf_freq;
            fprintf(stderr, "[present] interval %.2f ms mean, %.2f..%.2f ms, target %.2f ms "
                            "(%d Hz): %d long (>1.5x), %d short (<0.5x) of %d\n",
                    (double)s_sum / s_n * ms, (double)s_min * ms, (double)s_max * ms,
                    period * ms, Platform_ActivePacingFps(), s_long, s_short, s_n);
            s_sum = s_max = 0; s_n = s_long = s_short = 0;
        }
    }
    s_last = now;
}

int Platform_Present(void)
{
    {
        extern volatile uint16_t _playGame, _playHighlightFlag;
        Platform_ResourceSample((_playGame || _playHighlightFlag)?
            PLATFORM_RESOURCE_FRAME_MATCH:PLATFORM_RESOURCE_FRAME_NONMATCH);
    }
    if (s_debug_match_fast) {
        extern volatile uint16_t _playGame;
        if (!_playGame) {
            s_debug_match_fast=0;
            s_debug_fast_frame=0;
            fprintf(stderr,"[match-debug] restored normal match pacing\n");
        }
    }
    /* Stamp first so the async timer callback sees a recent main-thread
     * render as soon as we enter RenderFrame — prevents the timer from
     * firing a concurrent render while we're holding the mutex. */
    s_last_main_render_ms = SDL_GetTicks();
    /* Here, not in Platform_VBlank: a live netplay match presents its frames
     * directly, so a key script ticked only from VBlank stopped at kick-off and
     * could never press a key during an online match. */
    key_script_tick();
    if (s_present_stats)
        present_interval_stats();
    /* Four full original gameplay iterations per rendered frame when the
     * tester enables F12+5 inside a career match. Sprite/gameplay update
     * is still run by GameLoop_Frame on every iteration. Skip only the
     * expensive GPU upload/present and pump input on intermediate frames. */
#ifndef SWOS_WASM_BUILD
    if (debug_match_factor()==4 && (++s_debug_fast_frame&3)!=0) {
        pump_events_any_thread();
        s_next_frame_perf += (Uint64)((double)s_perf_freq /
                                         (double)Platform_ActivePacingFps());
        Uint64 now_fast=SDL_GetPerformanceCounter();
        if (s_next_frame_perf>now_fast) {
            Uint32 wait=(Uint32)((s_next_frame_perf-now_fast)*1000u/s_perf_freq);
            if (wait>0) SDL_Delay(wait);
        } else if (now_fast-s_next_frame_perf>s_perf_freq/10u) {
            s_next_frame_perf=now_fast;
        }
        return _quitToDos?1:0;
    }
#endif
    Platform_RenderFrame();

#ifndef SWOS_WASM_BUILD
    /* No 50-Hz VSYNC/D3D pacing during historical fast-forward.
     * Match physics outside midseason recovery retains the exact timing.
     * WASM must still yield to the browser event loop below. */
    if (Expanded_MidseasonJoin_Active()) {
        s_next_frame_perf=SDL_GetPerformanceCounter();
        if ((s_catchup_hidden_frames & 31u)==0u) SDL_Delay(0);
        return _quitToDos ? 1 : 0;
    }
#endif

#ifdef SWOS_WASM_BUILD
    /* The browser owns the event loop, so a C program must hand control back
     * every frame or the tab freezes. ASYNCIFY rewinds the C stack here and
     * resumes later — turning "render this frame, return to the browser" out of
     * the same blocking loop the native build runs. This ONE yield paces every
     * blocking loop in the game (match loop, menus, fades, replays), so no
     * per-loop rewrite is needed.
     *
     * Pace to a FIXED frame period that ABSORBS the frame's own work time. A plain
     * emscripten_sleep(period) sleeps the whole period AFTER rendering, so every
     * frame actually took work + period and the real rate fell well below target
     * (~35 fps). And because WASM has no timer thread, the game clock
     * (_currentGameTick) advances exactly once per Platform_VBlank — so a low frame
     * rate makes the whole game run in slow-motion. Sleep only (deadline - now), with
     * an accumulating deadline that self-corrects for setTimeout jitter; if a slow
     * frame overruns, resync instead of building up a backlog (no spiral of death). */
    {
        double period = 1000.0 / Platform_ActivePacingFps();
        static double s_frame_deadline;
        double now = emscripten_get_now();
        if (s_frame_deadline <= 0.0) s_frame_deadline = now;   /* first frame */
        s_frame_deadline += period;
        double sleep_ms = s_frame_deadline - now;
        if (sleep_ms < 1.0) {                 /* work overran the frame budget */
            sleep_ms = 1.0;                   /* still yield so the browser paints + polls input */
            /* Drop the backlog past one frame (s_catchup_frames), as the native limiter does. */
            if (now - s_frame_deadline > period * (s_catchup_frames - 1))
                s_frame_deadline = now + period - period * (s_catchup_frames - 1);
        } else if (sleep_ms > period) {       /* first frame / clock jumped back */
            sleep_ms = period;
            s_frame_deadline = now + period;
        }
        /* A wait netplay asked for (Platform_DelayNextFrame): this frame waits longer
         * and the whole schedule moves with it, as the native limiter's does. */
        if (s_wasm_extra_ms > 0.0) {
            double extra = s_wasm_extra_ms > 100.0 ? 100.0 : s_wasm_extra_ms;
            s_wasm_extra_ms = 0.0;
            sleep_ms += extra;
            s_frame_deadline += extra;
        }
        emscripten_sleep((unsigned)(sleep_ms + 0.5));
    }
    return _quitToDos ? 1 : 0;
#endif

    /* 50 Hz pacing — wait until the next frame boundary on the
     * high-resolution counter. Hybrid sleep + spin: SDL_Delay() for the
     * bulk of the wait (cheap on CPU, releases the core), then a busy
     * spin for the last ~2 ms to land on the deadline accurately. Even
     * with SDL_HINT_TIMER_RESOLUTION=1, SDL_Delay can still wake up
     * 1–2 ms late depending on what the OS scheduler is doing, and that
     * jitter is exactly what looks like "uneven framerate" to a player.
     *
     * Catch-up cap: if we fell behind by more than one frame (e.g. the
     * main thread blocked on a slow asset load), reset the deadline to
     * "now" instead of trying to render N frames back-to-back to catch
     * up — which would just make the next batch of frames feel even
     * more uneven. The 50 Hz audio tick is locked to the same loop so
     * skipping a catch-up keeps music time-aligned with game state. */
    /* Turbo skips the 50 Hz real-time wait entirely: under gdb we drive the
     * inferior frame-by-frame and want frames CPU-bound, not paced to a wall
     * clock the WSL2 scheduler stretches unpredictably. Skipping the
     * SDL_Delay + spin removes the per-frame real-time cost that
     * "timer-thread starvation" was ballooning to 10–120 s per cont. */
    if (s_harness_turbo)
        return _quitToDos ? 1 : 0;

    /* PACE ONCE, NEVER TWICE.
     *
     * When vsync is on AND the monitor refreshes at exactly our frame rate,
     * SDL_RenderPresent above already blocked for precisely one frame — it IS
     * the clock, and it is a better one than any timer, because it is the
     * display's own. Sleeping to a software deadline on top of that is pure
     * damage:
     *
     *  - It adds latency. The sleep sits between the present and the next
     *    frame's input poll, so everything the player does is seen that much
     *    later. A tester on a 50 Hz screen reported exactly this: "with vsync
     *    ON everything is totally smooth... but the input lag seems pretty
     *    huge, bigger than the +0.5 frames you expect from vsync".
     *  - It drifts. Our deadline advances by exactly 1/fps while the panel
     *    runs at its own slightly-different rate, so the gap between the two
     *    walks through the whole frame interval and periodically pushes the
     *    next present past a refresh — a hitch, then it repeats.
     *
     * Only when the two rates are EQUAL. At 60 Hz with a 50 Hz game, or any
     * multiple, present-alone would run the game at the monitor's rate, so the
     * limiter still has to gate it (SDL2's renderer vsync is swap-interval 1;
     * there is no "present every Nth refresh"). This is what Ruff n Tumble's
     * loop does too — vsync XOR a precise sleep, never both.
     *
     * The deadline is kept fresh so a later mode change (a DOS-gameplay
     * toggle, a replay at another rate) does not resume against a stale one. */
    if (s_vsync_enabled && s_display_hz > 0 &&
        s_display_hz == Platform_ActivePacingFps()) {
        s_next_frame_perf = SDL_GetPerformanceCounter();
        return _quitToDos ? 1 : 0;
    }

    /* Read the frame rate live so an in-game DOS-gameplay toggle — or a loaded
     * replay's own recorded framerate — re-paces each frame. */
    k_frame_secs = 1.0 / (double)Platform_ActivePacingFps();
    s_next_frame_perf += (Uint64)((double)s_perf_freq * k_frame_secs);
    Uint64 now = SDL_GetPerformanceCounter();

    {
    const Sint64 frame_perf = (Sint64)((double)s_perf_freq * k_frame_secs);
    if ((Sint64)(now - s_next_frame_perf) > frame_perf * s_catchup_frames) {
        /* Further behind than we catch up on (s_catchup_frames: one frame) — drop the
         * rest, and run what is left back to back. */
        s_next_frame_perf = now - (Uint64)(frame_perf * (s_catchup_frames - 1));
    } else {
        /* Sleep almost-to-deadline, leaving a 2 ms margin for the spin. */
        const Uint64 spin_margin = (Uint64)((double)s_perf_freq * 0.002);
        if (s_next_frame_perf > now + spin_margin) {
            double secs = (double)(s_next_frame_perf - now - spin_margin)
                          / (double)s_perf_freq;
            Uint32 ms = (Uint32)(secs * 1000.0);
            if (ms > 0) SDL_Delay(ms);
        }
        /* Spin out the remainder. SDL_Delay typically wakes 0–2 ms late
         * with TIMER_RESOLUTION=1; this loop is at most ~2 ms of spin. */
        while (SDL_GetPerformanceCounter() < s_next_frame_perf) {
            /* tight loop — SDL_GetPerformanceCounter is a CPU register read */
        }
    }
    }

    return _quitToDos ? 1 : 0;
}

Uint64 Platform_NowMs(void)
{
    return SDL_GetTicks64();
}

/* Mouse coordinates are window pixels; SDL converts them to the logical
 * 320/336-wide game canvas before the button hit test. */
int Platform_ExitConfirmHitTest(int mouseX,int mouseY) {
    float lx=0,ly=0;
    if(!s_renderer || !InputSDL_ExitConfirmOpen()) return -1;
    SDL_RenderWindowToLogical(s_renderer,mouseX,mouseY,&lx,&ly);
    int x=(_screen_width-160)/2,y=(_screen_height-68)/2;
    /* Mouse hitboxes follow the visible buttons after cropping the art. */
    if(ly<y+49 || ly>=y+64) return -1;
    if(lx>=x+7 && lx<x+79) return 0;
    if(lx>=x+82 && lx<x+154) return 1;
    return -1;
}
