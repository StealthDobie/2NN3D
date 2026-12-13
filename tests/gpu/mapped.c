/* mapped.c: directional light isolates the tangent of an imported normal-mapped skin. */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "gpu.h"
#include "nn3d/color.h"
#include "nn3d/gltf_gpu.h"

enum {
    MAPPED_JOINTS = 60,
    MAPPED_CENTER = GPU_WIDTH * (GPU_HEIGHT / 2) + GPU_WIDTH / 2,
    MAPPED_OFFSET = 56,
    MAPPED_BLACK = 2,
    MAPPED_LIT = 120
};
static const float MAPPED_TOLERANCE = 3;
static const float MAPPED_Z = -4;
static const float MAPPED_X = 1.2f;
static const float MAPPED_HALF = 0.5f;
static const float MAPPED_BYTE = 255;

typedef struct {
    scene_t scene;
    camera_t camera;
    gltf_asset_t *asset;
    gltf_gpu_t *upload;
    texture_t opposite;
    size_t surface;
    render_skin_t skin;
    mat4_t matrices[MAPPED_JOINTS];
    render_pass_t pass;
} mapped_test_t;

/* Fill zeroed fixture storage. The caller releases partial uploads on failure. */
static gpu_status_t mapped_init(mapped_test_t *test, const game_t *game);

/* Rotate only the final joint so the mapped normal turns into a grazing light. */
static gpu_status_t mapped_check_pose(mapped_test_t *test, game_t *game);

/* Place two copies in bind pose with the same albedo but opposite tangent-space tilts. */
static gpu_status_t mapped_place_pair(mapped_test_t *test, size_t *right);

/* Compare the half-opacity sample under reversed light to the opaque reference. */
static gpu_status_t mapped_check_blend(mapped_test_t *test, game_t *game, size_t right);

gpu_status_t gpu_check_mapped(game_t *game)
{
    if (!game)
        return GPU_ERR_ARG;
    mapped_test_t *test = calloc(1, sizeof(*test));
    if (!test)
        return GPU_ERR_ALLOC;
    size_t right = NN_NONE;
    gpu_status_t status = mapped_init(test, game);
    if (status == GPU_OK)
        status = mapped_check_pose(test, game);
    if (status == GPU_OK)
        status = mapped_place_pair(test, &right);
    if (status == GPU_OK)
        status = mapped_check_blend(test, game, right);
    texture_deinit(&test->opposite);
    gltf_gpu_destroy(test->upload);
    gltf_asset_destroy(test->asset);
    free(test);
    printf("%s mapped skin and shared GGX albedo (%d)\n", status == GPU_OK ? "PASS" : "FAIL",
           status);
    return status;
}

static gpu_status_t mapped_init(mapped_test_t *test, const game_t *game)
{
    assert(test && game);
    char path[PATH_BYTES] = {0};
    if (gpu_asset_path(path, sizeof(path), "assets/mapped.gltf") != GPU_OK ||
        gltf_asset_create(&test->asset, path) != GLTF_OK ||
        gltf_gpu_create(&test->upload, test->asset) != GLTF_OK)
        return GPU_ERR_ASSET;
    scene_t *scene = &test->scene;
    gltf_placement_t place = {
        .gpu = test->upload, .parent = NN_NONE, .skin_nodes = &test->skin.node, .skin_capacity = 1
    };
    size_t needed = 0;
    if (gpu_scene_init(scene, &test->camera, game) != GPU_OK ||
        gltf_scene_add(scene, &needed, test->asset, place) != GLTF_OK ||
        scene_resolve_ref(scene, &test->surface, test->skin.node) != SCENE_OK ||
        scene_set_position(scene, test->surface, vec_make(0, 0, MAPPED_Z)) != SCENE_OK)
        return GPU_ERR_SCENE;
    scene_update(scene);
    test->skin.matrices = test->matrices;
    test->skin.count = MAPPED_JOINTS;
    test->pass = (render_pass_t){
        .scene = scene, .camera = &test->camera, .skins = &test->skin, .skin_count = 1,
        .width_px = GPU_WIDTH, .height_px = GPU_HEIGHT,
        .env = {.light_dir = {-1, 0, 0}, .sun_color = {1, 1, 1}, .sun_intensity = 1,
                .exposure = MAPPED_HALF, .tone = RENDER_TONE_NONE}
    };
    return GPU_OK;
}

static gpu_status_t mapped_check_pose(mapped_test_t *test, game_t *game)
{
    assert(test && game);
    for (size_t i = 0; i < MAPPED_JOINTS; ++i)
        test->matrices[i] = mat_identity();
    gpu_status_t status = gpu_read_pass(&game->renderer, &game->baseline, &test->pass);
    if (status != GPU_OK)
        return status;
    /* A Z rotation keeps the geometric normal fixed while turning U from +Y toward +X. */
    test->matrices[MAPPED_JOINTS - 1] = mat_rotate_z(-MAT_PI * MAPPED_HALF);
    status = gpu_read_pass(&game->renderer, &game->candidate, &test->pass);
    if (status != GPU_OK)
        return status;
    int bind = game->baseline.pixels[MAPPED_CENTER][0];
    int posed = game->candidate.pixels[MAPPED_CENTER][0];
    printf("Skin joint %d, bind %d, rotated %d\n", MAPPED_JOINTS, bind, posed);
    return bind <= MAPPED_BLACK && posed >= MAPPED_LIT ? GPU_OK : GPU_ERR_PICTURE;
}

static gpu_status_t mapped_place_pair(mapped_test_t *test, size_t *right)
{
    assert(test && right);
    const uint8_t pixel[GPU_RGBA] = {26, 128, 204, 255};
    texture_rgba8_t image = {
        .pixels = pixel, .bytes = sizeof(pixel), .width_px = 1, .height_px = 1
    };
    if (texture_upload_rgba(&test->opposite, image, TEXTURE_LINEAR) != TEXTURE_OK)
        return GPU_ERR_ASSET;
    test->pass.skins = NULL;
    test->pass.skin_count = 0;
    scene_t *scene = &test->scene;
    const scene_node_t *left = &scene->nodes[test->surface];
    mesh_t mesh = left->mesh;
    texture_t albedo = left->texture;
    scene_material_t material = left->material;
    material.normal_map = test->opposite;
    vec3_t a = vec_make(-MAPPED_X, 0, MAPPED_Z);
    vec3_t b = vec_make(MAPPED_X, 0, MAPPED_Z);
    if (scene_add(scene, right, NN_NONE) != SCENE_OK ||
        scene_set_drawable(scene, *right, mesh, albedo) != SCENE_OK ||
        scene_set_material(scene, *right, material) != SCENE_OK ||
        scene_set_position(scene, test->surface, a) != SCENE_OK ||
        scene_set_position(scene, *right, b) != SCENE_OK)
        return GPU_ERR_SCENE;
    scene_update(scene);
    return GPU_OK;
}

static gpu_status_t mapped_check_blend(mapped_test_t *test, game_t *game, size_t right)
{
    assert(test && game && right < test->scene.count);
    test->pass.env.light_dir = vec_make(0, -1, 0);
    gpu_status_t status = gpu_read_pass(&game->renderer, &game->baseline, &test->pass);
    if (status != GPU_OK)
        return status;
    scene_material_t material = test->scene.nodes[right].material;
    material.blend = SCENE_BLENDED;
    material.opacity = MAPPED_HALF;
    if (scene_set_material(&test->scene, right, material) != SCENE_OK)
        return GPU_ERR_SCENE;
    test->pass.env.light_dir = vec_make(0, 1, 0);
    status = gpu_read_pass(&game->renderer, &game->candidate, &test->pass);
    if (status != GPU_OK)
        return status;
    const size_t a = MAPPED_CENTER - MAPPED_OFFSET;
    const size_t b = MAPPED_CENTER + MAPPED_OFFSET;
    int opaque = game->baseline.pixels[a][0];
    int blended = game->candidate.pixels[b][0];
    float linear = color_srgb_to_linear((float)opaque / MAPPED_BYTE);
    float expected = MAPPED_BYTE * color_linear_to_srgb(linear * MAPPED_HALF);
    printf("GGX opaque %d, blended %d, expected %.1f\n", opaque, blended, (double)expected);
    bool dark = game->baseline.pixels[b][0] <= MAPPED_BLACK &&
                game->candidate.pixels[a][0] <= MAPPED_BLACK;
    bool half = fabsf((float)blended - expected) <= MAPPED_TOLERANCE;
    return dark && opaque >= MAPPED_LIT && half ? GPU_OK : GPU_ERR_PICTURE;
}
