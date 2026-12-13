/* bloom.c: check a bright quad, target reuse and display-stage ordering. */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu.h"
#include "nn3d/mesh_gpu.h"

enum {
    GPU_BLOOM_CENTER = GPU_WIDTH * (GPU_HEIGHT / 2) + GPU_WIDTH / 2,
    GPU_BLOOM_OUTSIDE = GPU_BLOOM_CENTER + 9,
    GPU_BLOOM_MIN_CENTER = 225,
    GPU_BLOOM_FIELD_WIDTH = 17,
    GPU_BLOOM_FIELD_HEIGHT = 9,
    GPU_BLOOM_EXPECTED_SCENE_OBJECTS = 3,
    GPU_BLOOM_ATTACHMENT_OBJECTS = 2,
    GPU_BLOOM_DISPLAY_TARGETS = 2,
    GPU_BLOOM_HALF = 2,
    GPU_BLOOM_SCENE = RENDER_POOL_TARGETS,
    GPU_BLOOM_DISPLAY,
    GPU_BLOOM_TARGET_COUNT,
    GPU_BLOOM_MAX_DIVISOR = 6
};
static const float GPU_BLOOM_STRENGTH = 0.1f;
static const float GPU_BLOOM_DIM = 0.5f;
static const vec3_t GPU_BLOOM_CLEAR = {.x = 0.5f, .y = 0.5f, .z = 0.5f};
static const float GPU_BLOOM_HALF_PERIOD = 3.14159265f;
static const char GPU_BLOOM_VIGNETTE[] =
    "in vec2 v_uv;\n"
    "uniform sampler2D u_scene;\n"
    "uniform vec2 u_resolution;\n"
    "uniform float u_time;\n"
    "out vec4 color;\n"
    "void main() {\n"
    "    vec2 p = (gl_FragCoord.xy - 0.5 * u_resolution) / u_resolution.y;\n"
    "    float gain = 0.75 + 0.25 * cos(u_time);\n"
    "    gain *= 1.0 - smoothstep(0.15, 0.7, length(p));\n"
    "    color = vec4(gain * texture(u_scene, v_uv).rgb, 1.0);\n"
    "}\n";

/* Allocate the private renderer and scene together off the WebAssembly stack.
 * The post program and white source texture on game are borrowed throughout. */
typedef struct {
    renderer_t renderer;
    scene_t scene;
    camera_t camera;
    mesh_t quad;
    render_post_t vignette;
} gpu_bloom_t;

/* The pool may retain inactive targets. Record every slot, followed by scene and display. */
typedef struct {
    render_target_t items[GPU_BLOOM_TARGET_COUNT];
} gpu_bloom_targets_t;

/* Snapshot all recorded names from the borrowed renderer before resize or teardown. */
static gpu_bloom_targets_t gpu_bloom_capture_targets(const renderer_t *renderer);

/* Check current GL names plus those retired since the borrowed snapshot. */
static bool gpu_bloom_has_expected_objects(const renderer_t *renderer,
                                           const gpu_bloom_targets_t *previous);

/* Exclude names reused in the same namespace by the borrowed current targets. */
static render_target_t gpu_bloom_retired_names(render_target_t old,
                                               const gpu_bloom_targets_t *current);

/* Build an isolated unlit quad fixture. Partial setup is owned by the caller. */
static gpu_status_t gpu_bloom_init(gpu_bloom_t *fixture, const game_t *game);

/* Upload one front-facing square under a fixed perspective camera. */
static gpu_status_t gpu_bloom_upload(mesh_t *quad);

/* Compare the automatic target with the forced fallback, then exercise chains. */
static gpu_status_t gpu_bloom_run(gpu_bloom_t *fixture, game_t *game);

/* Read the current viewport into caller storage. */
static gpu_status_t gpu_bloom_read(renderer_t *renderer, gpu_frame_t *out,
                                   const render_pass_t *pass);

/* A uniform non-black scene stays uniform even when the coarsest levels reach one pixel. */
static gpu_status_t gpu_bloom_check_field(game_t *game, renderer_t *renderer, render_pass_t pass);

/* A halo outside the square must be absent on an eight-bit target. */
static gpu_status_t gpu_bloom_check_halo(game_t *game, renderer_t *renderer, render_pass_t pass);

/* A bypassed halo returns the original frame byte for byte without extra targets. */
static bool gpu_bloom_is_bypassed(const renderer_t *renderer, const game_t *game);

/* Verify that a below-white emitter contributes too, without a threshold. */
static gpu_status_t gpu_bloom_check_dim(game_t *game, renderer_t *renderer, render_pass_t pass,
                                        uint8_t bright);

/* Switch to a display chain without discarding the previous float pyramid. */
static gpu_status_t gpu_bloom_check_switch(game_t *game, renderer_t *renderer, render_pass_t pass);

/* Verify the scaled output and attachment accounting at one viewport. */
static gpu_status_t gpu_bloom_check_size(game_t *game, size_t *live, renderer_t *renderer,
                                         const render_pass_t *pass);

/* Vary the input and viewport of the two-stage vignette. */
static gpu_status_t gpu_bloom_check_chain(gpu_bloom_t *fixture, game_t *game, render_pass_t pass);

/* Reject nonfinite shader inputs and blend weights outside the unit interval. */
static gpu_status_t gpu_bloom_check_values(renderer_t *renderer, render_pass_t pass);

/* Reject invalid stage lists or a non-live shader on an otherwise valid stage. */
static gpu_status_t gpu_bloom_check_invalid(renderer_t *renderer, render_pass_t pass);

/* A new early scale must not evict a target needed later in the same chain. */
static gpu_status_t gpu_bloom_check_pool(game_t *game, renderer_t *renderer, render_pass_t pass);

gpu_status_t gpu_check_bloom(game_t *game)
{
    if (game == NULL)
        return GPU_ERR_ARG;
    gpu_bloom_t *fixture = calloc(1, sizeof(*fixture));
    if (fixture == NULL)
        return GPU_ERR_ALLOC;
    gpu_status_t status = gpu_bloom_init(fixture, game);
    if (status == GPU_OK)
        status = gpu_bloom_run(fixture, game);
    mesh_deinit(&fixture->quad);
    render_post_deinit(&fixture->vignette);
    gpu_bloom_targets_t previous = gpu_bloom_capture_targets(&fixture->renderer);
    render_deinit(&fixture->renderer);
    bool released = gpu_bloom_has_expected_objects(&fixture->renderer, &previous);
    size_t objects = fixture->renderer.target_objects;
    free(fixture);
    bool clean = render_device_is_ok();
    if (objects || !released || !clean)
        return GPU_ERR_RENDER;
    printf("%s bloom and stage chain, target objects after teardown %zu\n",
           status == GPU_OK ? "PASS" : "FAIL", objects);
    return status;
}

static gpu_bloom_targets_t gpu_bloom_capture_targets(const renderer_t *renderer)
{
    assert(renderer != NULL);
    gpu_bloom_targets_t targets = {0};
    memcpy(targets.items, renderer->pool, sizeof(renderer->pool));
    targets.items[GPU_BLOOM_SCENE] = renderer->scene_target;
    targets.items[GPU_BLOOM_DISPLAY] = renderer->post_target;
    return targets;
}

static bool gpu_bloom_has_expected_objects(const renderer_t *renderer,
                                           const gpu_bloom_targets_t *previous)
{
    assert(renderer != NULL && previous != NULL);
    const render_target_t *old = previous->items;
    gpu_bloom_targets_t current = gpu_bloom_capture_targets(renderer);
    size_t live = 0;
    size_t leaked = 0;
    for (size_t i = 0; i < GPU_BLOOM_TARGET_COUNT; i++) {
        render_target_t target = current.items[i];
        live += render_device_count_objects(target.color, target.framebuffer, target.depth);
        render_target_t retired = gpu_bloom_retired_names(old[i], &current);
        leaked += render_device_count_objects(retired.color, retired.framebuffer, retired.depth);
    }
    return !leaked && live == renderer->target_objects;
}

static render_target_t gpu_bloom_retired_names(render_target_t old,
                                               const gpu_bloom_targets_t *current)
{
    assert(current != NULL);
    const render_target_t *items = current->items;
    for (size_t i = 0; i < GPU_BLOOM_TARGET_COUNT; i++) {
        if (items[i].color == old.color)
            old.color = 0;
        if (items[i].framebuffer == old.framebuffer)
            old.framebuffer = 0;
        if (items[i].depth == old.depth)
            old.depth = 0;
    }
    return old;
}

static gpu_status_t gpu_bloom_init(gpu_bloom_t *fixture, const game_t *game)
{
    assert(fixture != NULL && game != NULL);
    render_status_t status = render_init(&fixture->renderer);
    if (status != RENDER_OK)
        return GPU_ERR_RENDER;
    status = render_post_init(&fixture->vignette, GPU_BLOOM_VIGNETTE);
    if (status != RENDER_OK)
        return GPU_ERR_RENDER;
    gpu_status_t uploaded = gpu_bloom_upload(&fixture->quad);
    if (uploaded != GPU_OK)
        return uploaded;
    scene_t *scene = &fixture->scene;
    scene_status_t result = scene_init(scene);
    if (result != SCENE_OK)
        return GPU_ERR_SCENE;
    size_t eye = NN_NONE;
    result = scene_add(scene, &eye, NN_NONE);
    if (result != SCENE_OK)
        return GPU_ERR_SCENE;
    fixture->camera = game->camera;
    result = scene_capture_ref(scene, &fixture->camera.node, eye);
    if (result != SCENE_OK)
        return GPU_ERR_SCENE;
    size_t node = NN_NONE;
    result = scene_add(scene, &node, NN_NONE);
    if (result != SCENE_OK)
        return GPU_ERR_SCENE;
    result = scene_set_drawable(scene, node, fixture->quad, game->white);
    if (result != SCENE_OK)
        return GPU_ERR_SCENE;
    scene_update(scene);
    return GPU_OK;
}

static gpu_status_t gpu_bloom_upload(mesh_t *quad)
{
    assert(quad != NULL);
    mesh_vertex_t vertices[] = {
        {.px = -0.1f, .py = -0.1f, .pz = -3, .nz = 1},
        {.px =  0.1f, .py = -0.1f, .pz = -3, .nz = 1, .u = 1},
        {.px =  0.1f, .py =  0.1f, .pz = -3, .nz = 1, .u = 1, .v = 1},
        {.px = -0.1f, .py =  0.1f, .pz = -3, .nz = 1, .v = 1}
    };
    uint32_t indices[] = {0, 1, 2, 0, 2, 3};
    mesh_cpu_t cpu = {
        .vertices = vertices, .vertex_count = sizeof(vertices) / sizeof(vertices[0]),
        .indices = indices, .index_count = sizeof(indices) / sizeof(indices[0])
    };
    mesh_status_t status = mesh_upload(quad, &cpu);
    return status == MESH_OK ? GPU_OK : GPU_ERR_ASSET;
}

static gpu_status_t gpu_bloom_run(gpu_bloom_t *fixture, game_t *game)
{
    assert(fixture != NULL && game != NULL);
    renderer_t *renderer = &fixture->renderer;
    render_pass_t pass = {
        .scene = &fixture->scene, .camera = &fixture->camera,
        .width_px = GPU_WIDTH, .height_px = GPU_HEIGHT,
        .env = {.light_dir = {.z = -1}, .ambient = 8, .exposure = 1}
    };
    gpu_status_t status = gpu_bloom_check_field(game, renderer, pass);
    if (status != GPU_OK)
        return status;
    pass.force_rgba8 = true;
    status = gpu_bloom_check_halo(game, renderer, pass);
    if (status != GPU_OK)
        return status;
    pass.force_rgba8 = false;
    status = gpu_bloom_check_halo(game, renderer, pass);
    if (status != GPU_OK)
        return status;
    pass.env.bloom_strength = GPU_BLOOM_STRENGTH;
    status = gpu_bloom_check_switch(game, renderer, pass);
    if (status != GPU_OK)
        return status;
    status = gpu_bloom_check_chain(fixture, game, pass);
    if (status != GPU_OK)
        return status;
    return gpu_bloom_check_pool(game, renderer, pass);
}

static gpu_status_t gpu_bloom_read(renderer_t *renderer, gpu_frame_t *out,
                                   const render_pass_t *pass)
{
    assert(renderer != NULL && out != NULL && pass != NULL);
    assert(pass->width_px <= GPU_WIDTH && pass->height_px <= GPU_HEIGHT);
    render_status_t status = render_draw(renderer, pass);
    if (status != RENDER_OK)
        return GPU_ERR_RENDER;
    status = render_read_rgba(out->pixels[0], pass->width_px, pass->height_px);
    bool clean = render_device_is_ok();
    return status == RENDER_OK && clean ? GPU_OK : GPU_ERR_RENDER;
}

static gpu_status_t gpu_bloom_check_field(game_t *game, renderer_t *renderer, render_pass_t pass)
{
    assert(game != NULL && renderer != NULL && pass.env.bloom_strength == 0);
    pass.width_px = GPU_BLOOM_FIELD_WIDTH;
    pass.height_px = GPU_BLOOM_FIELD_HEIGHT;
    pass.env.ambient = GPU_BLOOM_DIM;
    pass.env.clear_color = GPU_BLOOM_CLEAR;
    gpu_status_t status = gpu_bloom_read(renderer, &game->baseline, &pass);
    if (status != GPU_OK)
        return status;
    pass.env.bloom_strength = 1;
    status = gpu_bloom_read(renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    if (renderer->stats.bloom_active != renderer->scene_target.floating)
        return GPU_ERR_RENDER;
    const uint8_t *before = (const uint8_t *)&game->baseline;
    const uint8_t *after = (const uint8_t *)&game->candidate;
    for (size_t i = 0; i < GPU_BLOOM_FIELD_WIDTH * GPU_BLOOM_FIELD_HEIGHT * GPU_RGBA; i++) {
        if (!before[i] || abs(after[i] - before[i]) > 1)
            return GPU_ERR_PICTURE;
    }
    printf("PASS uniform bloom field %d x %d\n", pass.width_px, pass.height_px);
    return GPU_OK;
}

static gpu_status_t gpu_bloom_check_halo(game_t *game, renderer_t *renderer, render_pass_t pass)
{
    assert(game != NULL && renderer != NULL);
    gpu_status_t status = gpu_bloom_read(renderer, &game->baseline, &pass);
    if (status != GPU_OK)
        return status;
    uint8_t before = game->baseline.pixels[GPU_BLOOM_OUTSIDE][0];
    if (before || game->baseline.pixels[GPU_BLOOM_CENTER][0] < GPU_BLOOM_MIN_CENTER ||
        renderer->pool_used || renderer->stats.bloom_active)
        return GPU_ERR_PICTURE;
    pass.env.bloom_strength = GPU_BLOOM_STRENGTH;
    status = gpu_bloom_read(renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    uint8_t after = game->candidate.pixels[GPU_BLOOM_OUTSIDE][0];
    bool floating = renderer->scene_target.floating;
    if ((pass.force_rgba8 && floating) || renderer->stats.bloom_active != floating)
        return GPU_ERR_RENDER;
    if (floating && (after < 63 || after > 79 || renderer->pool_used != RENDER_BLOOM_STAGES))
        return GPU_ERR_PICTURE;
    if (!floating && !gpu_bloom_is_bypassed(renderer, game))
        return GPU_ERR_PICTURE;
    pass.env.bloom_strength = 0;
    status = gpu_bloom_read(renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    if (!gpu_bloom_is_bypassed(renderer, game))
        return GPU_ERR_PICTURE;
    printf("PASS %s halo outside quad %d -> %d, byte-identical bypass\n",
           floating ? "RGBA16F" : "RGBA8", before, after);
    if (floating)
        return gpu_bloom_check_dim(game, renderer, pass, after);
    return GPU_OK;
}

static bool gpu_bloom_is_bypassed(const renderer_t *renderer, const game_t *game)
{
    assert(renderer != NULL && game != NULL);
    return !renderer->pool_used && !renderer->stats.bloom_active &&
           memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) == 0;
}

static gpu_status_t gpu_bloom_check_dim(game_t *game, renderer_t *renderer, render_pass_t pass,
                                        uint8_t bright)
{
    assert(game != NULL && renderer != NULL && bright > 0);
    pass.env.ambient = GPU_BLOOM_DIM;
    pass.env.bloom_strength = GPU_BLOOM_STRENGTH;
    gpu_status_t status = gpu_bloom_read(renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    uint8_t dim = game->candidate.pixels[GPU_BLOOM_OUTSIDE][0];
    return dim > 0 && dim < bright ? GPU_OK : GPU_ERR_PICTURE;
}

static gpu_status_t gpu_bloom_check_switch(game_t *game, renderer_t *renderer, render_pass_t pass)
{
    assert(game != NULL && renderer != NULL);
    if (!renderer->scene_target.floating)
        return GPU_OK;
    gpu_status_t status = gpu_bloom_read(renderer, &game->baseline, &pass);
    if (status != GPU_OK)
        return status;
    uint64_t steady = renderer->stats.texture_binds;
    render_stage_t stage = {.program = &game->post, .divisor = GPU_BLOOM_HALF};
    render_pass_t display = pass;
    display.env.bloom_strength = 0;
    display.stages = &stage;
    display.stage_count = 1;
    display.post = &game->post;
    status = gpu_bloom_read(renderer, &game->candidate, &display);
    if (status != GPU_OK)
        return status;
    status = gpu_bloom_read(renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    bool same = memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) == 0;
    bool kept = steady == renderer->stats.texture_binds;
    printf("%s bloom targets after display-only frame\n", same && kept ? "PASS" : "FAIL");
    return same && kept ? GPU_OK : GPU_ERR_PICTURE;
}

static gpu_status_t gpu_bloom_check_size(game_t *game, size_t *live, renderer_t *renderer,
                                         const render_pass_t *pass)
{
    assert(game != NULL && live != NULL && renderer != NULL && pass != NULL);
    gpu_bloom_targets_t previous = gpu_bloom_capture_targets(renderer);
    gpu_status_t status = gpu_bloom_read(renderer, &game->candidate, pass);
    if (status != GPU_OK)
        return status;
    if (!gpu_bloom_has_expected_objects(renderer, &previous))
        return GPU_ERR_RENDER;
    size_t bloom = renderer->scene_target.floating ? RENDER_BLOOM_STAGES : 0;
    size_t targets = bloom + GPU_BLOOM_DISPLAY_TARGETS;
    size_t expected = GPU_BLOOM_EXPECTED_SCENE_OBJECTS + GPU_BLOOM_ATTACHMENT_OBJECTS * targets;
    const render_target_t *scaled = &renderer->pool[bloom];
    if (scaled->width_px != (pass->width_px + 1) / GPU_BLOOM_HALF ||
        scaled->height_px != (pass->height_px + 1) / GPU_BLOOM_HALF ||
        renderer->target_objects != expected || (*live && *live != expected) ||
        !renderer->stats.stages_requested || renderer->stats.gpu_available)
        return GPU_ERR_PICTURE;
    *live = renderer->target_objects;
    uint32_t reused = scaled->color;
    status = gpu_bloom_read(renderer, &game->candidate, pass);
    if (status != GPU_OK)
        return status;
    return scaled->color == reused ? GPU_OK : GPU_ERR_RENDER;
}

static gpu_status_t gpu_bloom_check_chain(gpu_bloom_t *fixture, game_t *game, render_pass_t pass)
{
    assert(fixture != NULL && game != NULL);
    renderer_t *renderer = &fixture->renderer;
    render_stage_t stages[] = {
        {.program = &fixture->vignette, .divisor = GPU_BLOOM_HALF},
        {.program = &game->post, .divisor = 1}
    };
    pass.stages = stages;
    pass.stage_count = sizeof(stages) / sizeof(stages[0]);
    pass.time_s = GPU_BLOOM_HALF_PERIOD;
    pass.env.clear_color = GPU_BLOOM_CLEAR;
    pass.measure_stages = true;
    pass.measure_gpu = true; /* Group timing must never nest elapsed-time queries. */
    static const int32_t sizes[][2] = {{GPU_WIDTH, GPU_HEIGHT}, {155, 91}, {GPU_WIDTH, GPU_HEIGHT}};
    size_t live = 0;
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        pass.width_px = sizes[i][0];
        pass.height_px = sizes[i][1];
        gpu_status_t status = gpu_bloom_check_size(game, &live, renderer, &pass);
        if (status != GPU_OK)
            return status;
    }
    uint8_t center = game->candidate.pixels[GPU_BLOOM_CENTER][0];
    uint8_t corner = game->candidate.pixels[0][0];
    if (center < 112 || center > 129 || corner > 1)
        return GPU_ERR_PICTURE;
    stages[1].input = RENDER_DISPLAY;
    gpu_status_t status = gpu_bloom_read(renderer, &game->candidate, &pass);
    if (status != GPU_OK)
        return status;
    if (game->candidate.pixels[GPU_BLOOM_CENTER][0] < GPU_BLOOM_MIN_CENTER)
        return GPU_ERR_PICTURE;
    printf("PASS two resizes, %zu target objects, vignette center %d corner %d\n",
           live, center, corner);
    status = gpu_bloom_check_values(renderer, pass);
    if (status != GPU_OK)
        return status;
    return gpu_bloom_check_invalid(renderer, pass);
}

static gpu_status_t gpu_bloom_check_values(renderer_t *renderer, render_pass_t pass)
{
    assert(renderer != NULL && pass.stages != NULL);
    static const float invalid[] = {-1, 1.01f, NAN};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        pass.env.bloom_strength = invalid[i];
        render_status_t status = render_draw(renderer, &pass);
        if (status != RENDER_ERR_ARG)
            return GPU_ERR_PICTURE;
    }
    pass.env.bloom_strength = GPU_BLOOM_STRENGTH;
    pass.time_s = INFINITY;
    render_status_t status = render_draw(renderer, &pass);
    return status == RENDER_ERR_ARG ? GPU_OK : GPU_ERR_PICTURE;
}

static gpu_status_t gpu_bloom_check_invalid(renderer_t *renderer, render_pass_t pass)
{
    assert(renderer != NULL && pass.stages != NULL);
    const render_post_t *live = pass.stages[0].program;
    render_post_t dead = {0};
    const render_stage_t invalid[] = {
        {.program = live, .divisor = GPU_BLOOM_HALF},
        {.program = live, .divisor = 0},
        {.program = live, .divisor = 1, .input = (render_input_t)(RENDER_DISPLAY + 1)},
        {.program = &dead, .divisor = 1},
        {.program = NULL, .divisor = 1}
    };
    pass.stage_count = 1;
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        pass.stages = &invalid[i];
        render_status_t status = render_draw(renderer, &pass);
        if (status != RENDER_ERR_ARG)
            return GPU_ERR_PICTURE;
    }
    pass.stages = NULL;
    render_status_t status = render_draw(renderer, &pass);
    if (status != RENDER_ERR_ARG)
        return GPU_ERR_PICTURE;
    render_stage_t excess[RENDER_GAME_STAGES + 1] = {0};
    pass.stage_count = sizeof(excess) / sizeof(excess[0]);
    for (size_t i = 0; i < pass.stage_count; i++) {
        excess[i] = (render_stage_t){.program = live, .divisor = 1};
    }
    pass.stages = excess;
    status = render_draw(renderer, &pass);
    return status == RENDER_ERR_ARG ? GPU_OK : GPU_ERR_PICTURE;
}

static gpu_status_t gpu_bloom_check_pool(game_t *game, renderer_t *renderer, render_pass_t pass)
{
    assert(game != NULL && renderer != NULL);
    render_stage_t stages[] = {
        {.program = &game->post, .divisor = 2}, {.program = &game->post, .divisor = 3},
        {.program = &game->post, .divisor = 4}, {.program = &game->post, .divisor = 5}
    };
    pass.stages = stages;
    pass.stage_count = sizeof(stages) / sizeof(stages[0]);
    pass.post = &game->post;
    gpu_status_t status = gpu_bloom_read(renderer, &game->baseline, &pass);
    if (status != GPU_OK)
        return status;
    status = gpu_bloom_read(renderer, &game->candidate, &pass);
    if (status != GPU_OK || renderer->pool_used < pass.stage_count)
        return GPU_ERR_RENDER;
    size_t base = renderer->pool_used - pass.stage_count;
    size_t live = renderer->target_objects;
    uint64_t steady = renderer->stats.texture_binds;
    uint32_t retained[RENDER_GAME_STAGES] = {0};
    for (size_t i = 0; i < pass.stage_count; ++i)
        retained[i] = renderer->pool[base + i].color;
    for (size_t i = pass.stage_count - 1; i > 0; i--)
        stages[i].divisor = stages[i - 1].divisor;
    stages[0].divisor = GPU_BLOOM_MAX_DIVISOR;
    status = gpu_bloom_read(renderer, &game->baseline, &pass);
    if (status != GPU_OK || renderer->target_objects != live ||
        renderer->stats.texture_binds != steady + 1)
        return GPU_ERR_RENDER;
    for (size_t i = 1; i < pass.stage_count; i++) {
        if (renderer->pool[base + i].color != retained[i - 1])
            return GPU_ERR_RENDER;
    }
    status = gpu_bloom_read(renderer, &game->candidate, &pass);
    if (status != GPU_OK || renderer->stats.texture_binds != steady ||
        memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) != 0)
        return GPU_ERR_RENDER;
    return GPU_OK;
}
