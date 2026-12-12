/* test_rig.c: exercise imported poses and vertex influences through the public API. */
#include <stdlib.h>

#include "../src/core/gltf_import.h"
#include "nn3d/gltf.h"
#include "test.h"

enum {
    RIG_JOINTS = 2,
    RIG_CORNERS = 24,
    RIG_KEYS = 12,
    RIG_HZ = 60,
    RIG_LOOPS = 2
};
static const float RIG_DURATION_S = 5.5f;
static const float RIG_HEIGHT_M = 2;
static const float RIG_TIP_WEIGHT = 0.25f;
static const float RIG_FINAL = 2;
static const float RIG_HALF_S = 0.5f;
static const float RIG_EPS = 1e-5f;

static const char RIG_STRIP[] = NN3D_TEST_ROOT "/assets/SimpleSkin/SimpleSkin.gltf";
static const char RIG_REVERSED[] = NN3D_TEST_ROOT "/assets/gltf/rig.gltf";

/* The hierarchy, inverse binds and key target must all agree on the palette order. */
static void test_rig_bind(const anim_clip_t *clip);

/* Preserve influences across flat-normal vertex expansion. */
static void test_rig_strip(const gltf_asset_t *asset);

/* Verify a quarter turn of the top edge and return to bind on each loop. */
static void test_rig_play(const anim_clip_t *clip);

/* Commit the skin reference only when all primitives can be placed. */
static void test_rig_scene(const gltf_asset_t *asset);

/* Import a child-first joint list and weights whose sum is one half. */
static void test_rig_reversed(void);

/* Decode the small strip once for the byte boundary tests. */
static void test_rig_budgets(void);

/* Exercise a one-byte shortfall and exact fit for weights and shared clip storage. */
static void test_rig_limits(const cgltf_data *data);

/* Free partial imports after each combination of mesh and clip budgets. */
static void test_rig_budget(const cgltf_data *data, size_t mesh, size_t clip,
                            gltf_status_t expected);

void test_rig_run(void)
{
    test_rig_budgets();
    test_rig_reversed();
    gltf_asset_t *asset = NULL;
    gltf_status_t status = gltf_asset_create(&asset, RIG_STRIP);
    if (!test_check(status == GLTF_OK, "import SimpleSkin"))
        return;
    gltf_info_t info = gltf_asset_info(asset);
    test_check(info.nodes == 1 && info.slots == 1 && info.clips == 1, "one animated object");
    test_check(gltf_asset_clip(asset, 1) == NULL, "missing clip");
    const anim_clip_t *clip = gltf_asset_clip(asset, 0);
    anim_skeleton_t skeleton = gltf_asset_skeleton(asset);
    if (test_check(clip && skeleton.count == RIG_JOINTS && clip->skeleton.joints == skeleton.joints,
                   "clip uses asset joints")) {
        test_rig_bind(clip);
        test_rig_play(clip);
    }
    test_rig_strip(asset);
    test_rig_scene(asset);
    gltf_asset_destroy(asset);
}

static void test_rig_bind(const anim_clip_t *clip)
{
    anim_skeleton_t skeleton = clip->skeleton;
    if (!test_check(skeleton.count == RIG_JOINTS && skeleton.joints[0].parent == NN_NONE &&
                    skeleton.joints[1].parent == 0, "root precedes child"))
        return;
    anim_local_t pose[RIG_JOINTS] = {0};
    anim_pose_t out = {.items = pose, .count = RIG_JOINTS};
    mat4_t model[RIG_JOINTS] = {0};
    mat4_t skin[RIG_JOINTS] = {0};
    anim_palette_t palette = {.model = model, .skin = skin, .capacity = RIG_JOINTS};
    if (!test_check(anim_sample(clip, out, 0, false) == ANIM_OK, "sample strip bind pose"))
        return;
    if (!test_check(anim_build_palette(skeleton, palette, pose) == ANIM_OK, "rig bind sample"))
        return;
    mat4_t identity = mat_identity();
    for (size_t i = 0; i < RIG_JOINTS; ++i) {
        for (size_t k = 0; k < MAT_FLOATS; ++k)
            test_check(skin[i].m[k] == identity.m[k], "imported bind palette identity");
    }
}

static void test_rig_strip(const gltf_asset_t *asset)
{
    const gltf_mesh_t *mesh = gltf_asset_mesh(asset, 0);
    if (!test_check(mesh && mesh->weights && mesh->cpu.vertex_count == RIG_CORNERS,
                    "strip expanded to corners"))
        return;
    for (size_t i = 0; i < RIG_CORNERS; ++i) {
        const anim_weights_t *vertex = &mesh->weights[i];
        float tip = mesh->cpu.vertices[i].py / RIG_HEIGHT_M;
        test_check(vertex->weights[0] == 1 - tip && vertex->weights[1] == tip &&
                   vertex->joints[0] == 0 && (tip == 0 || vertex->joints[1] == 1),
                   "corner and source vertex weights agree");
    }
}

static void test_rig_play(const anim_clip_t *clip)
{
    if (!test_check(clip->duration_s == RIG_DURATION_S && clip->count == 1 &&
                    clip->channels[0].count == RIG_KEYS && clip->channels[0].joint == 1,
                    "strip rotation keys"))
        return;
    anim_player_t player = {.clip = clip, .loop = true};
    anim_local_t pose[RIG_JOINTS] = {0};
    anim_pose_t out = {.items = pose, .count = RIG_JOINTS};
    mat4_t model[RIG_JOINTS] = {0};
    mat4_t skin[RIG_JOINTS] = {0};
    anim_palette_t palette = {.model = model, .skin = skin, .capacity = RIG_JOINTS};
    size_t period = (size_t)(RIG_DURATION_S * (float)RIG_HZ);
    vec3_t tip = {.y = RIG_HEIGHT_M};
    vec3_t left = {.x = -1, .y = 1};
    for (size_t i = 1; i <= RIG_LOOPS * period; ++i) {
        anim_status_t status = anim_step(&player, out, NULL, 1.0 / (double)RIG_HZ);
        if (status == ANIM_OK)
            status = anim_build_palette(clip->skeleton, palette, pose);
        if (!test_check(status == ANIM_OK, "strip frame"))
            return;
        vec3_t point = mat_mul_point(skin[1], tip);
        if (i % period == RIG_HZ)
            test_check(vec_near(point, left, RIG_EPS), "strip bends around y = 1");
        if (i % period == 0)
            test_check(vec_near(point, tip, RIG_EPS), "strip loop returns to bind");
    }
}

static void test_rig_scene(const gltf_asset_t *asset)
{
    scene_t *scene = calloc(1, sizeof(*scene));
    if (!test_check(scene && scene_init(scene) == SCENE_OK, "rig fixture")) {
        free(scene);
        return;
    }
    nn_ref_t node = {0};
    size_t needed = 0;
    gltf_placement_t place = {.parent = NN_NONE, .skin_nodes = &node};
    gltf_status_t status = gltf_scene_add(scene, &needed, asset, place);
    test_check(status == GLTF_ERR_CAPACITY && needed == 1 && !scene->count, "short skin span");
    place.skin_capacity = 1;
    size_t slot = NN_NONE;
    status = gltf_scene_add(scene, &needed, asset, place);
    if (test_check(status == GLTF_OK && needed == 1 && scene->count == 1, "place strip")) {
        scene_status_t resolved = scene_resolve_ref(scene, &slot, node);
        test_check(resolved == SCENE_OK && slot == 0, "one scene slot for the entire strip");
    }
    free(scene);
}

static void test_rig_reversed(void)
{
    gltf_asset_t *asset = NULL;
    gltf_status_t status = gltf_asset_create(&asset, RIG_REVERSED);
    if (!test_check(status == GLTF_OK, "import reversed skin order"))
        return;
    const gltf_mesh_t *mesh = gltf_asset_mesh(asset, 0);
    if (test_check(mesh && mesh->weights && mesh->cpu.vertex_count, "triangle weights")) {
        const anim_weights_t *first = mesh->weights;
        test_check(first->joints[0] == 1 && first->joints[1] == 0 &&
                   first->weights[0] == RIG_TIP_WEIGHT && first->weights[1] == 1 - RIG_TIP_WEIGHT,
                   "normalized weights remapped to parent-first palette");
    }
    const anim_clip_t *clip = gltf_asset_clip(asset, 0);
    if (test_check(clip && clip->skeleton.count == RIG_JOINTS, "triangle clip")) {
        test_rig_bind(clip);
        anim_local_t pose[RIG_JOINTS] = {0};
        anim_pose_t out = {.items = pose, .count = RIG_JOINTS};
        test_check(anim_sample(clip, out, RIG_HALF_S, false) == ANIM_OK &&
                   pose[0].position.x == 1 && pose[1].scale.x == 1, "linear move and step hold");
        test_check(anim_sample(clip, out, 1, false) == ANIM_OK &&
                   pose[0].position.x == RIG_FINAL && pose[1].scale.x == RIG_FINAL,
                   "step reaches final key");
    }
    gltf_asset_destroy(asset);
}

static void test_rig_budgets(void)
{
    cgltf_options options = {0};
    cgltf_data *data = NULL;
    cgltf_result result = cgltf_parse_file(&options, RIG_STRIP, &data);
    if (!test_check(result == cgltf_result_success, "parse animated strip"))
        return;
    gltf_status_t status = gltf_validate(data);
    if (test_check(status == GLTF_OK, "validate strip for budget checks")) {
        result = cgltf_load_buffers(&options, data, RIG_STRIP);
        if (test_check(result == cgltf_result_success, "load animated strip buffers"))
            test_rig_limits(data);
    }
    cgltf_free(data);
}

static void test_rig_limits(const cgltf_data *data)
{
    /* Flat shading expands the skin to one influence record per triangle corner. */
    size_t mesh = RIG_CORNERS * (sizeof(mesh_vertex_t) + sizeof(anim_weights_t) + sizeof(uint32_t));
    size_t clip = RIG_KEYS * (sizeof(float) + sizeof(anim_value_t));
    test_rig_budget(data, mesh - 1, clip, GLTF_ERR_LIMIT);
    test_rig_budget(data, mesh, clip - 1, GLTF_ERR_LIMIT);
    test_rig_budget(data, mesh, clip, GLTF_OK);
    if (!test_check(data->animations_count == 1, "one source strip clip"))
        return;
    /* Borrow the same sampler twice. Each decoded clip owns its keys. */
    cgltf_animation clips[] = {data->animations[0], data->animations[0]};
    cgltf_data pair = *data;
    pair.animations = clips;
    pair.animations_count = 2;
    test_rig_budget(&pair, mesh, 2 * clip - 1, GLTF_ERR_LIMIT);
    test_rig_budget(&pair, mesh, 2 * clip, GLTF_OK);
}

static void test_rig_budget(const cgltf_data *data, size_t mesh, size_t clip,
                            gltf_status_t expected)
{
    gltf_asset_t *asset = calloc(1, sizeof(*asset));
    if (!test_check(asset != NULL, "allocate animated strip"))
        return;
    gltf_status_t status = gltf_read_nodes(asset, data);
    if (status == GLTF_OK)
        status = gltf_read_meshes(asset, data, mesh);
    if (status == GLTF_OK)
        status = gltf_read_skin(asset, data, clip);
    test_check(status == expected, "expanded weights and shared animation key budget");
    gltf_asset_destroy(asset);
}
