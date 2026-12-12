/* game.c: the four hooks the engine's entry point calls to run the rover. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "convoy.h"
#include "demo_actions.h"
#include "nn3d/game.h"
#include "rover.h"
#include "selftest.h"

enum { GAME_FIRST_ARG = 1, GAME_LINK_STEPS = 600, GAME_SWITCH = GAME_LINK_STEPS / 2 };

static const char GAME_MULTIPLAYER_FLAG[] = "--multiplayer";

static const char GAME_MOTION_FLAG[] = "--camera-motion";
static const camera_motion_cfg_t GAME_MOTION = {
    .motion_scale = 1, .decay_s = 0.5f, .shake_hz = 9, .shake_rad = 0.025f,
    .shake_m = 0.05f, .seed = 23,
    .lead_s = 0.18f, .lead_max_m = 1.2f, .lead_hz = 2, .follow_hz = 2.5f,
    .speed_fov_rad = 0.15f, .fov_half_life_s = 0.2f
};

static const char GAME_GRAYSCALE_FLAG[] = "--grayscale";
static const char GAME_SELF_TEST_FLAG[] = "--self-test";

/* The command line: play, or run the scripted check and exit.
 * frame_path is the optional picture the check writes, or NULL. */
typedef struct {
    bool self_test;
    bool grayscale;
    bool multiplayer;
    bool motion;
    const char *frame_path;
} game_args_t;

struct game {
    rover_t rover;
    game_args_t args;
};

/* Selects play options or "--self-test [frame.ppm]". Unknown arguments are ignored. */
static game_args_t game_parse_args(int argc, char **argv);

/* Runs the scripted check in place of a frame and maps its verdict to
 * GAME_DONE or GAME_ERR, so the program exits with the result. */
static game_status_t game_self_test(game_t *game, const char *frame_path);

/* Exercise both live views in place of the solo golden check. */
static game_status_t game_check_link(rover_t *rover);

game_status_t game_create(game_t **out_game, int argc, char **argv)
{
    if (out_game == NULL)
        return GAME_ERR;
    *out_game = NULL;

    game_args_t args = game_parse_args(argc, argv);
    game_t *game = calloc(1, sizeof(*game));
    if (game == NULL)
        return GAME_ERR;
    if (rover_init(&game->rover, !args.self_test) != ROVER_OK) {
        free(game);
        return GAME_ERR;
    }
    rover_status_t status = ROVER_OK;
    if (args.multiplayer)
        status = rover_enable_multiplayer(&game->rover);
    if (status == ROVER_OK && args.grayscale)
        status = rover_enable_grayscale(&game->rover);
    if (status != ROVER_OK) {
        game_destroy(game);
        return GAME_ERR;
    }
    if (args.motion) {
        game->rover.camera.cfg.motion = GAME_MOTION;
        float speed = game->rover.control.cfg.tuning.max_speed_mps;
        game->rover.camera.cfg.motion.full_speed_mps = speed;
    }
    game->args = args;
    *out_game = game;
    return GAME_OK;
}

input_t *game_input(game_t *game)
{
    if (game == NULL)
        return NULL;
    return &game->rover.input;
}

game_status_t game_frame(game_t *game)
{
    bool quit = false;

    if (game == NULL)
        return GAME_ERR;
    if (game->args.self_test && game->args.multiplayer)
        return game_check_link(&game->rover);
    if (game->args.self_test)
        return game_self_test(game, game->args.frame_path);
    if (game->args.motion && demo_is_chasing(&game->rover.demo) &&
        input_is_pressed(&game->rover.input, DEMO_ACTION_JUMP)) {
        camera_status_t status = camera_add_trauma(&game->rover.camera, 1);
        if (status != CAMERA_OK)
            return GAME_ERR;
    }
    if (rover_frame(&game->rover, &quit) != ROVER_OK)
        return GAME_ERR;
    if (quit)
        return GAME_DONE;
    return GAME_OK;
}

void game_destroy(game_t *game)
{
    if (game == NULL)
        return;
    rover_deinit(&game->rover);
    free(game);
}

static game_args_t game_parse_args(int argc, char **argv)
{
    game_args_t args = { .self_test = false, .frame_path = NULL };

    if (argv == NULL)
        return args;
    for (int idx = GAME_FIRST_ARG; idx < argc; idx++) {
        const char *arg = argv[idx];
        if (arg == NULL)
            continue;
        if (strcmp(arg, GAME_SELF_TEST_FLAG) == 0)
            args.self_test = true;
        else if (strcmp(arg, GAME_MULTIPLAYER_FLAG) == 0)
            args.multiplayer = true;
        else if (strcmp(arg, GAME_MOTION_FLAG) == 0)
            args.motion = true;
        else if (strcmp(arg, GAME_GRAYSCALE_FLAG) == 0)
            args.grayscale = true;
        else if (args.self_test && args.frame_path == NULL && arg[0] != '-')
            args.frame_path = arg;
    }
    /* The shared room supplies poses directly without the solo controller's jump or speed. */
    if (args.multiplayer)
        args.motion = false;
    return args;
}

static game_status_t game_self_test(game_t *game, const char *frame_path)
{
    selftest_status_t verdict = selftest_run(&game->rover, frame_path);

    if (verdict != SELFTEST_OK) {
        fprintf(stderr, "rover: self-test failed (status %d)\n", (int)verdict);
        return GAME_ERR;
    }
    printf("self-test ok\n");
    return GAME_DONE;
}

static game_status_t game_check_link(rover_t *rover)
{
    for (size_t i = 0; i < GAME_LINK_STEPS; i++) {
        if (i == GAME_SWITCH) {
            input_feed_key(&rover->input, INPUT_KEY_TAB, true);
            convoy_latch(rover->convoy, &rover->input);
            input_feed_key(&rover->input, INPUT_KEY_TAB, false);
        }
        rover_status_t status = rover_tick(rover);
        if (status != ROVER_OK)
            return GAME_ERR;
    }
    if (!convoy_is_live(rover->convoy))
        return GAME_ERR;
    rover_status_t status = rover_draw(rover, false);
    return status == ROVER_OK ? GAME_DONE : GAME_ERR;
}
