/* lights.c: known world positions on a white plane, viewed head on. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu.h"
#include "nn3d/color.h"

enum { LIGHT_X = GPU_WIDTH / 2, LIGHT_Y = GPU_HEIGHT / 2, LIGHT_LEVELS = 255 };
static const camera_cfg_t LIGHT_CAMERA = {
    .lens = {.fov_y_rad = 1.570796327f, .near_m = 0.1f, .far_m = 20},
    .chase = {.min_length_m = 1, .terrain_samples = 1}
};

/* The block's front face covers the viewport at z = -2. Its normal is +Z. */
static bool lights_plane(game_t *game, scene_t *scene, camera_t *camera);

/* Capture the entire plane with neutral output and no sunlight. */
static bool lights_draw(game_t *game, gpu_frame_t *out, const render_pass_t *pass);

/* Return one channel from the centre scanline, offset to the right. */
static int lights_read(const game_t *game, int offset, int channel);

/* Compare a pixel with a linear-light prediction, allowing for target quantization. */
static bool lights_match(const game_t *game, int offset, int channel, float linear);

/* Check falloff, expected spot footprint, additive colour and empty-list restoration. */
static bool lights_check(game_t *game, render_pass_t *pass);

gpu_status_t gpu_check_lights(game_t *game)
{
    if (game == NULL)
        return GPU_ERR_ARG;
    scene_t *scene = calloc(1, sizeof(*scene));
    if (scene == NULL)
        return GPU_ERR_ALLOC;
    camera_t camera;
    render_pass_t pass = {
        .scene = scene, .camera = &camera, .width_px = GPU_WIDTH, .height_px = GPU_HEIGHT,
        .env = {.tone = RENDER_TONE_NONE, .exposure = 1}
    };
    bool passed = lights_plane(game, scene, &camera) && lights_check(game, &pass);
    free(scene);
    printf("%s local lights and empty view\n", passed ? "PASS" : "FAIL");
    return passed ? GPU_OK : GPU_ERR_PICTURE;
}

static bool lights_plane(game_t *game, scene_t *scene, camera_t *camera)
{
    size_t eye, plane;
    scene_material_t white = {.tint = {1, 1, 1}};
    if (scene_init(scene) != SCENE_OK || camera_init(camera, LIGHT_CAMERA) != CAMERA_OK ||
        scene_add(scene, &eye, NN_NONE) != SCENE_OK ||
        scene_capture_ref(scene, &camera->node, eye) != SCENE_OK ||
        scene_add(scene, &plane, NN_NONE) != SCENE_OK ||
        scene_set_drawable(scene, plane, game->block, game->white) != SCENE_OK ||
        scene_set_material(scene, plane, white) != SCENE_OK ||
        scene_set_position(scene, plane, vec_make(0, -3, -2.5f)) != SCENE_OK ||
        scene_set_scale(scene, plane, vec_make(8, 3, 1)) != SCENE_OK)
        return false;
    scene_update(scene);
    return true;
}

static bool lights_draw(game_t *game, gpu_frame_t *out, const render_pass_t *pass)
{
    return render_draw(&game->renderer, pass) == RENDER_OK &&
           render_read_rgba(out->pixels[0], GPU_WIDTH, GPU_HEIGHT) == RENDER_OK &&
           render_device_ok();
}

static int lights_read(const game_t *game, int offset, int channel)
{
    return game->candidate.pixels[LIGHT_Y * GPU_WIDTH + LIGHT_X + offset][channel];
}

static bool lights_match(const game_t *game, int offset, int channel, float linear)
{
    if (!game->renderer.scene_target.floating)
        linear = roundf(linear * (float)LIGHT_LEVELS) / (float)LIGHT_LEVELS;
    float expected = color_linear_to_srgb(linear) * (float)LIGHT_LEVELS;
    return fabsf(expected - (float)lights_read(game, offset, channel)) <= 2;
}

static bool lights_check(game_t *game, render_pass_t *pass)
{
    light_t pair[] = {
        {.position = {0, 0, -1}, .color = {1, 0, 0.5f}, .intensity = 0.5f, .range_m = 2},
        {.position = {0, 0, -1}, .color = {0, 1, 0.5f}, .intensity = 0.25f, .range_m = 2}
    };
    if (!lights_draw(game, &game->baseline, pass))
        return false;
    pass->light_count = 1;
    if (render_draw(&game->renderer, pass) != RENDER_ERR_ARG)
        return false;
    pass->lights = pair;
    if (!lights_draw(game, &game->candidate, pass))
        return false;
    int peak = lights_read(game, 0, 0);
    int middle = lights_read(game, 40, 0);
    int edge = lights_read(game, 65, 0);
    int outside = lights_read(game, 85, 0);
    printf("Point red samples %d %d %d %d\n", peak, middle, edge, outside);
    if (!(peak > middle && middle > edge && edge > 0 && outside == 0))
        return false;
    pass->light_count = 2;
    if (!lights_draw(game, &game->candidate, pass))
        return false;
    float gain = light_attenuation(1, pair[0].range_m);
    if (!lights_match(game, 0, 0, gain * 0.5f) || !lights_match(game, 0, 1, gain * 0.25f) ||
        !lights_match(game, 0, 2, gain * 0.375f))
        return false;
    pass->light_count = 1;
    pair[0].type = LIGHT_SPOT;
    pair[0].direction = vec_make(0, 0, -2);
    pair[0].inner_rad = atanf(0.5f);
    pair[0].outer_rad = atanf(1);
    if (!lights_draw(game, &game->candidate, pass))
        return false;
    /* At 45 pixels per metre the cone radii are 22.5 and 45 pixels. */
    static const int samples[] = {0, 21, 29, 37, 46, 60};
    for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
        float x = ((float)samples[i] + 0.5f) / 45;
        float y = 0.5f / 45;
        float d = sqrtf(1 + x * x + y * y);
        float diffuse = light_attenuation(d, pair[0].range_m) / d;
        float red = pair[0].intensity * diffuse * light_cone(&pair[0], 1 / d);
        if (!lights_match(game, samples[i], 0, red))
            return false;
    }
    pass->light_count = 0;
    return lights_draw(game, &game->candidate, pass) &&
           memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) == 0;
}
