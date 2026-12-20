/* test_rig.c: exercise imported poses and vertex influences through the public API. */
#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "../src/core/gltf_import.h"
#include "animation_fixture.h"
#include "nn3d/gltf.h"
#include "test.h"

enum {
    RIG_JOINTS = ANIM_TEST_JOINTS,
    RIG_MAPPED_JOINTS = 60,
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
static const char RIG_MAPPED[] = NN3D_TEST_ROOT "/assets/gltf/mapped.gltf";

/* Match each indexed vertex's tangent frame to its joint influences. */
static void test_rig_mapped(void);

/* The hierarchy, inverse binds and key target must all agree on the palette order. */
static void test_rig_bind(const anim_clip_t *clip);

/* Preserve influences across flat-normal vertex expansion. */
static void test_rig_strip(const gltf_asset_t *asset);

/* Verify a quarter turn of the top edge and return to bind on each loop. */
static void test_rig_play(const anim_clip_t *clip);

/* Commit the skin reference only when all primitives can be placed. */
static void test_rig_scene(const gltf_asset_t *asset, bool named);

/* Import a child-first joint list and weights whose sum is one half. */
static void test_rig_reversed(void);

/* Sample normalized integer keys through the public importer. */
static void test_rig_rotations(const gltf_asset_t *asset);

/* Borrow one parsed strip across the importer boundary tests. */
static void test_rig_document(void);

/* Reject a repeated joint, an out-of-range influence or a cubic sampler. */
static void test_rig_invalid(cgltf_data *data);

/* A JOINTS_0 index equal to the joint count must fail before remapping. */
static void test_rig_bad_index(cgltf_data *data);

/* Exercise a one-byte shortfall and exact fit for weights and shared clip storage. */
static void test_rig_limits(const cgltf_data *data);

/* Reuse the import pipeline under a pair of byte limits. */
static gltf_status_t test_rig_decode(const cgltf_data *data, size_t mesh, size_t clip);

void test_rig_run(void)
{
    test_rig_document();
    test_rig_reversed();
    test_rig_mapped();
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
    test_rig_scene(asset, false);
    gltf_asset_destroy(asset);
}

static void test_rig_mapped(void)
{
    gltf_asset_t *asset = NULL;
    gltf_status_t status = gltf_asset_create(&asset, RIG_MAPPED);
    if (!test_check(status == GLTF_OK, "import normal-mapped skin"))
        return;
    const gltf_mesh_t *mesh = gltf_asset_mesh(asset, 0);
    test_check(gltf_asset_skeleton(asset).count == RIG_MAPPED_JOINTS, "full ES palette");
    if (test_check(mesh && mesh->weights && mesh->cpu.vertex_count == 4 &&
                   mesh->cpu.index_count == 6, "mapped skin retains indexed vertices")) {
        gltf_map_t normal = mesh->maps[GLTF_MAP_NORMAL];
        test_check(normal.image == 0 && normal.space == TEXTURE_LINEAR, "linear skin normal map");
        for (size_t i = 0; i < mesh->cpu.vertex_count; ++i) {
            mesh_vertex_t v = mesh->cpu.vertices[i];
            mesh_tangent_t t = v.tangent;
            const anim_weights_t *w = &mesh->weights[i];
            float root = v.py > 0 ? 0.25f : 0.5f;
            test_check(v.nz == 1 && v.u == (v.py + 1) / 2 && v.v == (v.px + 1) / 2 &&
                       t.x == 0 && t.y == 1 && t.z == 0 && t.w == 1,
                       "skin tangent follows U along positive Y");
            test_check(w->joints[0] == 0 && w->joints[1] == RIG_MAPPED_JOINTS - 1 &&
                       w->weights[0] == root && w->weights[1] == 1 - root,
                       "skin weights follow the correct edge");
        }
    }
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
    test_anim_matrices_t storage = {0};
    anim_palette_t palette = test_anim_palette(&storage);
    if (!test_check(anim_sample(clip, out, 0, false) == ANIM_OK, "sample strip bind pose"))
        return;
    if (!test_check(anim_build_palette(skeleton, palette, pose) == ANIM_OK, "rig bind sample"))
        return;
    for (size_t i = 0; i < RIG_JOINTS; ++i)
        test_check(test_anim_is_identity(palette.skin[i]), "imported bind palette identity");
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
    test_anim_matrices_t storage = {0};
    anim_palette_t palette = test_anim_palette(&storage);
    size_t period = (size_t)(RIG_DURATION_S * (float)RIG_HZ);
    vec3_t tip = {.y = RIG_HEIGHT_M};
    vec3_t left = {.x = -1, .y = 1};
    for (size_t i = 1; i <= RIG_LOOPS * period; ++i) {
        anim_status_t status = anim_step(&player, out, NULL, 1.0 / (double)RIG_HZ);
        if (status == ANIM_OK)
            status = anim_build_palette(clip->skeleton, palette, pose);
        if (!test_check(status == ANIM_OK, "strip frame"))
            return;
        vec3_t point = mat_mul_point(palette.skin[1], tip);
        if (i % period == RIG_HZ)
            test_check(vec_near(point, left, RIG_EPS), "strip bends around y = 1");
        if (i % period == 0)
            test_check(vec_near(point, tip, RIG_EPS), "strip loop returns to bind");
    }
}

static void test_rig_scene(const gltf_asset_t *asset, bool named)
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
    gltf_instance_t instance = {0};
    place.instance = named ? &instance : NULL;
    place.skin_capacity = 1;
    size_t slot = NN_NONE;
    status = gltf_scene_add(scene, &needed, asset, place);
    if (test_check(status == GLTF_OK && needed == 1 && scene->count == 1, "place strip")) {
        scene_status_t resolved = scene_resolve_ref(scene, &slot, node);
        test_check(resolved == SCENE_OK && slot == 0, "one scene slot for the entire strip");
        if (named) {
            nn_ref_t found = {0};
            test_check(gltf_instance_find(&instance, &found, "strip") == GLTF_OK &&
                       found.slot == node.slot && found.generation == node.generation,
                       "the mesh name resolves to the placed skin");
            test_check(gltf_instance_find(&instance, &found, "hip") == GLTF_ERR_MISSING,
                       "skin joints have no scene names");
        }
    }
    free(scene);
}

static void test_rig_reversed(void)
{
    gltf_asset_t *asset = NULL;
    gltf_status_t status = gltf_asset_create(&asset, RIG_REVERSED);
    if (!test_check(status == GLTF_OK, "import reversed skin order"))
        return;
    test_rig_scene(asset, true);
    test_rig_rotations(asset);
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

static void test_rig_rotations(const gltf_asset_t *asset)
{
    assert(asset);
    /* Signed byte, unsigned byte, signed short, unsigned short. */
    const float y[] = {-1, 1, -1, 1};
    anim_local_t pose[RIG_JOINTS] = {0};
    anim_pose_t out = {.items = pose, .count = RIG_JOINTS};
    for (size_t i = 0; i < sizeof(y) / sizeof(y[0]); ++i) {
        const anim_clip_t *clip = gltf_asset_clip(asset, i + 1);
        anim_status_t status = anim_sample(clip, out, 1, false);
        if (!test_check(status == ANIM_OK, "sample normalized integer rotation"))
            return;
        vec3_t right = mat_right(quat_matrix(pose[1].rotation));
        test_check(vec_near(right, vec_make(0, y[i], 0), RIG_EPS), "packed quarter turn");
    }
}

static void test_rig_document(void)
{
    cgltf_options options = {0};
    cgltf_data *data = NULL;
    cgltf_result result = cgltf_parse_file(&options, RIG_STRIP, &data);
    if (!test_check(result == cgltf_result_success, "parse animated strip"))
        return;
    gltf_status_t status = gltf_validate(data);
    if (test_check(status == GLTF_OK, "validate strip for budget checks")) {
        result = cgltf_load_buffers(&options, data, RIG_STRIP);
        if (test_check(result == cgltf_result_success, "load animated strip buffers")) {
            test_rig_limits(data);
            test_rig_invalid(data);
        }
    }
    cgltf_free(data);
}

static void test_rig_invalid(cgltf_data *data)
{
    assert(data && data->skins_count && data->animations_count);
    cgltf_skin *skin = data->skins;
    if (!test_check(skin->joints_count == RIG_JOINTS, "two strip joints"))
        return;
    cgltf_node *child = skin->joints[1];
    skin->joints[1] = skin->joints[0];
    gltf_status_t status = test_rig_decode(data, GLTF_MAX_BYTES, GLTF_MAX_BYTES);
    skin->joints[1] = child;
    test_check(status == GLTF_ERR_FORMAT, "duplicate skin joint");
    test_rig_bad_index(data);

    /* Reuse twelve VEC4s as four triples of tangent, value, tangent. */
    cgltf_animation *animation = data->animations;
    cgltf_animation_sampler *sampler = animation->samplers;
    cgltf_accessor *times = sampler->input;
    cgltf_interpolation_type original = sampler->interpolation;
    size_t count = times->count;
    sampler->interpolation = cgltf_interpolation_type_cubic_spline;
    times->count = count / 3;
    status = test_rig_decode(data, GLTF_MAX_BYTES, GLTF_MAX_BYTES);
    sampler->interpolation = original;
    times->count = count;
    test_check(status == GLTF_ERR_UNSUPPORTED, "CUBICSPLINE is a valid unsupported layout");
}

static void test_rig_bad_index(cgltf_data *data)
{
    assert(data && data->meshes_count);
    const cgltf_mesh *mesh = data->meshes;
    const cgltf_accessor *joints = cgltf_find_accessor(mesh->primitives,
                                                      cgltf_attribute_type_joints, 0);
    if (!test_check(joints && joints->component_type == cgltf_component_type_r_16u,
                    "unsigned short joint stream"))
        return;
    cgltf_buffer_view *view = joints->buffer_view;
    const uint8_t *bytes = cgltf_buffer_view_data(view);
    uint8_t *copy = malloc(view->size);
    if (!test_check(copy != NULL, "copy strip influences"))
        return;
    memcpy(copy, bytes, view->size);
    uint16_t past_end = RIG_JOINTS;
    memcpy(copy + joints->offset, &past_end, sizeof(past_end));
    void *original = view->data;
    view->data = copy;
    gltf_status_t status = test_rig_decode(data, GLTF_MAX_BYTES, GLTF_MAX_BYTES);
    view->data = original;
    free(copy);
    test_check(status == GLTF_ERR_FORMAT, "JOINTS_0 cannot address one past the skin");
}

static void test_rig_limits(const cgltf_data *data)
{
    /* Flat shading expands the skin to one influence record per triangle corner. */
    size_t mesh = RIG_CORNERS * (sizeof(mesh_vertex_t) + sizeof(anim_weights_t) + sizeof(uint32_t));
    size_t clip = RIG_KEYS * (sizeof(float) + sizeof(anim_value_t));
    test_check(test_rig_decode(data, mesh - 1, clip) == GLTF_ERR_LIMIT, "short mesh budget");
    test_check(test_rig_decode(data, mesh, clip - 1) == GLTF_ERR_LIMIT, "short clip budget");
    test_check(test_rig_decode(data, mesh, clip) == GLTF_OK, "exact mesh and clip budgets");
    if (!test_check(data->animations_count == 1, "one source strip clip"))
        return;
    /* Borrow the same sampler twice. Each decoded clip owns its keys. */
    cgltf_animation clips[] = {data->animations[0], data->animations[0]};
    cgltf_data pair = *data;
    pair.animations = clips;
    pair.animations_count = 2;
    test_check(test_rig_decode(&pair, mesh, 2 * clip - 1) == GLTF_ERR_LIMIT, "short shared budget");
    test_check(test_rig_decode(&pair, mesh, 2 * clip) == GLTF_OK, "exact shared budget");
}

static gltf_status_t test_rig_decode(const cgltf_data *data, size_t mesh, size_t clip)
{
    assert(data);
    gltf_asset_t *asset = calloc(1, sizeof(*asset));
    if (!asset)
        return GLTF_ERR_ALLOC;
    gltf_status_t status = gltf_read_nodes(asset, data);
    if (status == GLTF_OK)
        status = gltf_read_meshes(asset, data, mesh);
    if (status == GLTF_OK)
        status = gltf_read_skin(asset, data, clip);
    gltf_asset_destroy(asset);
    return status;
}
