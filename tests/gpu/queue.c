/* queue.c: submission counters and readback checks on a separate, disposable scene. */

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu.h"
#include "nn3d/mesh_gpu.h"

enum { GPU_QUEUE_DRAWS = 20 };

/* Builds a pair of front-facing triangles about the local origin. */
static bool gpu_queue_quad(mesh_t *out);

/* Runs the checks with borrowed GPU handles. The caller releases them even on failure. */
static gpu_status_t gpu_queue_run(game_t *game, scene_t *scene, mesh_t quad, texture_t other);

/* Verify a cutout material selects the coarse triangle in both rendering passes. */
static gpu_status_t gpu_queue_detail(game_t *game, render_pass_t pass,
                                     scene_t *scene, size_t node);

/* Captures the test view without involving the golden fixture. */
static bool gpu_queue_frame(renderer_t *renderer, render_pass_t pass, gpu_frame_t *out);

/* Opaque quads at equal depth keep first-use texture order even with descending names. */
static bool gpu_queue_tie(game_t *game, scene_t *scene, render_pass_t pass, const size_t *nodes);

/* Place a red quad in front of a blue one, preserving the requested insertion order. */
static bool gpu_queue_place(scene_t *scene, size_t front, size_t back);

/* Swaps the two insertion slots, then verifies opaque depth rejection at every pixel. */
static bool gpu_queue_blend(game_t *game, scene_t *scene, render_pass_t pass,
                            const size_t *nodes);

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
    scene_t *scene = calloc(1, sizeof(*scene));
    gpu_status_t status = scene ? GPU_ERR_RENDER : GPU_ERR_ALLOC;
    if (scene && gpu_queue_quad(&quad))
        status = gpu_queue_run(game, scene, quad, other);
    free(scene);
    mesh_deinit(&quad);
    texture_deinit(&other);
    printf("%s render queue\n", status == GPU_OK ? "PASS" : "FAIL");
    return status;
}

static bool gpu_queue_quad(mesh_t *out)
{
    assert(out);
    mesh_vertex_t vertices[] = {
        {.px = -1, .py = -1, .nz = 1}, {.px = 1, .py = -1, .nz = 1, .u = 1},
        {.px = 1, .py = 1, .nz = 1, .u = 1, .v = 1}, {.px = -1, .py = 1, .nz = 1, .v = 1}
    };
    uint32_t indices[] = {0, 1, 2, 0, 2, 3};
    mesh_cpu_t cpu = {.vertices = vertices, .indices = indices,
                      .vertex_count = 4, .index_count = 6};
    return mesh_upload(out, &cpu) == MESH_OK;
}

static gpu_status_t gpu_queue_run(game_t *game, scene_t *scene, mesh_t quad, texture_t other)
{
    assert(game && scene);
    camera_t camera = {0};
    camera_cfg_t cfg = {.lens = {.fov_y_rad = 1, .near_m = 0.1f, .far_m = 50},
                        .chase = {.min_length_m = 1, .terrain_samples = 1}};
    size_t eye = NN_NONE;
    if (scene_init(scene) != SCENE_OK || scene_add(scene, &eye, NN_NONE) != SCENE_OK ||
        camera_init(&camera, cfg) != CAMERA_OK ||
        scene_capture_ref(scene, &camera.node, eye) != SCENE_OK)
        return GPU_ERR_SCENE;
    size_t nodes[GPU_QUEUE_DRAWS] = {0};
    for (size_t i = 0; i < GPU_QUEUE_DRAWS; i++) {
        texture_t texture = i % 2 ? other : game->white;
        if (scene_add(scene, &nodes[i], NN_NONE) != SCENE_OK ||
            scene_set_drawable(scene, nodes[i], quad, texture) != SCENE_OK ||
            scene_set_position(scene, nodes[i], vec_make(0, 0, -4)) != SCENE_OK)
            return GPU_ERR_SCENE;
    }
    scene_update(scene);
    render_pass_t pass = {.scene = scene, .camera = &camera, .width_px = GPU_WIDTH,
                          .height_px = GPU_HEIGHT, .env = {.ambient = 1, .light_dir = {0,0,-1}}};
    renderer_t *renderer = &game->renderer;
    if (render_draw(renderer, &pass) != RENDER_OK)
        return GPU_ERR_RENDER;
    printf("Alternating textures: %" PRIu64 " draws, %" PRIu64 " binds\n",
           renderer->stats.draw_calls, renderer->stats.texture_binds);
    if (renderer->stats.draw_calls != GPU_QUEUE_DRAWS || renderer->stats.texture_binds != 2)
        return GPU_ERR_PICTURE;
    for (size_t i = 2; i < GPU_QUEUE_DRAWS; i++) {
        if (scene_set_visible(scene, nodes[i], false) != SCENE_OK)
            return GPU_ERR_SCENE;
    }
    if (!gpu_queue_tie(game, scene, pass, nodes) || !gpu_queue_blend(game, scene, pass, nodes))
        return GPU_ERR_PICTURE;
    return gpu_queue_detail(game, pass, scene, nodes[1]);
}

static gpu_status_t gpu_queue_detail(game_t *game, render_pass_t pass,
                                     scene_t *scene, size_t node)
{
    assert(game && scene && node < scene->count);
    renderer_t *renderer = &game->renderer;
    /* Borrow the existing VAO. Draw the first triangle in both passes. */
    mesh_t first = scene->nodes[node].mesh;
    first.index_count = 3;
    scene_detail_t detail = {.count = 1, .levels = {{.mesh = first, .below_px = 1000}}};
    scene_material_t mask = {.tint = {1,1,1}, .blend = SCENE_CUTOUT, .cutoff = 0.5f};
    pass.env.shadow = (shadow_cfg_t){.radius_m = 12, .strength = 1};
    if (scene_set_material(scene, node, mask) != SCENE_OK)
        return GPU_ERR_SCENE;
    const uint8_t stripe[] = {255, 255, 255, 0, 255, 255, 255, 255};
    texture_t texture = {0};
    if (texture_upload_rgba(&texture, stripe, 2, 1) != TEXTURE_OK)
        return GPU_ERR_ASSET;
    mesh_t quad = scene->nodes[node].mesh;
    scene_status_t setup = scene_set_drawable(scene, node, quad, texture);
    if (setup == SCENE_OK)
        setup = scene_set_detail(scene, node, &detail);
    bool drawn = setup == SCENE_OK && gpu_queue_frame(renderer, pass, &game->candidate);
    scene_status_t cleared = scene_set_detail(scene, node, NULL);
    texture_deinit(&texture);
    if (setup != SCENE_OK || cleared != SCENE_OK)
        return GPU_ERR_SCENE;
    if (!drawn)
        return GPU_ERR_RENDER;
    /* Sample on either side of the stripe, below the triangle's diagonal. */
    size_t row = (GPU_HEIGHT / 6) * GPU_WIDTH + GPU_WIDTH / 2;
    uint8_t gap = game->candidate.pixels[row - GPU_WIDTH / 8][0];
    uint8_t board = game->candidate.pixels[row + GPU_WIDTH / 8][0];
    bool shared = renderer->stats.triangles == 2 && renderer->stats.draw_calls == 2;
    printf("Cutout gap and board: %u %u\n", (unsigned)gap, (unsigned)board);
    return shared && gap == 0 && board == 255 ? GPU_OK : GPU_ERR_PICTURE;
}

static bool gpu_queue_frame(renderer_t *renderer, render_pass_t pass, gpu_frame_t *out)
{
    assert(renderer && out);
    return render_draw(renderer, &pass) == RENDER_OK &&
           render_read_rgba((uint8_t *)out->pixels, GPU_WIDTH, GPU_HEIGHT) == RENDER_OK;
}

static bool gpu_queue_tie(game_t *game, scene_t *scene, render_pass_t pass, const size_t *nodes)
{
    assert(game && scene && nodes);
    size_t a = nodes[0];
    size_t b = nodes[1];
    texture_t x = scene->nodes[a].texture;
    texture_t y = scene->nodes[b].texture;
    mesh_t quad = scene->nodes[a].mesh;
    scene_material_t red = {.tint = {1,0,0}};
    scene_material_t blue = {.tint = {0,0,1}};
    if (scene_set_drawable(scene, a, quad, x.id > y.id ? x : y) != SCENE_OK ||
        scene_set_drawable(scene, b, quad, x.id > y.id ? y : x) != SCENE_OK ||
        scene_set_material(scene, a, red) != SCENE_OK ||
        scene_set_material(scene, b, blue) != SCENE_OK)
        return false;
    if (!gpu_queue_frame(&game->renderer, pass, &game->candidate) ||
        scene_set_visible(scene, a, false) != SCENE_OK ||
        !gpu_queue_frame(&game->renderer, pass, &game->baseline) ||
        scene_set_visible(scene, a, true) != SCENE_OK)
        return false;
    const uint8_t *pixel = game->baseline.pixels[GPU_PIXELS / 2 + GPU_WIDTH / 2];
    return pixel[2] == 255 && pixel[0] == 0 &&
           memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) == 0;
}

static bool gpu_queue_place(scene_t *scene, size_t front, size_t back)
{
    assert(scene && front != back);
    scene_material_t red = {.tint = {1,0,0}, .blend = SCENE_BLENDED, .opacity = 0.5f};
    scene_material_t blue = {.tint = {0,0,1}, .blend = SCENE_BLENDED, .opacity = 0.5f};
    if (scene_set_material(scene, front, red) != SCENE_OK ||
        scene_set_material(scene, back, blue) != SCENE_OK ||
        scene_set_position(scene, front, vec_make(0, 0, -2)) != SCENE_OK ||
        scene_set_position(scene, back, vec_make(0, 0, -4)) != SCENE_OK)
        return false;
    scene_update(scene);
    return true;
}

static bool gpu_queue_blend(game_t *game, scene_t *scene, render_pass_t pass,
                            const size_t *nodes)
{
    assert(game && scene && nodes);
    size_t a = nodes[0];
    size_t b = nodes[1];
    if (!gpu_queue_place(scene, a, b) ||
        !gpu_queue_frame(&game->renderer, pass, &game->baseline) ||
        !gpu_queue_place(scene, b, a) ||
        !gpu_queue_frame(&game->renderer, pass, &game->candidate))
        return false;
    const uint8_t *pixel = game->baseline.pixels[GPU_PIXELS / 2 + GPU_WIDTH / 2];
    printf("Blended centre: %u %u %u\n", (unsigned)pixel[0], (unsigned)pixel[1],
           (unsigned)pixel[2]);
    if (memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) != 0 ||
        pixel[0] < 127 || pixel[0] > 129 || pixel[1] != 0 || pixel[2] < 63 || pixel[2] > 65)
        return false;
    scene_material_t red = {.tint = {1,0,0}};
    if (scene_set_material(scene, b, red) != SCENE_OK)
        return false;
    if (!gpu_queue_frame(&game->renderer, pass, &game->baseline))
        return false;
    if (scene_set_visible(scene, a, false) != SCENE_OK)
        return false;
    return gpu_queue_frame(&game->renderer, pass, &game->candidate) &&
           memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) == 0 &&
           pixel[0] == 255 && pixel[2] == 0;
}
