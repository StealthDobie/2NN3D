#ifndef NN_RENDER_VISUAL_H
#define NN_RENDER_VISUAL_H

#include "nn3d/render.h"

/* Scratch for one view. The adjusted pass borrows these copies until presentation. */
typedef struct {
    mirror_surface_t mirror;
    radiance_pass_t radiance;
    daylight_t daylight;
} visual_frame_t;

/* Apply a borrowed mix to a validated view. Reject invalid settings or overflow. */
render_status_t render_visual_pass(render_pass_t *out, const render_pass_t *input,
                                   visual_frame_t *storage);

/* The sky and its reflected geometry share one 8 Hz drift phase in seconds. */
float visual_cloud_phase(const render_pass_t *pass);

/* Incident sky and secondary diffuse transport at one validated radiance sphere. */
vec3_t visual_interreflection(const render_pass_t *pass, size_t receiver);

/* Derive optical density for one material. A NULL mix keeps authored fog. */
float visual_fog(const visual_settings_t *visual, float authored);

#endif /* NN_RENDER_VISUAL_H */
