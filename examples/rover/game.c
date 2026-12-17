/* game.c: the four hooks the engine's entry point calls to run the rover. */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "convoy.h"
#include "lod.h"
#include "nn3d/game.h"
#include "nn3d/radiance.h"
#include "nn3d/reflection.h"
#include "nn3d/visual.h"
#include "rollback.h"
#include "rover.h"
#include "selftest.h"

enum {
    GAME_FIRST_ARG = 1,
    GAME_LINK_STEPS = 600,
    GAME_SWITCH = GAME_LINK_STEPS / 2,
    GAME_DECIMAL = 10,
    GAME_FRAME_DIGITS = 3,
    GAME_NS_PER_S = 1000000000,
    GAME_TARGET_HZ = 120,
    GAME_FALLBACK_HZ = 60,
    GAME_TARGET_BUDGET_NS = (GAME_NS_PER_S + GAME_TARGET_HZ / 2) / GAME_TARGET_HZ,
    GAME_FALLBACK_BUDGET_NS = (GAME_NS_PER_S + GAME_FALLBACK_HZ / 2) / GAME_FALLBACK_HZ,
    GAME_CADENCE_TOLERANCE_DIVISOR = 8,
    GAME_CADENCE_MISS_PERCENT = 75,
    GAME_OVERLOAD_PERCENT = 75,
    GAME_RECOVERY_PERCENT = 75
};

static const char GAME_MULTIPLAYER_FLAG[] = "--multiplayer";
static const char GAME_REWIND_FLAG[] = "--rewind";
static const char GAME_MOTION_FLAG[] = "--camera-motion";
static const char GAME_GRAYSCALE_FLAG[] = "--grayscale";
static const char GAME_SELF_TEST_FLAG[] = "--self-test";
static const char GAME_FULL_FLAG[] = "--lod=full";
static const char GAME_LEAN_FLAG[] = "--lod=lean";
static const char GAME_RUN_FLAG[] = "--lod-run";
static const char GAME_HOLD_FLAG[] = "--lod-frame=";
static const char GAME_QUALITY_FLAG[] = "--quality=";
static const char GAME_REFLECTIONS_FLAG[] = "--reflections";
static const char GAME_VISUALS_FLAG[] = "--visuals";
static const char GAME_METER_FLAG[] = "--meter";
static const char GAME_WEATHER_FLAG[] = "--environment=";
static const char GAME_BAKED_FLAG[] = "--baked-light";
static const char GAME_GI_FLAG[] = "--realtime-gi";
static const char GAME_RAYS_FLAG[] = "--ray-reflections";
static const char GAME_QUALITY_CHECK_FLAG[] = "--quality-check";

/* Keep the chase reflection legible without washing out the timber or grassy banks. */
static const float GAME_POOL_FRESNEL = 0.48f;
static const float GAME_COURSE_BLOOM = 0.1f;
static const float GAME_COURSE_CONTRAST = 0.57f;
static const float GAME_COURSE_MOSS = 0.08f;
static const float GAME_COURSE_METAL = 0.2f;
static const float GAME_COURSE_DETAIL = 0.32f;
static const float GAME_COURSE_RAYS = 0.38f;
static const float GAME_SHORE_CONTRAST = 0.78f;
static const float GAME_SHORE_SATURATION = 0.72f;
static const float GAME_SHORE_SHADOWS = 0.24f;
static const float GAME_SHORE_FILL = 0.25f;
static const float GAME_SHORE_RIM = 0.26f;
static const float GAME_SHORE_ABSORPTION = 0.68f;
static const float GAME_SHORE_SHALLOWS = 0.81f;
static const float GAME_SHORE_RELIEF = 0.65f;
static const float GAME_SHORE_CREVICE = 0.52f;
static const float GAME_SHORE_BOUNCE = 0.45f;
static const float GAME_SHORE_PROBES = 0.5f;
static const float GAME_SHORE_VOLUMETRICS = 0.48f;
static const float GAME_SHORE_CLOUD_SHADOW = 0.54f;
static const float GAME_SHORE_ADAPTATION = 0.4f;
static const float GAME_SHORE_DIFFUSION = 0.26f;

typedef enum {
    GAME_QUALITY_HIGH = 0,
    GAME_QUALITY_LOW,
    GAME_QUALITY_AUTO120,
    GAME_QUALITY_AUTO60,
    GAME_QUALITY_INVALID
} game_quality_t;

static const struct {
    const char *name;
    quality_cfg_t cfg;
} GAME_QUALITY_MODES[GAME_QUALITY_INVALID] = {
    [GAME_QUALITY_HIGH] = {"high", {.level = QUALITY_HIGH}},
    [GAME_QUALITY_LOW] = {"low", {.level = QUALITY_LOW}},
    [GAME_QUALITY_AUTO120] = {"auto120", {
        .level = QUALITY_HIGH,
        .budget_ns = GAME_TARGET_BUDGET_NS,
        .fallback_budget_ns = GAME_FALLBACK_BUDGET_NS,
        .cadence_tolerance_ns = GAME_TARGET_BUDGET_NS / GAME_CADENCE_TOLERANCE_DIVISOR,
        .cadence_miss_percent = GAME_CADENCE_MISS_PERCENT,
        .overload_percent = GAME_OVERLOAD_PERCENT,
        .recovery_percent = GAME_RECOVERY_PERCENT
    }},
    [GAME_QUALITY_AUTO60] = {"auto60", {
        .level = QUALITY_HIGH,
        .budget_ns = GAME_FALLBACK_BUDGET_NS,
        .overload_percent = GAME_OVERLOAD_PERCENT,
        .recovery_percent = GAME_RECOVERY_PERCENT
    }}
};

/* The weather fields are independent so a clearing sky can leave a wet shore. */
typedef struct {
    const char *name;
    float hour;
    float azimuth;
    float exposure;
    float shoulder;
    weather_t weather;
} game_environment_t;

static const game_environment_t GAME_ENVIRONMENTS[] = {
    {"sunset", 17.17f, 0.316f, 0.30f, 0.125f,
        {.cloud_cover = 0.47f, .mist = 0.22f, .wetness = 0.48f, .wind = 0.18f}},
    {"mist", 7.04f, 0.69f, 0.39f, 0.28f,
        {.cloud_cover = 0.64f, .mist = 0.88f, .wetness = 0.78f, .wind = 0.08f}},
    {"overcast", 13.0f, 0.38f, 0.30f, 0.38f,
        {.cloud_cover = 0.88f, .mist = 0.48f, .wetness = 0.96f, .wind = 0.80f}}
};
static const size_t GAME_SKY_COUNT = sizeof(GAME_ENVIRONMENTS) / sizeof(GAME_ENVIRONMENTS[0]);

/* The command line: play, or run the scripted check and exit.
 * frame_path is the optional picture the check writes, or NULL. */
typedef struct {
    game_quality_t quality;
    bool has_quality;
    bool visuals;
    bool meter;
    bool invalid_environment;
    const game_environment_t *environment;
    bool has_reflections;
    bool invalid_reflections;
    reflection_preset_t reflections;
    radiance_pass_t radiance;
    bool quality_check;
    bool self_test;
    bool grayscale;
    bool multiplayer;
    bool preview;
    bool lean;
    bool run;
    size_t hold;
    bool rewind;
    bool motion;
    const char *frame_path;
} game_args_t;

struct game {
    rover_t rover;
    rollback_t *rollback;
    game_args_t args;
    lod_t *tour;
};

/* Select play, the fixed LOD tour or the self-test. Unknown arguments are ignored. */
static game_args_t game_parse_args(int argc, char **argv);

/* Record a lighting or mirror option, forwarding other flags to the game. */
static void game_parse_option(game_args_t *args, const char *arg);

/* Require exactly one known profile when the environment flag is supplied. */
static void game_parse_environment(game_args_t *args, const char *name);

/* Record one optional mirror preset. Duplicate or unknown choices mark args invalid. */
static void game_parse_reflections(game_args_t *args, const char *suffix);

/* Process one non-null argument. Invalid sample indices fail before opening a window. */
static void game_parse_flag(game_args_t *args, const char *arg);

/* Read a non-null quality value, returning INVALID outside the supported modes. */
static game_quality_t game_parse_quality(const char *value);

/* Parse a decimal sample index. Return PERF_FRAME_CAPACITY if absent or out of range. */
static size_t game_parse_hold(const char *value);

/* Report invalid tour indices or mutually exclusive startup modes. */
static game_status_t game_validate_args(game_args_t args);

/* Apply a valid quality mode to the controller and the native window pacer. */
static game_status_t game_setup_quality(rover_t *rover, game_quality_t mode);

/* Enable requested presentation options on a fresh game. Reports failed setup. */
static game_status_t game_start(game_t *game);

/* Resolve the requested scene preview on a fresh, non-null game. Cannot fail. */
static void game_select_visuals(game_t *game);

/* Initialise a loaded shore with a fixed light rig before the first draw. */
static void game_set_shore(rover_t *rover, const game_environment_t *profile);

/* Tune the default view for this course. A selected layer goes to full strength. */
static visual_settings_t game_course_mix(radiance_pass_t layers);

/* Present one frame of a live camera tour. Translate completion or failure for the host. */
static game_status_t game_tour(lod_t *tour);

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
    game_status_t valid = game_validate_args(args);
    if (valid != GAME_OK)
        return valid;
    game_t *game = calloc(1, sizeof(*game));
    if (game == NULL)
        return GAME_ERR;
    game->args = args;
    bool interactive = !args.self_test && !args.run && !args.rewind;
    rover_options_t options = {
        .interactive = interactive,
        .shoreline = args.environment != NULL,
        .camera_motion = args.motion && interactive && !args.multiplayer
    };
    rover_status_t opened = rover_init(&game->rover, options);
    if (opened != ROVER_OK) {
        free(game);
        return GAME_ERR;
    }
    game_status_t status = game_setup_quality(&game->rover, args.quality);
    if (status == GAME_OK)
        status = game_start(game);
    if (status != GAME_OK) {
        game_destroy(game);
        return status;
    }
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
    if (game == NULL)
        return GAME_ERR;
    if (game->rollback) {
        const input_t *input = &game->rover.input;
        if (input_has_quit(input) || input_is_pressed(input, DEMO_ACTION_QUIT))
            return GAME_DONE;
        if (rollback_frame(game->rollback, game->args.self_test) != ROVER_OK)
            return GAME_ERR;
        if (game->args.self_test) {
            if (selftest_picture(&game->rover, game->args.frame_path) != SELFTEST_OK)
                return GAME_ERR;
            return GAME_DONE;
        }
        window_swap(game->rover.window);
        return GAME_OK;
    }
    if (game->args.self_test && game->args.multiplayer)
        return game_check_link(&game->rover);
    if (game->args.self_test)
        return game_self_test(game, game->args.frame_path);
    if (game->tour)
        return game_tour(game->tour);
    bool quit = false;
    rover_status_t status = rover_frame(&game->rover, &quit);
    if (status != ROVER_OK)
        return GAME_ERR;
    if (quit)
        return GAME_DONE;
    return GAME_OK;
}

void game_destroy(game_t *game)
{
    if (game == NULL)
        return;
    lod_destroy(game->tour);
    rollback_destroy(game->rollback);
    rover_deinit(&game->rover);
    free(game);
}

static game_args_t game_parse_args(int argc, char **argv)
{
    game_args_t args = {.hold = NN_NONE};
#ifdef NN3D_ROVER_THIN
    args.lean = true;
#endif
    if (argv == NULL)
        return args;
    for (int idx = GAME_FIRST_ARG; idx < argc; idx++) {
        const char *arg = argv[idx];
        if (arg)
            game_parse_option(&args, arg);
    }
    args.visuals = args.visuals || args.meter || args.environment;
    assert(args.frame_path == NULL || args.self_test);
    return args;
}

static void game_parse_option(game_args_t *args, const char *arg)
{
    assert(args && arg);
    const size_t prefix = sizeof(GAME_REFLECTIONS_FLAG) - 1;
    if (strncmp(arg, GAME_REFLECTIONS_FLAG, prefix) == 0)
        game_parse_reflections(args, arg + prefix);
    else if (strncmp(arg, GAME_WEATHER_FLAG, sizeof(GAME_WEATHER_FLAG) - 1) == 0)
        game_parse_environment(args, arg + sizeof(GAME_WEATHER_FLAG) - 1);
    else if (strcmp(arg, GAME_METER_FLAG) == 0)
        args->meter = true;
    else if (strcmp(arg, GAME_VISUALS_FLAG) == 0)
        args->visuals = true;
    else if (strcmp(arg, GAME_BAKED_FLAG) == 0)
        args->radiance.baked = 1;
    else if (strcmp(arg, GAME_GI_FLAG) == 0)
        args->radiance.realtime = 1;
    else if (strcmp(arg, GAME_RAYS_FLAG) == 0)
        args->radiance.traced = 1;
    else
        game_parse_flag(args, arg);
}

static void game_parse_environment(game_args_t *args, const char *name)
{
    assert(args && name);
    if (args->environment || args->invalid_environment) {
        args->invalid_environment = true;
        return;
    }
    for (size_t i = 0; i < GAME_SKY_COUNT; ++i) {
        if (strcmp(name, GAME_ENVIRONMENTS[i].name) == 0) {
            args->environment = &GAME_ENVIRONMENTS[i];
            return;
        }
    }
    args->invalid_environment = true;
}

static void game_parse_reflections(game_args_t *args, const char *suffix)
{
    assert(args != NULL && suffix != NULL);
    if (args->invalid_reflections || args->has_reflections || (*suffix && *suffix != '=')) {
        args->invalid_reflections = true;
        return;
    }
    args->has_reflections = true;
    if (*suffix) {
        reflection_status_t status = reflection_parse_preset(&args->reflections, suffix + 1);
        args->invalid_reflections = status != REFLECTION_OK;
    }
}

static void game_parse_flag(game_args_t *args, const char *arg)
{
    assert(args && arg);
    size_t prefix = sizeof(GAME_HOLD_FLAG) - 1;
    const size_t quality_prefix = sizeof(GAME_QUALITY_FLAG) - 1;
    if (strncmp(arg, GAME_QUALITY_FLAG, quality_prefix) == 0) {
        args->quality = args->has_quality ? GAME_QUALITY_INVALID :
                        game_parse_quality(arg + quality_prefix);
        args->has_quality = true;
        return;
    }
    if (strcmp(arg, GAME_QUALITY_CHECK_FLAG) == 0) {
        args->quality_check = true;
    } else if (strcmp(arg, GAME_SELF_TEST_FLAG) == 0) {
        args->self_test = true;
    } else if (strcmp(arg, GAME_MULTIPLAYER_FLAG) == 0) {
        args->multiplayer = true;
    } else if (strcmp(arg, GAME_REWIND_FLAG) == 0) {
        args->rewind = true;
    } else if (strcmp(arg, GAME_MOTION_FLAG) == 0) {
        args->motion = true;
    } else if (strcmp(arg, GAME_GRAYSCALE_FLAG) == 0) {
        args->grayscale = true;
    } else if (strcmp(arg, GAME_LEAN_FLAG) == 0 || strcmp(arg, GAME_FULL_FLAG) == 0) {
        args->preview = true;
        args->lean = strcmp(arg, GAME_LEAN_FLAG) == 0;
    } else if (strcmp(arg, GAME_RUN_FLAG) == 0) {
        args->run = true;
    } else if (strncmp(arg, GAME_HOLD_FLAG, prefix) == 0) {
        args->run = true;
        args->hold = game_parse_hold(arg + prefix);
    } else if (args->self_test && !args->frame_path && arg[0] != '-') {
        args->frame_path = arg;
    }
}

static game_quality_t game_parse_quality(const char *value)
{
    assert(value);
    for (size_t mode = 0; mode < GAME_QUALITY_INVALID; ++mode) {
        if (strcmp(value, GAME_QUALITY_MODES[mode].name) == 0)
            return (game_quality_t)mode;
    }
    return GAME_QUALITY_INVALID;
}

static size_t game_parse_hold(const char *value)
{
    assert(value);
    if (!value[0])
        return PERF_FRAME_CAPACITY;
    size_t frame = 0;
    for (size_t i = 0; i < GAME_FRAME_DIGITS && value[i]; ++i) {
        if (value[i] < '0' || value[i] > '9')
            return PERF_FRAME_CAPACITY;
        frame = frame * GAME_DECIMAL + (size_t)(value[i] - '0');
        if (!value[i + 1] && frame < PERF_FRAME_CAPACITY)
            return frame;
    }
    return PERF_FRAME_CAPACITY;
}

static game_status_t game_validate_args(game_args_t args)
{
    if (args.invalid_environment) {
        fprintf(stderr, "rover: choose one environment (sunset, mist or overcast)\n");
        return GAME_ERR;
    }
    if (args.invalid_reflections) {
        fprintf(stderr, "rover: choose one reflection preset (performance, quality or ultra)\n");
        return GAME_ERR;
    }
    if (args.quality == GAME_QUALITY_INVALID) {
        fprintf(stderr, "rover: choose one quality preset: auto120, auto60, low or high\n");
        return GAME_ERR;
    }
    if (args.quality != GAME_QUALITY_HIGH && (args.run || args.rewind)) {
        fprintf(stderr, "rover: the LOD and rewind runs use high quality\n");
        return GAME_ERR;
    }
    bool adaptive_check = args.self_test && args.quality == GAME_QUALITY_AUTO60 &&
                          !args.multiplayer && !args.frame_path && !args.grayscale;
    if (args.quality_check && !adaptive_check) {
        fprintf(stderr, "rover: --quality-check requires a solo --self-test --quality=auto60\n");
        return GAME_ERR;
    }
    if (args.self_test && !args.quality_check && args.quality != GAME_QUALITY_HIGH &&
        (args.quality != GAME_QUALITY_LOW || args.multiplayer)) {
        fprintf(stderr, "rover: --self-test supports high quality and solo low quality\n");
        return GAME_ERR;
    }
    if (args.hold != NN_NONE && args.hold >= PERF_FRAME_CAPACITY) {
        fprintf(stderr, "rover: invalid LOD frame index\n");
        return GAME_ERR;
    }
    if (args.run && (args.multiplayer || args.self_test || args.rewind)) {
        fprintf(stderr, "rover: run the LOD tour separately from other modes\n");
        return GAME_ERR;
    }
    if (args.rewind && args.multiplayer) {
        fprintf(stderr, "rover: choose either --rewind or --multiplayer\n");
        return GAME_ERR;
    }
    return GAME_OK;
}

static game_status_t game_setup_quality(rover_t *rover, game_quality_t mode)
{
    assert(rover && mode < GAME_QUALITY_INVALID);
    if (quality_init(&rover->quality, GAME_QUALITY_MODES[mode].cfg) != QUALITY_OK)
        return GAME_ERR;
    window_set_frame_budget(rover->window, rover->quality.budget_ns);
    return GAME_OK;
}

static game_status_t game_start(game_t *game)
{
    assert(game);
    if (game->args.visuals)
        game_select_visuals(game);
    rover_status_t status = ROVER_OK;
    if (game->args.multiplayer)
        status = rover_enable_multiplayer(&game->rover);
    else if (game->args.rewind)
        status = rollback_create(&game->rollback, &game->rover);
    if (status == ROVER_OK && game->args.grayscale)
        status = rover_enable_grayscale(&game->rover);
    if (status == ROVER_OK && game->args.has_reflections)
        status = rover_enable_water(&game->rover, game->args.reflections);
    if (status == ROVER_OK)
        status = rover_enable_radiance(&game->rover, game->args.radiance);
    if (status != ROVER_OK)
        return GAME_ERR;
    game->rover.lean_lod = game->args.lean;
    game->rover.demo.show_queue = game->args.preview;
    if (game->args.run) {
        lod_status_t started = lod_create(&game->tour, &game->rover, game->args.hold);
        if (started != LOD_OK) {
            fprintf(stderr, "rover: LOD tour unavailable (status %d)\n", (int)started);
            return GAME_ERR;
        }
    }
    return GAME_OK;
}

static void game_select_visuals(game_t *game)
{
    assert(game && game->args.visuals);
    assert(game->rover.renderer_ready);
    game_args_t *args = &game->args;
    rover_t *rover = &game->rover;
    rover->show_visuals = true;
    rover->visual = game_course_mix(args->radiance);
    rover->visual.false_color = args->meter;
    if (args->environment)
        game_set_shore(rover, args->environment);
    rover->demo.bloom = DEMO_BLOOM_ON;
    if (!args->has_reflections)
        args->reflections = rover->visual.preset;
    args->has_reflections = true;

    const visual_surface_t *surface = &rover->visual.surface;
    args->radiance = (radiance_pass_t){
        .baked = surface->baked, .realtime = surface->realtime, .traced = surface->traced
    };
}

static void game_set_shore(rover_t *rover, const game_environment_t *profile)
{
    assert(rover && rover->demo.host.shoreline && profile);
    rover->demo.sky_hour = profile->hour;
    rover->demo.weather = profile->weather;
    rover->demo.output = DEMO_OUTPUT_AGX;
    rover->visual.azimuth = profile->azimuth;
    rover->visual.exposure = profile->exposure;
    rover->visual.shoulder = profile->shoulder;
    rover->visual.filmic = 1;
    rover->visual.contrast = GAME_SHORE_CONTRAST;
    rover->visual.saturation = GAME_SHORE_SATURATION;
    rover->visual.shadows = GAME_SHORE_SHADOWS;
    rover->visual.fill = GAME_SHORE_FILL;
    rover->visual.rim = GAME_SHORE_RIM;
    rover->visual.absorption = GAME_SHORE_ABSORPTION;
    rover->visual.shallows = GAME_SHORE_SHALLOWS;
    rover->visual.surface.microrelief = GAME_SHORE_RELIEF;
    rover->visual.surface.crevice = GAME_SHORE_CREVICE;
    rover->visual.surface.bounce = GAME_SHORE_BOUNCE;
    rover->visual.surface.probes = GAME_SHORE_PROBES;
    rover->visual.volumetrics = GAME_SHORE_VOLUMETRICS;
    rover->visual.cloudshadow = GAME_SHORE_CLOUD_SHADOW;
    rover->visual.adaptation = GAME_SHORE_ADAPTATION;
    rover->visual.diffusion = GAME_SHORE_DIFFUSION;
}

static visual_settings_t game_course_mix(radiance_pass_t layers)
{
    assert(!layers.field);
    visual_settings_t mix = visual_defaults();
    mix.fresnel = GAME_POOL_FRESNEL;
    mix.bloom = GAME_COURSE_BLOOM;
    mix.contrast = GAME_COURSE_CONTRAST;
    mix.surface.moss = GAME_COURSE_MOSS;
    mix.surface.metal = GAME_COURSE_METAL;
    mix.surface.detail = GAME_COURSE_DETAIL;
    mix.surface.traced = layers.traced > 0 ? 1 : GAME_COURSE_RAYS;
    if (layers.baked > 0)
        mix.surface.baked = 1;
    if (layers.realtime > 0)
        mix.surface.realtime = 1;
    return mix;
}

static game_status_t game_tour(lod_t *tour)
{
    assert(tour);
    lod_status_t status = lod_frame(tour);
    if (status == LOD_OK)
        return GAME_OK;
    if (status == LOD_DONE)
        return GAME_DONE;
    fprintf(stderr, "rover: LOD tour stopped (status %d)\n", (int)status);
    return GAME_ERR;
}

static game_status_t game_self_test(game_t *game, const char *frame_path)
{
    assert(game && game->args.self_test);
    assert(!game->rollback && !game->rover.convoy);
    selftest_status_t verdict = game->args.quality_check ?
                               selftest_adaptive_quality(&game->rover) :
                               selftest_run(&game->rover, frame_path);

    if (verdict != SELFTEST_OK) {
        fprintf(stderr, "rover: self-test failed (status %d)\n", (int)verdict);
        return GAME_ERR;
    }
    printf("self-test ok\n");
    return GAME_DONE;
}

static game_status_t game_check_link(rover_t *rover)
{
    assert(rover && rover->convoy);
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
