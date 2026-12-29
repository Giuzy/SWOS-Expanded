/*
 * match_weather.c -- visible rain/snow and pre-match weather text.
 *
 * Scope: offline career 2026/27. Pitch types already chosen by the original
 * game drive both the text and the overlay:
 *   0 frozen -> SNOW/FROST, 1 muddy -> HEAVY RAIN/MUDDY,
 *   2 wet -> RAIN/WET, 3 soft -> LIGHT RAIN/SOFT,
 *   4 normal -> CLEAR/PERFECT, 5 dry -> CLEAR/DRY, 6 hard -> CLEAR/HARD.
 * Normal/dry/hard get no precipitation. This module is visual only: it uses
 * no game RNG and writes nothing to gameplay state, saves or replays.
 *
 * The weather drawing is a C port of pitch-weather by C4ppy77 (MIT):
 * https://github.com/C4ppy77/pitch-weather-SWOS
 * Copyright (c) 2026 C4ppy77. The licence notice is preserved in
 * third_party/pitch-weather/LICENSE.txt.
 *
 * As in the reference mod, the effect is drawn directly into the game's
 * current SDL render target in ONE SDL_RenderGeometry batch after the game
 * frame and before presentation. The earlier CPU version blended an RGBA
 * copy pixel by pixel and was heavy enough to introduce visible stalls.
 */
#include "match_weather.h"
#include "world.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef SWOS_SDL_BUILD
#include <SDL.h>
#include <math.h>
#include "netplay_match.h"
#include "text_render.h"
#endif

static int mw_VisualStarted;
#ifdef SWOS_SDL_BUILD
static int mw_VisualSeed;
static Uint64 mw_VisualStartTicks;
static Uint64 mw_VisualFrame;
#endif

MatchWeatherKind MatchWeather_KindForPitch(unsigned pitchType)
{
    switch (pitchType) {
    case 0: return MATCH_WEATHER_SNOW;
    case 1: return MATCH_WEATHER_HEAVY_RAIN;
    case 2: return MATCH_WEATHER_RAIN;
    case 3: return MATCH_WEATHER_DRIZZLE;
    default: return MATCH_WEATHER_NONE;
    }
}

const char *MatchWeather_WeatherLabel(unsigned pitchType)
{
    switch (pitchType) {
    case 0: return "SNOW";
    case 1: return "HEAVY RAIN";
    case 2: return "RAIN";
    case 3: return "LIGHT RAIN";
    case 4:
    case 5:
    case 6: return "CLEAR";
    default: return NULL;
    }
}

const char *MatchWeather_PitchLabel(unsigned pitchType)
{
    switch (pitchType) {
    case 0: return "FROST";
    case 1: return "MUDDY";
    case 2: return "WET";
    case 3: return "SOFT";
    case 4: return "PERFECT";
    case 5: return "DRY";
    case 6: return "HARD";
    default: return NULL;
    }
}

int MatchWeather_InfoText(unsigned pitchType, char *out, size_t cap)
{
    const char *weather = MatchWeather_WeatherLabel(pitchType);
    const char *pitch = MatchWeather_PitchLabel(pitchType);
    int n;
    if (!weather || !pitch || !out || cap == 0)
        return 0;
    n = snprintf(out, cap, "WEATHER: %s   PITCH: %s", weather, pitch);
    return n > 0 && (size_t)n < cap;
}

int MatchWeather_IsCareer2627(void)
{
    extern uint16_t _gameType, _trainingGame;
#ifdef SWOS_SDL_BUILD
    if (NetplayMatch_IsLive())
        return 0;
#endif
    return World_Current() == WORLD_2627 && _gameType == 4u && _trainingGame == 0;
}

void MatchWeather_ResetVisual(void)
{
    mw_VisualStarted = 0;
#ifdef SWOS_SDL_BUILD
    mw_VisualSeed = 0;
    mw_VisualStartTicks = 0;
    mw_VisualFrame = 0;
#endif
}

#ifdef SWOS_SDL_BUILD

typedef struct MatchWeatherRainStyle {
    float drops;
    float length;
    float width;
    float alpha;
    float speed;
} MatchWeatherRainStyle;

typedef struct MatchWeatherSnowLayer {
    float share;
    float radius, radiusSpread;
    float speed, speedSpread;
    float alpha, alphaSpread;
    float core;
    float flutter;
    float wind;
} MatchWeatherSnowLayer;

typedef struct MatchWeatherSnowCharacter {
    float density;
    float size;
    float fall;
    float windDir;
    float windStrength;
    float gustiness;
    float gustPhase;
    int layout;
} MatchWeatherSnowCharacter;

typedef struct MatchWeather {
    MatchWeatherKind kind;
    float intensity;
    int seed;
} MatchWeather;

static const float kWeatherRainSlant = 0.22f;
static const float kWeatherReferenceHeight = 390.0f;
static const float kWeatherSnowFlakes = 340.0f;
static const MatchWeatherSnowLayer kWeatherSnowLayers[] = {
    /* Source speeds/gusts retained; big close flakes reduced in size. */
    { 0.50f, 0.85f, 0.45f, 0.045f, 0.02f, 0.45f, 0.2f, 0.5f, 4.0f, 0.45f },
    { 0.38f, 1.5f, 0.7f, 0.08f, 0.03f, 0.7f, 0.25f, 0.45f, 7.0f, 0.8f },
    { 0.12f, 2.3f, 1.0f, 0.15f, 0.06f, 0.55f, 0.25f, 0.3f, 12.0f, 1.4f }
};

#define MW_MAX_VERTICES 7000
#define MW_MAX_INDICES 30000
static SDL_Vertex mw_Vertices[MW_MAX_VERTICES];
static int mw_Indices[MW_MAX_INDICES];
static int mw_VertexCount, mw_IndexCount;

static void mw_DrawReset(void)
{
    mw_VertexCount = 0;
    mw_IndexCount = 0;
}

static float mw_Clamp(float v, float low, float high)
{
    return v < low ? low : (v > high ? high : v);
}

static float mw_Random(int i, int salt)
{
    double value = sin(i * 12.9898 + salt * 78.233) * 43758.5453;
    return (float)(value - floor(value));
}

static double mw_Wrap(double value, double range)
{
    double wrapped = fmod(value, range);
    return wrapped < 0.0 ? wrapped + range : wrapped;
}

static SDL_Color mw_Color(Uint8 r, Uint8 g, Uint8 b, float alpha)
{
    SDL_Color c;
    c.r = r;
    c.g = g;
    c.b = b;
    c.a = (Uint8)(mw_Clamp(alpha, 0.0f, 1.0f) * 255.0f);
    return c;
}

static SDL_FPoint mw_Point(float x, float y)
{
    SDL_FPoint p;
    p.x = x;
    p.y = y;
    return p;
}

static SDL_Vertex mw_Vertex(float x, float y, SDL_Color color)
{
    SDL_Vertex v;
    v.position = mw_Point(x, y);
    v.color = color;
    v.tex_coord = mw_Point(0.0f, 0.0f);
    return v;
}

static MatchWeather mw_ForPitchType(unsigned pitchType, float minute, int seed)
{
    MatchWeather weather;
    float low, high;
    double t, phase, wave, intensity;
    weather.kind = MATCH_WEATHER_NONE;
    weather.intensity = 0.0f;
    weather.seed = seed;
    switch (pitchType) {
    case 0: weather.kind = MATCH_WEATHER_SNOW; low = 0.55f; high = 1.0f; break;
    /* Rain density is steady for the whole match. The source effect lets it
     * drift in slow waves; keeping it fixed avoids the rain visibly thinning. */
    case 1: weather.kind = MATCH_WEATHER_HEAVY_RAIN; low = 1.0f; high = 1.0f; break;
    case 2: weather.kind = MATCH_WEATHER_RAIN; low = 0.75f; high = 0.75f; break;
    /* Light rain uses fewer, shorter drops than RAIN, but needs a stronger
     * stroke to stay visible on dark grass. */
    case 3: weather.kind = MATCH_WEATHER_DRIZZLE; low = 0.80f; high = 0.80f; break;
    default: return weather;
    }
    t = (double)(minute > 0.0f ? minute : 0.0f) / 90.0 * 2.0 * 3.14159265358979;
    phase = (double)seed * 3.14159265358979 / 180.0;
    wave = (sin(1.3 * t + phase) + 0.5 * sin(3.1 * t + 2.0 * phase)) / 1.5;
    intensity = low + (high - low) * (wave + 1.0) / 2.0;
    weather.intensity = (float)(round(intensity * 10.0) / 10.0);
    return weather;
}

static MatchWeatherRainStyle mw_RainStyle(MatchWeatherKind kind)
{
    MatchWeatherRainStyle s;
    if (kind == MATCH_WEATHER_DRIZZLE) {
        s.drops = 80.0f; s.length = 10.0f; s.width = 1.0f; s.alpha = 0.45f; s.speed = 1.1f;
    } else if (kind == MATCH_WEATHER_RAIN) {
        s.drops = 130.0f; s.length = 14.0f; s.width = 1.0f; s.alpha = 0.28f; s.speed = 1.5f;
    } else {
        s.drops = 210.0f; s.length = 20.0f; s.width = 1.2f; s.alpha = 0.32f; s.speed = 1.9f;
    }
    return s;
}

static const MatchWeatherSnowLayer *mw_SnowLayerFor(float pick)
{
    unsigned i;
    for (i = 0; i < sizeof kWeatherSnowLayers / sizeof kWeatherSnowLayers[0]; ++i) {
        if (pick < kWeatherSnowLayers[i].share)
            return &kWeatherSnowLayers[i];
        pick -= kWeatherSnowLayers[i].share;
    }
    return &kWeatherSnowLayers[0];
}

static MatchWeatherSnowCharacter mw_SnowCharacter(int seed)
{
    MatchWeatherSnowCharacter c;
    c.density = 0.7f + 0.8f * mw_Random(seed, 20);
    c.size = 0.85f + 0.55f * mw_Random(seed, 21);
    c.fall = 0.8f + 0.45f * mw_Random(seed, 22);
    c.windDir = mw_Random(seed, 23) < 0.5f ? -1.0f : 1.0f;
    c.windStrength = 0.2f + 1.8f * mw_Random(seed, 24) * mw_Random(seed, 25);
    c.gustiness = 0.4f + 1.2f * mw_Random(seed, 26);
    c.gustPhase = mw_Random(seed, 27) * 6.2832f;
    c.layout = seed * 997;
    return c;
}

static void mw_AddQuad(const SDL_FPoint corners[4], float headAlpha, float tailAlpha)
{
    static const int order[6] = { 0, 1, 2, 0, 2, 3 };
    SDL_Color head = mw_Color(255, 255, 255, headAlpha);
    SDL_Color tail = mw_Color(255, 255, 255, tailAlpha);
    int i, base;
    if (mw_VertexCount + 4 > MW_MAX_VERTICES || mw_IndexCount + 6 > MW_MAX_INDICES)
        return;
    base = mw_VertexCount;
    for (i = 0; i < 4; ++i)
        mw_Vertices[mw_VertexCount++] = mw_Vertex(corners[i].x, corners[i].y,
                                                  i < 2 ? head : tail);
    for (i = 0; i < 6; ++i)
        mw_Indices[mw_IndexCount++] = base + order[i];
}

/* Soft hexagonal snow disc: solid core out to core*radius, fading at the rim. */
static void mw_AddFlake(float x, float y, float radius, float core, float alpha)
{
    static const float kCos[6] = { 1.0f, 0.5f, -0.5f, -1.0f, -0.5f, 0.5f };
    static const float kSin[6] = { 0.0f, 0.866f, 0.866f, 0.0f, -0.866f, -0.866f };
    SDL_Color solid = mw_Color(255, 255, 255, alpha);
    SDL_Color clear = mw_Color(255, 255, 255, 0.0f);
    int i, base;
    if (mw_VertexCount + 13 > MW_MAX_VERTICES || mw_IndexCount + 54 > MW_MAX_INDICES)
        return;
    base = mw_VertexCount;
    mw_Vertices[mw_VertexCount++] = mw_Vertex(x, y, solid);
    for (i = 0; i < 6; ++i)
        mw_Vertices[mw_VertexCount++] = mw_Vertex(x + kCos[i] * radius * core,
                                                  y + kSin[i] * radius * core, solid);
    for (i = 0; i < 6; ++i)
        mw_Vertices[mw_VertexCount++] = mw_Vertex(x + kCos[i] * radius,
                                                  y + kSin[i] * radius, clear);
    for (i = 0; i < 6; ++i) {
        int inner = base + 1 + i;
        int nextInner = base + 1 + (i + 1) % 6;
        int outer = inner + 6;
        int nextOuter = nextInner + 6;
        mw_Indices[mw_IndexCount++] = base;
        mw_Indices[mw_IndexCount++] = inner;
        mw_Indices[mw_IndexCount++] = nextInner;
        mw_Indices[mw_IndexCount++] = inner;
        mw_Indices[mw_IndexCount++] = outer;
        mw_Indices[mw_IndexCount++] = nextOuter;
        mw_Indices[mw_IndexCount++] = inner;
        mw_Indices[mw_IndexCount++] = nextOuter;
        mw_Indices[mw_IndexCount++] = nextInner;
    }
}

static void mw_DrawWeather(SDL_Renderer *renderer, const SDL_Rect *area,
                           const MatchWeather *weather, double seconds, float fade)
{
    float width = (float)area->w, height = (float)area->h;
    float originX = (float)area->x, originY = (float)area->y;
    float unit = height / kWeatherReferenceHeight;
    SDL_BlendMode oldBlendMode;
    SDL_GetRenderDrawBlendMode(renderer, &oldBlendMode);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    mw_DrawReset();

    if (weather->kind == MATCH_WEATHER_SNOW) {
        MatchWeatherSnowCharacter character = mw_SnowCharacter(weather->seed);
        double waves = 38.0 * sin(seconds * 0.21 + character.gustPhase) +
                       17.0 * sin(seconds * 0.57 + 2.0 * character.gustPhase);
        double gust = character.windDir *
            (seconds * 14.0 * character.windStrength + character.gustiness * waves);
        int count = (int)(kWeatherSnowFlakes * character.density * weather->intensity);
        int flake;
        for (flake = 0; flake < count; ++flake) {
            int i = flake + character.layout;
            const MatchWeatherSnowLayer *layer = mw_SnowLayerFor(mw_Random(i, 8));
            float radius = (layer->radius + layer->radiusSpread * mw_Random(i, 5)) *
                           character.size * unit;
            float margin = radius * 2.0f;
            double speed = height * (layer->speed + layer->speedSpread * mw_Random(i, 3)) *
                           character.fall;
            float y = (float)mw_Wrap(mw_Random(i, 1) * height + seconds * speed,
                                     height + 2.0 * margin) - margin;
            double phase = mw_Random(i, 7) * 6.2832;
            double flutter = sin(seconds * (0.7 + 0.9 * mw_Random(i, 6)) + phase) *
                             layer->flutter +
                             sin(seconds * (1.9 + 1.4 * mw_Random(i, 9)) + 2.0 * phase) *
                             layer->flutter * 0.3;
            double drift = (gust * layer->wind + flutter) * unit;
            float x = (float)mw_Wrap(mw_Random(i, 2) * width + drift,
                                     width + 2.0 * margin) - margin;
            float twinkle = 0.85f + 0.15f *
                (float)sin(seconds * (2.0 + 3.0 * mw_Random(i, 10)) + phase);
            float alpha = (layer->alpha + layer->alphaSpread * mw_Random(i, 4)) *
                          twinkle * fade;
            mw_AddFlake(originX + x, originY + y, radius, layer->core, alpha);
            if (mw_VertexCount + 13 > MW_MAX_VERTICES || mw_IndexCount + 54 > MW_MAX_INDICES)
                break;
        }
    } else {
        MatchWeatherRainStyle style = mw_RainStyle(weather->kind);
        int count = (int)(style.drops * weather->intensity);
        float length = style.length * unit;
        float halfWidth = style.width * unit / 2.0f;
        double fall = (double)style.speed * (double)height;
        float normalX = 1.0f / (float)sqrt(1.0 + kWeatherRainSlant * kWeatherRainSlant);
        float normalY = -kWeatherRainSlant * normalX;
        int i;
        for (i = 0; i < count; ++i) {
            double speed = fall * (0.8 + 0.4 * mw_Random(i, 3));
            float y = (float)fmod(mw_Random(i, 1) * height + seconds * speed,
                                  height + length);
            float x = (float)fmod(mw_Random(i, 2) * width + seconds * speed * kWeatherRainSlant,
                                  width);
            float tailX = x - length * kWeatherRainSlant, tailY = y - length;
            float alpha = style.alpha * (0.6f + 0.4f * mw_Random(i, 4)) * fade;
            SDL_FPoint corners[4];
            corners[0] = mw_Point(originX + x - normalX * halfWidth,
                                   originY + y - normalY * halfWidth);
            corners[1] = mw_Point(originX + x + normalX * halfWidth,
                                   originY + y + normalY * halfWidth);
            corners[2] = mw_Point(originX + tailX + normalX * halfWidth,
                                   originY + tailY + normalY * halfWidth);
            corners[3] = mw_Point(originX + tailX - normalX * halfWidth,
                                   originY + tailY - normalY * halfWidth);
            mw_AddQuad(corners, alpha, 0.0f);
        }
    }
    if (mw_VertexCount > 0)
        SDL_RenderGeometry(renderer, NULL, mw_Vertices, mw_VertexCount,
                           mw_Indices, mw_IndexCount);
    SDL_SetRenderDrawBlendMode(renderer, oldBlendMode);
}

void MatchWeather_DrawFrame(SDL_Renderer *renderer, int width, int height)
{
    extern volatile uint16_t _playGame, _playHighlightFlag;
    extern uint16_t _pitchNumberAndType;
    extern uint8_t _gameTime[4];
    extern int g_fadeLevel;
    extern int32_t Pitch_DrawnThisMatch(void);
    SDL_Rect area;
    MatchWeather weather;
    unsigned pitchType;
    float minute, fade;
    double seconds;
    if (!renderer || width <= 0 || height <= 0)
        return;
    if (!MatchWeather_IsCareer2627() || !_playGame || _playHighlightFlag ||
        !Pitch_DrawnThisMatch() || g_fadeLevel <= 0) {
        MatchWeather_ResetVisual();
        return;
    }
    pitchType = (unsigned)(_pitchNumberAndType & 0xFFu);
    if (MatchWeather_KindForPitch(pitchType) == MATCH_WEATHER_NONE) {
        MatchWeather_ResetVisual();
        return;
    }
    if (!mw_VisualStarted) {
        mw_VisualStarted = 1;
        mw_VisualSeed = (int)(SDL_GetPerformanceCounter() % 360u);
        mw_VisualStartTicks = SDL_GetTicks64();
    }
    seconds = (double)(SDL_GetTicks64() - mw_VisualStartTicks) / 1000.0;
    minute = (float)((unsigned)_gameTime[1] * 100u +
                     (unsigned)_gameTime[2] * 10u +
                     (unsigned)_gameTime[3]) / 60.0f;
    if (minute > 90.0f)
        minute = 90.0f;
    weather = mw_ForPitchType(pitchType, minute, mw_VisualSeed);
    fade = mw_Clamp((float)g_fadeLevel / 128.0f, 0.0f, 1.0f);
    area.x = 0;
    area.y = 0;
    area.w = width;
    area.h = height;
    mw_DrawWeather(renderer, &area, &weather, seconds, fade);
}

void Expanded_PreMatchWeatherDraw(void)
{
    extern uintptr_t _currentMenuPtr;
    extern uint8_t _stadiumMenu[];
    extern void *_charTables[];
    extern uint16_t _pitchNumberAndType;
    char text[64];
    if (_currentMenuPtr != (uintptr_t)_stadiumMenu ||
        !MatchWeather_IsCareer2627() || !_charTables[0])
        return;
    if (!MatchWeather_InfoText((unsigned)(_pitchNumberAndType & 0xFFu),
                               text, sizeof text))
        return;
    DrawMenuTextCentered(160, 10, 2, (uint8_t *)text, (uint8_t *)_charTables[0]);
}

#endif
