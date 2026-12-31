/* instances.c: isolated image checks for a single instance under controlled lighting. */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu.h"
#include "nn3d/grass.h"
#include "nn3d/mesh_gpu.h"

static const float GPU_INSTANCE_FOV_RAD = 1.57079633f;
static const float GPU_INSTANCE_REVERSED_RAD = 3.14159265f;
static const float GPU_INSTANCE_DEPTH_M = 5;
static const float GPU_INSTANCE_HALF = 0.5f;
static const float GPU_INSTANCE_FADE_M = 5.5f;
static const float GPU_INSTANCE_EDGE_M = 12;
static const float GPU_INSTANCE_BEND_M = 6;
static const float GPU_INSTANCE_TIME_S = 0.5f;
enum {
    GPU_INSTANCE_DARK = 2,
    GPU_INSTANCE_BRIGHT = 253,
    GPU_INSTANCE_ROW = (GPU_HEIGHT / 2 + 9) * GPU_WIDTH + GPU_WIDTH / 2,
    GPU_INSTANCE_SPAN = 6
};
static const vec3_t GPU_INSTANCE_WHITE = {.x = 1, .y = 1, .z = 1};

/* Keep the scene off the WebAssembly stack. The batch borrows the embedded cell and item. */
typedef struct {
    scene_t scene;
    camera_t camera;
    instance_t item;
    instance_cell_t cell;
    render_batch_t batch;
    texture_t edge;
    render_pass_t pass;
} gpu_instance_t;

/* Inclusive tolerances for lit area and the brightest red sample on black. */
typedef struct {
    size_t least;
    size_t most;
    uint8_t low;
    uint8_t high;
} gpu_picture_t;

/* Set up an empty scene looking down -Z. Return GPU_ERR_SCENE on camera setup failure. */
static gpu_status_t gpu_instance_scene(gpu_instance_t *test);

/* Upload a one-sided quad with a constant alpha below the grass cutoff. */
static gpu_status_t gpu_instance_quad(gpu_instance_t *test);

/* Compare a split snapshot against the same visible cells streamed at full precision. */
static bool gpu_tint_match(game_t *game, render_pass_t pass, render_batch_t batch,
                            render_tints_t *tints);

/* Fill the gap between two visible snapshot cells with a streamed quad in either order. */
static bool gpu_tint_mixed(game_t *game, const gpu_instance_t *test, render_batch_t ends,
                           render_tints_t *tints);

/* Reject invalid setup and updates, leaving a valid snapshot for the pixel checks. */
static bool gpu_tint_setup(render_tints_t *tints, const instance_t *items, size_t count);

/* Check validation, noncontiguous draws and both partial and complete RGB replacement. */
static gpu_status_t gpu_instance_tints(const gpu_instance_t *test, game_t *game);

/* Compare opaque and two-sided geometry. The fixture owns both scratch frames. */
static gpu_status_t gpu_instance_faces(gpu_instance_t *test, game_t *game);

/* Compare the interior alpha edge of a grass quad with MSAA off versus on. */
static gpu_status_t gpu_instance_msaa(gpu_instance_t *test, game_t *game);

/* Verify a black-to-white transition with partial coverage only when requested. */
static bool gpu_instance_has_edge(const gpu_frame_t *frame, bool multisampled);

/* Check projected size at fixed distance for two scales and the fade interval. */
static gpu_status_t gpu_instance_size(gpu_instance_t *test, game_t *game);

/* Isolate the wrapped diffuse term from the upward normal bias using two light directions. */
static gpu_status_t gpu_instance_light(gpu_instance_t *test, game_t *game);

/* Bend a previously invisible tuft through the right frustum plane. */
static gpu_status_t gpu_instance_edge(gpu_instance_t *test, game_t *game);

/* Project an off-camera caster onto a single instance in the second shadow tile. */
static gpu_status_t gpu_instance_cascades(gpu_instance_t *test, game_t *game);

/* Check a raised grass receiver against the sky, height fog and nighttime shadow cutoff. */
static gpu_status_t gpu_instance_day(gpu_instance_t *test, game_t *game);

/* Capture one full-size pass into the fixture's candidate frame. */
static gpu_status_t gpu_instance_capture(game_t *game, const render_pass_t *pass);

/* Read the whole frame. Return GPU_ERR_PICTURE when the measured range misses the target. */
static gpu_status_t gpu_instance_expect(const gpu_instance_t *test, game_t *game,
                                        gpu_picture_t target, const char *label);

gpu_status_t gpu_check_instances(game_t *game)
{
    if (game == NULL)
        return GPU_ERR_ARG;
    gpu_instance_t *test = calloc(1, sizeof(*test));
    if (test == NULL)
        return GPU_ERR_ALLOC;
    gpu_status_t status = gpu_instance_scene(test);
    if (status == GPU_OK)
        status = gpu_instance_quad(test);
    if (status == GPU_OK)
        status = gpu_instance_tints(test, game);
    if (status == GPU_OK)
        status = gpu_instance_faces(test, game);
    if (status == GPU_OK)
        status = gpu_instance_msaa(test, game);
    if (status == GPU_OK)
        status = gpu_instance_size(test, game);
    if (status == GPU_OK)
        status = gpu_instance_light(test, game);
    if (status == GPU_OK)
        status = gpu_instance_edge(test, game);
    if (status == GPU_OK)
        status = gpu_instance_cascades(test, game);
    if (status == GPU_OK)
        status = gpu_instance_day(test, game);
    texture_deinit(&test->edge);
    texture_deinit(&test->batch.texture);
    mesh_deinit(&test->batch.mesh);
    free(test);
    return status;
}

static gpu_status_t gpu_instance_scene(gpu_instance_t *test)
{
    assert(test);
    scene_status_t scene = scene_init(&test->scene);
    if (scene != SCENE_OK)
        return GPU_ERR_SCENE;
    size_t eye = NN_NONE;
    scene = scene_add(&test->scene, &eye, NN_NONE);
    if (scene != SCENE_OK)
        return GPU_ERR_SCENE;
    camera_cfg_t cfg = {
        .lens = {.fov_y_rad = GPU_INSTANCE_FOV_RAD, .near_m = 0.1f, .far_m = 50},
        .chase = {.min_length_m = 1, .terrain_samples = 1}
    };
    camera_status_t camera = camera_init(&test->camera, cfg);
    if (camera != CAMERA_OK)
        return GPU_ERR_SCENE;
    scene = scene_capture_ref(&test->scene, &test->camera.node, eye);
    if (scene != SCENE_OK)
        return GPU_ERR_SCENE;
    scene_update(&test->scene);
    test->pass = (render_pass_t){
        .scene = &test->scene, .camera = &test->camera, .batches = &test->batch, .batch_count = 1,
        .width_px = GPU_WIDTH, .height_px = GPU_HEIGHT,
        .env = {.light_dir = {.z = -1}, .ambient = 1, .sun_color = GPU_INSTANCE_WHITE,
                .exposure = 1, .tone = RENDER_TONE_NONE}
    };
    return GPU_OK;
}

static gpu_status_t gpu_instance_quad(gpu_instance_t *test)
{
    assert(test);
    test->item = (instance_t){
        .position = {.z = -GPU_INSTANCE_DEPTH_M}, .tint = GPU_INSTANCE_WHITE, .scale = 1
    };
    test->cell = (instance_cell_t){.centre = test->item.position, .max_scale = 1, .count = 1};
    test->batch = (render_batch_t){
        .instances = &test->item, .count = 1, .cells = &test->cell, .cell_count = 1,
        .material = {.tint = GPU_INSTANCE_WHITE, .blend = SCENE_OPAQUE, .cutoff = GRASS_CUTOFF}
    };
    mesh_vertex_t vertices[] = {
        {.px = -1, .nz = 1}, {.px = 1, .nz = 1, .u = 1},
        {.px = 1, .py = 1, .nz = 1, .u = 1}, {.px = -1, .py = 1, .nz = 1}
    };
    uint32_t indices[] = {0, 1, 2, 0, 2, 3};
    mesh_cpu_t cpu = {
        .vertices = vertices, .indices = indices,
        .vertex_count = sizeof(vertices) / sizeof(vertices[0]),
        .index_count = sizeof(indices) / sizeof(indices[0])
    };
    mesh_status_t uploaded = mesh_upload(&test->batch.mesh, &cpu);
    if (uploaded != MESH_OK)
        return GPU_ERR_ASSET;
    const uint8_t pixel[GPU_RGBA] = {255, 255, 255, 96};
    texture_rgba8_t image = {
        .pixels = pixel, .bytes = sizeof(pixel), .width_px = 1, .height_px = 1
    };
    texture_status_t texture = texture_upload_rgba(&test->batch.texture, image, TEXTURE_SRGB);
    return texture == TEXTURE_OK ? GPU_OK : GPU_ERR_ASSET;
}

static bool gpu_tint_match(game_t *game, render_pass_t pass, render_batch_t batch,
                            render_tints_t *tints)
{
    assert(game && tints && batch.instances);
    pass.batches = &batch;
    renderer_t *renderer = &game->renderer;
    if (gpu_read_pass(renderer, &game->baseline, &pass) != GPU_OK)
        return false;
    uint64_t drawn = renderer->stats.instances_drawn;
    uint64_t calls = renderer->stats.draw_calls;
    if (drawn != batch.cell_count || renderer->stats.stream_bytes != drawn * sizeof(instance_t))
        return false;
    batch.tints = tints;
    if (render_draw(renderer, &pass) != RENDER_ERR_ARG)
        return false;
    batch.instances = NULL;
    return gpu_read_pass(renderer, &game->candidate, &pass) == GPU_OK &&
           renderer->stats.instances_drawn == drawn && renderer->stats.draw_calls == calls &&
           renderer->stats.stream_bytes == 0 &&
           memcmp(&game->candidate, &game->baseline, sizeof(game->baseline)) == 0;
}

static bool gpu_tint_mixed(game_t *game, const gpu_instance_t *test, render_batch_t ends,
                           render_tints_t *tints)
{
    assert(game && test && tints && ends.cell_count == 2);
    renderer_t *renderer = &game->renderer;
    render_pass_t pass = test->pass;
    pass.batch_count = 2;
    for (size_t i = 0; i < pass.batch_count; i++) {
        render_batch_t batches[] = {ends, ends};
        batches[1 - i] = test->batch;
        pass.batches = batches;
        if (gpu_read_pass(renderer, &game->baseline, &pass) != GPU_OK ||
            renderer->stats.stream_bytes != 3 * sizeof(instance_t) ||
            game->baseline.pixels[GPU_INSTANCE_ROW][0] < GPU_INSTANCE_BRIGHT)
            return false;
        /* The snapshot finishes on its rightmost quad. The stream must use its own pose. */
        batches[i].instances = NULL;
        batches[i].tints = tints;
        if (gpu_read_pass(renderer, &game->candidate, &pass) != GPU_OK ||
            renderer->stats.stream_bytes != sizeof(instance_t) ||
            renderer->stats.instances_drawn != 3 ||
            memcmp(&game->candidate, &game->baseline, sizeof(game->baseline)) != 0)
            return false;
    }
    return true;
}

static bool gpu_tint_setup(render_tints_t *tints, const instance_t *items, size_t count)
{
    assert(tints && items && count > 1);
    const vec3_t invalid[] = {{0, 0, 0}, {0, NAN, 0}};
    instance_t broken = *items;
    broken.scale = 0;
    return render_tints_init(tints, &broken, 1) == RENDER_ERR_ARG &&
           render_tints_init(tints, items, SIZE_MAX) == RENDER_ERR_LIMIT &&
           render_tints_init(tints, items, count) == RENDER_OK &&
           render_tints_init(tints, items, count) == RENDER_ERR_ARG &&
           render_tints_update(tints, 0, invalid, 2) == RENDER_ERR_ARG &&
           render_tints_update(tints, 1, invalid, SIZE_MAX) == RENDER_ERR_ARG;
}

static gpu_status_t gpu_instance_tints(const gpu_instance_t *test, game_t *game)
{
    assert(test && game);
    instance_t items[] = {test->item, test->item, test->item};
    items[0].position.x = -3;
    items[0].scale = 0.75f;
    items[2].position.x = 3;
    items[2].yaw_rad = 0.37f;
    instance_cell_t cells[] = {test->cell, test->cell, test->cell};
    for (size_t i = 0; i < 3; i++) {
        cells[i].first = i;
        cells[i].centre = items[i].position;
    }
    render_batch_t batch = test->batch;
    batch.instances = items;
    batch.cells = cells;
    batch.count = 3;
    batch.cell_count = 3;
    render_tints_t tints = {0};
    const vec3_t rgb[] = {{0.017f, 1, 0}, {0, 0.009f, 1}, {1, 0, 0.21f}};
    bool ok = gpu_tint_setup(&tints, items, batch.count) &&
              gpu_tint_match(game, test->pass, batch, &tints) &&
              game->candidate.pixels[GPU_INSTANCE_ROW][0] >= GPU_INSTANCE_BRIGHT;
    items[1].tint = rgb[0];
    ok = ok && render_tints_update(&tints, 1, rgb, 1) == RENDER_OK &&
         gpu_tint_match(game, test->pass, batch, &tints) &&
         game->candidate.pixels[GPU_INSTANCE_ROW][0] < GPU_INSTANCE_BRIGHT;
    for (size_t i = 0; i < 3; i++)
        items[i].tint = rgb[i];
    cells[1] = cells[2];
    batch.cell_count = 2;
    ok = ok && render_tints_update(&tints, 0, rgb, 3) == RENDER_OK &&
         gpu_tint_match(game, test->pass, batch, &tints) &&
         gpu_tint_mixed(game, test, batch, &tints) &&
         tints.submitted_bytes == sizeof(items) + sizeof(rgb[0]) + sizeof(rgb);
    render_tints_deinit(&tints);
    ok = ok && render_tints_update(&tints, 0, rgb, 1) == RENDER_ERR_ARG;
    return ok ? GPU_OK : GPU_ERR_PICTURE;
}

static gpu_status_t gpu_instance_faces(gpu_instance_t *test, game_t *game)
{
    assert(test && game);
    /* At 5 metres a 2 by 1 metre quad covers 36 by 18 pixels. */
    const gpu_picture_t full = {.least = 630, .most = 666, .low = 254, .high = 255};
    const gpu_picture_t empty = {0};
    gpu_status_t status = gpu_instance_expect(test, game, full, "opaque front");
    if (status != GPU_OK)
        return status;
    game->baseline = game->candidate;
    test->pass.env.wind_dir.x = 1;
    test->pass.env.wind_strength_m = GPU_INSTANCE_BEND_M;
    test->pass.env.wind_time_s = GPU_INSTANCE_TIME_S;
    status = gpu_instance_expect(test, game, full, "opaque in wind");
    if (status != GPU_OK)
        return status;
    if (memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) != 0)
        return GPU_ERR_PICTURE;
    test->pass.env.wind_strength_m = 0;
    test->item.yaw_rad = GPU_INSTANCE_REVERSED_RAD;
    status = gpu_instance_expect(test, game, empty, "opaque back face");
    if (status != GPU_OK)
        return status;
    test->batch.grass = true;
    status = gpu_instance_expect(test, game, full, "grass back face");
    if (status != GPU_OK)
        return status;
    test->batch.material.blend = SCENE_CUTOUT;
    return gpu_instance_expect(test, game, empty, "cutout rejects low alpha");
}

static gpu_status_t gpu_instance_msaa(gpu_instance_t *test, game_t *game)
{
    assert(test && game);
    /* Linear filtering makes a nine-pixel alpha ramp inside the 36-pixel quad. */
    const uint8_t pixels[][GPU_RGBA] = {
        {255, 255, 255, 0}, {255, 255, 255, 0}, {255, 255, 255, 255}, {255, 255, 255, 255}
    };
    texture_rgba8_t image = {
        .pixels = pixels[0], .bytes = sizeof(pixels),
        .width_px = sizeof(pixels) / sizeof(pixels[0]), .height_px = 1
    };
    if (texture_upload_rgba(&test->edge, image, TEXTURE_SRGB) != TEXTURE_OK)
        return GPU_ERR_ASSET;
    instance_t item = test->item;
    item.yaw_rad = 0;
    render_batch_t batch = test->batch;
    batch.instances = &item;
    batch.texture = test->edge;
    batch.grass = true;
    batch.material.blend = SCENE_CUTOUT;
    render_pass_t pass = test->pass;
    pass.batches = &batch;
    pass.force_rgba8 = true;
    gpu_status_t status = gpu_read_pass(&game->renderer, &game->baseline, &pass);
    if (status != GPU_OK)
        return status;
    pass.samples = RENDER_MSAA_4X;
    status = gpu_read_pass(&game->renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    bool active = game->renderer.scene_samples >= RENDER_MSAA_2X;
    if (!active && game->renderer.max_samples >= RENDER_MSAA_2X)
        return GPU_ERR_PICTURE;
    bool sharp = gpu_instance_has_edge(&game->baseline, false);
    bool resolved = gpu_instance_has_edge(&game->candidate, active);
    return sharp && resolved ? GPU_OK : GPU_ERR_PICTURE;
}

static bool gpu_instance_has_edge(const gpu_frame_t *frame, bool multisampled)
{
    assert(frame);
    const size_t left = GPU_INSTANCE_ROW - GPU_INSTANCE_SPAN;
    const size_t right = GPU_INSTANCE_ROW + GPU_INSTANCE_SPAN;
    size_t count = 0;
    for (size_t i = left; i <= right; ++i) {
        uint8_t red = frame->pixels[i][0];
        if (red > GPU_INSTANCE_DARK && red < GPU_INSTANCE_BRIGHT)
            ++count;
    }
    printf("Grass alpha edge, MSAA %s, %zu intermediate pixels\n", multisampled ? "on" : "off",
           count);
    return frame->pixels[left][0] <= GPU_INSTANCE_DARK &&
           frame->pixels[right][0] >= GPU_INSTANCE_BRIGHT && (count > 0) == multisampled;
}

static gpu_status_t gpu_instance_size(gpu_instance_t *test, game_t *game)
{
    assert(test && game);
    test->batch.material.blend = SCENE_OPAQUE;
    test->item.yaw_rad = 0;
    test->item.scale = GPU_INSTANCE_HALF;
    const gpu_picture_t small = {.least = 150, .most = 175, .low = 254, .high = 255};
    gpu_status_t status = gpu_instance_expect(test, game, small, "half-scale area");
    if (status != GPU_OK)
        return status;
    test->item.scale = 1;
    test->batch.max_distance_m = GPU_INSTANCE_FADE_M;
    const gpu_picture_t faded = {.least = 100, .most = 140, .low = 254, .high = 255};
    status = gpu_instance_expect(test, game, faded, "distance shrink");
    if (status != GPU_OK)
        return status;
    test->batch.max_distance_m = GPU_INSTANCE_DEPTH_M;
    return gpu_instance_expect(test, game, (gpu_picture_t){0}, "zero size at range limit");
}

static gpu_status_t gpu_instance_light(gpu_instance_t *test, game_t *game)
{
    assert(test && game);
    test->batch.max_distance_m = 0;
    test->pass.env.ambient = 0;
    test->pass.env.sun_intensity = 1;
    test->pass.env.light_dir = vec_make(1, 0, 0);
    /* The side light gives 1/3 linear brightness, about 156 after sRGB encoding. */
    const gpu_picture_t side = {.least = 630, .most = 666, .low = 152, .high = 160};
    gpu_status_t status = gpu_instance_expect(test, game, side, "wrapped side light");
    if (status != GPU_OK)
        return status;
    test->pass.env.light_dir = vec_make(0, -1, 0);
    const gpu_picture_t top = {.least = 630, .most = 666, .low = 246, .high = 253};
    status = gpu_instance_expect(test, game, top, "up-biased grass normal");
    if (status != GPU_OK)
        return status;
    test->pass.env.sun_color.x = GPU_INSTANCE_HALF;
    test->pass.env.sun_intensity = GPU_INSTANCE_HALF;
    const gpu_picture_t dim = {.least = 630, .most = 666, .low = 132, .high = 137};
    return gpu_instance_expect(test, game, dim, "grass sun colour and intensity");
}

static gpu_status_t gpu_instance_edge(gpu_instance_t *test, game_t *game)
{
    assert(test && game);
    test->pass.env.ambient = 1;
    test->pass.env.sun_intensity = 0;
    test->item.position.x = GPU_INSTANCE_EDGE_M;
    test->cell.centre = test->item.position;
    /* At this depth the right edge is x = 8.89. Only the bent tip can enter. */
    gpu_status_t status = gpu_instance_expect(test, game, (gpu_picture_t){0}, "outside frustum");
    if (status != GPU_OK)
        return status;
    if (game->renderer.stats.cells_visible != 0)
        return GPU_ERR_PICTURE;
    test->pass.env.wind_dir.x = 1;
    test->pass.env.wind_time_s = GPU_INSTANCE_TIME_S;
    test->pass.env.wind_strength_m = GPU_INSTANCE_BEND_M;
    const gpu_picture_t tip = {.least = 1, .most = GPU_PIXELS, .low = 254, .high = 255};
    return gpu_instance_expect(test, game, tip, "wind bends tip into view");
}

static gpu_status_t gpu_instance_cascades(gpu_instance_t *test, game_t *game)
{
    assert(test && game);
    scene_t *scene = &test->scene;
    size_t caster = NN_NONE;
    scene_status_t setup = scene_add(scene, &caster, NN_NONE);
    if (setup == SCENE_OK)
        setup = scene_set_drawable(scene, caster, test->batch.mesh, test->batch.texture);
    if (setup == SCENE_OK)
        setup = scene_set_position(scene, caster, vec_make(0, -GPU_INSTANCE_HALF, 1));
    if (setup == SCENE_OK)
        setup = scene_set_scale(scene, caster, vec_make(2, 2, 1));
    if (setup != SCENE_OK)
        return GPU_ERR_SCENE;
    scene_update(scene);
    test->item.position.x = 0;
    test->cell.centre = test->item.position;
    test->batch.grass = false;
    test->pass.env = (render_env_t){
        .light_dir = {.z = -1}, .ambient = GPU_INSTANCE_HALF,
        .sun_color = GPU_INSTANCE_WHITE, .sun_intensity = GPU_INSTANCE_HALF,
        .exposure = 1, .tone = RENDER_TONE_NONE,
        .shadow = {.cascades = 2, .distance_m = 8, .size_px = SHADOW_DEFAULT_SIZE / 2,
                   .strength = 1, .filtered = true}
    };
    /* At 5 m the second tile's green tint reduces linear red from 0.5 to 0.3. */
    const gpu_picture_t dark = {.least = 630, .most = 666, .low = 186, .high = 190};
    gpu_status_t status = gpu_instance_expect(test, game, dark, "instance fitted shadow");
    if (status != GPU_OK)
        return status;
    test->pass.env.shadow.debug_cascades = true;
    const gpu_picture_t green = {.least = 630, .most = 666, .low = 147, .high = 151};
    status = gpu_instance_expect(test, game, green, "instance second cascade tint");
    if (status != GPU_OK)
        return status;
    test->pass.env.shadow.distance_m = 4;
    const gpu_picture_t full = {.least = 630, .most = 666, .low = 254, .high = 255};
    return gpu_instance_expect(test, game, full, "instance beyond final split");
}

static gpu_status_t gpu_instance_day(gpu_instance_t *test, game_t *game)
{
    assert(test && game);
    daylight_t night = {
        .direction = {.y = -1},
        .colors = {.zenith = {.x = 1}, .horizon = {.y = 1}, .ground = {.z = 1},
                   .sun = GPU_INSTANCE_WHITE, .intensity = 1, .falloff_per_m = 1}
    };
    size_t eye = test->camera.node.slot;
    scene_status_t moved = scene_set_position(&test->scene, eye, vec_up());
    if (moved != SCENE_OK)
        return GPU_ERR_SCENE;
    scene_update(&test->scene);
    test->item.position.y = 1;
    test->cell.centre = test->item.position;
    test->batch.grass = true;
    test->batch.material.fog_per_m = GPU_INSTANCE_HALF;
    render_pass_t pass = test->pass;
    pass.daylight = &night;
    pass.env.sky_intensity = GPU_INSTANCE_HALF;
    pass.env.shadow.distance_m = 8; /* The tint must disappear with the sun. */
    gpu_status_t status = gpu_instance_capture(game, &pass);
    if (status != GPU_OK)
        return status;
    /* At 5 m this ray rises 0.528 m. Visibility is 0.489 and the normal's Y is 0.928.
     * Each channel isolates one contribution from the zenith, horizon and ground. */
    size_t sample = (GPU_HEIGHT / 2 + 9) * GPU_WIDTH + GPU_WIDTH / 2;
    const uint8_t *p = game->candidate.pixels[sample];
    bool matched = p[0] >= 130 && p[0] <= 137 && p[1] >= 135 && p[1] <= 141 &&
                   p[2] >= 19 && p[2] <= 27;
    printf("%s grass hemisphere and fog (%u %u %u)\n", matched ? "PASS" : "FAIL",
           (unsigned)p[0], (unsigned)p[1], (unsigned)p[2]);
    return matched ? GPU_OK : GPU_ERR_PICTURE;
}

static gpu_status_t gpu_instance_capture(game_t *game, const render_pass_t *pass)
{
    assert(game && pass && pass->width_px == GPU_WIDTH && pass->height_px == GPU_HEIGHT);
    render_status_t drawn = render_draw(&game->renderer, pass);
    if (drawn != RENDER_OK)
        return GPU_ERR_RENDER;
    uint8_t *pixels = (uint8_t *)game->candidate.pixels;
    render_status_t captured = render_read_rgba(pixels, GPU_WIDTH, GPU_HEIGHT);
    return captured == RENDER_OK ? GPU_OK : GPU_ERR_RENDER;
}

static gpu_status_t gpu_instance_expect(const gpu_instance_t *test, game_t *game,
                                        gpu_picture_t target, const char *label)
{
    assert(test && game && label);
    gpu_status_t status = gpu_instance_capture(game, &test->pass);
    if (status != GPU_OK)
        return status;
    size_t count = 0;
    uint8_t peak = 0;
    for (size_t i = 0; i < GPU_PIXELS; i++) {
        uint8_t red = game->candidate.pixels[i][0];
        if (red)
            count++;
        if (red > peak)
            peak = red;
    }
    bool passed = count >= target.least && count <= target.most &&
                  peak >= target.low && peak <= target.high;
    printf("%s %s (%zu pixels, peak %u)\n", passed ? "PASS" : "FAIL", label, count, (unsigned)peak);
    return passed ? GPU_OK : GPU_ERR_PICTURE;
}
