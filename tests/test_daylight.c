/* test_daylight.c: clock wrapping, interpolation and integrated height fog. */
#include <math.h>

#include "nn3d/daylight.h"
#include "test.h"

static const float DAYLIGHT_TEST_EPS = 1e-5f;

/* Check a tilted path and continuity through the final key-to-first-key interval. */
static void test_daylight_clock(void);

/* Check the zero falloff and horizontal limits, plus the exact sloped integral. */
static void test_daylight_fog(void);

void test_daylight_run(void)
{
    test_daylight_clock();
    test_daylight_fog();
}

static void test_daylight_clock(void)
{
    vec3_t noon = daylight_sun(12, 5, 0.4f);
    test_check(noon.y > 0 && noon.z < 0 && daylight_sun(5, 5, 0.4f).y == 0 &&
               daylight_sun(0, 5, 0.4f).y < 0, "solar elevations");
    test_check(vec_near(daylight_sun(-12, 5, 0.4f), noon, DAYLIGHT_TEST_EPS), "wrapped sun");
    daylight_key_t keys[] = {
        {.hour = 2, .colors = {.intensity = 1, .zenith = {0, 1, 1}}},
        {.hour = 22, .colors = {.intensity = 3, .zenith = {1, 0, 1}}}
    };
    daylight_t before = {0}, after = {0}, midnight = {0};
    bool sampled = daylight_sample(&before, keys, 2, 23.999f, 6, 0) == DAYLIGHT_OK &&
                   daylight_sample(&after, keys, 2, 0.001f, 6, 0) == DAYLIGHT_OK &&
                   daylight_sample(&midnight, keys, 2, 24, 6, 0) == DAYLIGHT_OK;
    test_check(sampled && daylight_valid(&midnight) && midnight.colors.intensity == 2 &&
               vec_near(midnight.colors.zenith, vec_make(0.5f, 0.5f, 1), DAYLIGHT_TEST_EPS) &&
               vec_near(before.colors.zenith, after.colors.zenith, 0.001f), "seamless midnight");
    test_check(daylight_visibility(&midnight) == 0, "no sun at midnight");
    daylight_t day = {0};
    test_check(daylight_sample(&day, keys, 1, 12, 6, 0) == DAYLIGHT_OK &&
               daylight_visibility(&day) == 1 && day.colors.intensity == 1, "one key");
    test_check(daylight_sample(&day, keys, 1, 6.1f, 6, 0) == DAYLIGHT_OK &&
               daylight_visibility(&day) > 0 && daylight_visibility(&day) < 1, "sunrise fade");
    float saved = day.colors.intensity;
    keys[1].hour = keys[0].hour;
    test_check(daylight_sample(&day, keys, 2, 0, 6, 0) == DAYLIGHT_ERR_ARG &&
               day.colors.intensity == saved, "duplicate hours rejected");
    keys[0].colors.sun.y = NAN;
    test_check(daylight_sample(&day, keys, 1, 0, 6, 0) == DAYLIGHT_ERR_ARG, "bad colour");
}

static void test_daylight_fog(void)
{
    float low = daylight_fog(0.1f, 0.02f, 10, 0, 0);
    float high = daylight_fog(0.1f, 0.02f, 10, 50, 50);
    test_check(low > high && high > 0, "ground is hazier");
    float flat = daylight_fog(0.1f, 0, 10, -10, 50);
    test_check(fabsf(flat - (1 - expf(-1))) < DAYLIGHT_TEST_EPS, "constant density limit");
    float sloped = daylight_fog(0.1f, 0.1f, 10, 0, 10);
    float downhill = daylight_fog(0.1f, 0.1f, 10, 10, 0);
    test_check(fabsf(sloped - (1 - expf(-flat))) < DAYLIGHT_TEST_EPS && sloped == downhill,
               "integrated exponential density");
    test_check(fabsf(daylight_fog(0.1f, 0.02f, 10, 0, 1e-6f) - low) < DAYLIGHT_TEST_EPS,
               "nearly horizontal limit");
    test_check(daylight_fog(0, 1, 1, -500, 0) == 0, "fog bypass");
}
