/* daylight.c: pure helpers for a game-owned clock and sky table. */
#include <math.h>
#include <stdint.h>

#include "nn3d/daylight.h"

static const float DAYLIGHT_HOURS = 24;
static const float DAYLIGHT_HALF_PI = 1.5707963268f;
static const float DAYLIGHT_TAU = 6.2831853072f;
static const float DAYLIGHT_HORIZON_SINE = 0.1f;
static const float DAYLIGHT_DIRECTION_EPS = 1e-4f;
static const double DAYLIGHT_MAX_EXPONENT = 80;

/* Wrap finite hours, including negative offsets. */
static float daylight_hour(float hour);

/* Checks the colour channels for nonnegative finite values. */
static bool daylight_color_valid(vec3_t color);

/* Checks a complete set of interpolation endpoints. */
static bool daylight_colors_valid(daylight_colors_t colors);

/* Blend linear RGB without gamma encoding. */
static vec3_t daylight_mix(vec3_t a, vec3_t b, float t);

vec3_t daylight_sun(float hour, float sunrise_hour, float tilt_rad)
{
    if (!isfinite(hour) || !isfinite(sunrise_hour) || !(fabsf(tilt_rad) < DAYLIGHT_HALF_PI))
        return vec_zero();
    float elapsed = daylight_hour(daylight_hour(hour) - daylight_hour(sunrise_hour));
    float angle = elapsed * (DAYLIGHT_TAU / DAYLIGHT_HOURS);
    float height = sinf(angle);
    return vec_make(cosf(angle), height * cosf(tilt_rad), -height * sinf(tilt_rad));
}

daylight_status_t daylight_sample(daylight_t *out, const daylight_key_t *keys, size_t count,
                                  float hour, float sunrise_hour, float tilt_rad)
{
    if (out == NULL || keys == NULL || count == 0 || count > SIZE_MAX / sizeof(*keys))
        return DAYLIGHT_ERR_ARG;
    vec3_t sun = daylight_sun(hour, sunrise_hour, tilt_rad);
    if (vec_dot(sun, sun) == 0)
        return DAYLIGHT_ERR_ARG;
    float time = daylight_hour(hour);
    size_t next = 0;
    for (size_t i = 0; i < count; i++) {
        float h = keys[i].hour;
        if (!(h >= 0 && h < DAYLIGHT_HOURS) || (i > 0 && h <= keys[i - 1].hour) ||
            !daylight_colors_valid(keys[i].colors))
            return DAYLIGHT_ERR_ARG;
        if (h <= time)
            next = i + 1;
    }
    size_t previous = next == 0 ? count - 1 : next - 1;
    if (next == count)
        next = 0;
    float start = keys[previous].hour;
    float end = keys[next].hour;
    if (time < start)
        time += DAYLIGHT_HOURS;
    if (end <= start)
        end += DAYLIGHT_HOURS;
    float t = (time - start) / (end - start);
    daylight_colors_t a = keys[previous].colors;
    daylight_colors_t b = keys[next].colors;
    daylight_colors_t colors = {
        .zenith = daylight_mix(a.zenith, b.zenith, t),
        .horizon = daylight_mix(a.horizon, b.horizon, t),
        .ground = daylight_mix(a.ground, b.ground, t),
        .sun = daylight_mix(a.sun, b.sun, t),
        .intensity = a.intensity + (b.intensity - a.intensity) * t,
        .falloff_per_m = a.falloff_per_m + (b.falloff_per_m - a.falloff_per_m) * t
    };
    *out = (daylight_t){.colors = colors, .direction = sun};
    return DAYLIGHT_OK;
}

bool daylight_valid(const daylight_t *day)
{
    return day != NULL && daylight_colors_valid(day->colors) &&
           fabsf(vec_dot(day->direction, day->direction) - 1) <= DAYLIGHT_DIRECTION_EPS;
}

float daylight_visibility(const daylight_t *day)
{
    if (day == NULL || !(day->colors.intensity > 0))
        return 0;
    return vec_clampf(day->direction.y / DAYLIGHT_HORIZON_SINE, 0, 1);
}

float daylight_fog(float density_per_m, float falloff_per_m, float depth_m,
                   float start_y_m, float end_y_m)
{
    if (!isfinite(density_per_m) || density_per_m <= 0 || !isfinite(depth_m) || depth_m <= 0 ||
        !isfinite(falloff_per_m) || falloff_per_m < 0 || !isfinite(start_y_m) ||
        !isfinite(end_y_m))
        return 0;
    /* Integrate from the lower endpoint. expm1 retains accuracy near horizontal. */
    double k = falloff_per_m;
    double span = k * fabs((double)end_y_m - start_y_m);
    double weight = span == 0 ? 1 : -expm1(-span) / span;
    double lower = fmin(start_y_m, end_y_m);
    double density = density_per_m * exp(fmin(-k * lower, DAYLIGHT_MAX_EXPONENT));
    return (float)-expm1(-density * depth_m * weight);
}

static float daylight_hour(float hour)
{
    float wrapped = fmodf(hour, DAYLIGHT_HOURS);
    return wrapped < 0 ? wrapped + DAYLIGHT_HOURS : wrapped;
}

static bool daylight_color_valid(vec3_t color)
{
    return isfinite(color.x) && color.x >= 0 && isfinite(color.y) && color.y >= 0 &&
           isfinite(color.z) && color.z >= 0;
}

static bool daylight_colors_valid(daylight_colors_t colors)
{
    return daylight_color_valid(colors.zenith) && daylight_color_valid(colors.horizon) &&
           daylight_color_valid(colors.ground) && daylight_color_valid(colors.sun) &&
           isfinite(colors.intensity) && colors.intensity >= 0 &&
           isfinite(colors.falloff_per_m) && colors.falloff_per_m >= 0;
}

static vec3_t daylight_mix(vec3_t a, vec3_t b, float t)
{
    return vec_add(a, vec_scale(vec_sub(b, a), t));
}
