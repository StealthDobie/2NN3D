/* Device check using the public frame callbacks. The engine owns the loop and controller. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/game.h"
#include "nn3d/host.h"
#include "nn3d/render.h"
#include "nn3d/window.h"
#include "pad.h"

enum { PAD_WIDTH = 840, PAD_HEIGHT = 320, PAD_DURATION_MS = 250, PAD_SMOKE_FRAMES = 2 };
static const camera_cfg_t PAD_CAMERA = {
    .lens = { 1, 0.1f, 100 },
    .chase = { .min_length_m = 1, .terrain_samples = 1 }
};
static const vec3_t PAD_BACKGROUND = { 0.04f, 0.08f, 0.13f };
static const float PAD_MAX_FRAME_S = 0.1f;
static const double PAD_SECONDS_PER_NS = 1e-9;
static const float PAD_SCALE = 0.5f;
static const float PAD_LINE = 36;
static const hud_text_style_t PAD_TEXT = { 24, 24, 3, { 0.88f, 0.94f, 1 } };
static const vec3_t PAD_ACCENT = { 0.31f, 0.95f, 0.76f };

struct game {
    pad_t pad;
    window_t *window;
    camera_t camera;
    renderer_t renderer;
    uint64_t last_ns;
    const char *rumble;
    bool active;
    bool held;
    int remaining;
};

/* Requests a short pulse or a stop. Stops win simultaneous requests. */
static bool pad_rumble(game_t *game);

/* Logs input transitions and manual samples including the applied view angles. */
static void pad_report(game_t *game, float elapsed_s);

/* Presents the current command and pose in an otherwise empty scene. */
static bool pad_draw(game_t *game, float elapsed_s);

/* Displays live input, response, device feedback and the handoff instructions. */
static bool pad_table(game_t *game, hud_view_t view, float elapsed_s);

game_status_t game_create(game_t **out, int argc, char **argv)
{
    game_t *game = calloc(1, sizeof(*game));
    *out = game;
    window_cfg_t window = { "nn3d gamepad", PAD_WIDTH, PAD_HEIGHT, false };
    if (game == NULL || !pad_init(&game->pad) ||
        camera_init(&game->camera, PAD_CAMERA) != CAMERA_OK ||
        window_create(&game->window, window) != WINDOW_OK ||
        render_init(&game->renderer) != RENDER_OK) {
        fprintf(stderr, "Gamepad check setup failed %s\n", window_last_error());
        return GAME_ERR;
    }
    game->camera.node = game->pad.control.node;
    game->rumble = "UNTESTED";
    game->last_ns = host_ticks_ns();
    if (argc > 1 && strcmp(argv[1], "--smoke") == 0)
        game->remaining = PAD_SMOKE_FRAMES;
    return GAME_OK;
}

input_t *game_input(game_t *game)
{
    return &game->pad.input;
}

game_status_t game_frame(game_t *game)
{
    const input_t *in = game_input(game);
    if (input_has_quit(in) || in->pressed[INPUT_KEY_ESCAPE])
        return GAME_DONE;
    uint64_t now = host_ticks_ns();
    float dt = (float)((double)(now - game->last_ns) * PAD_SECONDS_PER_NS);
    game->last_ns = now;
    dt = fminf(dt, PAD_MAX_FRAME_S);
    if (!pad_frame(&game->pad, dt))
        return GAME_ERR;
    pad_report(game, dt);
    if (!pad_draw(game, dt))
        return GAME_ERR;
    window_swap(game->window);
    if (game->remaining > 0 && --game->remaining == 0)
        return GAME_DONE;
    return GAME_OK;
}

void game_destroy(game_t *game)
{
    if (game != NULL) {
        if (game->window != NULL)
            render_deinit(&game->renderer);
        window_destroy(game->window);
        free(game);
    }
}

static bool pad_rumble(game_t *game)
{
    const input_t *in = game_input(game);
    bool stop = input_is_pressed(in, PAD_STOP);
    if (!stop && !input_is_pressed(in, PAD_PULSE))
        return false;
    bool sent = gamepad_rumble(1, 1, PAD_DURATION_MS, stop ? 0 : PAD_SCALE);
    if (stop)
        game->rumble = sent ? "ZERO SUBMITTED" : "ZERO UNAVAILABLE";
    else
        game->rumble = sent ? "PULSE SUBMITTED" : "PULSE UNAVAILABLE";
    return true;
}

static void pad_report(game_t *game, float elapsed_s)
{
    const pad_t *pad = &game->pad;
    const input_t *in = &pad->input;
    float f = input_axis(in, PAD_FORWARD), side = input_axis(in, PAD_STRAFE);
    float x = input_axis(in, PAD_X), y = input_axis(in, PAD_Y);
    bool held = in->held[INPUT_PAD_SOUTH], edge = input_is_pressed(in, PAD_SOUTH);
    bool active = f != 0 || side != 0 || x != 0 || y != 0;
    bool request = game->remaining == 0 && pad_rumble(game);
    if (request || held != game->held || active != game->active ||
        edge || in->pressed[INPUT_KEY_ENTER]) {
        printf("dt=%.6f move=%.4f,%.4f look=%.4f,%.4f xyz=%.4f,%.4f,%.4f "
               "yaw=%.4f pitch=%.4f held=%d pressed=%d count=%u last=%s\n",
               elapsed_s, f, side, x, y, pad->position.x, pad->position.y, pad->position.z,
               pad->angles.y, pad->angles.x, held, edge, pad->presses, game->rumble);
        fflush(stdout);
    }
    game->held = held;
    game->active = active;
}

static bool pad_draw(game_t *game, float elapsed_s)
{
    render_pass_t pass = {
        .scene = &game->pad.scene, .camera = &game->camera,
        .env = { .clear_color = PAD_BACKGROUND, .light_dir = { 0, -1, 0 } }
    };
    window_drawable_size(game->window, &pass.width_px, &pass.height_px);
    if (pass.width_px <= 0 || pass.height_px <= 0)
        return true;
    if (render_draw(&game->renderer, &pass) != RENDER_OK)
        return false;
    float scale = fminf((float)pass.width_px / (float)PAD_WIDTH,
                        (float)pass.height_px / (float)PAD_HEIGHT);
    hud_view_t view = { pass.width_px, pass.height_px, scale };
    return pad_table(game, view, elapsed_s);
}

static bool pad_table(game_t *game, hud_view_t view, float elapsed_s)
{
    const pad_t *pad = &game->pad;
    char axes[HUD_MAX_CHARS], pose[HUD_MAX_CHARS], button[HUD_MAX_CHARS], motor[HUD_MAX_CHARS];
    const input_t *in = &pad->input;
    int command = snprintf(axes, sizeof(axes), "FWD %.3f SIDE %.3f    LOOK %.3f %.3f   DT %.4f S",
                           input_axis(in, PAD_FORWARD), input_axis(in, PAD_STRAFE),
                           input_axis(in, PAD_X), input_axis(in, PAD_Y), elapsed_s);
    int motion = snprintf(pose, sizeof(pose), "XYZ %.2f %.2f %.2f M    YAW %.3f PITCH %.3f RAD",
                          pad->position.x, pad->position.y, pad->position.z,
                          pad->angles.y, pad->angles.x);
    if (command < 0 || command >= HUD_MAX_CHARS || motion < 0 || motion >= HUD_MAX_CHARS)
        return false;
    snprintf(button, sizeof(button), "SOUTH HELD %d   PRESSED %d   TOTAL %u",
             game->held, input_is_pressed(in, PAD_SOUTH), pad->presses);
    snprintf(motor, sizeof(motor), "LAST RUMBLE   %s", game->rumble);
    const char *lines[] = {
        "GAMEPAD   /   LEFT STICK DRIVE   /   RIGHT STICK LOOK",
        axes, pose, button, motor,
        "HOLD SOUTH AND BOTH STICKS   /   UNPLUG THEN CHECK ZERO INPUT",
        "WEST OR R PULSE  /  EAST OR 0 STOP  /  ENTER LOG  /  ESC QUIT"
    };
    hud_text_style_t style = PAD_TEXT;
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        style.color = i == 0 ? PAD_ACCENT : PAD_TEXT.color;
        if (render_draw_hud_text(&game->renderer, view, lines[i], style) != RENDER_OK)
            return false;
        style.y += PAD_LINE;
    }
    return true;
}
