#ifndef NN_VISUAL_H
#define NN_VISUAL_H

#include "nn3d/reflection.h"
#include "nn3d/scene.h"

/* All gains are finite, in [0, 1]. A receiver needs a radiance field for the
 * three light transport gains. Emission scales an authored light source. */
typedef struct {
    float wet;
    float sheen;
    float beads;
    float moss;
    float metal;
    float roughness;
    float shadow;
    float detail;
    float emission;
    float spill;
    float baked;
    float realtime;
    float traced;
    /* Receiver-local relief, recess shading, transport and probe gain. */
    float microrelief;
    float crevice;
    float bounce;
    float probes;
} visual_surface_t;

/* Copy the scene surface first, then change the desired gains for one live node.
 * A new generation in the same slot never inherits the previous settings. */
typedef struct {
    nn_ref_t node;
    visual_surface_t surface;
} visual_override_t;

/* Borrowed for one render. Each node can appear at most once in overrides.
 * All floats must be finite in [0, 1]. The water settings require a mirror.
 * The remaining lighting, camera and display settings affect the entire view. */
typedef struct {
    visual_surface_t surface;
    const visual_override_t *overrides;
    size_t override_count;

    float sun;
    float sky;
    float azimuth;
    float haze;
    float fill;
    float rim;
    float bloom;
    float shafts;

    reflection_preset_t preset;
    float reflection;
    float waves;
    float wind;
    float ripple;
    float fresnel;
    float glint;
    float displacement;

    float exposure;
    float temperature;
    float tint;
    float highlights;
    float shadows;
    float contrast;
    float saturation;
    float filmic;
    float sharpen;
    float glare;
    float halation;
    float aberration;
    float grain;
    float vignette;

    /* Roll off exposed peaks above 0.5 before the tone curve. Zero disables it.
     * False colour meters stops from 18% grey in the exposed linear scene.
     * It bypasses bloom, lens, grading, FXAA and game post stages for this view. */
    float shoulder;
    bool false_color;

    /* The extra water controls require a bed. Only atmosphere affects the
     * mirrored world. Camera operations run once on the finished view. */
    float absorption;
    float shallows;
    float volumetrics;
    float cloudshadow;
    float adaptation;
    float diffusion;
} visual_settings_t;

/* Return a complete starting mix with Quality reflections, no node overrides. */
visual_settings_t visual_defaults(void);

/* Reject missing settings, out-of-range controls or invalid scene references. */
bool visual_is_valid(const visual_settings_t *visual, const scene_t *scene);

/* Look up the borrowed surface for a node in a validated mix. A missing mix
 * returns NULL. A node without an override inherits the scene surface. */
const visual_surface_t *visual_surface_for(const visual_settings_t *visual, nn_ref_t node);

#endif /* NN_VISUAL_H */
