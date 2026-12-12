/* queue.c: submission counters and readback checks on a separate, disposable scene. */

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "gpu.h"
#include "nn3d/mesh_gpu.h"

enum { GPU_QUEUE_DRAWS = 20 };

/* Builds a pair of front-facing triangles about the local origin. */
static bool gpu_queue_quad(mesh_t *out);

/* Runs the checks with borrowed GPU handles. The caller releases them even on failure. */
static gpu_status_t gpu_queue_run(game_t *game, mesh_t quad, texture_t other);

/* Captures the test view without involving the golden fixture. */
static bool gpu_queue_frame(renderer_t *renderer, render_pass_t pass, gpu_frame_t *out);

/* Swaps the two insertion slots, then verifies opaque depth rejection at every pixel. */
static bool gpu_queue_blend(game_t *game, scene_t *scene, render_pass_t pass, size_t a, size_t b);

gpu_status_t gpu_check_queue(game_t *game)
{
    if (game == NULL)
        return GPU_ERR_ARG;
    char path[PATH_BYTES] = {0};
    texture_t other = {0};
    mesh_t quad = {0};
    if (gpu_asset_path(path, sizeof(path), "assets/white.ppm") != GPU_OK ||
        texture_load_2d(&other, path) != TEXTURE_OK)
        return GPU_ERR_ASSET;
    gpu_status_t status = GPU_ERR_RENDER;
    if (gpu_queue_quad(&quad))
        status = gpu_queue_run(game, quad, other);
    mesh_deinit(&quad);
    texture_deinit(&other);
    printf("%s render queue\n", status == GPU_OK ? "PASS" : "FAIL");
    return status;
}

static bool gpu_queue_quad(mesh_t *out)
{
    mesh_vertex_t vertices[] = {
        {-1,-1,0, 0,0,1, 0,0}, {1,-1,0, 0,0,1, 1,0},
        {1,1,0, 0,0,1, 1,1}, {-1,1,0, 0,0,1, 0,1}
    };
    uint32_t indices[] = {0, 1, 2, 0, 2, 3};
    mesh_cpu_t cpu = {vertices, indices, 4, 6};
    return mesh_upload(out, &cpu) == MESH_OK;
}

static gpu_status_t gpu_queue_run(game_t *game, mesh_t quad, texture_t other)
{
    /* This fixture runs once per context. Keep the scene off the browser's stack. */
    static scene_t scene;
    camera_t camera;
    camera_cfg_t cfg = {.lens = {1, 0.1f, 50}, .chase = {.min_length_m = 1, .terrain_samples = 1}};
    size_t eye = NN_NONE;
    if (scene_init(&scene) != SCENE_OK || scene_add(&scene, &eye, NN_NONE) != SCENE_OK ||
        camera_init(&camera, cfg) != CAMERA_OK ||
        scene_capture_ref(&scene, &camera.node, eye) != SCENE_OK)
        return GPU_ERR_SCENE;
    size_t nodes[GPU_QUEUE_DRAWS];
    for (size_t i = 0; i < GPU_QUEUE_DRAWS; i++) {
        texture_t texture = i % 2 ? other : game->white;
        if (scene_add(&scene, &nodes[i], NN_NONE) != SCENE_OK ||
            scene_set_drawable(&scene, nodes[i], quad, texture) != SCENE_OK ||
            scene_set_position(&scene, nodes[i], vec_make(0, 0, -4)) != SCENE_OK)
            return GPU_ERR_SCENE;
    }
    scene_update(&scene);
    render_pass_t pass = {.scene = &scene, .camera = &camera, .width_px = GPU_WIDTH,
                          .height_px = GPU_HEIGHT, .env = {.ambient = 1, .light_dir = {0,0,-1}}};
    renderer_t *renderer = &game->renderer;
    if (render_draw(renderer, &pass) != RENDER_OK)
        return GPU_ERR_RENDER;
    printf("Alternating textures: %" PRIu64 " draws, %" PRIu64 " binds\n",
           renderer->stats.draw_calls, renderer->stats.texture_binds);
    if (renderer->stats.draw_calls != GPU_QUEUE_DRAWS || renderer->stats.texture_binds != 2)
        return GPU_ERR_PICTURE;
    for (size_t i = 2; i < GPU_QUEUE_DRAWS; i++)
        scene_set_visible(&scene, nodes[i], false);
    if (!gpu_queue_blend(game, &scene, pass, nodes[0], nodes[1]))
        return GPU_ERR_PICTURE;

    /* The coarse handle draws just the first triangle of the same VAO. Expect one triangle
     * in the colour pass and one in the depth-only pass, both with alpha testing. */
    scene_detail_t detail = {.count = 1, .levels = {{.mesh = quad, .below_px = 1000}}};
    detail.levels[0].mesh.index_count = 3;
    scene_material_t mask = {.tint = {1,1,1}, .blend = SCENE_CUTOUT, .cutoff = 0.5f};
    pass.env.shadow = (shadow_cfg_t){.radius_m = 12, .strength = 1};
    if (scene_set_detail(&scene, nodes[1], &detail) != SCENE_OK ||
        scene_set_material(&scene, nodes[1], mask) != SCENE_OK ||
        render_draw(renderer, &pass) != RENDER_OK)
        return GPU_ERR_RENDER;
    bool shared = renderer->stats.triangles == 2 && renderer->stats.draw_calls == 2;
    scene_set_detail(&scene, nodes[1], NULL);
    return shared ? GPU_OK : GPU_ERR_PICTURE;
}

static bool gpu_queue_frame(renderer_t *renderer, render_pass_t pass, gpu_frame_t *out)
{
    return render_draw(renderer, &pass) == RENDER_OK &&
           render_read_rgba((uint8_t *)out->pixels, GPU_WIDTH, GPU_HEIGHT) == RENDER_OK;
}

static bool gpu_queue_blend(game_t *game, scene_t *scene, render_pass_t pass, size_t a, size_t b)
{
    scene_material_t red = {.tint = {1,0,0}, .blend = SCENE_BLENDED, .opacity = 0.5f};
    scene_material_t blue = {.tint = {0,0,1}, .blend = SCENE_BLENDED, .opacity = 0.5f};
    for (size_t order = 0; order < 2; order++) {
        size_t front = order == 0 ? a : b;
        size_t back = order == 0 ? b : a;
        scene_set_material(scene, front, red);
        scene_set_material(scene, back, blue);
        scene_set_position(scene, front, vec_make(0, 0, -2));
        scene_set_position(scene, back, vec_make(0, 0, -4));
        scene_update(scene);
        gpu_frame_t *frame = order == 0 ? &game->baseline : &game->candidate;
        if (!gpu_queue_frame(&game->renderer, pass, frame))
            return false;
    }
    const uint8_t *pixel = game->baseline.pixels[GPU_PIXELS / 2 + GPU_WIDTH / 2];
    printf("Blended centre: %u %u %u\n", (unsigned)pixel[0], (unsigned)pixel[1],
           (unsigned)pixel[2]);
    if (memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) != 0 ||
        pixel[0] < 127 || pixel[0] > 129 || pixel[1] != 0 || pixel[2] < 63 || pixel[2] > 65)
        return false;
    red.blend = SCENE_OPAQUE;
    scene_set_material(scene, b, red);
    if (!gpu_queue_frame(&game->renderer, pass, &game->baseline))
        return false;
    scene_set_visible(scene, a, false);
    return gpu_queue_frame(&game->renderer, pass, &game->candidate) &&
           memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) == 0 &&
           pixel[0] == 255 && pixel[2] == 0;
}
