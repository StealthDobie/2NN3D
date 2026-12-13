#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/game.h"
#include "nn3d/host.h"
#include "nn3d/render.h"
#include "nn3d/window.h"

#include "course.h"

enum {
    FLIGHT_WIDTH_PX = 960,
    FLIGHT_HEIGHT_PX = 540,
    FLIGHT_TITLE_BYTES = 80,
    FLIGHT_TEST_FRAMES = 24,
    FLIGHT_TEST_HZ = 60,
    FLIGHT_RGBA = 4,
    FLIGHT_RED = 0,
    FLIGHT_GREEN = 1,
    FLIGHT_BLUE = 2,
    FLIGHT_HULL_BLUE_MIN = 100,
    FLIGHT_HULL_COLOR_DELTA = 30,
    FLIGHT_PAD_TURN = 0,
    FLIGHT_PAD_TILT,
    FLIGHT_PAD_THRUST,
    FLIGHT_PAD_BRAKE
};

static const double FLIGHT_NS_TO_S = 1e-9;
static const float FLIGHT_TEST_MIN_SPEED_MPS = 10;
static const float FLIGHT_TEST_MIN_TRAVEL_M = 2;
static const float FLIGHT_TRIGGER_PRESS = 0.5f;

static const input_axis_bind_t FLIGHT_AXES[] = {
    {.action = FLIGHT_PAD_TURN, .source = INPUT_SOURCE_PAD_LEFT_X},
    {.action = FLIGHT_PAD_TILT, .source = INPUT_SOURCE_PAD_LEFT_Y},
    {.action = FLIGHT_PAD_THRUST, .source = INPUT_SOURCE_PAD_RIGHT_Y},
    {.action = FLIGHT_PAD_BRAKE, .source = INPUT_SOURCE_PAD_LEFT_TRIGGER}
};

static const render_env_t FLIGHT_LIGHT = {
    .clear_color = {0.009f, 0.016f, 0.034f},
    .light_dir = {0.3f, -0.9f, -0.3f},
    .sun_color = {0.78f, 0.89f, 1},
    .sun_intensity = 1.6f,
    .ambient = 0.45f,
    .sky_intensity = 1,
    .exposure = 1,
    .sky_ambient = {0.12f, 0.19f, 0.29f}
};

struct game {
    renderer_t renderer;
    scene_t scene;
    camera_t camera;
    window_t *window;
    size_t camera_node;
    input_t input;
    spaceship_pilot_t pilot;
    spaceship_course_t course;
    uint64_t last_ns;
    size_t frames;
    size_t title_gate;
    int32_t title_speed;
    bool title_ready;
    bool self_test;
    bool renderer_ready;
};

/* Set up the scene, the chase eye and the input map. */
static bool flight_setup(game_t *game);

/* Read the input map and step the shared pilot, or drive fixed smoke input. */
static void flight_step(game_t *game, float elapsed);

/* Expose current speed and course progress in the native and browser title. */
static void flight_update_title(game_t *game);

/* Drive scene transforms from the current pilot and render the playable view. */
static bool flight_draw(game_t *game, int32_t width_px, int32_t height_px);

/* Verify a drawn hull pixel, not just submitted geometry, after scripted thrust. */
static bool flight_check(game_t *game, int32_t width_px, int32_t height_px);

/* Identify the blue-cyan hull independently of resolution and antialiasing. */
static bool flight_matches_hull(const uint8_t *pixels, size_t bytes);

game_status_t game_create(game_t **out_game, int argc, char **argv)
{
    assert(out_game);
    *out_game = NULL;
    bool self_test = argc == 2 && strcmp(argv[1], "--self-test") == 0;
    if (argc > 1 && !self_test) {
        fputs("Run spaceship with optional --self-test.\n", stderr);
        return GAME_ERR;
    }
    game_t *game = calloc(1, sizeof(*game));
    if (!game)
        return GAME_ERR;
    *out_game = game;
    game->self_test = self_test;
    window_cfg_t window = {"2NN3D Spaceship", FLIGHT_WIDTH_PX, FLIGHT_HEIGHT_PX, false};
    if (window_create(&game->window, window) != WINDOW_OK) {
        fprintf(stderr, "Spaceship window failed. %s\n", window_last_error());
        return GAME_ERR;
    }
    if (render_init(&game->renderer) != RENDER_OK) {
        fputs("Spaceship renderer failed to initialize.\n", stderr);
        return GAME_ERR;
    }
    game->renderer_ready = true;
    if (!flight_setup(game)) {
        fputs("Spaceship course failed to initialize.\n", stderr);
        return GAME_ERR;
    }
    game->last_ns = host_ticks_ns();
    return GAME_OK;
}

input_t *game_input(game_t *game)
{
    return game ? &game->input : NULL;
}

game_status_t game_frame(game_t *game)
{
    assert(game);
    if (game->input.quit || game->input.pressed[INPUT_KEY_ESCAPE])
        return game->self_test ? GAME_ERR : GAME_DONE;
    int32_t width_px = 0;
    int32_t height_px = 0;
    window_drawable_size(game->window, &width_px, &height_px);
    uint64_t now = host_ticks_ns();
    float elapsed = (float)((double)(now - game->last_ns) * FLIGHT_NS_TO_S);
    game->last_ns = now;
    if (width_px <= 0 || height_px <= 0)
        return GAME_OK;
    flight_step(game, elapsed);
    flight_update_title(game);
    if (!flight_draw(game, width_px, height_px)) {
        fputs("Spaceship frame failed to render.\n", stderr);
        return GAME_ERR;
    }
    bool done = game->self_test && ++game->frames == FLIGHT_TEST_FRAMES;
    if (done && !flight_check(game, width_px, height_px))
        return GAME_ERR;
    window_swap(game->window);
    return done ? GAME_DONE : GAME_OK;
}

void game_destroy(game_t *game)
{
    if (!game)
        return;
    if (game->renderer_ready) {
        spaceship_course_deinit(&game->course);
        render_deinit(&game->renderer);
    }
    window_destroy(game->window);
    free(game);
}

static bool flight_setup(game_t *game)
{
    static const camera_cfg_t camera = {
        .lens = {0.91f, 0.18f, 6500},
        .chase = {.min_length_m = 0.2f, .terrain_samples = 1}
    };
    static const input_map_t map = {
        .axes = FLIGHT_AXES, .axis_count = sizeof(FLIGHT_AXES) / sizeof(FLIGHT_AXES[0]),
        .left_stick = {.inner = 0.12f}, .right_stick = {.inner = 0.12f}
    };
    assert(game);
    spaceship_pilot_reset(&game->pilot);
    return input_init(&game->input, map) == INPUT_OK &&
           scene_init(&game->scene) == SCENE_OK &&
           scene_add(&game->scene, &game->camera_node, NN_NONE) == SCENE_OK &&
           camera_init(&game->camera, camera) == CAMERA_OK &&
           scene_capture_ref(&game->scene, &game->camera.node, game->camera_node) == SCENE_OK &&
           spaceship_course_init(&game->course, &game->scene);
}

static void flight_step(game_t *game, float elapsed)
{
    assert(game);
    input_t scripted = {0};
    const input_t *input = &game->input;
    if (game->self_test) {
        scripted.held[INPUT_KEY_W] = true;
        elapsed = 1.0f / (float)FLIGHT_TEST_HZ;
        input = &scripted;
    }
    spaceship_axes_t axes = {
        .turn = input_axis(input, FLIGHT_PAD_TURN),
        .tilt = -input_axis(input, FLIGHT_PAD_TILT),
        .thrust = -input_axis(input, FLIGHT_PAD_THRUST),
        .brake = input_axis(input, FLIGHT_PAD_BRAKE) > FLIGHT_TRIGGER_PRESS
    };
    spaceship_pilot_step(&game->pilot, input, SPACESHIP_GATES, elapsed, axes);
}

static void flight_update_title(game_t *game)
{
    assert(game);
    int32_t speed = (int32_t)game->pilot.speed_mps;
    size_t gate = game->pilot.gate;
    if (game->title_ready && speed == game->title_speed && gate == game->title_gate)
        return;
    char title[FLIGHT_TITLE_BYTES];
    int bytes = snprintf(title, sizeof(title), "2NN3D Spaceship  %" PRId32 " m/s  Gates %zu/%d",
                         speed, gate, SPACESHIP_GATE_COUNT);
    if (bytes < 0 || (size_t)bytes >= sizeof(title))
        return;
    window_set_title(game->window, title);
    game->title_speed = speed;
    game->title_gate = gate;
    game->title_ready = true;
}

static bool flight_draw(game_t *game, int32_t width_px, int32_t height_px)
{
    assert(game);
    scene_t *scene = &game->scene;
    const spaceship_pilot_t *pilot = &game->pilot;
    vec3_t attitude = vec_make(pilot->pitch_rad, -pilot->yaw_rad, pilot->roll_rad);
    vec3_t look = camera_euler_from_forward(vec_sub(pilot->target, pilot->eye));
    if (scene_set_position_immediate(scene, game->course.ship, pilot->position) != SCENE_OK ||
        scene_set_euler_immediate(scene, game->course.ship, attitude) != SCENE_OK ||
        scene_set_position_immediate(scene, game->camera_node, pilot->eye) != SCENE_OK ||
        scene_set_euler_immediate(scene, game->camera_node, look) != SCENE_OK)
        return false;
    scene_update(scene);
    render_pass_t pass = {
        .scene = scene, .camera = &game->camera, .env = FLIGHT_LIGHT,
        .width_px = width_px, .height_px = height_px
    };
    return render_draw(&game->renderer, &pass) == RENDER_OK;
}

static bool flight_check(game_t *game, int32_t width_px, int32_t height_px)
{
    assert(game && width_px > 0 && height_px > 0);
    if ((size_t)width_px > SIZE_MAX / FLIGHT_RGBA / (size_t)height_px)
        return false;
    size_t bytes = (size_t)width_px * (size_t)height_px * FLIGHT_RGBA;
    uint8_t *pixels = malloc(bytes);
    bool drawn = pixels && render_read_rgba(pixels, width_px, height_px) == RENDER_OK &&
                 flight_matches_hull(pixels, bytes);
    free(pixels);
    bool device_ok = render_device_is_ok();
    uint64_t draws = game->renderer.stats.draw_calls;
    if (!drawn || !device_ok || draws == 0 ||
        game->pilot.speed_mps <= FLIGHT_TEST_MIN_SPEED_MPS ||
        game->pilot.position.z >= -FLIGHT_TEST_MIN_TRAVEL_M) {
        fprintf(stderr, "Spaceship self-test failed. "
                "Hull %d, GL %d, draws %" PRIu64 ", speed %.2f, z %.2f.\n",
                (int)drawn, (int)device_ok, draws, (double)game->pilot.speed_mps,
                (double)game->pilot.position.z);
        return false;
    }
    puts("Spaceship self-test passed.");
    return true;
}

static bool flight_matches_hull(const uint8_t *pixels, size_t bytes)
{
    assert(pixels);
    for (size_t i = 0; i < bytes; i += FLIGHT_RGBA) {
        if (pixels[i + FLIGHT_BLUE] > FLIGHT_HULL_BLUE_MIN &&
            pixels[i + FLIGHT_GREEN] > pixels[i + FLIGHT_RED] + FLIGHT_HULL_COLOR_DELTA &&
            pixels[i + FLIGHT_BLUE] > pixels[i + FLIGHT_RED] + FLIGHT_HULL_COLOR_DELTA)
            return true;
    }
    return false;
}
