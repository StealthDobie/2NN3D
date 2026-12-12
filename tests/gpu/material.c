/* Controlled GGX samples on a front-facing plane and one authored texture set. */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu.h"
#include "nn3d/gltf_gpu.h"
#include "nn3d/mesh_gpu.h"

enum {
    CENTER = GPU_WIDTH * (GPU_HEIGHT / 2) + GPU_WIDTH / 2,
    AWAY = CENTER + 112,
    LAMBERT_TOLERANCE = 4,
    LAMBERT_MIN = 186,
    LAMBERT_MAX = 189,
    HALF_LINEAR = 188,
    QUARTER_LINEAR = 137,
    TRIANGLE_SLOTS = 2,
    MIN_AUTHORED_PIXELS = 1000
};

static const float MATERIAL_POLISHED = 0.2f;

enum {
    FLAT,
    TILTED,
    SMOOTH,
    DIELECTRIC,
    GENERATED,
    BASE = GENERATED,
    PACKED,
    NORMAL,
    MAPS
};

typedef struct {
    scene_t scene;
    camera_t camera;
    size_t surface;
    mesh_t quad;
    texture_t maps[MAPS];
    gltf_asset_t *triangle;
    gltf_gpu_t *upload;
    render_pass_t pass;
} material_test_t;

/* Set up the fixture once and compare the standard and forced RGBA8 paths. */
static gpu_status_t material_check_paths(material_test_t *test, game_t *game);

/* Assemble a unit-facing quad and compute its tangent frame before upload. */
static bool material_build_plane(mesh_t *out_plane);

/* Build the front-facing plane and its camera. The caller releases partial resources. */
static bool material_init(material_test_t *test, game_t *game);

/* Upload single-texel linear fixtures and load authored data with the proper transfer. */
static bool material_load_maps(material_test_t *test);

/* Reject short buffers and invalid image descriptors without creating a texture. */
static bool material_check_upload(void);

/* Submit the current material and read back one full display image. */
static bool material_read(material_test_t *test, renderer_t *renderer, gpu_frame_t *frame,
                          scene_material_t material);

/* Check the rough dielectric against Lambert and return its centre red sample. */
static bool material_check_dielectric(material_test_t *test, game_t *game, int *out_rough);

/* Compare each RGB channel against the white reference without display clipping. */
static bool material_is_bounded(const gpu_frame_t *sample, const gpu_frame_t *reference);

/* Compare smooth and rough metals, normal decoding and both packed channels. */
static bool material_check_direct(material_test_t *test, game_t *game);

/* Compare the authored base texture with and without its packed and normal maps. */
static bool material_check_authored(material_test_t *test, game_t *game);

/* Compare the packed maps to the polished metal frame and rough dielectric sample. */
static bool material_check_packed(material_test_t *test, game_t *game, int rough);

/* Check flat specular sky, emission with no direct light and the authored maps. */
static bool material_check_indirect(material_test_t *test, game_t *game);

/* Exercise glTF import, upload and placement when one PNG has four material uses. */
static gpu_status_t material_check_import(material_test_t *test, game_t *game);

/* Isolate the two transfer functions by sampling each texture through emission. */
static bool material_check_encoding(material_test_t *test, game_t *game, scene_material_t material);

gpu_status_t gpu_check_material(game_t *game)
{
    if (game == NULL)
        return GPU_ERR_ARG;
    /* Keep the temporary scene off the WebAssembly stack. */
    material_test_t *test = calloc(1, sizeof(*test));
    if (test == NULL)
        return GPU_ERR_ALLOC;
    gpu_status_t status = material_check_paths(test, game);
    gltf_gpu_destroy(test->upload);
    gltf_asset_destroy(test->triangle);
    for (size_t i = 0; i < MAPS; i++)
        texture_deinit(&test->maps[i]);
    mesh_deinit(&test->quad);
    free(test);
    if (!render_device_is_ok())
        return GPU_ERR_RENDER;
    printf("%s GGX material checks\n", status == GPU_OK ? "PASS" : "FAIL");
    return status;
}

static gpu_status_t material_check_paths(material_test_t *test, game_t *game)
{
    assert(test != NULL && game != NULL);
    if (!material_init(test, game))
        return GPU_ERR_SCENE;
    if (!material_check_upload())
        return GPU_ERR_ASSET;
    if (!material_load_maps(test))
        return GPU_ERR_ASSET;
    if (!material_check_direct(test, game))
        return GPU_ERR_PICTURE;
    test->pass.force_rgba8 = true;
    if (!material_check_direct(test, game))
        return GPU_ERR_PICTURE;
    test->pass.force_rgba8 = false;
    /* A unit point one metre in front gives nearly the same centre irradiance.
     * Exercise both data maps in this shader variant too. */
    light_t point = {.position = {0, 0, -2}, .color = {1, 1, 1}, .intensity = 1, .range_m = 4};
    test->pass.env.sun_intensity = 0;
    test->pass.local_lights = (light_list_t){.lights = &point, .count = 1};
    bool matches = material_check_direct(test, game);
    test->pass.local_lights = (light_list_t){0};
    if (!matches)
        return GPU_ERR_PICTURE;
    if (!material_check_indirect(test, game))
        return GPU_ERR_PICTURE;
    return material_check_import(test, game);
}

static bool material_build_plane(mesh_t *out_plane)
{
    assert(out_plane != NULL);
    mesh_vertex_t vertices[] = {
        {.px = -2, .py = -1, .pz = -3, .nz = 1},
        {.px =  2, .py = -1, .pz = -3, .nz = 1, .u = 1},
        {.px =  2, .py =  1, .pz = -3, .nz = 1, .u = 1, .v = 1},
        {.px = -2, .py =  1, .pz = -3, .nz = 1, .v = 1}
    };
    uint32_t indices[] = {0, 1, 2, 0, 2, 3};
    mesh_cpu_t cpu = {
        .vertices = vertices, .vertex_count = sizeof(vertices) / sizeof(vertices[0]),
        .indices = indices, .index_count = sizeof(indices) / sizeof(indices[0])
    };
    if (mesh_cpu_tangents(&cpu) != MESH_OK)
        return false;
    return mesh_upload(out_plane, &cpu) == MESH_OK;
}

static bool material_init(material_test_t *test, game_t *game)
{
    assert(test != NULL && game != NULL);
    if (!material_build_plane(&test->quad))
        return false;
    test->camera = game->camera;
    scene_t *scene = &test->scene;
    size_t eye = 0;
    if (scene_init(scene) != SCENE_OK)
        return false;
    if (scene_add(scene, &eye, NN_NONE) != SCENE_OK)
        return false;
    if (scene_capture_ref(scene, &test->camera.node, eye) != SCENE_OK)
        return false;
    if (scene_add(scene, &test->surface, NN_NONE) != SCENE_OK)
        return false;
    if (scene_set_drawable(scene, test->surface, test->quad, game->white) != SCENE_OK)
        return false;
    scene_update(scene);
    /* Half exposure keeps the white Lambert reference below display clipping. */
    test->pass = (render_pass_t){
        .scene = scene, .camera = &test->camera,
        .width_px = GPU_WIDTH, .height_px = GPU_HEIGHT,
        .env = {.light_dir = {0, 0, -1}, .sun_color = {1, 1, 1}, .sun_intensity = 1,
                .exposure = 0.5f, .tone = RENDER_TONE_NONE}
    };
    return true;
}

static bool material_load_maps(material_test_t *test)
{
    assert(test != NULL);
    static const uint8_t pixels[GENERATED][GPU_RGBA] = {
        [FLAT] = {128, 128, 255, 255}, [TILTED] = {204, 128, 230, 255},
        [SMOOTH] = {37, 51, 255, 255}, [DIELECTRIC] = {11, 255, 0, 255}
    };
    static const char *const files[] = {
        "assets/ToyCar/ToyCar_basecolor.png",
        "assets/ToyCar/ToyCar_occlusion_roughness_metallic.png",
        "assets/ToyCar/ToyCar_normal.png"
    };
    for (size_t i = 0; i < GENERATED; i++) {
        texture_rgba8_t texel = {
            .pixels = pixels[i], .bytes = sizeof(pixels[i]), .width_px = 1, .height_px = 1
        };
        if (texture_upload_rgba(&test->maps[i], texel, TEXTURE_LINEAR) != TEXTURE_OK)
            return false;
    }
    for (size_t i = BASE; i < MAPS; i++) {
        char path[PATH_BYTES] = {0};
        texture_space_t space = i == BASE ? TEXTURE_SRGB : TEXTURE_LINEAR;
        if (gpu_asset_path(path, sizeof(path), files[i - BASE]) != GPU_OK)
            return false;
        if (texture_load_2d(&test->maps[i], path, space) != TEXTURE_OK)
            return false;
    }
    return true;
}

static bool material_check_upload(void)
{
    static const uint8_t pixel[GPU_RGBA] = {0};
    texture_t output = texture_empty();
    texture_rgba8_t image = {
        .pixels = pixel, .bytes = sizeof(pixel) - 1, .width_px = 1, .height_px = 1
    };
    texture_status_t status = texture_upload_rgba(&output, image, TEXTURE_LINEAR);
    bool rejected = status == TEXTURE_ERR_ARG && !texture_is_live(output);
    texture_deinit(&output);
    image.bytes = sizeof(pixel);
    image.width_px = 0;
    status = texture_upload_rgba(&output, image, TEXTURE_LINEAR);
    bool limited = status == TEXTURE_ERR_LIMIT && !texture_is_live(output);
    texture_deinit(&output);
    return rejected && limited;
}

static bool material_read(material_test_t *test, renderer_t *renderer, gpu_frame_t *frame,
                          scene_material_t material)
{
    assert(test != NULL && renderer != NULL && frame != NULL);
    if (scene_set_material(&test->scene, test->surface, material) != SCENE_OK)
        return false;
    if (render_draw(renderer, &test->pass) != RENDER_OK)
        return false;
    if (render_read_rgba(frame->pixels[0], GPU_WIDTH, GPU_HEIGHT) != RENDER_OK)
        return false;
    return render_device_is_ok();
}

static bool material_check_dielectric(material_test_t *test, game_t *game, int *out_rough)
{
    assert(test != NULL && game != NULL && out_rough != NULL);
    scene_material_t m = scene_material_default();
    gpu_frame_t *a = &game->baseline;
    gpu_frame_t *b = &game->candidate;
    renderer_t *r = &game->renderer;
    m.ggx = false;
    if (!material_read(test, r, a, m))
        return false;
    m.ggx = true;
    if (!material_read(test, r, b, m))
        return false;
    int lambert = a->pixels[CENTER][0];
    int rough = b->pixels[CENTER][0];
    printf("%s Lambert %d, rough dielectric %d\n",
           r->scene_target.floating ? "RGBA16F" : "RGBA8", lambert, rough);
    if (lambert < LAMBERT_MIN || lambert > LAMBERT_MAX ||
        abs(rough - lambert) > LAMBERT_TOLERANCE)
        return false;
    *out_rough = rough;
    return material_is_bounded(b, a);
}

static bool material_is_bounded(const gpu_frame_t *sample, const gpu_frame_t *reference)
{
    assert(sample && reference);
    for (size_t i = 0; i < GPU_PIXELS; i++) {
        const uint8_t *pixel = sample->pixels[i];
        const uint8_t *limit = reference->pixels[i];
        if (pixel[0] > limit[0] || pixel[1] > limit[1] || pixel[2] > limit[2])
            return false;
    }
    return true;
}

static bool material_check_direct(material_test_t *test, game_t *game)
{
    assert(test != NULL && game != NULL);
    scene_material_t m = scene_material_default();
    gpu_frame_t *a = &game->baseline;
    gpu_frame_t *b = &game->candidate;
    renderer_t *r = &game->renderer;
    int rough = 0;
    if (!material_check_dielectric(test, game, &rough))
        return false;
    m.metallic = 1;
    if (!material_read(test, r, a, m))
        return false;
    m.roughness = MATERIAL_POLISHED;
    if (!material_read(test, r, b, m))
        return false;
    int bright = b->pixels[CENTER][0];
    int dark = b->pixels[AWAY][0];
    printf("Metal rough -> smooth, mirror %d -> %d, away %d -> %d\n",
           a->pixels[CENTER][0], bright, a->pixels[AWAY][0], dark);
    if (bright <= a->pixels[CENTER][0] || dark >= a->pixels[AWAY][0])
        return false;
    m.normal_map = test->maps[FLAT];
    if (!material_read(test, r, a, m) || memcmp(a, b, sizeof(*a)) != 0)
        return false;
    m.normal_map = test->maps[TILTED];
    if (!material_read(test, r, a, m) || a->pixels[CENTER][0] >= bright)
        return false;
    printf("Flat normal byte-identical, tilted normal mirror %d\n", a->pixels[CENTER][0]);
    m.normal_scale = 0;
    if (!material_read(test, r, a, m) || memcmp(a, b, sizeof(*a)) != 0)
        return false;
    return material_check_packed(test, game, rough);
}

static bool material_check_packed(material_test_t *test, game_t *game, int rough)
{
    assert(test != NULL && game != NULL);
    scene_material_t m = scene_material_default();
    gpu_frame_t *a = &game->baseline;
    renderer_t *r = &game->renderer;
    int bright = game->candidate.pixels[CENTER][0];
    int dark = game->candidate.pixels[AWAY][0];
    m.metallic = 1;
    m.metallic_roughness = test->maps[SMOOTH];
    if (!material_read(test, r, a, m) || abs(a->pixels[CENTER][0] - bright) > 1 ||
        abs(a->pixels[AWAY][0] - dark) > 1)
        return false;
    m.metallic_roughness = test->maps[DIELECTRIC];
    if (!material_read(test, r, a, m) || abs(a->pixels[CENTER][0] - rough) > 1)
        return false;
    puts("PASS packed G roughness and B metallic agree with scalar factors");
    return true;
}

static bool material_check_indirect(material_test_t *test, game_t *game)
{
    assert(test != NULL && game != NULL);
    scene_material_t m = scene_material_default();
    m.metallic = 1;
    m.emissive = vec_make(1, 0, 0);
    m.emissive_strength = 1;
    render_env_t *env = &test->pass.env;
    env->sun_intensity = 0;
    env->ambient = 1;
    env->sky_ambient = vec_make(0, 0, 0.5f);
    gpu_frame_t *a = &game->baseline;
    renderer_t *r = &game->renderer;
    if (!material_read(test, r, a, m))
        return false;
    const uint8_t *center = a->pixels[CENTER];
    printf("Emission plus sky RGB %d %d %d\n", center[0], center[1], center[2]);
    if (abs(center[0] - HALF_LINEAR) > 1 || center[1] != 0 ||
        abs(center[2] - QUARTER_LINEAR) > 1)
        return false;
    return material_check_authored(test, game);
}

static bool material_check_authored(material_test_t *test, game_t *game)
{
    assert(test != NULL && game != NULL);
    scene_material_t m = scene_material_default();
    m.metallic = 1;
    render_env_t *env = &test->pass.env;
    gpu_frame_t *a = &game->baseline;
    gpu_frame_t *b = &game->candidate;
    renderer_t *r = &game->renderer;
    env->sun_intensity = 1;
    env->ambient = 0.1f;
    env->sky_ambient = vec_make(0.2f, 0.25f, 0.3f);
    if (scene_set_drawable(&test->scene, test->surface, test->quad, test->maps[BASE]) !=
        SCENE_OK)
        return false;
    if (!material_read(test, r, a, m))
        return false;
    m.normal_map = test->maps[NORMAL];
    m.metallic_roughness = test->maps[PACKED];
    if (!material_read(test, r, b, m))
        return false;
    size_t changed = 0;
    for (size_t i = 0; i < GPU_PIXELS; i++) {
        if (memcmp(a->pixels[i], b->pixels[i], GPU_RGBA) != 0)
            changed++;
    }
    printf("Toy Car data maps changed %zu pixels\n", changed);
    return changed > MIN_AUTHORED_PIXELS;
}

static gpu_status_t material_check_import(material_test_t *test, game_t *game)
{
    assert(test && game);
    char path[PATH_BYTES] = {0};
    if (gpu_asset_path(path, sizeof(path), "assets/triangle.gltf") != GPU_OK)
        return GPU_ERR_ASSET;
    if (gltf_asset_create(&test->triangle, path) != GLTF_OK)
        return GPU_ERR_ASSET;
    if (gltf_gpu_create(&test->upload, test->triangle) != GLTF_OK)
        return GPU_ERR_ASSET;
    gltf_placement_t placement = {.parent = NN_NONE, .gpu = test->upload};
    size_t needed = 0;
    scene_t *scene = &test->scene;
    if (gltf_scene_add(scene, &needed, test->triangle, placement) != GLTF_OK)
        return GPU_ERR_SCENE;
    if (needed != TRIANGLE_SLOTS)
        return GPU_ERR_SCENE;
    size_t slot = scene->count - 1;
    const scene_node_t *node = &scene->nodes[slot];
    scene_material_t m = node->material;
    if (!m.ggx || !texture_is_live(m.normal_map) || !texture_is_live(m.emissive_map) ||
        m.normal_map.id != m.metallic_roughness.id || m.emissive_map.id != node->texture.id ||
        m.normal_map.id == m.emissive_map.id)
        return GPU_ERR_SCENE;
    if (scene_set_visible(scene, slot, false) != SCENE_OK)
        return GPU_ERR_SCENE;
    scene_update(scene);
    if (!material_check_encoding(test, game, m))
        return GPU_ERR_PICTURE;
    /* A red point exercises the local program without adding to the sampled green. */
    static const light_t red = {
        .position = {0, 0, -2}, .color = {1, 0, 0}, .intensity = 1, .range_m = 4
    };
    test->pass.local_lights = (light_list_t){.lights = &red, .count = 1};
    bool matches = material_check_encoding(test, game, m);
    test->pass.local_lights = (light_list_t){0};
    return matches ? GPU_OK : GPU_ERR_PICTURE;
}

static bool material_check_encoding(material_test_t *test, game_t *game, scene_material_t material)
{
    assert(test && game);
    render_env_t *env = &test->pass.env;
    env->sun_intensity = 0;
    env->ambient = 0;
    env->sky_ambient = vec_make(0, 0, 0);
    material.emissive = vec_make(1, 1, 1);
    if (!material_read(test, &game->renderer, &game->baseline, material))
        return false;
    material.emissive_map = material.normal_map;
    if (!material_read(test, &game->renderer, &game->candidate, material))
        return false;
    int color = game->baseline.pixels[CENTER][1];
    int data = game->candidate.pixels[CENTER][1];
    printf("Shared glTF PNG, green through sRGB %d, linear %d\n", color, data);
    return color > 0 && data > color;
}
