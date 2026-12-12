#ifndef ROVER_PENNANT_H
#define ROVER_PENNANT_H

#include "nn3d/gltf.h"
#include "nn3d/render.h"

enum { PENNANT_JOINTS = 2 };

/* The clip belongs to the asset. The frame palette is borrowed by a single draw. */
typedef struct {
    gltf_asset_t *asset;
    gltf_gpu_t *gpu;
    anim_player_t player;
    anim_local_t previous[PENNANT_JOINTS];
    anim_local_t current[PENNANT_JOINTS];
    mat4_t matrices[PENNANT_JOINTS];
    render_skin_t skin;
    bool visible;
} pennant_t;

/* Load on first use, then toggle visibility. Pass a zero-initialized flag and live scene.
 * A failed placement stops the demo. Release the flag when discarding its scene. */
bool pennant_toggle(pennant_t *flag, scene_t *scene, const char *path, vec3_t base);

/* Advance visible flags once per fixed step. */
bool pennant_step(pennant_t *flag, float dt_s);

/* Attach the interpolated palette to the rover pass. Neither endpoint changes. */
bool pennant_present(pennant_t *flag, render_pass_t *pass, float alpha);

/* Release both the GPU upload and the CPU asset while the context is current. */
void pennant_deinit(pennant_t *flag);

#endif /* ROVER_PENNANT_H */
