/* app.c: owns the windowed loop, the fixed timestep, and the frame self-test. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"

enum {
    APP_WINDOW_W = 1280,
    APP_WINDOW_H = 720,
    APP_SIM_HZ = 60,
    APP_MAX_STEPS = 5,
    APP_FORWARD_STEPS = 90,
    APP_STRAFE_STEPS = 90,
    APP_PUSH_STEPS = 120,
    APP_TITLE_BYTES = 128,
    APP_TOP_BLUE = 100,
    APP_VIEW_SLICE = 8,
    APP_RGBA = 4
};

static const float APP_STEP_S = 1.0f / (float)APP_SIM_HZ;
static const float APP_FRAME_MAX_S = 0.25f;
static const float APP_MOVE_M = 1.0f;
static const float APP_PUSH_M = 0.2f;
static const float APP_BEHIND_M = 2.0f;
static const char *APP_FRAME_PATH = "/tmp/nn3d-frame.ppm";

/* Copies text into the app error buffer. */
static void app_note(app_t *app, const char *text);

/* Opens the GL window. */
static app_status_t app_open_window(app_t *app);

/* Builds the scene, renderer, and demo. */
static app_status_t app_boot(app_t *app);

/* Runs one presented frame. Returns the new counter sample. */
static uint64_t app_frame(app_t *app, uint64_t prev);

/* Clamps dt and runs the fixed steps for this frame. */
static void app_simulate(app_t *app, float dt_s);

/* Runs as many 60 Hz steps as the accumulator allows. */
static void app_steps(app_t *app);

/* Draws the current scene. */
static app_status_t app_draw(app_t *app, bool colliders);

/* Sets the title from chase and collider state. */
static void app_title(app_t *app);

/* Enables scripted axes and clears them. */
static void app_script_clear(app_t *app);

/* Runs steps with one axis held. */
static app_status_t app_script_steps(app_t *app, input_action_t action, float value, size_t steps);

/* Copies a node world position. */
static bool app_position(const app_t *app, vec3_t *out, size_t node);

/* True when the player moved along -Z more than along X. */
static bool app_moved_forward(const app_t *app, vec3_t start);

/* True when the player moved along +X. */
static bool app_moved_strafe(const app_t *app, vec3_t start);

/* True when the chase camera sits behind the player. */
static bool app_camera_behind(const app_t *app);

/* True when the push crate moved toward -Z. */
static bool app_crate_pushed(const app_t *app);

/* Writes a top-down PPM from bottom-left pixels. */
static app_status_t app_write_ppm(const uint8_t *pixels, int32_t width_px, int32_t height_px);

/* Writes one PPM row. */
static app_status_t app_write_row(FILE *file, const uint8_t *pixels, int32_t width_px, int32_t y);

/* Points at one RGBA pixel. Origin is bottom-left. */
static const uint8_t *app_pixel(const uint8_t *pixels, int32_t width_px, int32_t x, int32_t y);

/* True when the top center pixel is sky blue. */
static bool app_sky_pixel(const uint8_t *pixels, int32_t width_px, int32_t height_px);

/* True when the bottom center pixel is not sky. */
static bool app_ground_pixel(const uint8_t *pixels, int32_t width_px, int32_t height_px);

/* Draws a frame and checks the picture. */
static app_status_t app_check_frame(app_t *app);

static void app_note(app_t *app, const char *text)
{
    snprintf(app->error, (size_t)APP_ERROR_BYTES, "%s", text);
}

static app_status_t app_open_window(app_t *app)
{
    window_cfg_t cfg;
    window_status_t status = WINDOW_OK;

    cfg.title = "nn3d";
    cfg.width_px = APP_WINDOW_W;
    cfg.height_px = APP_WINDOW_H;
    cfg.grab_mouse = !app->self_test;
    status = window_create(&app->window, cfg);
    if (status != WINDOW_OK) {
        app_note(app, window_last_error());
        return APP_ERR_WINDOW;
    }
    return APP_OK;
}

static app_status_t app_boot(app_t *app)
{
    demo_host_t host;
    demo_status_t demo_status = DEMO_OK;

    if (scene_init(&app->scene) != SCENE_OK)
        return APP_ERR_BOOT;
    if (physics_init(&app->physics, &app->scene) != PHYSICS_OK)
        return APP_ERR_BOOT;
    if (camera_init(&app->camera) != CAMERA_OK)
        return APP_ERR_BOOT;
    if (control_init(&app->control, &app->scene, &app->physics, &app->input) != CONTROL_OK)
        return APP_ERR_BOOT;
    if (render_init(&app->renderer) != RENDER_OK) {
        app_note(app, "renderer failed");
        return APP_ERR_BOOT;
    }
    app->renderer_ready = true;
    host.scene = &app->scene;
    host.physics = &app->physics;
    host.camera = &app->camera;
    host.control = &app->control;
    host.input = &app->input;
    demo_status = demo_init(&app->demo, host);
    if (demo_status != DEMO_OK) {
        snprintf(app->error, (size_t)APP_ERROR_BYTES, "demo status %d", (int)demo_status);
        return APP_ERR_BOOT;
    }
    return APP_OK;
}

static void app_steps(app_t *app)
{
    size_t steps = 0;

    while (app->accumulator_s >= APP_STEP_S && steps < (size_t)APP_MAX_STEPS) {
        if (demo_substep(&app->demo, APP_STEP_S) != DEMO_OK) {
            app->quit = true;
            break;
        }
        app->accumulator_s -= APP_STEP_S;
        steps += 1;
    }
    if (steps == (size_t)APP_MAX_STEPS)
        app->accumulator_s = 0.0f;
}

static void app_simulate(app_t *app, float dt_s)
{
    if (dt_s > APP_FRAME_MAX_S)
        dt_s = APP_FRAME_MAX_S;
    if (dt_s < 0.0f)
        dt_s = 0.0f;
    if (demo_begin_frame(&app->demo) != DEMO_OK) {
        app->quit = true;
        return;
    }
    app->accumulator_s += dt_s;
    app_steps(app);
    if (demo_finish_frame(&app->demo) != DEMO_OK)
        app->quit = true;
}

static app_status_t app_draw(app_t *app, bool colliders)
{
    render_pass_t pass;

    pass.scene = &app->scene;
    pass.camera = &app->camera;
    pass.sky = &app->demo.sky;
    pass.physics = &app->physics;
    pass.draw_colliders = colliders;
    pass.width_px = 0;
    pass.height_px = 0;
    window_drawable_size(app->window, &pass.width_px, &pass.height_px);
    if (render_draw(&app->renderer, &pass) != RENDER_OK)
        return APP_ERR_CHECK;
    return APP_OK;
}

static void app_title(app_t *app)
{
    char title[APP_TITLE_BYTES];
    const char *mode = "free";
    const char *lines = "off";

    if (demo_chase(&app->demo))
        mode = "chase";
    if (demo_colliders(&app->demo))
        lines = "on";
    snprintf(title, (size_t)APP_TITLE_BYTES, "nn3d  %s  colliders %s", mode, lines);
    window_set_title(app->window, title);
}

static uint64_t app_frame(app_t *app, uint64_t prev)
{
    uint64_t now = window_counter();
    uint64_t freq = window_frequency();
    float dt_s = 0.0f;

    if (freq != 0)
        dt_s = (float)(now - prev) / (float)freq;
    input_poll(&app->input);
    if (input_quit(&app->input) || input_pressed(&app->input, INPUT_ACTION_QUIT))
        app->quit = true;
    if (!app->quit)
        app_simulate(app, dt_s);
    if (!app->quit && app_draw(app, demo_colliders(&app->demo)) != APP_OK)
        app->quit = true;
    if (!app->quit) {
        window_swap(app->window);
        app_title(app);
    }
    return now;
}

static void app_script_clear(app_t *app)
{
    size_t idx = 0;

    input_script_enable(&app->input, true);
    for (idx = 0; idx < (size_t)INPUT_ACTION_COUNT; idx++) {
        input_script_axis(&app->input, (input_action_t)idx, 0.0f);
        input_script_press(&app->input, (input_action_t)idx, false);
    }
}

static app_status_t app_script_steps(app_t *app, input_action_t action, float value, size_t steps)
{
    size_t step = 0;

    app_script_clear(app);
    input_script_axis(&app->input, action, value);
    for (step = 0; step < steps; step++) {
        if (demo_begin_frame(&app->demo) != DEMO_OK)
            return APP_ERR_CHECK;
        if (demo_substep(&app->demo, APP_STEP_S) != DEMO_OK)
            return APP_ERR_CHECK;
        if (demo_finish_frame(&app->demo) != DEMO_OK)
            return APP_ERR_CHECK;
    }
    return APP_OK;
}

static bool app_position(const app_t *app, vec3_t *out, size_t node)
{
    return scene_world_position(&app->scene, out, node) == SCENE_OK;
}

static bool app_moved_forward(const app_t *app, vec3_t start)
{
    vec3_t now = vec_zero();
    vec3_t delta = vec_zero();

    if (!app_position(app, &now, app->demo.player.node))
        return false;
    delta = vec_sub(now, start);
    fprintf(stderr, "forward delta %.3f %.3f %.3f\n", (double)delta.x, (double)delta.y,
            (double)delta.z);
    if (delta.z >= -APP_MOVE_M)
        return false;
    if (fabsf(delta.x) >= fabsf(delta.z))
        return false;
    return true;
}

static bool app_moved_strafe(const app_t *app, vec3_t start)
{
    vec3_t now = vec_zero();
    vec3_t delta = vec_zero();

    if (!app_position(app, &now, app->demo.player.node))
        return false;
    delta = vec_sub(now, start);
    fprintf(stderr, "strafe delta %.3f %.3f %.3f\n", (double)delta.x, (double)delta.y,
            (double)delta.z);
    return delta.x > APP_MOVE_M;
}

static bool app_camera_behind(const app_t *app)
{
    vec3_t cam = vec_zero();
    vec3_t player = vec_zero();
    vec3_t forward = vec_zero();
    vec3_t offset = vec_zero();

    if (!app_position(app, &cam, app->camera.node))
        return false;
    if (!app_position(app, &player, app->demo.player.node))
        return false;
    if (scene_planar_forward(&app->scene, &forward, app->demo.player.node) != SCENE_OK)
        return false;
    offset = vec_sub(cam, player);
    fprintf(stderr, "camera offset %.3f %.3f %.3f\n", (double)offset.x, (double)offset.y,
            (double)offset.z);
    if (cam.z <= player.z + APP_BEHIND_M)
        return false;
    if (vec_dot(offset, forward) >= 0.0f)
        return false;
    return true;
}

static bool app_crate_pushed(const app_t *app)
{
    vec3_t now = vec_zero();
    float start_z = app->demo.props[DEMO_PUSH_SLOT].spawn.z;

    if (!app_position(app, &now, app->demo.props[DEMO_PUSH_SLOT].node))
        return false;
    fprintf(stderr, "crate z %.3f start %.3f\n", (double)now.z, (double)start_z);
    return now.z < start_z - APP_PUSH_M;
}

static app_status_t app_write_row(FILE *file, const uint8_t *pixels, int32_t width_px, int32_t y)
{
    int32_t x = 0;

    for (x = 0; x < width_px; x++) {
        const uint8_t *px = app_pixel(pixels, width_px, x, y);
        unsigned char rgb[APP_RGBA - 1];

        rgb[0] = px[0];
        rgb[1] = px[1];
        rgb[2] = px[2];
        if (fwrite(rgb, 1, sizeof(rgb), file) != sizeof(rgb))
            return APP_ERR_CHECK;
    }
    return APP_OK;
}

static app_status_t app_write_ppm(const uint8_t *pixels, int32_t width_px, int32_t height_px)
{
    FILE *file = fopen(APP_FRAME_PATH, "wb");
    int32_t y = 0;

    if (file == NULL)
        return APP_ERR_CHECK;
    fprintf(file, "P6\n%d %d\n255\n", (int)width_px, (int)height_px);
    for (y = height_px - 1; y >= 0; y--) {
        if (app_write_row(file, pixels, width_px, y) != APP_OK) {
            fclose(file);
            return APP_ERR_CHECK;
        }
    }
    fclose(file);
    return APP_OK;
}

static const uint8_t *app_pixel(const uint8_t *pixels, int32_t width_px, int32_t x, int32_t y)
{
    size_t offset = ((size_t)y * (size_t)width_px + (size_t)x) * (size_t)APP_RGBA;

    return pixels + offset;
}

static bool app_sky_pixel(const uint8_t *pixels, int32_t width_px, int32_t height_px)
{
    int32_t x = width_px / 2;
    int32_t y = height_px - 1 - height_px / APP_VIEW_SLICE;
    const uint8_t *px = app_pixel(pixels, width_px, x, y);

    fprintf(stderr, "top pixel %u %u %u\n", (unsigned)px[0], (unsigned)px[1], (unsigned)px[2]);
    if (px[2] <= (uint8_t)APP_TOP_BLUE)
        return false;
    if (px[2] <= px[0])
        return false;
    return true;
}

static bool app_ground_pixel(const uint8_t *pixels, int32_t width_px, int32_t height_px)
{
    int32_t x = width_px / 2;
    int32_t y = height_px / APP_VIEW_SLICE;
    const uint8_t *px = app_pixel(pixels, width_px, x, y);

    fprintf(stderr, "bottom pixel %u %u %u\n", (unsigned)px[0], (unsigned)px[1], (unsigned)px[2]);
    return px[2] < px[0] || px[2] < px[1];
}

static app_status_t app_check_frame(app_t *app)
{
    int32_t width_px = 0;
    int32_t height_px = 0;
    uint8_t *pixels = NULL;
    app_status_t status = APP_OK;
    size_t bytes = 0;

    window_drawable_size(app->window, &width_px, &height_px);
    if (width_px <= 0 || height_px <= 0)
        return APP_ERR_CHECK;
    if (app_draw(app, true) != APP_OK)
        return APP_ERR_CHECK;
    if (app_draw(app, false) != APP_OK)
        return APP_ERR_CHECK;
    bytes = (size_t)width_px * (size_t)height_px * (size_t)APP_RGBA;
    pixels = calloc(bytes, 1);
    if (pixels == NULL)
        return APP_ERR_CHECK;
    if (render_read_rgba(pixels, width_px, height_px) != RENDER_OK) {
        free(pixels);
        return APP_ERR_CHECK;
    }
    status = app_write_ppm(pixels, width_px, height_px);
    if (status == APP_OK && !app_sky_pixel(pixels, width_px, height_px))
        status = APP_ERR_CHECK;
    if (status == APP_OK && !app_ground_pixel(pixels, width_px, height_px))
        status = APP_ERR_CHECK;
    free(pixels);
    window_swap(app->window);
    return status;
}

app_status_t app_init(app_t *app, bool self_test)
{
    if (app == NULL)
        return APP_ERR_ARG;
    memset(app, 0, sizeof(*app));
    app->self_test = self_test;
    input_init(&app->input);
    if (app_open_window(app) != APP_OK)
        return APP_ERR_WINDOW;
    if (app_boot(app) != APP_OK) {
        app_shutdown(app);
        return APP_ERR_BOOT;
    }
    return APP_OK;
}

app_status_t app_run(app_t *app)
{
    uint64_t prev = 0;

    if (app == NULL || app->window == NULL)
        return APP_ERR_ARG;
    prev = window_counter();
    /* Intentionally nonterminating until the user quits. */
    while (!app->quit && !input_quit(&app->input))
        prev = app_frame(app, prev);
    return APP_OK;
}

app_status_t app_self_test(app_t *app)
{
    vec3_t start = vec_zero();

    if (app == NULL)
        return APP_ERR_ARG;
    app_script_clear(app);
    if (!app_position(app, &start, app->demo.player.node))
        return APP_ERR_CHECK;
    if (app_script_steps(app, INPUT_ACTION_FORWARD, 1.0f, (size_t)APP_FORWARD_STEPS) != APP_OK)
        return APP_ERR_CHECK;
    if (!app_moved_forward(app, start) || !app_camera_behind(app)) {
        app_note(app, "forward or chase camera check failed");
        return APP_ERR_CHECK;
    }
    if (demo_reset(&app->demo) != DEMO_OK)
        return APP_ERR_CHECK;
    if (!app_position(app, &start, app->demo.player.node))
        return APP_ERR_CHECK;
    if (app_script_steps(app, INPUT_ACTION_STRAFE, 1.0f, (size_t)APP_STRAFE_STEPS) != APP_OK)
        return APP_ERR_CHECK;
    if (!app_moved_strafe(app, start)) {
        app_note(app, "strafe check failed");
        return APP_ERR_CHECK;
    }
    if (demo_reset(&app->demo) != DEMO_OK)
        return APP_ERR_CHECK;
    if (app_script_steps(app, INPUT_ACTION_FORWARD, 1.0f, (size_t)APP_PUSH_STEPS) != APP_OK)
        return APP_ERR_CHECK;
    if (!app_crate_pushed(app)) {
        app_note(app, "crate push check failed");
        return APP_ERR_CHECK;
    }
    if (app_check_frame(app) != APP_OK) {
        app_note(app, "frame check failed");
        return APP_ERR_CHECK;
    }
    return APP_OK;
}

void app_shutdown(app_t *app)
{
    if (app == NULL)
        return;
    if (app->window == NULL)
        return;
    demo_destroy(&app->demo);
    if (app->renderer_ready)
        render_shutdown(&app->renderer);
    window_destroy(app->window);
    app->window = NULL;
    app->renderer_ready = false;
}

const char *app_last_error(const app_t *app)
{
    if (app == NULL || app->error[0] == '\0')
        return "app failed";
    return app->error;
}
