/* A small white quad in otherwise black HDR, followed by a two-stage display effect. */
#include <stdio.h>
#include <string.h>

#include "gpu.h"
#include "nn3d/mesh_gpu.h"

enum {
    CENTER = GPU_WIDTH * (GPU_HEIGHT / 2) + GPU_WIDTH / 2,
    OUTSIDE = CENTER + 9,
    EXPECTED_SCENE_OBJECTS = 3,
    ATTACHMENT_OBJECTS = 2,
    DISPLAY_TARGETS = 2
};
static const float HALF_PERIOD = 3.14159265f;
static const char VIGNETTE[] =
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

/* Build a camera looking down -Z at a quad covering about twelve pixels per axis. */
static bool bloom_scene(scene_t *scene, camera_t *camera, mesh_t *quad, texture_t white);

/* Read the completed display result with the default framebuffer still bound. */
static bool bloom_read(renderer_t *renderer, const render_pass_t *pass, gpu_frame_t *out);

/* Check the exact off frame, halo outside the outline and automatic RGBA8 bypass. */
static bool bloom_halo(game_t *game, renderer_t *renderer, render_pass_t pass, bool force);

/* Exercise scale, input routing, time, target reuse and two viewport changes. */
static bool bloom_chain(game_t *game, renderer_t *renderer, render_pass_t pass,
                        const render_post_t *vignette);

/* Resolve the bright scene, run FXAA and fill every game slot including pass.post. */
static bool bloom_antialias(game_t *game, renderer_t *renderer, render_pass_t pass,
                            const render_post_t *vignette);

gpu_status_t gpu_check_bloom(game_t *game)
{
    /* Keep the renderer and scene off the WebAssembly stack. */
    static renderer_t renderer;
    static scene_t scene;
    if (game == NULL)
        return GPU_ERR_ARG;
    camera_t camera = game->camera;
    mesh_t quad = mesh_empty();
    render_post_t vignette = {0};
    render_pass_t pass = {
        .scene = &scene, .camera = &camera,
        .width_px = GPU_WIDTH, .height_px = GPU_HEIGHT,
        .env = {.light_dir = {0, 0, -1}, .ambient = 8, .exposure = 1}
    };
    bool ok = render_init(&renderer) == RENDER_OK &&
              render_post_init(&vignette, VIGNETTE) == RENDER_OK &&
              bloom_scene(&scene, &camera, &quad, game->white) &&
              bloom_halo(game, &renderer, pass, true) &&
              bloom_halo(game, &renderer, pass, false) &&
              bloom_chain(game, &renderer, pass, &vignette) &&
              bloom_antialias(game, &renderer, pass, &vignette);
    mesh_deinit(&quad);
    render_post_deinit(&vignette);
    render_deinit(&renderer);
    ok = ok && renderer.target_objects == 0 && render_device_ok();
    printf("%s bloom and stage chain, target objects after teardown %zu\n",
           ok ? "PASS" : "FAIL", renderer.target_objects);
    return ok ? GPU_OK : GPU_ERR_PICTURE;
}

static bool bloom_scene(scene_t *scene, camera_t *camera, mesh_t *quad, texture_t white)
{
    mesh_vertex_t vertices[] = {
        {-0.1f, -0.1f, -3, 0, 0, 1, 0, 0}, { 0.1f, -0.1f, -3, 0, 0, 1, 1, 0},
        { 0.1f,  0.1f, -3, 0, 0, 1, 1, 1}, {-0.1f,  0.1f, -3, 0, 0, 1, 0, 1}
    };
    uint32_t indices[] = {0, 1, 2, 0, 2, 3};
    mesh_cpu_t cpu = {vertices, indices, 4, 6};
    size_t eye, node;
    if (mesh_upload(quad, &cpu) != MESH_OK || scene_init(scene) != SCENE_OK ||
        scene_add(scene, &eye, NN_NONE) != SCENE_OK ||
        scene_capture_ref(scene, &camera->node, eye) != SCENE_OK ||
        scene_add(scene, &node, NN_NONE) != SCENE_OK ||
        scene_set_drawable(scene, node, *quad, white) != SCENE_OK)
        return false;
    scene_update(scene);
    return true;
}

static bool bloom_read(renderer_t *renderer, const render_pass_t *pass, gpu_frame_t *out)
{
    return render_draw(renderer, pass) == RENDER_OK &&
           render_read_rgba(out->pixels[0], pass->width_px, pass->height_px) == RENDER_OK &&
           render_device_ok();
}

static bool bloom_halo(game_t *game, renderer_t *renderer, render_pass_t pass, bool force)
{
    pass.force_rgba8 = force;
    if (!bloom_read(renderer, &pass, &game->baseline))
        return false;
    int before = game->baseline.pixels[OUTSIDE][0];
    if (before != 0 || game->baseline.pixels[CENTER][0] < 225 || renderer->pool_used != 0)
        return false;
    pass.env.bloom_strength = 0.1f;
    if (!bloom_read(renderer, &pass, &game->candidate))
        return false;
    int after = game->candidate.pixels[OUTSIDE][0];
    bool hdr = renderer->scene_target.floating;
    if (force && hdr)
        return false;
    /* The same sample is checked on desktop and WebGL, within eight channel values. */
    if (hdr && (after < 63 || after > 79 || renderer->pool_used != 2 * RENDER_BLOOM_LEVELS))
        return false;
    if (!hdr && (renderer->pool_used || memcmp(&game->baseline, &game->candidate,
                                              sizeof(game->baseline)) != 0))
        return false;
    pass.env.bloom_strength = 0;
    if (!bloom_read(renderer, &pass, &game->candidate) || renderer->pool_used ||
        memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) != 0)
        return false;
    if (hdr) {
        pass.env.ambient = 0.5f;
        pass.env.bloom_strength = 0.1f;
        if (!bloom_read(renderer, &pass, &game->candidate) ||
            game->candidate.pixels[OUTSIDE][0] <= before ||
            game->candidate.pixels[OUTSIDE][0] >= after)
            return false;
    }
    printf("PASS %s halo outside quad %d -> %d, byte-identical bypass\n",
           hdr ? "RGBA16F" : "RGBA8", before, after);
    return true;
}

static bool bloom_chain(game_t *game, renderer_t *renderer, render_pass_t pass,
                        const render_post_t *vignette)
{
    render_stage_t stages[] = {{vignette, RENDER_PREVIOUS, 2}, {&game->post, RENDER_PREVIOUS, 1}};
    pass.stages = stages;
    pass.stage_count = 2;
    pass.time_s = HALF_PERIOD;
    pass.env.clear_color = vec_make(0.5f, 0.5f, 0.5f);
    pass.env.bloom_strength = 0.1f;
    pass.measure_stages = true;
    pass.measure_gpu = true; /* Stage mode must never nest elapsed-time queries. */
    int32_t sizes[][2] = {{GPU_WIDTH, GPU_HEIGHT}, {155, 91}, {GPU_WIDTH, GPU_HEIGHT}};
    size_t live = 0;
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        pass.width_px = sizes[i][0];
        pass.height_px = sizes[i][1];
        if (!bloom_read(renderer, &pass, &game->candidate))
            return false;
        size_t bloom = renderer->scene_target.floating ? 2 * RENDER_BLOOM_LEVELS : 0;
        size_t expected = EXPECTED_SCENE_OBJECTS + ATTACHMENT_OBJECTS * (bloom + DISPLAY_TARGETS);
        const render_target_t *scaled = &renderer->pool[bloom];
        if (scaled->width_px != (pass.width_px + 1) / 2 ||
            scaled->height_px != (pass.height_px + 1) / 2 ||
            renderer->target_objects != expected || (i > 0 && live != expected) ||
            !renderer->stats.stages_requested || renderer->stats.gpu_available)
            return false;
        live = renderer->target_objects;
        uint32_t reused = scaled->color;
        if (!bloom_read(renderer, &pass, &game->candidate) || scaled->color != reused)
            return false;
    }
    int center = game->candidate.pixels[CENTER][0];
    int corner = game->candidate.pixels[0][0];
    stages[1].input = RENDER_DISPLAY;
    if (center < 112 || center > 129 || corner > 1 ||
        !bloom_read(renderer, &pass, &game->candidate) || game->candidate.pixels[CENTER][0] < 225)
        return false;
    stages[1].divisor = 2;
    if (render_draw(renderer, &pass) != RENDER_ERR_ARG)
        return false;
    stages[1].divisor = 1;
    stages[0].divisor = 0;
    if (render_draw(renderer, &pass) != RENDER_ERR_ARG)
        return false;
    pass.stage_count = RENDER_GAME_STAGES + 1;
    if (render_draw(renderer, &pass) != RENDER_ERR_ARG)
        return false;
    printf("PASS two resizes, %zu target objects, vignette center %d corner %d\n",
           live, center, corner);
    return true;
}

static bool bloom_antialias(game_t *game, renderer_t *renderer, render_pass_t pass,
                            const render_post_t *vignette)
{
    pass.samples = 3;
    if (render_draw(renderer, &pass) != RENDER_ERR_ARG)
        return false;
    pass.force_rgba8 = true;
    pass.samples = RENDER_MSAA_4X;
    if (!bloom_read(renderer, &pass, &game->baseline) ||
        (renderer->max_samples >= RENDER_MSAA_4X && renderer->scene_samples != RENDER_MSAA_4X))
        return false;
    printf("RGBA8 MSAA request 4, GL_SAMPLES %d, GL error none\n", (int)renderer->scene_samples);

    pass.force_rgba8 = false;
    pass.samples = RENDER_MSAA_2X;
    pass.fxaa = true;
    pass.env.bloom_strength = 0.1f;
    if (!bloom_read(renderer, &pass, &game->baseline) ||
        game->baseline.pixels[CENTER][0] < 225 ||
        (renderer->scene_target.floating && !game->baseline.pixels[OUTSIDE][0]))
        return false;
    int32_t samples = renderer->scene_samples;
    if (samples > renderer->max_samples || (samples && samples < RENDER_MSAA_2X))
        return false;

    /* The last stage discards earlier vignette passes and reads the filtered display
     * image. Both grayscale draws must preserve this achromatic scene byte for byte. */
    render_stage_t stages[RENDER_GAME_STAGES];
    for (size_t i = 0; i < RENDER_GAME_STAGES; i++)
        stages[i] = (render_stage_t){vignette, RENDER_PREVIOUS, 2};
    stages[RENDER_GAME_STAGES - 1] = (render_stage_t){&game->post, RENDER_DISPLAY, 1};
    pass.stages = stages;
    pass.stage_count = RENDER_GAME_STAGES;
    pass.post = &game->post;
    pass.time_s = HALF_PERIOD;
    size_t expected = RENDER_GAME_STAGES + 1;
    if (renderer->scene_target.floating)
        expected += 2 * RENDER_BLOOM_LEVELS;
    if (!bloom_read(renderer, &pass, &game->candidate) || renderer->pool_used != expected ||
        renderer->scene_samples != samples ||
        memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) != 0)
        return false;
    printf("PASS MSAA request 2, GL_SAMPLES %d, FXAA before all game stages, %zu slots\n",
           (int)samples, renderer->pool_used);
    return true;
}
