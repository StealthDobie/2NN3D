/* render_visual.c: derives one view without mutating the game's borrowed scene or lights. */

#include <assert.h>
#include <math.h>

#include "render_visual.h"

static const float VISUAL_FULL_TURN_RAD = 6.2831853f;
static const float VISUAL_NEUTRAL = 0.5f;
static const float VISUAL_BASE_HAZE_PER_M = 0.012f;

/* Apply shared lighting to the local environment. */
static void visual_light(render_env_t *env, const visual_settings_t *visual);

/* Turn a world-space vector around the vertical axis. */
static vec3_t visual_rotate(vec3_t direction, float azimuth);

/* Preserve the original resources while substituting the current view's gains. */
static void visual_borrow(render_pass_t *pass, visual_frame_t *storage);

/* Keep metering independent of post effects on the required local pass. Cannot fail. */
static void visual_bypass_effects(render_pass_t *pass);

/* Reject overflow in angular transforms or scaled colour channels. */
static bool visual_is_finite(const render_pass_t *pass);

/* Check each component of a vector. */
static bool visual_is_finite_vector(vec3_t value);

render_status_t render_visual_pass(render_pass_t *out, const render_pass_t *input,
                                   visual_frame_t *storage)
{
    assert(out && input && storage);
    if (!visual_is_valid(input->visual, input->scene))
        return RENDER_ERR_ARG;
    *out = *input;
    visual_light(&out->env, input->visual);
    visual_borrow(out, storage);
    const visual_settings_t *visual = input->visual;
    if (visual->false_color)
        visual_bypass_effects(out);
    return visual_is_finite(out) ? RENDER_OK : RENDER_ERR_ARG;
}

float visual_fog(const visual_settings_t *visual, float authored)
{
    if (!visual)
        return authored;
    return visual->haze * fmaxf(VISUAL_BASE_HAZE_PER_M, authored);
}

static void visual_light(render_env_t *env, const visual_settings_t *visual)
{
    assert(env && visual);
    env->light_dir = visual_rotate(env->light_dir, visual->azimuth);
    env->sun_intensity *= visual->sun / VISUAL_NEUTRAL;
    env->sky_intensity *= visual->sky;
    env->ambient *= visual->sky;
    env->sky_ambient = vec_scale(env->sky_ambient, visual->sky);
    env->clear_color = vec_scale(env->clear_color, visual->sky);
    env->bloom_strength = visual->bloom;
}

static vec3_t visual_rotate(vec3_t direction, float azimuth)
{
    float radians = (azimuth - VISUAL_NEUTRAL) * VISUAL_FULL_TURN_RAD;
    float cosine = cosf(radians);
    float sine = sinf(radians);
    return vec_make(cosine * direction.x + sine * direction.z, direction.y,
                    cosine * direction.z - sine * direction.x);
}

static void visual_borrow(render_pass_t *pass, visual_frame_t *storage)
{
    assert(pass && pass->visual && storage);
    const visual_settings_t *visual = pass->visual;
    if (pass->daylight) {
        storage->daylight = *pass->daylight;
        storage->daylight.direction = vec_scale(pass->env.light_dir, -1);
        pass->daylight = &storage->daylight;
    }
    if (pass->mirror) {
        storage->mirror = *pass->mirror;
        storage->mirror.preset = visual->preset;
        pass->mirror = &storage->mirror;
    }
    if (pass->radiance) {
        storage->radiance = *pass->radiance;
        storage->radiance.baked = visual->surface.baked;
        storage->radiance.realtime = visual->surface.realtime;
        storage->radiance.traced = visual->surface.traced;
        pass->radiance = &storage->radiance;
    }
}

static void visual_bypass_effects(render_pass_t *pass)
{
    assert(pass);
    assert(pass->visual);
    pass->env.bloom_strength = 0;
    pass->fxaa = false;
    pass->post = NULL;
    pass->stages = NULL;
    pass->stage_count = 0;
}

static bool visual_is_finite(const render_pass_t *pass)
{
    assert(pass);
    const render_env_t *env = &pass->env;
    vec3_t sun = vec_scale(env->sun_color, env->sun_intensity);
    return isfinite(env->sun_intensity) && visual_is_finite_vector(sun) &&
           visual_is_finite_vector(env->light_dir);
}

static bool visual_is_finite_vector(vec3_t value)
{
    return isfinite(value.x) && isfinite(value.y) && isfinite(value.z);
}
