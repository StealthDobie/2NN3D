/* visual.c: owns normalized scene settings and generation-safe surface selection. */

#include <assert.h>

#include "nn3d/visual.h"

static const visual_settings_t VISUAL_DEFAULTS = {
    .surface = {
        .wet = 0.76f, .sheen = 0.8f, .beads = 0.55f, .moss = 0.42f, .metal = 0.76f,
        .roughness = 0.48f, .shadow = 0.68f, .detail = 0.7f, .emission = 0.78f,
        .spill = 0.85f, .baked = 0.65f, .realtime = 0.5f, .traced = 0.65f
    },
    .sun = 0.55f, .sky = 0.8f, .azimuth = 0.5f, .haze = 0.28f, .fill = 0.5f,
    .rim = 0.5f, .bloom = 0.6f, .shafts = 0.16f,
    .preset = REFLECTION_QUALITY, .reflection = 0.93f, .waves = 0.54f, .wind = 0.42f,
    .ripple = 0.8f, .fresnel = 1, .glint = 0.65f, .displacement = 0.6f,
    .exposure = 0.5f, .temperature = 0.5f, .tint = 0.5f, .highlights = 0.5f,
    .shadows = 0.5f, .contrast = 0.5f, .saturation = 0.5f, .filmic = 0.2f,
    .sharpen = 0.18f, .glare = 0.12f, .halation = 0.08f, .aberration = 0,
    .grain = 0.11f, .vignette = 0.28f
};

/* Check every global gain without assuming any struct padding layout. */
static bool visual_has_valid_globals(const visual_settings_t *visual);

/* Check all gains that can be overridden for one object. */
static bool visual_has_valid_surface(const visual_surface_t *surface);

/* Resolve each override at most once per live scene slot. */
static bool visual_has_valid_targets(const visual_settings_t *visual, const scene_t *scene);

/* Check one normalized control, rejecting nonfinite values. */
static bool visual_is_unit(float value);

visual_settings_t visual_defaults(void)
{
    return VISUAL_DEFAULTS;
}

bool visual_is_valid(const visual_settings_t *visual, const scene_t *scene)
{
    if (!visual || !scene || scene->count > SCENE_MAX_NODES)
        return false;
    return reflection_is_valid_preset(visual->preset) && visual_has_valid_globals(visual) &&
           visual_has_valid_surface(&visual->surface) && visual_has_valid_targets(visual, scene);
}

const visual_surface_t *visual_surface_for(const visual_settings_t *visual, nn_ref_t node)
{
    if (!visual || visual->override_count > SCENE_MAX_NODES)
        return NULL;
    if (visual->override_count && !visual->overrides)
        return NULL;
    for (size_t i = 0; i < visual->override_count; ++i) {
        const visual_override_t *entry = &visual->overrides[i];
        if (entry->node.slot == node.slot && entry->node.generation == node.generation)
            return &entry->surface;
    }
    return &visual->surface;
}

static bool visual_has_valid_globals(const visual_settings_t *visual)
{
    assert(visual);
    const float gains[] = {
        visual->sun, visual->sky, visual->azimuth, visual->haze, visual->fill, visual->rim,
        visual->bloom, visual->shafts, visual->reflection, visual->waves, visual->wind,
        visual->ripple, visual->fresnel, visual->glint, visual->displacement, visual->exposure,
        visual->temperature, visual->tint, visual->highlights, visual->shadows, visual->contrast,
        visual->saturation, visual->filmic, visual->sharpen, visual->glare, visual->halation,
        visual->aberration, visual->grain, visual->vignette, visual->shoulder,
        visual->absorption, visual->shallows, visual->volumetrics, visual->cloudshadow,
        visual->adaptation, visual->diffusion
    };
    for (size_t i = 0; i < sizeof(gains) / sizeof(gains[0]); ++i) {
        if (!visual_is_unit(gains[i]))
            return false;
    }
    return true;
}

static bool visual_has_valid_surface(const visual_surface_t *surface)
{
    assert(surface);
    return visual_is_unit(surface->wet) && visual_is_unit(surface->sheen) &&
           visual_is_unit(surface->beads) && visual_is_unit(surface->moss) &&
           visual_is_unit(surface->metal) && visual_is_unit(surface->roughness) &&
           visual_is_unit(surface->shadow) && visual_is_unit(surface->detail) &&
           visual_is_unit(surface->emission) && visual_is_unit(surface->spill) &&
           visual_is_unit(surface->baked) && visual_is_unit(surface->realtime) &&
           visual_is_unit(surface->traced) && visual_is_unit(surface->microrelief) &&
           visual_is_unit(surface->crevice) && visual_is_unit(surface->bounce) &&
           visual_is_unit(surface->probes);
}

static bool visual_has_valid_targets(const visual_settings_t *visual, const scene_t *scene)
{
    assert(visual && scene && scene->count <= SCENE_MAX_NODES);
    if (visual->override_count > scene->count || (visual->override_count && !visual->overrides))
        return false;
    bool used[SCENE_MAX_NODES] = {false};
    for (size_t i = 0; i < visual->override_count; ++i) {
        const visual_override_t *entry = &visual->overrides[i];
        size_t slot = 0;
        scene_status_t status = scene_resolve_ref(scene, &slot, entry->node);
        if (status != SCENE_OK || used[slot] || !visual_has_valid_surface(&entry->surface))
            return false;
        used[slot] = true;
    }
    return true;
}

static bool visual_is_unit(float value)
{
    return value >= 0 && value <= 1;
}
