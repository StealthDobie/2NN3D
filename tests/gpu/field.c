/* field.c: a real 20,736-instance render in the same fixture on GL 3.3 and WebGL 2. */

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu.h"
#include "nn3d/grass.h"
#include "nn3d/host.h"
#include "nn3d/mesh_gpu.h"

enum {
    FIELD_SIDE = 144,
    FIELD_CELL = 24,
    FIELD_COUNT = FIELD_SIDE * FIELD_SIDE,
    FIELD_CELLS = FIELD_COUNT / (FIELD_CELL * FIELD_CELL),
    FIELD_FRAMES = 32,
    FIELD_GRID = 9,
    FIELD_TUFT_TRIANGLES = 6,
    FIELD_BLOCK_TRIANGLES = 12,
    FIELD_SURFACE_TRIANGLES = 2 * (FIELD_GRID - 1) * (FIELD_GRID - 1),
    FIELD_EXPECTED_TRIANGLES =
        FIELD_COUNT * FIELD_TUFT_TRIANGLES + FIELD_SURFACE_TRIANGLES + FIELD_BLOCK_TRIANGLES,
    FIELD_DRAW_LIMIT = 64
};

static const float FIELD_MAX_DISTANCE_M = 20;
static const float FIELD_STEP_S = 1.0f / 60;
static const double FIELD_NS_PER_MS = 1000000.0;

/* A single test owns the large scene and sample buffers outside the WebAssembly stack. */
typedef struct {
    scene_t scene;
    instance_t items[FIELD_COUNT];
    instance_cell_t cells[FIELD_CELLS];
    render_batch_t batch;
    size_t ground;
} gpu_field_t;

/* Populate borrowed scratch storage using the same terrain as the ground mesh. */
static bool gpu_field_init(gpu_field_t *field, const terrain_t *terrain, grass_t grass);

/* A fully rejected batch must have the same state cost and image as no batch. */
static bool gpu_field_empty(game_t *game, render_pass_t pass, render_batch_t *batch);


/* Reuses the fixture camera and block with a level patch of turf in a private scene. */
static gpu_status_t gpu_field_run(game_t *game, gpu_field_t *field, mesh_t ground);

/* Draws once and synchronizes by reading the actual framebuffer. */
static bool gpu_field_frame(game_t *game, const render_pass_t *pass, gpu_frame_t *out);

/* Compares wind phases and counts submitted instances, visible cells and calls. */
static bool gpu_field_wind(game_t *game, render_pass_t pass);

/* Checks receivers against a clear background, with only the block casting. */
static bool gpu_field_shadow(game_t *game, render_pass_t pass);

/* Measures mean render time including a single final readback, excluding swap. */
static bool gpu_field_time(game_t *game, render_pass_t pass);

gpu_status_t gpu_check_field(game_t *game)
{
    if (game == NULL)
        return GPU_ERR_ARG;
    terrain_t terrain = {0};
    mesh_cpu_t cpu = {0};
    mesh_t ground = {0};
    grass_t grass = {0};
    gpu_status_t status = GPU_ERR_ASSET;
    gpu_field_t *field = calloc(1, sizeof(*field));
    if (field != NULL && terrain_init_flat(&terrain, FIELD_GRID, 1, 0) == TERRAIN_OK &&
        terrain_build_mesh(&terrain, &cpu) == TERRAIN_OK &&
        mesh_upload(&ground, &cpu) == MESH_OK && grass_init(&grass) == RENDER_OK &&
        gpu_field_init(field, &terrain, grass))
        status = gpu_field_run(game, field, ground);
    free(field);
    grass_deinit(&grass);
    mesh_deinit(&ground);
    mesh_cpu_deinit(&cpu);
    terrain_deinit(&terrain);
    printf("%s grass field\n", status == GPU_OK ? "PASS" : "FAIL");
    return status;
}

static bool gpu_field_init(gpu_field_t *field, const terrain_t *terrain, grass_t grass)
{
    assert(field && terrain);
    scatter_buffer_t buffer = {
        .instances = field->items, .capacity = FIELD_COUNT,
        .cells = field->cells, .cell_capacity = FIELD_CELLS
    };
    scatter_kind_t kind = {
        .seed = 31, .cell_side = FIELD_CELL, .density_m2 = 324, .min_gap_m = 0.02f,
        .min_up = 1, .max_up = 1, .min_scale = 0.075f, .max_scale = 0.13f,
        .tint = {0.48f, 0.92f, 0.23f}
    };
    if (scatter_generate(&buffer, terrain, kind) != SCATTER_OK ||
        buffer.count != FIELD_COUNT || buffer.cell_count != FIELD_CELLS)
        return false;
    field->batch = (render_batch_t){
        .mesh = grass.mesh, .texture = grass.texture, .grass = true,
        .material = {.tint = {1,1,1}, .blend = SCENE_CUTOUT, .cutoff = 0.45f},
        .max_distance_m = FIELD_MAX_DISTANCE_M, .instances = field->items, .count = buffer.count,
        .cells = field->cells, .cell_count = buffer.cell_count
    };
    return true;
}

static gpu_status_t gpu_field_run(game_t *game, gpu_field_t *field, mesh_t ground)
{
    assert(game && field);
    field->scene = game->scene;
    scene_t *scene = &field->scene;
    if (scene_resolve_ref(scene, &field->ground, game->ground) != SCENE_OK ||
        scene_set_drawable(scene, field->ground, ground, game->white) != SCENE_OK)
        return GPU_ERR_SCENE;
    render_batch_t *batch = &field->batch;
    render_pass_t pass = {
        .camera = &game->camera, .scene = scene, .width_px = GPU_WIDTH, .height_px = GPU_HEIGHT,
        .env = {.light_dir = {1,-1,-0.4f}, .ambient = 0.23f, .wind_dir = {1,0,0.4f},
                .wind_strength_m = 0.65f, .wind_time_s = 0.25f},
        .batches = batch, .batch_count = 1
    };
    batch->count--;
    if (render_draw(&game->renderer, &pass) != RENDER_ERR_ARG)
        return GPU_ERR_RENDER;
    batch->count++;
    if (!gpu_field_wind(game, pass))
        return GPU_ERR_PICTURE;
    pass.batch_count = 0;
    if (!gpu_field_time(game, pass))
        return GPU_ERR_RENDER;
    pass.batch_count = 1;
    if (!gpu_field_time(game, pass))
        return GPU_ERR_RENDER;
    if (!gpu_field_empty(game, pass, batch))
        return GPU_ERR_PICTURE;
    if (scene_set_visible(scene, field->ground, false) != SCENE_OK ||
        !gpu_field_shadow(game, pass))
        return GPU_ERR_PICTURE;
    return GPU_OK;
}

static bool gpu_field_empty(game_t *game, render_pass_t pass, render_batch_t *batch)
{
    assert(game && batch);
    batch->max_distance_m = 1;
    render_pass_t empty = pass;
    empty.batch_count = 0;
    if (!gpu_field_frame(game, &empty, &game->baseline))
        return false;
    perf_render_t before = game->renderer.stats;
    if (!gpu_field_frame(game, &pass, &game->candidate))
        return false;
    perf_render_t after = game->renderer.stats;
    printf("Culled field programs %" PRIu64 "/%" PRIu64 ", textures %" PRIu64 "/%" PRIu64 "\n",
           before.program_binds, after.program_binds, before.texture_binds, after.texture_binds);
    if (after.instances_drawn || after.cells_visible || after.draw_calls != before.draw_calls ||
        after.triangles != before.triangles || after.program_binds != before.program_binds ||
        after.texture_binds != before.texture_binds ||
        memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) != 0)
        return false;
    batch->max_distance_m = FIELD_MAX_DISTANCE_M;
    return true;
}

static bool gpu_field_frame(game_t *game, const render_pass_t *pass, gpu_frame_t *out)
{
    return render_draw(&game->renderer, pass) == RENDER_OK &&
           render_read_rgba((uint8_t *)out->pixels, GPU_WIDTH, GPU_HEIGHT) == RENDER_OK;
}

static bool gpu_field_wind(game_t *game, render_pass_t pass)
{
    if (!gpu_field_frame(game, &pass, &game->baseline))
        return false;
    perf_render_t stats = game->renderer.stats;
    printf("Grass %" PRIu64 " instances %" PRIu64 " cells %" PRIu64 " draws %" PRIu64
           " triangles\n", stats.instances_drawn, stats.cells_visible, stats.draw_calls,
           stats.triangles);
    if (stats.instances_drawn != FIELD_COUNT || stats.cells_visible != FIELD_CELLS ||
        stats.draw_calls > FIELD_DRAW_LIMIT || stats.triangles != FIELD_EXPECTED_TRIANGLES)
        return false;
    pass.env.wind_time_s += 1;
    if (!gpu_field_frame(game, &pass, &game->candidate))
        return false;
    size_t changed = 0;
    for (size_t i = 0; i < GPU_PIXELS; i++) {
        if (memcmp(game->baseline.pixels[i], game->candidate.pixels[i], GPU_RGBA))
            changed++;
    }
    pass.env.wind_time_s -= 1;
    if (!gpu_field_frame(game, &pass, &game->candidate))
        return false;
    bool repeat = memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) == 0;
    printf("Grass wind changed %zu pixels, same phase identical %d\n", changed, (int)repeat);
    return changed > 0 && repeat;
}

static bool gpu_field_shadow(game_t *game, render_pass_t pass)
{
    if (!gpu_field_frame(game, &pass, &game->baseline))
        return false;
    pass.env.shadow = (shadow_cfg_t){.radius_m = 12, .strength = 0.8f, .bias = 0.00005f};
    if (!gpu_field_frame(game, &pass, &game->candidate))
        return false;
    size_t darker = 0;
    for (size_t i = 0; i < GPU_PIXELS; i++) {
        const uint8_t *p = game->baseline.pixels[i];
        if (p[1] > p[0] && p[1] > game->candidate.pixels[i][1])
            darker++;
    }
    printf("Grass shadow darkened %zu green pixels, %" PRIu64 " draws\n",
           darker, game->renderer.stats.draw_calls);
    if (!darker)
        return false;
    pass.env.shadow.filtered = true;
    if (!gpu_field_frame(game, &pass, &game->candidate))
        return false;
    /* Only the block enters the shadow map. Colour draws are the block and the grass. */
    return game->renderer.stats.draw_calls == 3 &&
           memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) != 0;
}

static bool gpu_field_time(game_t *game, render_pass_t pass)
{
    if (!gpu_field_frame(game, &pass, &game->candidate))
        return false;
    uint64_t start = host_ticks_ns();
    for (size_t i = 0; i < FIELD_FRAMES; i++) {
        pass.env.wind_time_s += FIELD_STEP_S;
        if (render_draw(&game->renderer, &pass) != RENDER_OK)
            return false;
    }
    if (render_read_rgba((uint8_t *)game->candidate.pixels, GPU_WIDTH, GPU_HEIGHT) != RENDER_OK)
        return false;
    uint64_t elapsed = host_ticks_ns() - start;
    printf("Grass %s %d frames mean %.6f ms (one final readback, no swap)\n",
           pass.batch_count ? "on" : "off", FIELD_FRAMES,
           (double)elapsed / (FIELD_NS_PER_MS * (double)FIELD_FRAMES));
    return true;
}
