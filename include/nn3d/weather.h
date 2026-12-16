#ifndef NN_WEATHER_H
#define NN_WEATHER_H

#include "nn3d/daylight.h"
#include "nn3d/visual.h"

typedef enum {
    WEATHER_OK = 0,
    WEATHER_ERR_ARG = -1
} weather_status_t;

/* Normalized independent controls. Retain surface moisture when the clouds clear. */
typedef struct {
    float cloud_cover;
    float mist;
    float wetness;
    float wind;
} weather_t;

/* Evaluate a transition at fraction [0, 1]. Invalid input leaves out untouched. */
weather_status_t weather_blend(weather_t *out, weather_t start, weather_t end, float fraction);

/* Apply once to fresh copies of clear daylight and the game's valid visual mix.
 * Sets cloud cover, attenuates direct light, softens sky contrast, sets haze,
 * wind and surface wetness. Leaves explicit object overrides untouched.
 * Returns WEATHER_ERR_ARG without mutation for missing or invalid sky or weather. */
weather_status_t weather_apply(daylight_t *sky, visual_settings_t *look, weather_t weather);

#endif /* NN_WEATHER_H */
