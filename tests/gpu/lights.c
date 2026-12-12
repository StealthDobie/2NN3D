/* lights.c: known world positions on a white plane, viewed head on. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu.h"
#include "nn3d/color.h"

enum {
    LIGHT_X = GPU_WIDTH / 2,
    LIGHT_Y = GPU_HEIGHT / 2,
    LIGHT_LEVELS = 255,
    LIGHT_MARGIN = 2,
    LIGHT_CENTER = 0,
    LIGHT_MIDDLE = 40,
    LIGHT_EDGE = 65,
    LIGHT_OUTSIDE = 85,
    LIGHT_CONE = 20,
    LIGHT_LANE = GPU_HEIGHT / 2
};
static const camera_cfg_t LIGHT_CAMERA = {
    .lens = {.fov_y_rad = 1.570796327f, .near_m = 0.1f, .far_m = 20},
    .chase = {.min_length_m = 1, .terrain_samples = 1}
};

/* Render diffuse and metallic passes. Restore the original plane between tests. */
static gpu_status_t lights_check_scene(game_t *game, scene_t *scene);

/* The block's front face covers the viewport at z = -2. Its normal is +Z. */
static bool lights_set_plane(game_t *game, scene_t *scene, camera_t *camera, size_t *out_plane);

/* Capture the entire plane with neutral output and no sunlight. */
static bool lights_draw(game_t *game, gpu_frame_t *out, const render_pass_t *pass);

/* Return one channel from the centre scanline, offset to the right. */
static int lights_read(const game_t *game, int offset, int channel);

/* Compare a pixel with a linear-light prediction, allowing for target quantization. */
static bool lights_match(const game_t *game, int offset, int channel, float linear);

/* Check one red point against the range window at nine independent positions. */
static bool lights_check_falloff(const game_t *game);

/* Check the inner cone, smooth edge and exterior of the current red spot. */
static bool lights_check_spot(const game_t *game);

/* Check the sum of both point emitters in the centre pixel. */
static bool lights_check_sum(const game_t *game);

/* Check falloff, expected spot footprint, additive colour and empty-list restoration. */
static bool lights_check_pair(game_t *game, render_pass_t pass);

/* Place a small white receiver on the borrowed scene's centre scanline. */
static bool lights_place_receiver(scene_t *scene, size_t slot, float x);

/* Each receiver needs one different light, so equal counts cannot imply equal selections. */
static bool lights_check_adjacent(game_t *game, scene_t *scene, size_t plane, render_pass_t pass);

/* A scaled parent with a rotated child must not waste the entire light budget. */
static bool lights_check_scaled(game_t *game, scene_t *scene, size_t plane, render_pass_t pass);

/* Project one pixel onto the plane at depth two. */
static double lights_predict_radius(int offset);

/* Predict the smooth inverse-square falloff without CPU light helpers. */
static double lights_predict_gain(double radius);

/* Predict the two emitter channels and the unlit blue component at one offset. */
static bool lights_check_sample(const game_t *game, int offset);

/* Predict both emitter channels and the unlit blue component on a white metal. */
static bool lights_check_response(const game_t *game);

/* Check a white conductor under overlapping red point and green spot emitters. */
static bool lights_check_metal(game_t *game, scene_t *scene, size_t plane, render_pass_t pass);

gpu_status_t gpu_check_lights(game_t *game)
{
    if (game == NULL)
        return GPU_ERR_ARG;
    scene_t *scene = calloc(1, sizeof(*scene));
    if (scene == NULL)
        return GPU_ERR_ALLOC;
    gpu_status_t status = lights_check_scene(game, scene);
    free(scene);
    printf("%s local lights and empty view\n", status == GPU_OK ? "PASS" : "FAIL");
    return status;
}

static gpu_status_t lights_check_scene(game_t *game, scene_t *scene)
{
    assert(game != NULL && scene != NULL);
    camera_t camera = {0};
    render_pass_t pass = {
        .scene = scene, .camera = &camera, .width_px = GPU_WIDTH, .height_px = GPU_HEIGHT,
        .env = {.tone = RENDER_TONE_NONE, .exposure = 1}
    };
    size_t plane = 0;
    if (!lights_set_plane(game, scene, &camera, &plane))
        return GPU_ERR_SCENE;
    if (!lights_check_pair(game, pass))
        return GPU_ERR_PICTURE;
    if (!lights_check_scaled(game, scene, plane, pass))
        return GPU_ERR_PICTURE;
    if (!lights_set_plane(game, scene, &camera, &plane))
        return GPU_ERR_SCENE;
    if (!lights_check_metal(game, scene, plane, pass))
        return GPU_ERR_PICTURE;
    pass.force_rgba8 = true;
    if (!lights_check_metal(game, scene, plane, pass))
        return GPU_ERR_PICTURE;
    return lights_check_adjacent(game, scene, plane, pass) ? GPU_OK : GPU_ERR_PICTURE;
}

static bool lights_set_plane(game_t *game, scene_t *scene, camera_t *camera, size_t *out_plane)
{
    assert(game != NULL && scene != NULL && camera != NULL && out_plane != NULL);
    size_t eye = 0;
    size_t plane = 0;
    scene_material_t white = {.tint = {1, 1, 1}};
    if (scene_init(scene) != SCENE_OK)
        return false;
    if (camera_init(camera, LIGHT_CAMERA) != CAMERA_OK)
        return false;
    if (scene_add(scene, &eye, NN_NONE) != SCENE_OK)
        return false;
    if (scene_capture_ref(scene, &camera->node, eye) != SCENE_OK)
        return false;
    if (scene_add(scene, &plane, NN_NONE) != SCENE_OK)
        return false;
    if (scene_set_drawable(scene, plane, game->block_mesh, game->white) != SCENE_OK)
        return false;
    if (scene_set_material(scene, plane, white) != SCENE_OK)
        return false;
    if (scene_set_position(scene, plane, vec_make(0, -3, -2.5f)) != SCENE_OK)
        return false;
    if (scene_set_scale(scene, plane, vec_make(8, 3, 1)) != SCENE_OK)
        return false;
    scene_update(scene);
    *out_plane = plane;
    return true;
}

static bool lights_draw(game_t *game, gpu_frame_t *out, const render_pass_t *pass)
{
    assert(game != NULL && out != NULL && pass != NULL);
    if (render_draw(&game->renderer, pass) != RENDER_OK)
        return false;
    if (render_read_rgba(out->pixels[0], GPU_WIDTH, GPU_HEIGHT) != RENDER_OK)
        return false;
    return render_device_is_ok();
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
    int actual = lights_read(game, offset, channel);
    if (fabsf(expected - (float)actual) <= (float)LIGHT_MARGIN)
        return true;
    printf("Offset %d channel %d expected %.2f, got %d\n", offset, channel, expected, actual);
    return false;
}

static bool lights_check_falloff(const game_t *game)
{
    int peak = lights_read(game, LIGHT_CENTER, 0);
    int middle = lights_read(game, LIGHT_MIDDLE, 0);
    int edge = lights_read(game, LIGHT_EDGE, 0);
    int outside = lights_read(game, LIGHT_OUTSIDE, 0);
    printf("Point red samples %d %d %d %d\n", peak, middle, edge, outside);
    if (!(peak > middle && middle > edge && edge > 0 && outside == 0))
        return false;
    static const int offsets[] = {0, 16, 30, 40, 56, 65, 73, 78, 85};
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
        double r = lights_predict_radius(offsets[i]);
        double red = 0.5 * lights_predict_gain(r) / hypot(1, r);
        if (!lights_match(game, offsets[i], 0, (float)red))
            return false;
    }
    return true;
}

static bool lights_check_spot(const game_t *game)
{
    /* At 45 pixels per metre the cone radii are 22.5 and 45 pixels. Predict
     * smoothstep in double precision, independently of the CPU helpers. */
    static const int samples[] = {0, 21, 29, 37, 46, 60};
    double inner = 1 / hypot(1, 0.5);
    double outer = 1 / hypot(1, 1);
    for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
        double radius = lights_predict_radius(samples[i]);
        double cosine = 1 / hypot(1, radius);
        double u = fmin(1, fmax(0, (cosine - outer) / (inner - outer)));
        double red = 0.5 * lights_predict_gain(radius) * cosine * u * u * (3 - 2 * u);
        if (!lights_match(game, samples[i], 0, (float)red))
            return false;
    }
    return true;
}

static bool lights_check_sum(const game_t *game)
{
    assert(game != NULL);
    double radius = lights_predict_radius(0);
    float gain = (float)(lights_predict_gain(radius) / hypot(1, radius));
    return lights_match(game, 0, 0, gain * 0.5f) && lights_match(game, 0, 1, gain * 0.25f) &&
           lights_match(game, 0, 2, gain * 0.375f);
}

static bool lights_check_pair(game_t *game, render_pass_t pass)
{
    assert(game && !pass.lights && !pass.light_count);
    light_t pair[] = {
        {.position = {0, 0, -1}, .color = {1, 0, 0.5f}, .intensity = 0.5f, .range_m = 2},
        {.position = {0, 0, -1}, .color = {0, 1, 0.5f}, .intensity = 0.25f, .range_m = 2}
    };
    if (!lights_draw(game, &game->baseline, &pass))
        return false;
    pass.light_count = 1;
    if (render_draw(&game->renderer, &pass) != RENDER_ERR_ARG)
        return false;
    pass.lights = pair;
    if (!lights_draw(game, &game->candidate, &pass))
        return false;
    if (!lights_check_falloff(game))
        return false;
    pass.light_count = 2;
    if (!lights_draw(game, &game->candidate, &pass))
        return false;
    if (!lights_check_sum(game))
        return false;
    pass.light_count = 1;
    pair[0].type = LIGHT_SPOT;
    pair[0].direction = vec_make(0, 0, -2);
    pair[0].inner_rad = atanf(0.5f);
    pair[0].outer_rad = atanf(1);
    if (!lights_draw(game, &game->candidate, &pass))
        return false;
    if (!lights_check_spot(game))
        return false;
    pass.light_count = 0;
    /* A retained list must be ignored with zero count, even when the entry is invalid. */
    pair[0].range_m = 0;
    if (!lights_draw(game, &game->candidate, &pass))
        return false;
    return memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) == 0;
}

static bool lights_place_receiver(scene_t *scene, size_t slot, float x)
{
    assert(scene && slot < scene->count);
    scene_material_t white = {.tint = {1, 1, 1}};
    if (scene_set_material(scene, slot, white) != SCENE_OK)
        return false;
    if (scene_set_position(scene, slot, vec_make(x, -0.25f, -2.25f)) != SCENE_OK)
        return false;
    return scene_set_scale(scene, slot, vec_make(0.5f, 0.25f, 0.5f)) == SCENE_OK;
}

static bool lights_check_adjacent(game_t *game, scene_t *scene, size_t plane, render_pass_t pass)
{
    assert(game && scene && plane < scene->count);
    static const light_t lamps[] = {
        {.position = {-2, 0, -1.5f}, .color = {1, 0, 0}, .intensity = 0.25f, .range_m = 1},
        {.position = {2, 0, -1.5f}, .color = {0, 1, 0}, .intensity = 0.25f, .range_m = 1}
    };
    size_t other = NN_NONE;
    if (scene_add(scene, &other, NN_NONE) != SCENE_OK)
        return false;
    if (scene_set_drawable(scene, other, game->block_mesh, game->white) != SCENE_OK)
        return false;
    if (!lights_place_receiver(scene, plane, lamps[0].position.x))
        return false;
    if (!lights_place_receiver(scene, other, lamps[1].position.x))
        return false;
    scene_update(scene);
    pass.lights = lamps;
    pass.light_count = sizeof(lamps) / sizeof(lamps[0]);
    if (!lights_draw(game, &game->candidate, &pass))
        return false;
    return lights_read(game, -LIGHT_LANE, 0) > 0 && lights_read(game, -LIGHT_LANE, 1) == 0 &&
           lights_read(game, LIGHT_LANE, 0) == 0 && lights_read(game, LIGHT_LANE, 1) > 0;
}

static bool lights_check_scaled(game_t *game, scene_t *scene, size_t plane, render_pass_t pass)
{
    assert(game && scene && plane < scene->count);
    mat4_t parent = mat_identity();
    if (scene_world(scene, &parent, plane) != SCENE_OK)
        return false;
    if (scene_set_local(scene, plane, mat_mul(parent, mat_rotate_z(0.4f))) != SCENE_OK)
        return false;
    scene_update(scene);
    /* The scaled sphere reaches eight local radii. Nearer emitters stop at 8.3. */
    vec3_t center = mat_translation(parent);
    float radius = game->block_mesh.radius_m;
    light_t list[LIGHTS_PER_DRAW + 1];
    for (size_t i = 0; i < LIGHTS_PER_DRAW; i++) {
        list[i] = (light_t){
            .position = {center.x, center.y, center.z + 8.4f * radius},
            .color = {0, 1, 0}, .intensity = 1, .range_m = 0.1f * radius
        };
    }
    list[LIGHTS_PER_DRAW] = (light_t){
        .position = {center.x, center.y, center.z + 10 * radius},
        .color = {1, 0, 0}, .intensity = 200, .range_m = 20 * radius
    };
    pass.lights = &list[LIGHTS_PER_DRAW];
    pass.light_count = 1;
    if (!lights_draw(game, &game->baseline, &pass))
        return false;
    pass.lights = list;
    pass.light_count = LIGHTS_PER_DRAW + 1;
    if (!lights_draw(game, &game->candidate, &pass))
        return false;
    int before = game->baseline.pixels[LIGHT_Y * GPU_WIDTH + LIGHT_X][0];
    printf("Scaled light, centre red %d with distant light alone, %d with full list\n",
           before, lights_read(game, 0, 0));
    return before > 0 && memcmp(&game->baseline, &game->candidate, sizeof(game->baseline)) == 0;
}

static double lights_predict_radius(int offset)
{
    /* At depth 2 with this lens the image spans four metres vertically. */
    return hypot((double)offset + 0.5, 0.5) * 4 / (double)GPU_HEIGHT;
}

static double lights_predict_gain(double radius)
{
    /* One metre perpendicular distance, two metres range. */
    double squared = 1 + radius * radius;
    double window = fmax(0, 1 - squared * squared / 16);
    return window * window / squared;
}

static bool lights_check_metal(game_t *game, scene_t *scene, size_t plane, render_pass_t pass)
{
    assert(game && scene && plane < scene->count);
    scene_material_t m = scene_material_default();
    m.metallic = 1;
    m.roughness = 0.5f;
    m.emissive = vec_make(0, 0, 1);
    m.emissive_strength = 0.04f;
    pass.env.sky_ambient = vec_make(0, 0, 0.05f);
    light_t pair[] = {
        {.position = {0, 0, -1}, .color = {1, 0, 0}, .intensity = 0.125f, .range_m = 2},
        {.position = {0, 0, -1}, .color = {0, 1, 0}, .intensity = 0.125f, .range_m = 2,
         .type = LIGHT_SPOT, .direction = {0, 0, -1}, .inner_rad = atanf(0.25f),
         .outer_rad = atanf(0.75f)}
    };
    pass.lights = pair;
    pass.light_count = 2;
    if (scene_set_material(scene, plane, m) != SCENE_OK)
        return false;
    if (!lights_draw(game, &game->candidate, &pass))
        return false;
    printf("Metal point and spot RGB %d %d %d, edge %d %d\n", lights_read(game, 0, 0),
           lights_read(game, 0, 1), lights_read(game, 0, 2), lights_read(game, LIGHT_CONE, 0),
           lights_read(game, LIGHT_CONE, 1));
    return lights_check_response(game);
}

static bool lights_check_sample(const game_t *game, int offset)
{
    double radius = lights_predict_radius(offset);
    /* White metal has Fresnel 1 and no diffuse. Use the half angle directly
     * and the correlated Smith term in tan(theta) form. alpha^2 = 0.5^4. */
    double half_angle = 0.5 * (atan(radius) + atan(radius / 2));
    double d = 1 - (15.0 / 16) * pow(cos(half_angle), 2);
    double smith = 2 / (hypot(1, radius / 4) + hypot(1, radius / 8));
    double response = smith * hypot(1, radius / 2) / (64 * d * d);
    double point = 0.125 * lights_predict_gain(radius) * response;
    double ramp = (1 / hypot(1, radius) - 0.8) / (4 / sqrt(17.0) - 0.8);
    double u = fmin(1, fmax(0, ramp));
    double spot = point * u * u * (3 - 2 * u);
    return lights_match(game, offset, 0, (float)point) &&
           lights_match(game, offset, 1, (float)spot) && lights_match(game, offset, 2, 0.09f);
}

static bool lights_check_response(const game_t *game)
{
    /* Keep the faint samples clear of RGBA8 rounding boundaries. */
    static const int samples[] = {0, 8, 12, 16, 20, 31, 37, 45, 65, 85};
    for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
        if (!lights_check_sample(game, samples[i]))
            return false;
    }
    return true;
}
