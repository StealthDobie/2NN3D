/* test_weather.c: daylight sampling, changing cover and wet-surface persistence. */
#include <math.h>

#include "nn3d/weather.h"
#include "test.h"

static const weather_t WEATHER_CLEAR = {.wind = 0.25f};
static const weather_t WEATHER_RAIN = {.cloud_cover = 1, .mist = 0.75f, .wetness = 1, .wind = 1};
static const daylight_t WEATHER_DAY = {
    .colors = {.intensity = 1, .zenith = {0, 0, 1}, .horizon = {1, 1, 1}},
    .direction = {0, 1, 0}
};

/* Check daylight coverage boundaries including samples from the clock. */
static void test_weather_sky(void);

/* Check a transition without overwriting a dry prop or the view direction. */
static void test_weather_rain(void);

/* Failed samples leave every destination unchanged. */
static void test_weather_invalid(void);

void test_weather_run(void)
{
    test_weather_sky();
    test_weather_rain();
    test_weather_invalid();
}

static void test_weather_sky(void)
{
    daylight_t sky = WEATHER_DAY;
    sky.cloud_cover = NAN;
    test_check(!daylight_is_valid(&sky), "nonfinite cover");
    sky.cloud_cover = -0.001f;
    test_check(!daylight_is_valid(&sky), "negative cover");
    sky.cloud_cover = 1.001f;
    test_check(!daylight_is_valid(&sky), "excessive cover");
    sky.cloud_cover = 1;
    test_check(daylight_is_valid(&sky), "overcast sky");
    daylight_key_t key = {.colors = sky.colors};
    daylight_cfg_t cfg = {.keys = &key, .count = 1};
    test_check(daylight_sample(&cfg, &sky, 6) == DAYLIGHT_OK &&
               sky.cloud_cover == 0 && daylight_is_valid(&sky), "new clock sample clears clouds");
}

static void test_weather_rain(void)
{
    weather_t mix = {0};
    daylight_t sky = WEATHER_DAY;
    visual_settings_t look = visual_defaults();
    visual_override_t prop = {.surface = look.surface};
    prop.surface.wet = 0;
    look.overrides = &prop;
    look.override_count = 1;
    test_check(weather_blend(&mix, WEATHER_CLEAR, WEATHER_RAIN, 0.5f) == WEATHER_OK,
               "halfway between clear and rainy");
    test_check(weather_apply(&sky, &look, mix) == WEATHER_OK, "weather applied");
    test_check(test_near(look.surface.wet, 0.5f) && look.overrides == &prop &&
               look.overrides->surface.wet == 0, "wet scene with dry override");
    test_check(test_near(look.wind, 0.625f) && test_near(look.haze, 0.375f),
               "wind and mist interpolate independently");
    test_check(sky.colors.intensity < 1 && sky.colors.intensity > 0 &&
               sky.colors.zenith.x > 0 && sky.cloud_cover == 0.5f &&
               test_near_vec(WEATHER_DAY.direction, sky.direction), "diffuse skylight");
    test_check(weather_blend(&mix, WEATHER_CLEAR, WEATHER_RAIN, 1) == WEATHER_OK &&
               mix.mist == WEATHER_RAIN.mist, "end of transition");
}

static void test_weather_invalid(void)
{
    daylight_t sky = WEATHER_DAY;
    visual_settings_t look = visual_defaults();
    weather_t broken = WEATHER_CLEAR;
    broken.wind = NAN;
    weather_t mix = WEATHER_RAIN;
    test_check(weather_blend(&mix, broken, WEATHER_CLEAR, 0) == WEATHER_ERR_ARG &&
               mix.wetness == 1, "invalid transition endpoint");
    test_check(weather_blend(&mix, WEATHER_RAIN, WEATHER_CLEAR, 1.01f) == WEATHER_ERR_ARG &&
               mix.wetness == 1, "invalid transition fraction");
    test_check(weather_apply(&sky, &look, broken) == WEATHER_ERR_ARG &&
               sky.colors.intensity == 1 && look.wind == visual_defaults().wind,
               "failed forecast leaves sky and materials intact");
}
