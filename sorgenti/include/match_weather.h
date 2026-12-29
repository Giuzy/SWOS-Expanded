/*
 * match_weather.h -- visible match weather and pre-match WEATHER/PITCH text.
 *
 * Scope: offline career 2026/27. The pitch condition remains the original
 * game's; this module only describes it and draws over the finished frame.
 * It never changes gameplay, simulation state or the game's RNG.
 */
#ifndef MATCH_WEATHER_H
#define MATCH_WEATHER_H

#include <stddef.h>
#include <stdint.h>

typedef enum MatchWeatherKind {
    MATCH_WEATHER_NONE = 0,
    MATCH_WEATHER_DRIZZLE,
    MATCH_WEATHER_RAIN,
    MATCH_WEATHER_HEAVY_RAIN,
    MATCH_WEATHER_SNOW
} MatchWeatherKind;

/* SWOS pitch types: 0 frozen, 1 muddy, 2 wet, 3 soft, 4 normal, 5 dry, 6 hard. */
MatchWeatherKind MatchWeather_KindForPitch(unsigned pitchType);
const char *MatchWeather_WeatherLabel(unsigned pitchType);
const char *MatchWeather_PitchLabel(unsigned pitchType);

/* One compact pre-match line, e.g. "WEATHER: RAIN   PITCH: WET".
 * Returns 0 for an unknown pitch type or a buffer too small. */
int MatchWeather_InfoText(unsigned pitchType, char *out, size_t cap);

/* True only for a non-training offline career in world 2026/27. */
int MatchWeather_IsCareer2627(void);

/* Forget the visual-only seed/clock between matches. */
void MatchWeather_ResetVisual(void);

#ifdef SWOS_SDL_BUILD
#include <SDL.h>

/* Draw the effects directly into the current SDL render target, after the
 * game frame/HUD and before presentation. One GPU geometry pass, as in the
 * reference mod; no per-pixel CPU compositing. */
void MatchWeather_DrawFrame(SDL_Renderer *renderer, int width, int height);

/* Pre-match stadium presentation only: one line above the competition title.
 * Keeps the original menu entries and their coordinates untouched. */
void Expanded_PreMatchWeatherDraw(void);
#endif

#endif
