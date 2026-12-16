/* weather.c: resolve a game-owned forecast before rendering either view. */
#include <assert.h>
#include <math.h>

#include "nn3d/weather.h"

static const float WEATHER_MAX_SUN_LOSS = 0.91f;
static const float WEATHER_SKY_DIFFUSION = 0.72f;

/* Check a normalized, finite gain. */
static bool weather_in_range(float gain);

/* Reject malformed forecasts before writing a destination. */
static bool weather_is_valid(weather_t weather);

/* Blend finite endpoints without overflowing. Fraction must be normalized. */
static float weather_mix(float start, float end, float fraction);

/* Blend linear sky radiance toward the horizon under thick clouds. */
static vec3_t weather_diffuse(vec3_t zenith, vec3_t horizon, float cover);

weather_status_t weather_blend(weather_t *out, weather_t start, weather_t end, float fraction)
{
    if (!out || !weather_in_range(fraction) || !weather_is_valid(start) || !weather_is_valid(end))
        return WEATHER_ERR_ARG;
    *out = (weather_t){
        .cloud_cover = weather_mix(start.cloud_cover, end.cloud_cover, fraction),
        .mist = weather_mix(start.mist, end.mist, fraction),
        .wetness = weather_mix(start.wetness, end.wetness, fraction),
        .wind = weather_mix(start.wind, end.wind, fraction)
    };
    assert(weather_is_valid(*out));
    return WEATHER_OK;
}

weather_status_t weather_apply(daylight_t *sky, visual_settings_t *look, weather_t weather)
{
    if (!look || !daylight_is_valid(sky) || !weather_is_valid(weather))
        return WEATHER_ERR_ARG;
    float cover = weather.cloud_cover;
    daylight_colors_t *colors = &sky->colors;
    sky->cloud_cover = cover;
    colors->intensity *= 1 - WEATHER_MAX_SUN_LOSS * cover * cover;
    colors->zenith = weather_diffuse(colors->zenith, colors->horizon, cover);
    look->haze = weather.mist;
    look->surface.wet = weather.wetness;
    look->wind = weather.wind;
    assert(daylight_is_valid(sky));
    return WEATHER_OK;
}

static bool weather_in_range(float gain)
{
    return isfinite(gain) && gain >= 0 && gain <= 1;
}

static bool weather_is_valid(weather_t weather)
{
    return weather_in_range(weather.cloud_cover) && weather_in_range(weather.mist) &&
           weather_in_range(weather.wetness) && weather_in_range(weather.wind);
}

static float weather_mix(float start, float end, float fraction)
{
    assert(weather_in_range(fraction));
    return (float)((1 - (double)fraction) * start + (double)fraction * end);
}

static vec3_t weather_diffuse(vec3_t zenith, vec3_t horizon, float cover)
{
    assert(weather_in_range(cover));
    float amount = WEATHER_SKY_DIFFUSION * cover * cover;
    return vec_make(weather_mix(zenith.x, horizon.x, amount),
                    weather_mix(zenith.y, horizon.y, amount),
                    weather_mix(zenith.z, horizon.z, amount));
}
