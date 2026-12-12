/* Exercise the same mesh, material, texture loader and output pass as the scene harness. */
#include <stdio.h>

#include "gpu.h"

enum { SAMPLE_X = 188, SAMPLE_Y = 90 };

/* Read a pixel inside the upward-facing ridge under a vertical white sun. */
static int output_sample(game_t *game, render_pass_t *pass, size_t node, texture_t texture);

/* Test both target formats. A device without float support runs the fallback twice. */
static bool output_check(game_t *game, size_t node, texture_t grey, texture_t data, bool force);

gpu_status_t gpu_check_output(game_t *game)
{
    if (game == NULL)
        return GPU_ERR_ARG;
    size_t node;
    if (scene_resolve_ref(&game->scene, &node, game->ground) != SCENE_OK)
        return GPU_ERR_SCENE;
    char path[PATH_BYTES];
    if (gpu_asset_path(path, sizeof(path), "assets/grey.ppm") != GPU_OK)
        return GPU_ERR_ASSET;
    texture_t grey = texture_empty(), data = texture_empty();
    if (texture_load_2d(&grey, path, TEXTURE_SRGB) != TEXTURE_OK ||
        texture_load_2d(&data, path, TEXTURE_LINEAR) != TEXTURE_OK) {
        texture_deinit(&grey);
        return GPU_ERR_ASSET;
    }
    scene_node_t saved = game->scene.nodes[node];
    bool automatic = output_check(game, node, grey, data, false);
    bool fallback = output_check(game, node, grey, data, true);
    game->scene.nodes[node] = saved;
    texture_deinit(&data);
    texture_deinit(&grey);
    return automatic && fallback && render_device_ok() ? GPU_OK : GPU_ERR_PICTURE;
}

static int output_sample(game_t *game, render_pass_t *pass, size_t node, texture_t texture)
{
    scene_material_t white = {.tint = {1, 1, 1}};
    if (scene_set_drawable(&game->scene, node, game->ridge, texture) != SCENE_OK ||
        scene_set_material(&game->scene, node, white) != SCENE_OK ||
        render_draw(&game->renderer, pass) != RENDER_OK ||
        render_read_rgba(game->candidate.pixels[0], GPU_WIDTH, GPU_HEIGHT) != RENDER_OK ||
        !render_device_ok())
        return -1;
    const uint8_t *rgb = game->candidate.pixels[SAMPLE_Y * GPU_WIDTH + SAMPLE_X];
    for (size_t channel = 1; channel < GPU_RGB; channel++) {
        int difference = rgb[0] - rgb[channel];
        if (difference < -1 || difference > 1)
            return -1;
    }
    return rgb[0];
}

static bool output_check(game_t *game, size_t node, texture_t grey, texture_t data, bool force)
{
    render_pass_t pass = {
        .scene = &game->scene, .camera = &game->camera,
        .width_px = GPU_WIDTH, .height_px = GPU_HEIGHT, .force_rgba8 = force,
        .env = {.sun_color = {1, 1, 1}, .sun_intensity = 1, .light_dir = {0, -1, 0},
                .tone = RENDER_TONE_NONE, .exposure = 1}
    };
    int mid = output_sample(game, &pass, node, grey);
    int linear = output_sample(game, &pass, node, data);
    pass.env.exposure = 2;
    int brighter = output_sample(game, &pass, node, grey);
    pass.env.exposure = 0;
    int black = output_sample(game, &pass, node, grey);
    pass.env.exposure = 1;
    pass.env.tone = RENDER_TONE_ACES;
    int base = output_sample(game, &pass, node, game->white);
    pass.env.sun_intensity = 4;
    int high = output_sample(game, &pass, node, game->white);
    pass.env.sun_intensity = 0;
    pass.env.ambient = 4;
    int ambient = output_sample(game, &pass, node, game->white);
    pass.env.tone = RENDER_TONE_AGX;
    int agx = output_sample(game, &pass, node, grey);
    bool floating = game->renderer.scene_target.floating;
    bool format = floating == (game->renderer.float_supported && !force);
#ifndef __EMSCRIPTEN__
    format = format && (floating != force);
#endif
    bool passed = format && mid >= 127 && mid <= 129 && linear >= 187 && linear <= 189 &&
                  brighter > mid && brighter < 255 && black == 0 && base >= 230 && base <= 234 &&
                  (floating ? high >= 250 : high == base) && high < 255 && ambient == high &&
                  agx >= 193 && agx <= 199;
    printf("%s output %s, sRGB %d data %d doubled %d black %d ACES %d -> %d ambient %d AgX %d\n",
           passed ? "PASS" : "FAIL", floating ? "RGBA16F" : "RGBA8", mid, linear, brighter,
           black, base, high, ambient, agx);
    return passed;
}
