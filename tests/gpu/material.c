/* Controlled GGX samples on a front-facing plane and one authored texture set. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu.h"
#include "nn3d/mesh_gpu.h"

enum {
    CENTER = GPU_WIDTH * (GPU_HEIGHT / 2) + GPU_WIDTH / 2,
    AWAY = CENTER + 112,
    LAMBERT_TOLERANCE = 4
};

enum {
    FLAT, TILTED, SMOOTH, DIELECTRIC, GENERATED,
    BASE = GENERATED, PACKED, NORMAL, MAPS
};

typedef struct {
    scene_t scene;
    camera_t camera;
    size_t surface;
    mesh_t quad;
    texture_t maps[MAPS];
    render_pass_t pass;
} material_test_t;

/* Build the front-facing plane and its camera. Always release partial resources. */
static bool material_init(material_test_t *test, game_t *game);

/* Upload single-texel linear fixtures and load authored data with the proper transfer. */
static bool material_maps(material_test_t *test);

/* Submit the current material and read back one full display image. */
static bool material_read(material_test_t *test, renderer_t *renderer, scene_material_t material,
                          gpu_frame_t *frame);

/* Compare energy, smooth versus rough response, normal decoding and both packed channels. */
static bool material_direct(material_test_t *test, game_t *game);

/* Check flat specular sky, emission with no direct light and the authored maps. */
static bool material_indirect(material_test_t *test, game_t *game);

gpu_status_t gpu_check_material(game_t *game)
{
    if (game == NULL)
        return GPU_ERR_ARG;
    /* Keep the temporary scene off the WebAssembly stack. */
    static material_test_t test;
    bool ok = material_init(&test, game) && material_maps(&test) &&
              material_direct(&test, game);
    test.pass.force_rgba8 = true;
    ok = ok && material_direct(&test, game);
    test.pass.force_rgba8 = false;
    ok = ok && material_indirect(&test, game);
    for (size_t i = 0; i < MAPS; i++)
        texture_deinit(&test.maps[i]);
    mesh_deinit(&test.quad);
    ok = ok && render_device_ok();
    printf("%s GGX material checks\n", ok ? "PASS" : "FAIL");
    return ok ? GPU_OK : GPU_ERR_PICTURE;
}

static bool material_init(material_test_t *test, game_t *game)
{
    mesh_vertex_t vertices[] = {
        {-2, -1, -3, 0, 0, 1, 0, 0, {0}}, { 2, -1, -3, 0, 0, 1, 1, 0, {0}},
        { 2,  1, -3, 0, 0, 1, 1, 1, {0}}, {-2,  1, -3, 0, 0, 1, 0, 1, {0}}
    };
    uint32_t indices[] = {0, 1, 2, 0, 2, 3};
    mesh_cpu_t cpu = {vertices, indices, 4, 6};
    test->camera = game->camera;
    scene_t *scene = &test->scene;
    size_t eye;
    if (mesh_cpu_tangents(&cpu) != MESH_OK || mesh_upload(&test->quad, &cpu) != MESH_OK ||
        scene_init(scene) != SCENE_OK || scene_add(scene, &eye, NN_NONE) != SCENE_OK ||
        scene_capture_ref(scene, &test->camera.node, eye) != SCENE_OK ||
        scene_add(scene, &test->surface, NN_NONE) != SCENE_OK ||
        scene_set_drawable(scene, test->surface, test->quad, game->white) != SCENE_OK)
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

static bool material_maps(material_test_t *test)
{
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
        if (texture_init_rgba8(&test->maps[i], pixels[i], GPU_RGBA, 1, 1,
                               TEXTURE_LINEAR) != TEXTURE_OK)
            return false;
    }
    for (size_t i = BASE; i < MAPS; i++) {
        char path[PATH_BYTES];
        texture_space_t space = i == BASE ? TEXTURE_SRGB : TEXTURE_LINEAR;
        if (gpu_asset_path(path, sizeof(path), files[i - BASE]) != GPU_OK ||
            texture_load_2d(&test->maps[i], path, space) != TEXTURE_OK)
            return false;
    }
    return true;
}

static bool material_read(material_test_t *test, renderer_t *renderer, scene_material_t material,
                          gpu_frame_t *frame)
{
    return scene_set_material(&test->scene, test->surface, material) == SCENE_OK &&
           render_draw(renderer, &test->pass) == RENDER_OK &&
           render_read_rgba(frame->pixels[0], GPU_WIDTH, GPU_HEIGHT) == RENDER_OK &&
           render_device_ok();
}

static bool material_direct(material_test_t *test, game_t *game)
{
    scene_material_t m = scene_material_default();
    gpu_frame_t *a = &game->baseline, *b = &game->candidate;
    renderer_t *r = &game->renderer;
    m.ggx = false;
    if (!material_read(test, r, m, a))
        return false;
    m.ggx = true;
    if (!material_read(test, r, m, b))
        return false;
    int lambert = a->pixels[CENTER][0], rough = b->pixels[CENTER][0];
    printf("%s Lambert %d, rough dielectric %d\n",
           r->scene_target.floating ? "RGBA16F" : "RGBA8", lambert, rough);
    if (lambert < 186 || lambert > 189 || abs(rough - lambert) > LAMBERT_TOLERANCE)
        return false;
    for (size_t i = 0; i < GPU_PIXELS; i++) {
        for (size_t c = 0; c < GPU_RGB; c++) {
            if (b->pixels[i][c] > a->pixels[i][c])
                return false;
        }
    }
    m.metallic = 1;
    if (!material_read(test, r, m, a))
        return false;
    m.roughness = 0.2f;
    if (!material_read(test, r, m, b))
        return false;
    int bright = b->pixels[CENTER][0], dark = b->pixels[AWAY][0];
    printf("Metal rough -> smooth, mirror %d -> %d, away %d -> %d\n",
           a->pixels[CENTER][0], bright, a->pixels[AWAY][0], dark);
    if (bright <= a->pixels[CENTER][0] || dark >= a->pixels[AWAY][0])
        return false;
    m.normal_map = test->maps[FLAT];
    if (!material_read(test, r, m, a) || memcmp(a, b, sizeof(*a)) != 0)
        return false;
    m.normal_map = test->maps[TILTED];
    if (!material_read(test, r, m, a) || a->pixels[CENTER][0] >= bright)
        return false;
    printf("Flat normal byte-identical, tilted normal mirror %d\n", a->pixels[CENTER][0]);
    m.normal_map = texture_empty();
    m.roughness = 1;
    m.metallic_roughness = test->maps[SMOOTH];
    if (!material_read(test, r, m, a) || abs(a->pixels[CENTER][0] - bright) > 1 ||
        abs(a->pixels[AWAY][0] - dark) > 1)
        return false;
    m.metallic_roughness = test->maps[DIELECTRIC];
    if (!material_read(test, r, m, a) || abs(a->pixels[CENTER][0] - rough) > 1)
        return false;
    puts("PASS packed G roughness and B metallic agree with scalar factors");
    return true;
}

static bool material_indirect(material_test_t *test, game_t *game)
{
    scene_material_t m = scene_material_default();
    m.metallic = 1;
    m.emissive = vec_make(1, 0, 0);
    m.emissive_strength = 1;
    render_env_t *env = &test->pass.env;
    env->sun_intensity = 0;
    env->ambient = 1;
    env->sky_ambient = vec_make(0, 0, 0.5f);
    gpu_frame_t *a = &game->baseline, *b = &game->candidate;
    renderer_t *r = &game->renderer;
    if (!material_read(test, r, m, a))
        return false;
    const uint8_t *center = a->pixels[CENTER];
    printf("Emission plus sky RGB %d %d %d\n", center[0], center[1], center[2]);
    if (abs(center[0] - 188) > 1 || center[1] != 0 || abs(center[2] - 137) > 1)
        return false;
    env->sun_intensity = 1;
    env->ambient = 0.1f;
    env->sky_ambient = vec_make(0.2f, 0.25f, 0.3f);
    m.emissive_strength = 0;
    if (scene_set_drawable(&test->scene, test->surface, test->quad, test->maps[BASE]) !=
        SCENE_OK || !material_read(test, r, m, a))
        return false;
    m.normal_map = test->maps[NORMAL];
    m.metallic_roughness = test->maps[PACKED];
    if (!material_read(test, r, m, b))
        return false;
    size_t changed = 0;
    for (size_t i = 0; i < GPU_PIXELS; i++) {
        if (memcmp(a->pixels[i], b->pixels[i], GPU_RGBA) != 0)
            changed++;
    }
    printf("Toy Car data maps changed %zu pixels\n", changed);
    return changed > 1000;
}
