/* mirror.c: test the reflected image and refresh policy through render_draw. */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu.h"
#include "nn3d/mesh_gpu.h"

enum {
    GPU_MIRROR_RED = 0,
    GPU_MIRROR_GREEN = 1,
    GPU_MIRROR_CENTER = GPU_HEIGHT / 2 * GPU_WIDTH + GPU_WIDTH / 2,
    GPU_MIRROR_PATCH = GPU_HEIGHT / 5 * GPU_WIDTH + GPU_WIDTH / 2
};

static const vec3_t GPU_MIRROR_QUAD = {.x = 1, .y = 0.22f, .z = -4};
static const vec3_t GPU_MIRROR_CENTER_M = {.y = -0.6f, .z = -3};
static const float GPU_MIRROR_HALF_M = 2;
static const vec3_t GPU_MIRROR_SHIFT = {.x = 2};
static const vec3_t GPU_MIRROR_BLOCKER = {.y = -0.9f, .z = 3};
static const scene_material_t GPU_MIRROR_ABOVE = {.tint = {.x = 1}};
static const scene_material_t GPU_MIRROR_BELOW = {.tint = {.y = 1}};
/* At the fixture lens and capture size this moves a corner by about half a texel. */
static const float GPU_MIRROR_TURN_RAD = 0.0045f;
static const float GPU_MIRROR_TAP_AGE_S = 0.45f;

/* Place a green blocker across the reflected eye's ray to the red quad. */
static gpu_status_t gpu_mirror_populate(gpu_quad_t *quad, texture_t white);

/* Borrow a populated scene for one mirror's complete lifetime. */
static gpu_status_t gpu_mirror_run(game_t *game, gpu_quad_t *quad);

/* Reject a zero extent before checking the first two valid frames. */
static gpu_status_t gpu_mirror_check_image(game_t *game, render_pass_t pass,
                                           mirror_surface_t *surface);

/* At startup, a required mirror with zero reflection must shade without a capture. */
static gpu_status_t gpu_mirror_check_cold(game_t *game, render_pass_t pass);

/* A moving mesh must vacate its reflected footprint even if the camera is stationary. */
static gpu_status_t gpu_mirror_check_motion(game_t *game, gpu_quad_t *quad, render_pass_t pass);

/* Exercise both sides of the subpixel threshold, then force two identical draws. */
static gpu_status_t gpu_mirror_check_presets(game_t *game, gpu_quad_t *quad,
                                             render_pass_t pass, mirror_surface_t *surface);

/* Exercise explicit resource revision, changed light and target resize. */
static gpu_status_t gpu_mirror_check_changes(game_t *game, render_pass_t pass,
                                             mirror_surface_t *surface);

/* Check that a changed override refreshes the reflection of a borrowed quad. */
static gpu_status_t gpu_mirror_check_surface(game_t *game, render_pass_t pass,
                                             const gpu_quad_t *quad);

/* Animate only the water in the required pass. Reject stale pixels or a new capture. */
static gpu_status_t gpu_mirror_check_water(game_t *game, render_pass_t pass);

/* Replacing, rejecting and clearing a bed must only affect transmitted light. */
static gpu_status_t gpu_mirror_check_bed(game_t *game, render_pass_t pass);

/* Exercise an anchored lower strip and flexible upper strip in the reflected scene. */
static gpu_status_t gpu_mirror_wind(game_t *game, gpu_quad_t *quad, render_pass_t pass);

/* Compare tip, root and reflection motion and check cache invalidation. */
static gpu_status_t gpu_mirror_sway(game_t *game, render_pass_t pass, nn_ref_t node);

/* Capture a frame into borrowed storage. A counter mismatch fails the check. */
static gpu_status_t gpu_mirror_frame(game_t *game, gpu_frame_t *out, const render_pass_t *pass,
                                      bool redraw);

gpu_status_t gpu_check_mirror(game_t *game)
{
    if (!game)
        return GPU_ERR_ARG;
    gpu_quad_t *quad = calloc(1, sizeof(*quad));
    if (!quad)
        return GPU_ERR_ALLOC;
    gpu_status_t status = gpu_quad_init(quad, game, GPU_MIRROR_QUAD);
    if (status == GPU_OK)
        status = gpu_mirror_populate(quad, game->white);
    if (status == GPU_OK)
        status = gpu_mirror_run(game, quad);
    mesh_deinit(&quad->mesh);
    free(quad);
    return status;
}

static gpu_status_t gpu_mirror_populate(gpu_quad_t *quad, texture_t white)
{
    assert(quad);
    scene_t *scene = &quad->scene;
    if (scene_set_material(scene, quad->surface, GPU_MIRROR_ABOVE) != SCENE_OK)
        return GPU_ERR_SCENE;

    /* The virtual eye at y=-1.2 looks through (0,-0.9,-1) to (0,0,-4). Without
     * clipping at y=-0.6 the submerged green quad hides the red one in the mirror. */
    size_t slot = NN_NONE;
    if (scene_add(scene, &slot, NN_NONE) != SCENE_OK)
        return GPU_ERR_SCENE;
    if (scene_set_drawable(scene, slot, quad->mesh, white) != SCENE_OK)
        return GPU_ERR_SCENE;
    if (scene_set_material(scene, slot, GPU_MIRROR_BELOW) != SCENE_OK)
        return GPU_ERR_SCENE;
    if (scene_set_position(scene, slot, GPU_MIRROR_BLOCKER) != SCENE_OK)
        return GPU_ERR_SCENE;
    scene_update(scene);
    return GPU_OK;
}

static gpu_status_t gpu_mirror_run(game_t *game, gpu_quad_t *quad)
{
    assert(game && quad);
    mirror_surface_t surface = {.center = GPU_MIRROR_CENTER_M};
    if (mirror_create(&surface.resource) != MIRROR_OK)
        return GPU_ERR_RENDER;
    render_pass_t pass = {
        .camera = &quad->camera, .scene = &quad->scene, .mirror = &surface,
        .width_px = GPU_WIDTH, .height_px = GPU_HEIGHT,
        .env = {.light_dir = {.z = -1}, .ambient = 1, .exposure = 1, .tone = RENDER_TONE_NONE}
    };
    gpu_status_t status = gpu_mirror_check_image(game, pass, &surface);
    if (status == GPU_OK)
        status = gpu_mirror_check_motion(game, quad, pass);
    if (status == GPU_OK)
        status = gpu_mirror_check_presets(game, quad, pass, &surface);
    if (status == GPU_OK)
        status = gpu_mirror_check_changes(game, pass, &surface);
    if (status == GPU_OK)
        status = gpu_mirror_check_surface(game, pass, quad);
    if (status == GPU_OK)
        status = gpu_mirror_check_bed(game, pass);
    if (status == GPU_OK)
        status = gpu_mirror_wind(game, quad, pass);
    mirror_destroy(surface.resource);
    if (status != GPU_OK)
        return status;
    if (!render_device_is_ok())
        return GPU_ERR_RENDER;

    pass.mirror = NULL;
    status = gpu_read_pass(&game->renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    const gpu_frame_t *dry = &game->candidate;
    bool empty = dry->pixels[GPU_MIRROR_PATCH][GPU_MIRROR_RED] <= 1;
    bool visible = dry->pixels[GPU_MIRROR_CENTER][GPU_MIRROR_RED] > 1;
    return empty && visible ? GPU_OK : GPU_ERR_PICTURE;
}

static gpu_status_t gpu_mirror_check_image(game_t *game, render_pass_t pass,
                                           mirror_surface_t *surface)
{
    assert(game && surface && surface->resource);
    render_status_t invalid = render_draw(&game->renderer, &pass);
    if (invalid != RENDER_ERR_ARG || mirror_stats(surface->resource).draws)
        return GPU_ERR_RUN;
    surface->half_extent_m = GPU_MIRROR_HALF_M;
    gpu_status_t status = gpu_mirror_check_cold(game, pass);
    if (status != GPU_OK)
        return status;
    status = gpu_mirror_frame(game, &game->baseline, &pass, true);
    if (status != GPU_OK)
        return status;
    const uint8_t *patch = game->baseline.pixels[GPU_MIRROR_PATCH];
    if (patch[GPU_MIRROR_RED] <= patch[GPU_MIRROR_GREEN])
        return GPU_ERR_PICTURE;
    surface->time_s = 1;
    status = gpu_mirror_frame(game, &game->candidate, &pass, false);
    if (status != GPU_OK)
        return status;
    bool same = memcmp(&game->candidate, &game->baseline, sizeof(game->candidate)) == 0;
    return same ? GPU_OK : GPU_ERR_PICTURE;
}

static gpu_status_t gpu_mirror_check_cold(game_t *game, render_pass_t pass)
{
    assert(game && pass.mirror);
    const mirror_surface_t *surface = pass.mirror;
    assert(surface->resource);
    visual_settings_t visual = visual_defaults();
    visual.reflection = 0;
    pass.visual = &visual;
    gpu_status_t status = gpu_read_pass(&game->renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    mirror_stats_t stats = mirror_stats(surface->resource);
    if (stats.draws || stats.reuses)
        return GPU_ERR_RUN;
    uint8_t green = game->candidate.pixels[GPU_MIRROR_PATCH][GPU_MIRROR_GREEN];
    return green > 1 ? GPU_OK : GPU_ERR_PICTURE;
}

static gpu_status_t gpu_mirror_check_motion(game_t *game, gpu_quad_t *quad, render_pass_t pass)
{
    assert(game && quad && pass.mirror);
    if (scene_set_position(&quad->scene, quad->surface, GPU_MIRROR_SHIFT) != SCENE_OK)
        return GPU_ERR_SCENE;
    scene_update(&quad->scene);
    gpu_status_t status = gpu_mirror_frame(game, &game->candidate, &pass, true);
    if (status != GPU_OK)
        return status;
    uint8_t original = game->baseline.pixels[GPU_MIRROR_PATCH][GPU_MIRROR_RED];
    if (game->candidate.pixels[GPU_MIRROR_PATCH][GPU_MIRROR_RED] >= original)
        return GPU_ERR_PICTURE;
    if (scene_set_position(&quad->scene, quad->surface, vec_zero()) != SCENE_OK)
        return GPU_ERR_SCENE;
    scene_update(&quad->scene);
    return gpu_mirror_frame(game, &game->candidate, &pass, true);
}

static gpu_status_t gpu_mirror_check_presets(game_t *game, gpu_quad_t *quad,
                                             render_pass_t pass, mirror_surface_t *surface)
{
    assert(game && quad && surface);
    size_t eye = quad->camera.node.slot;
    vec3_t turn = {.y = GPU_MIRROR_TURN_RAD};
    if (scene_set_euler(&quad->scene, eye, turn) != SCENE_OK)
        return GPU_ERR_SCENE;
    scene_update(&quad->scene);
    gpu_status_t status = gpu_mirror_frame(game, &game->candidate, &pass, true);
    if (status != GPU_OK)
        return status;
    surface->preset = REFLECTION_PERFORMANCE;
    status = gpu_mirror_frame(game, &game->candidate, &pass, true);
    if (status != GPU_OK)
        return status;
    if (scene_set_euler(&quad->scene, eye, vec_zero()) != SCENE_OK)
        return GPU_ERR_SCENE;
    scene_update(&quad->scene);
    status = gpu_mirror_frame(game, &game->candidate, &pass, false);
    if (status != GPU_OK)
        return status;
    surface->preset = REFLECTION_ULTRA;
    status = gpu_mirror_frame(game, &game->candidate, &pass, true);
    if (status != GPU_OK)
        return status;
    return gpu_mirror_frame(game, &game->candidate, &pass, true);
}

static gpu_status_t gpu_mirror_check_changes(game_t *game, render_pass_t pass,
                                             mirror_surface_t *surface)
{
    assert(game && surface && surface->resource);
    surface->preset = REFLECTION_QUALITY;
    gpu_status_t status = gpu_mirror_frame(game, &game->baseline, &pass, true);
    if (status != GPU_OK)
        return status;
    ++surface->revision;
    status = gpu_mirror_frame(game, &game->candidate, &pass, true);
    if (status != GPU_OK)
        return status;
    pass.env.ambient = 0;
    status = gpu_mirror_frame(game, &game->candidate, &pass, true);
    if (status != GPU_OK)
        return status;
    uint8_t lit = game->baseline.pixels[GPU_MIRROR_PATCH][GPU_MIRROR_RED];
    if (game->candidate.pixels[GPU_MIRROR_PATCH][GPU_MIRROR_RED] >= lit)
        return GPU_ERR_PICTURE;

    mirror_stats_t full = mirror_stats(surface->resource);
    pass.width_px /= GPU_HALF_SIZE_DIVISOR;
    pass.height_px /= GPU_HALF_SIZE_DIVISOR;
    status = gpu_mirror_frame(game, &game->candidate, &pass, true);
    if (status != GPU_OK)
        return status;
    mirror_stats_t half = mirror_stats(surface->resource);
    bool smaller = half.width_px < full.width_px && half.height_px < full.height_px;
    return smaller && half.width_px > 0 && half.height_px > 0 ? GPU_OK : GPU_ERR_RUN;
}

static gpu_status_t gpu_mirror_check_surface(game_t *game, render_pass_t pass,
                                             const gpu_quad_t *quad)
{
    assert(game && pass.mirror);
    assert(quad && pass.scene == &quad->scene);
    visual_settings_t visual = visual_defaults();
    visual_override_t edit = {.surface = visual.surface};
    if (scene_capture_ref(&quad->scene, &edit.node, quad->surface) != SCENE_OK)
        return GPU_ERR_SCENE;
    visual.overrides = &edit;
    visual.override_count = 1;
    visual.grain = 0;
    visual.fresnel = 0;
    visual.displacement = 0;
    pass.visual = &visual;
    gpu_status_t status = gpu_mirror_frame(game, &game->baseline, &pass, true);
    if (status != GPU_OK)
        return status;

    /* Editing the borrowed override in place must invalidate a stationary capture. */
    edit.surface.wet = 0;
    status = gpu_mirror_frame(game, &game->candidate, &pass, true);
    if (status != GPU_OK)
        return status;
    uint8_t before = game->baseline.pixels[GPU_MIRROR_PATCH][GPU_MIRROR_RED];
    uint8_t after = game->candidate.pixels[GPU_MIRROR_PATCH][GPU_MIRROR_RED];
    if (before == after)
        return GPU_ERR_PICTURE;
    /* Only inputs visible in the mirror should discard its history. */
    visual.absorption = 1;
    visual.shallows = 1;
    visual.diffusion = 1;
    visual.adaptation = 1;
    status = gpu_mirror_frame(game, &game->candidate, &pass, false);
    if (status != GPU_OK)
        return status;
    float *inputs[] = {
        &edit.surface.microrelief, &edit.surface.crevice, &edit.surface.bounce,
        &edit.surface.probes, &visual.volumetrics, &visual.cloudshadow
    };
    for (size_t i = 0; i < sizeof(inputs) / sizeof(inputs[0]); ++i) {
        *inputs[i] = 1;
        status = gpu_mirror_frame(game, &game->candidate, &pass, true);
        if (status != GPU_OK)
            return status;
    }
    pass.time_s += 1;
    status = gpu_mirror_frame(game, &game->candidate, &pass, true);
    if (status != GPU_OK)
        return status;
    visual.adaptation = 0;
    visual.diffusion = 0;
    return gpu_mirror_check_water(game, pass);
}

static gpu_status_t gpu_mirror_check_water(game_t *game, render_pass_t pass)
{
    assert(game && pass.mirror);
    assert(pass.visual);
    mirror_surface_t surface = *pass.mirror;
    surface.time_s = GPU_MIRROR_TAP_AGE_S;
    pass.mirror = &surface;
    gpu_status_t status = gpu_mirror_frame(game, &game->baseline, &pass, false);
    if (status != GPU_OK)
        return status;
    surface.tap = (mirror_tap_t){.active = true, .position = surface.center};
    status = gpu_mirror_frame(game, &game->candidate, &pass, false);
    if (status != GPU_OK)
        return status;
    bool changed = memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) != 0;
    return changed ? GPU_OK : GPU_ERR_PICTURE;
}

static gpu_status_t gpu_mirror_check_bed(game_t *game, render_pass_t pass)
{
    assert(game && pass.mirror);
    mirror_t *mirror = pass.mirror->resource;
    visual_settings_t visual = visual_defaults();
    visual.reflection = 0.15f;
    visual.fresnel = 0;
    visual.waves = 0;
    visual.displacement = 0;
    visual.grain = 0;
    pass.visual = &visual;
    gpu_status_t status = gpu_mirror_frame(game, &game->baseline, &pass, true);
    if (status != GPU_OK)
        return status;

    /* The floor spans the whole pool, ten centimetres below the y=-0.6 surface. */
    float heights[] = {-0.7f, -0.7f, -0.7f, -0.7f};
    terrain_t bed = {.grid = 2, .cell_m = 12, .height_m = heights};
    if (mirror_set_bed(mirror, &bed, game->white) != MIRROR_OK)
        return GPU_ERR_RENDER;
    status = gpu_mirror_frame(game, &game->candidate, &pass, false);
    if (status != GPU_OK)
        return status;
    if (memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) != 0)
        return GPU_ERR_PICTURE;

    visual.shallows = 1;
    status = gpu_mirror_frame(game, &game->candidate, &pass, false);
    if (status != GPU_OK)
        return status;
    uint8_t shallow = game->candidate.pixels[GPU_MIRROR_PATCH][GPU_MIRROR_GREEN];
    if (shallow <= game->baseline.pixels[GPU_MIRROR_PATCH][GPU_MIRROR_GREEN])
        return GPU_ERR_PICTURE;

    /* Mutate the CPU data and reject an invalid replacement. Neither may change the bed. */
    for (size_t i = 0; i < sizeof(heights) / sizeof(heights[0]); ++i)
        heights[i] = -2;
    if (mirror_set_bed(mirror, &bed, texture_empty()) != MIRROR_ERR_ARG)
        return GPU_ERR_RUN;
    status = gpu_mirror_frame(game, &game->candidate, &pass, false);
    if (status != GPU_OK)
        return status;
    if (game->candidate.pixels[GPU_MIRROR_PATCH][GPU_MIRROR_GREEN] != shallow)
        return GPU_ERR_PICTURE;

    visual.absorption = 1;
    status = gpu_mirror_frame(game, &game->candidate, &pass, false);
    if (status != GPU_OK)
        return status;
    uint8_t absorbed = game->candidate.pixels[GPU_MIRROR_PATCH][GPU_MIRROR_GREEN];
    if (absorbed >= shallow)
        return GPU_ERR_PICTURE;
    if (mirror_set_bed(mirror, &bed, game->white) != MIRROR_OK)
        return GPU_ERR_RENDER;
    status = gpu_mirror_frame(game, &game->candidate, &pass, false);
    if (status != GPU_OK)
        return status;
    if (game->candidate.pixels[GPU_MIRROR_PATCH][GPU_MIRROR_GREEN] >= absorbed)
        return GPU_ERR_PICTURE;

    if (mirror_set_bed(mirror, NULL, texture_empty()) != MIRROR_OK)
        return GPU_ERR_RENDER;
    status = gpu_mirror_frame(game, &game->candidate, &pass, false);
    if (status != GPU_OK)
        return status;
    bool same = memcmp(&game->candidate, &game->baseline, sizeof(game->baseline)) == 0;
    return same ? GPU_OK : GPU_ERR_PICTURE;
}

static gpu_status_t gpu_mirror_wind(game_t *game, gpu_quad_t *quad, render_pass_t pass)
{
    assert(game && quad && pass.mirror);
    mesh_vertex_t vertices[] = {
        {.px = -1, .py = -0.22f, .pz = -4, .nz = 1},
        {.px =  1, .py = -0.22f, .pz = -4, .nz = 1, .u = 0.9f},
        {.px = -1, .pz = -4, .nz = 1, .v = 0.5f},
        {.px =  1, .pz = -4, .nz = 1, .u = 0.9f, .v = 0.5f},
        {.px = -1, .py = 0.22f, .pz = -4, .nz = 1, .u = 255, .v = 1},
        {.px =  1, .py = 0.22f, .pz = -4, .nz = 1, .u = 255.9f, .v = 1}
    };
    uint32_t indices[] = {0, 1, 2, 2, 1, 3, 2, 3, 4, 4, 3, 5};
    mesh_cpu_t cpu = {
        .vertices = vertices, .vertex_count = sizeof(vertices) / sizeof(vertices[0]),
        .indices = indices, .index_count = sizeof(indices) / sizeof(indices[0])
    };
    mesh_t mesh = mesh_empty();
    if (mesh_upload(&mesh, &cpu) != MESH_OK)
        return GPU_ERR_ASSET;
    nn_ref_t node = {0};
    scene_t *scene = &quad->scene;
    gpu_status_t status = GPU_ERR_SCENE;
    if (scene_capture_ref(scene, &node, quad->surface) == SCENE_OK &&
        scene_set_drawable(scene, quad->surface, mesh, game->white) == SCENE_OK)
        status = gpu_mirror_sway(game, pass, node);
    if (scene_set_drawable(scene, quad->surface, quad->mesh, game->white) != SCENE_OK)
        status = GPU_ERR_SCENE;
    mesh_deinit(&mesh);
    return status;
}

static gpu_status_t gpu_mirror_sway(game_t *game, render_pass_t pass, nn_ref_t node)
{
    assert(game && pass.mirror);
    pass.wind_nodes = &node;
    pass.wind_node_count = 1;
    pass.env.wind_dir.x = 1;
    gpu_status_t status = gpu_mirror_frame(game, &game->baseline, &pass, true);
    if (status != GPU_OK)
        return status;
    pass.env.wind_time_s = 1;
    status = gpu_mirror_frame(game, &game->candidate, &pass, false);
    if (status != GPU_OK)
        return status;
    pass.env.wind_strength_m = 0.4f;
    status = gpu_mirror_frame(game, &game->baseline, &pass, true);
    if (status != GPU_OK)
        return status;
    pass.env.wind_time_s = 2;
    status = gpu_mirror_frame(game, &game->candidate, &pass, true);
    if (status != GPU_OK)
        return status;
    /* The upright quad straddles the centre row. Its reflection is in the bottom third. */
    const size_t tip = GPU_PIXELS / 2;
    const size_t root = tip - GPU_WIDTH * 8;
    const size_t pixel = sizeof(game->baseline.pixels[0]);
    const gpu_frame_t *a = &game->baseline;
    const gpu_frame_t *b = &game->candidate;
    if (memcmp(a->pixels + tip, b->pixels + tip, tip * pixel) == 0 ||
        memcmp(a->pixels + root, b->pixels + root, (tip - root) * pixel) != 0 ||
        memcmp(a->pixels, b->pixels, GPU_PIXELS / 3 * pixel) == 0)
        return GPU_ERR_PICTURE;
    status = gpu_mirror_frame(game, &game->candidate, &pass, false);
    if (status != GPU_OK)
        return status;
    pass.mirror = NULL;
    nn_ref_t duplicate[] = {node, node};
    pass.wind_nodes = duplicate;
    pass.wind_node_count = 2;
    if (render_draw(&game->renderer, &pass) != RENDER_ERR_ARG)
        return GPU_ERR_RUN;
    pass.wind_node_count = 1;
    duplicate[0].slot = NN_NONE;
    if (render_draw(&game->renderer, &pass) != RENDER_ERR_ARG)
        return GPU_ERR_RUN;
    pass.wind_nodes = &node;
    pass.env.wind_time_s = NAN;
    return render_draw(&game->renderer, &pass) == RENDER_ERR_ARG ? GPU_OK : GPU_ERR_RUN;
}

static gpu_status_t gpu_mirror_frame(game_t *game, gpu_frame_t *out, const render_pass_t *pass,
                                      bool redraw)
{
    assert(game && out && pass && pass->mirror);
    const mirror_surface_t *surface = pass->mirror;
    assert(surface->resource);
    mirror_stats_t before = mirror_stats(surface->resource);
    gpu_status_t status = gpu_read_pass(&game->renderer, out, pass);
    if (status != GPU_OK)
        return status;
    mirror_stats_t after = mirror_stats(surface->resource);
    bool draws = after.draws == before.draws + (redraw ? 1u : 0u);
    bool reuses = after.reuses == before.reuses + (redraw ? 0u : 1u);
    if (draws && reuses)
        return GPU_OK;
    fprintf(stderr, "FAIL mirror preset %d expected %s after %zu frames\n",
            surface->preset, redraw ? "draw" : "reuse", (size_t)(before.draws + before.reuses));
    return GPU_ERR_RUN;
}
