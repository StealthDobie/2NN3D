/* radiance.c: bakes static diffuse transfer into a slice atlas for mesh shading. */

#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../core/generation.h"
#include "gl.h"
#include "nn3d/mat.h"
#include "radiance.h"
#include "render_units.h"

enum {
    RADIANCE_UNIT = RENDER_UNIT_REFLECTION + 1,
    RADIANCE_SIDE = 32,
    RADIANCE_ROWS = RADIANCE_SIDE * RADIANCE_SIDE,
    RADIANCE_PROBES = RADIANCE_SIDE * RADIANCE_ROWS,
    RADIANCE_BYTES = RADIANCE_PROBES * TEXTURE_CHANNELS,
    RADIANCE_VECTOR_FLOATS = 4,
    RADIANCE_ARRAY_FLOATS = RADIANCE_MAX_SPHERES * RADIANCE_VECTOR_FLOATS,
    RADIANCE_RED = 0,
    RADIANCE_GREEN = 1,
    RADIANCE_BLUE = 2,
    RADIANCE_ALPHA = 3
};

static const float RADIANCE_MIN_M = 0.0001f;
static const float RADIANCE_MAX_M = 1e6f;
static const float RADIANCE_MAX_LIGHT = 64;
static const float RADIANCE_BYTE_MAX = UINT8_MAX;
static const float RADIANCE_DIFFUSE_SCALE = 2.0f / 3.0f;
static const float RADIANCE_HALF = 0.5f;

typedef struct {
    vec3_t energy;
    float visibility;
} radiance_probe_t;

/* Reject unbounded inputs before sampling caller-owned proxy data. */
static bool radiance_is_valid_config(const radiance_cfg_t *cfg);

/* Test a finite world-space vector against the supported scene extent. */
static bool radiance_is_position(vec3_t point);

/* Require nonnegative finite components no brighter than the supplied ceiling. */
static bool radiance_is_color(vec3_t color, float maximum);

/* Validate the radius, emission and diffuse reflectance of a required proxy. */
static bool radiance_is_sphere(const radiance_sphere_t *sphere);

/* Generate the atlas in temporary memory. On allocation or upload failure out stays empty. */
static radiance_status_t radiance_upload(texture_t *out, const radiance_cfg_t *cfg);

/* Convert a bounded grid coordinate to a world-space sample inside the bake cube. */
static vec3_t radiance_position(const radiance_cfg_t *cfg, size_t index);

/* Evaluate a probe's sky visibility and incoming diffuse energy at a finite sample. */
static radiance_probe_t radiance_sample(const radiance_cfg_t *cfg, vec3_t point);

/* Add the energy and sky occlusion of one validated proxy to the probe. */
static void radiance_accumulate(radiance_probe_t *probe, const radiance_cfg_t *cfg,
                                const radiance_sphere_t *sphere, vec3_t point);

/* Integrate reflected sunlight over the visible disk of a diffuse sphere. */
static float radiance_phase(vec3_t toward, vec3_t travel);

/* Store square-root RGB with linear visibility into a required four-byte destination. */
static void radiance_encode(uint8_t *out, radiance_probe_t probe);

/* Quantize positive energy up to the atlas's linear peak of four. */
static uint8_t radiance_channel(float energy);

/* Upload a bounded list of proxy geometry and surface coefficients. */
static void radiance_bind_proxies(const radiance_uniforms_t *uniforms, const radiance_cfg_t *cfg);

radiance_status_t radiance_bake(radiance_field_t *field, const radiance_cfg_t *cfg)
{
    if (!field || !cfg || !radiance_is_valid_config(cfg))
        return RADIANCE_ERR_ARG;
    radiance_field_t next = {.cfg = *cfg, .revision = nn_issue_generation()};
    if (!next.revision)
        return RADIANCE_ERR_LIMIT;
    next.cfg.light_dir = vec_normalize(cfg->light_dir);
    radiance_status_t status = radiance_upload(&next.atlas, &next.cfg);
    if (status != RADIANCE_OK)
        return status;
    radiance_deinit(field);
    *field = next;
    return RADIANCE_OK;
}

void radiance_deinit(radiance_field_t *field)
{
    if (!field)
        return;
    texture_deinit(&field->atlas);
    *field = (radiance_field_t){0};
}

uint64_t radiance_revision(const radiance_pass_t *pass)
{
    const radiance_field_t *field = pass ? pass->field : NULL;
    return field ? field->revision : 0;
}

bool radiance_is_valid(const radiance_pass_t *pass)
{
    if (!pass)
        return true;
    const radiance_field_t *field = pass->field;
    if (!field || !field->revision || !texture_is_live(field->atlas))
        return false;
    vec3_t gain = vec_make(pass->baked, pass->realtime, pass->traced);
    return field->cfg.count > 0 && field->cfg.count <= RADIANCE_MAX_SPHERES &&
           radiance_is_color(gain, 1);
}

radiance_uniforms_t radiance_cache(shader_t shader)
{
    assert(shader.program);
    return (radiance_uniforms_t){
        .controls = shader_uniform(shader, "u_radiance"),
        .bounds = shader_uniform(shader, "u_radiance_bounds"),
        .atlas = shader_uniform(shader, "u_radiance_atlas"),
        .centers = shader_uniform(shader, "u_radiance_centers[0]"),
        .colors = shader_uniform(shader, "u_radiance_colors[0]")
    };
}

void radiance_bind(const radiance_uniforms_t *uniforms, const radiance_pass_t *pass)
{
    assert(uniforms && radiance_is_valid(pass));
    /* WebGL validates sampler bindings even when a uniform branch is inactive. */
    if (!pass) {
        glUniform1i(uniforms->atlas, RENDER_UNIT_ALBEDO);
        glUniform4f(uniforms->controls, 0, 0, 0, 0);
        return;
    }
    const radiance_field_t *field = pass->field;
    const radiance_cfg_t *cfg = &field->cfg;
    texture_bind(field->atlas, RADIANCE_UNIT);
    glUniform1i(uniforms->atlas, RADIANCE_UNIT);
    glUniform4f(uniforms->controls, pass->baked, pass->realtime, pass->traced, (float)cfg->count);
    vec3_t center = cfg->center;
    glUniform4f(uniforms->bounds, center.x, center.y, center.z, cfg->half_extent_m);
    radiance_bind_proxies(uniforms, cfg);
}

static bool radiance_is_valid_config(const radiance_cfg_t *cfg)
{
    assert(cfg);
    if (cfg->count == 0 || cfg->count > RADIANCE_MAX_SPHERES)
        return false;
    if (!(cfg->half_extent_m >= RADIANCE_MIN_M && cfg->half_extent_m <= RADIANCE_MAX_M))
        return false;
    if (!radiance_is_position(cfg->center) || !radiance_is_position(cfg->light_dir) ||
        !radiance_is_color(cfg->sun, RADIANCE_MAX_LIGHT))
        return false;
    for (size_t i = 0; i < cfg->count; i++) {
        if (!radiance_is_sphere(&cfg->spheres[i]))
            return false;
    }
    return true;
}

static bool radiance_is_position(vec3_t point)
{
    return fabsf(point.x) <= RADIANCE_MAX_M && fabsf(point.y) <= RADIANCE_MAX_M &&
           fabsf(point.z) <= RADIANCE_MAX_M;
}

static bool radiance_is_color(vec3_t color, float maximum)
{
    assert(maximum > 0);
    return color.x >= 0 && color.y >= 0 && color.z >= 0 &&
           color.x <= maximum && color.y <= maximum && color.z <= maximum;
}

static bool radiance_is_sphere(const radiance_sphere_t *sphere)
{
    assert(sphere);
    return radiance_is_position(sphere->center) && radiance_is_color(sphere->albedo, 1) &&
           sphere->radius_m >= RADIANCE_MIN_M && sphere->radius_m <= RADIANCE_MAX_M &&
           sphere->emission >= 0 && sphere->emission <= RADIANCE_MAX_LIGHT;
}

static radiance_status_t radiance_upload(texture_t *out, const radiance_cfg_t *cfg)
{
    assert(out && cfg);
    assert(!texture_is_live(*out));
    uint8_t *pixels = malloc(RADIANCE_BYTES);
    if (!pixels)
        return RADIANCE_ERR_ALLOC;
    for (size_t i = 0; i < RADIANCE_PROBES; ++i) {
        vec3_t position = radiance_position(cfg, i);
        radiance_encode(pixels + i * TEXTURE_CHANNELS, radiance_sample(cfg, position));
    }
    texture_rgba8_t image = {
        .pixels = pixels, .bytes = RADIANCE_BYTES,
        .width_px = RADIANCE_SIDE, .height_px = RADIANCE_ROWS
    };
    texture_status_t status = texture_upload_rgba(out, image, TEXTURE_LINEAR);
    free(pixels);
    GLenum error = glGetError();
    if (status == TEXTURE_OK && error == GL_NO_ERROR)
        return RADIANCE_OK;
    texture_deinit(out);
    return RADIANCE_ERR_GL;
}

static vec3_t radiance_position(const radiance_cfg_t *cfg, size_t index)
{
    assert(cfg && index < RADIANCE_PROBES);
    vec3_t grid = vec_make((float)(index % RADIANCE_SIDE), (float)(index / RADIANCE_ROWS),
                           (float)((index / RADIANCE_SIDE) % RADIANCE_SIDE));
    float extent = cfg->half_extent_m;
    float step = (extent + extent) / (RADIANCE_SIDE - 1);
    vec3_t lower = vec_sub(cfg->center, vec_make(extent, extent, extent));
    return vec_add(lower, vec_scale(grid, step));
}

static radiance_probe_t radiance_sample(const radiance_cfg_t *cfg, vec3_t point)
{
    assert(cfg && cfg->count <= RADIANCE_MAX_SPHERES);
    radiance_probe_t probe = {.visibility = 1};
    for (size_t i = 0; i < cfg->count; ++i)
        radiance_accumulate(&probe, cfg, &cfg->spheres[i], point);
    return probe;
}

static void radiance_accumulate(radiance_probe_t *probe, const radiance_cfg_t *cfg,
                                const radiance_sphere_t *sphere, vec3_t point)
{
    assert(probe && cfg && sphere);
    vec3_t delta = vec_sub(sphere->center, point);
    float area = sphere->radius_m * sphere->radius_m;
    float disk = area / fmaxf(area, vec_dot(delta, delta));
    float phase = radiance_phase(vec_normalize(delta), cfg->light_dir);
    vec3_t light = vec_scale(cfg->sun, phase);
    vec3_t bounce = vec_make(light.x * sphere->albedo.x, light.y * sphere->albedo.y,
                             light.z * sphere->albedo.z);
    vec3_t energy = vec_add(bounce, vec_scale(sphere->albedo, sphere->emission));
    probe->energy = vec_add(probe->energy, vec_scale(energy, disk));
    probe->visibility *= RADIANCE_HALF * (1 + sqrtf(1 - disk));
}

static float radiance_phase(vec3_t toward, vec3_t travel)
{
    if (vec_dot(travel, travel) == 0)
        return 0;
    float cosine = vec_clampf(vec_dot(toward, travel), -1, 1);
    float integral = sqrtf(1 - cosine * cosine) + (MAT_PI - acosf(cosine)) * cosine;
    return RADIANCE_DIFFUSE_SCALE * integral / MAT_PI;
}

static void radiance_encode(uint8_t *out, radiance_probe_t probe)
{
    assert(out && probe.visibility >= 0 && probe.visibility <= 1);
    out[RADIANCE_RED] = radiance_channel(probe.energy.x);
    out[RADIANCE_GREEN] = radiance_channel(probe.energy.y);
    out[RADIANCE_BLUE] = radiance_channel(probe.energy.z);
    out[RADIANCE_ALPHA] = (uint8_t)roundf(probe.visibility * RADIANCE_BYTE_MAX);
}

static uint8_t radiance_channel(float energy)
{
    assert(energy >= 0);
    float encoded = sqrtf(energy) * RADIANCE_HALF;
    return (uint8_t)roundf(fminf(1, encoded) * RADIANCE_BYTE_MAX);
}

static void radiance_bind_proxies(const radiance_uniforms_t *uniforms, const radiance_cfg_t *cfg)
{
    assert(uniforms && cfg);
    assert(cfg->count <= RADIANCE_MAX_SPHERES);
    float centers[RADIANCE_ARRAY_FLOATS] = {0};
    float colors[RADIANCE_ARRAY_FLOATS] = {0};
    for (size_t i = 0; i < cfg->count; ++i) {
        const radiance_sphere_t *sphere = &cfg->spheres[i];
        vec3_t point = sphere->center;
        vec3_t color = sphere->albedo;
        float geometry[RADIANCE_VECTOR_FLOATS] = {point.x, point.y, point.z, sphere->radius_m};
        float material[RADIANCE_VECTOR_FLOATS] = {color.x, color.y, color.z, sphere->emission};
        size_t offset = i * RADIANCE_VECTOR_FLOATS;
        memcpy(centers + offset, geometry, sizeof(geometry));
        memcpy(colors + offset, material, sizeof(material));
    }
    glUniform4fv(uniforms->centers, (GLsizei)cfg->count, centers);
    glUniform4fv(uniforms->colors, (GLsizei)cfg->count, colors);
}
