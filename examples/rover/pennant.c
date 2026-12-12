/* pennant.c: one animated flag just off the start of the course. */

#include <assert.h>
#include <string.h>

#include "nn3d/gltf_gpu.h"
#include "pennant.h"

/* Stage the bind pose and one scene node while the player borrows the loaded clip. */
static bool pennant_add(pennant_t *flag, scene_t *scene, const char *path, vec3_t base);

bool pennant_toggle(pennant_t *flag, scene_t *scene, const char *path, vec3_t base)
{
    assert(flag && scene && path);
    if (!flag->asset) {
        if (pennant_add(flag, scene, path, base))
            return true;
        pennant_deinit(flag);
        return false;
    }
    size_t node = NN_NONE;
    if (scene_resolve_ref(scene, &node, flag->skin.node) != SCENE_OK)
        return false;
    if (scene_set_visible(scene, node, !flag->visible) != SCENE_OK)
        return false;
    /* The first frame after a pause may have no fixed step to refresh the endpoints. */
    if (!flag->visible)
        memcpy(flag->previous, flag->current, sizeof(flag->previous));
    flag->visible = !flag->visible;
    return true;
}

bool pennant_step(pennant_t *flag, float dt_s)
{
    assert(flag);
    if (!flag->visible)
        return true;
    memcpy(flag->previous, flag->current, sizeof(flag->previous));
    anim_pose_t out = {.items = flag->current, .count = PENNANT_JOINTS};
    return anim_step(&flag->player, out, NULL, dt_s) == ANIM_OK;
}

bool pennant_present(pennant_t *flag, render_pass_t *pass, float alpha)
{
    assert(flag && pass && !pass->skin_count);
    if (!flag->visible)
        return true;
    anim_local_t frame[PENNANT_JOINTS] = {0};
    anim_pose_t out = {.items = frame, .count = PENNANT_JOINTS};
    mat4_t model[PENNANT_JOINTS] = {0};
    anim_palette_t palette = {
        .model = model, .skin = flag->matrices, .capacity = PENNANT_JOINTS
    };
    const anim_clip_t *clip = flag->player.clip;
    if (anim_blend(out, flag->previous, flag->current, alpha) != ANIM_OK)
        return false;
    if (anim_build_palette(clip->skeleton, palette, frame) != ANIM_OK)
        return false;
    pass->skins = &flag->skin;
    pass->skin_count = 1;
    return true;
}

void pennant_deinit(pennant_t *flag)
{
    assert(flag);
    gltf_gpu_destroy(flag->gpu);
    gltf_asset_destroy(flag->asset);
    *flag = (pennant_t){0};
}

static bool pennant_add(pennant_t *flag, scene_t *scene, const char *path, vec3_t base)
{
    assert(flag && !flag->asset && scene && path);
    if (gltf_asset_create(&flag->asset, path) != GLTF_OK)
        return false;
    if (gltf_gpu_create(&flag->gpu, flag->asset) != GLTF_OK)
        return false;
    const anim_clip_t *clip = gltf_asset_clip(flag->asset, 0);
    anim_pose_t pose = {.items = flag->current, .count = PENNANT_JOINTS};
    if (!clip || clip->skeleton.count != PENNANT_JOINTS)
        return false;
    if (anim_sample(clip, pose, 0, true) != ANIM_OK)
        return false;
    memcpy(flag->previous, flag->current, sizeof(flag->previous));
    flag->player = (anim_player_t){.clip = clip, .loop = true};
    flag->skin = (render_skin_t){.matrices = flag->matrices, .count = PENNANT_JOINTS};
    gltf_placement_t place = {
        .parent = NN_NONE, .gpu = flag->gpu, .skin_nodes = &flag->skin.node, .skin_capacity = 1
    };
    size_t slots = 0;
    size_t node = NN_NONE;
    if (gltf_scene_add(scene, &slots, flag->asset, place) != GLTF_OK)
        return false;
    if (scene_resolve_ref(scene, &node, flag->skin.node) != SCENE_OK)
        return false;
    if (scene_set_position(scene, node, base) != SCENE_OK)
        return false;
    flag->visible = true;
    return true;
}
