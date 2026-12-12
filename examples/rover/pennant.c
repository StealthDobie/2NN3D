/* pennant.c: one animated flag just off the start of the course. */

#include <assert.h>
#include <string.h>

#include "nn3d/gltf_gpu.h"
#include "pennant.h"

/* Stage the bind pose and one scene node while the player borrows the loaded clip. */
static pennant_status_t pennant_add(pennant_t *flag, scene_t *scene, const char *path, vec3_t base);

/* Position the first frame without interpolating from the asset origin. */
static pennant_status_t pennant_place(pennant_t *flag, scene_t *scene, vec3_t base);

pennant_status_t pennant_toggle(pennant_t *flag, scene_t *scene, const char *path, vec3_t base)
{
    if (!flag || !scene || !path)
        return PENNANT_ERR_ARG;
    if (!flag->asset) {
        pennant_status_t status = pennant_add(flag, scene, path, base);
        if (status != PENNANT_OK)
            pennant_deinit(flag);
        return status;
    }
    size_t node = NN_NONE;
    scene_status_t status = scene_resolve_ref(scene, &node, flag->skin.node);
    if (status != SCENE_OK)
        return PENNANT_ERR_SCENE;
    status = scene_set_visible(scene, node, !flag->visible);
    if (status != SCENE_OK)
        return PENNANT_ERR_SCENE;
    /* The first frame after a pause may have no fixed step to refresh the endpoints. */
    if (!flag->visible)
        memcpy(flag->previous, flag->current, sizeof(flag->previous));
    flag->visible = !flag->visible;
    return PENNANT_OK;
}

pennant_status_t pennant_step(pennant_t *flag, float dt_s)
{
    if (!flag)
        return PENNANT_ERR_ARG;
    if (!flag->visible)
        return PENNANT_OK;
    memcpy(flag->previous, flag->current, sizeof(flag->previous));
    anim_pose_t out = {.items = flag->current, .count = PENNANT_JOINTS};
    anim_status_t status = anim_step(&flag->player, out, NULL, dt_s);
    return status == ANIM_OK ? PENNANT_OK : PENNANT_ERR_POSE;
}

pennant_status_t pennant_present(pennant_t *flag, render_pass_t *pass, float alpha)
{
    if (!flag || !pass || pass->skin_count)
        return PENNANT_ERR_ARG;
    if (!flag->visible)
        return PENNANT_OK;
    anim_local_t frame[PENNANT_JOINTS] = {0};
    anim_pose_t out = {.items = frame, .count = PENNANT_JOINTS};
    mat4_t model[PENNANT_JOINTS] = {0};
    anim_palette_t palette = {
        .model = model, .skin = flag->matrices, .capacity = PENNANT_JOINTS
    };
    const anim_clip_t *clip = flag->player.clip;
    anim_status_t status = anim_blend(out, flag->previous, flag->current, alpha);
    if (status != ANIM_OK)
        return PENNANT_ERR_POSE;
    status = anim_build_palette(clip->skeleton, palette, frame);
    if (status != ANIM_OK)
        return PENNANT_ERR_POSE;
    pass->skins = &flag->skin;
    pass->skin_count = 1;
    return PENNANT_OK;
}

void pennant_deinit(pennant_t *flag)
{
    if (!flag)
        return;
    gltf_gpu_destroy(flag->gpu);
    gltf_asset_destroy(flag->asset);
    *flag = (pennant_t){0};
}

static pennant_status_t pennant_add(pennant_t *flag, scene_t *scene, const char *path, vec3_t base)
{
    assert(flag && !flag->asset && scene && path);
    gltf_status_t status = gltf_asset_create(&flag->asset, path);
    if (status != GLTF_OK)
        return PENNANT_ERR_ASSET;
    const anim_clip_t *clip = gltf_asset_clip(flag->asset, 0);
    anim_pose_t pose = {.items = flag->current, .count = PENNANT_JOINTS};
    if (!clip || clip->skeleton.count != PENNANT_JOINTS)
        return PENNANT_ERR_ASSET;
    anim_status_t sample = anim_sample(clip, pose, 0, true);
    if (sample != ANIM_OK)
        return PENNANT_ERR_POSE;
    status = gltf_gpu_create(&flag->gpu, flag->asset);
    if (status != GLTF_OK)
        return PENNANT_ERR_UPLOAD;
    memcpy(flag->previous, flag->current, sizeof(flag->previous));
    flag->player = (anim_player_t){.clip = clip, .loop = true};
    flag->skin = (render_skin_t){.matrices = flag->matrices, .count = PENNANT_JOINTS};
    return pennant_place(flag, scene, base);
}

static pennant_status_t pennant_place(pennant_t *flag, scene_t *scene, vec3_t base)
{
    assert(flag && flag->asset && flag->gpu && scene);
    gltf_placement_t place = {
        .parent = NN_NONE, .gpu = flag->gpu, .skin_nodes = &flag->skin.node, .skin_capacity = 1
    };
    size_t slots = 0;
    size_t node = NN_NONE;
    gltf_status_t added = gltf_scene_add(scene, &slots, flag->asset, place);
    if (added != GLTF_OK)
        return PENNANT_ERR_SCENE;
    scene_status_t status = scene_resolve_ref(scene, &node, flag->skin.node);
    if (status != SCENE_OK)
        return PENNANT_ERR_SCENE;
    status = scene_set_position_immediate(scene, node, base);
    if (status != SCENE_OK)
        return PENNANT_ERR_SCENE;
    flag->visible = true;
    return PENNANT_OK;
}
