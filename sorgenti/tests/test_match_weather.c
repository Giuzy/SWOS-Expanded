/* Static checks for the weather text and scope. Not a gameplay capture. */
#include <stdio.h>
#include <string.h>
#include "match_weather.h"
#include "world.h"

uint16_t _gameType = 4;
uint16_t _trainingGame = 0;
static WorldId test_world = WORLD_2627;

WorldId World_Current(void)
{
    return test_world;
}

static int check(int condition, const char *name)
{
    if (!condition)
        fprintf(stderr, "FAIL %s\n", name);
    return condition;
}

int main(void)
{
    static const char *weather[7] = {
        "SNOW", "HEAVY RAIN", "RAIN", "LIGHT RAIN", "CLEAR", "CLEAR", "CLEAR"
    };
    static const char *pitch[7] = {
        "FROST", "MUDDY", "WET", "SOFT", "PERFECT", "DRY", "HARD"
    };
    char line[64], expected[64];
    int i, ok = 1;

    for (i = 0; i < 7; ++i) {
        snprintf(expected, sizeof expected, "WEATHER: %s   PITCH: %s",
                 weather[i], pitch[i]);
        ok &= check(MatchWeather_InfoText((unsigned)i, line, sizeof line),
                    "info text exists");
        ok &= check(strcmp(line, expected) == 0, expected);
        ok &= check(strcmp(MatchWeather_WeatherLabel((unsigned)i), weather[i]) == 0,
                    "weather label");
        ok &= check(strcmp(MatchWeather_PitchLabel((unsigned)i), pitch[i]) == 0,
                    "pitch label");
    }
    ok &= check(MatchWeather_KindForPitch(0) == MATCH_WEATHER_SNOW, "snow kind");
    ok &= check(MatchWeather_KindForPitch(1) == MATCH_WEATHER_HEAVY_RAIN, "heavy rain kind");
    ok &= check(MatchWeather_KindForPitch(2) == MATCH_WEATHER_RAIN, "rain kind");
    ok &= check(MatchWeather_KindForPitch(3) == MATCH_WEATHER_DRIZZLE, "light rain kind");
    for (i = 4; i <= 6; ++i)
        ok &= check(MatchWeather_KindForPitch((unsigned)i) == MATCH_WEATHER_NONE,
                    "clear has no precipitation");
    ok &= check(MatchWeather_KindForPitch(7) == MATCH_WEATHER_NONE, "unknown kind");
    ok &= check(!MatchWeather_InfoText(7, line, sizeof line), "unknown rejected");
    ok &= check(!MatchWeather_InfoText(4, line, 8), "small buffer rejected");
    ok &= check(!MatchWeather_InfoText(4, NULL, sizeof line), "null buffer rejected");

    test_world = WORLD_2627;
    _gameType = 4;
    _trainingGame = 0;
    ok &= check(MatchWeather_IsCareer2627(), "career 2627 in scope");
    _gameType = 0;
    ok &= check(!MatchWeather_IsCareer2627(), "friendly out of scope");
    _gameType = 4;
    _trainingGame = 1;
    ok &= check(!MatchWeather_IsCareer2627(), "training out of scope");
    _trainingGame = 0;
    test_world = WORLD_9697;
    ok &= check(!MatchWeather_IsCareer2627(), "9697 out of scope");

    printf("%s match weather labels/scope (%d conditions)\n", ok ? "PASS" : "FAIL", 7);
    return ok ? 0 : 1;
}
