/* Native fixed-step playback under the same SDL callbacks as interactive games.
 * Callback adapters use the SDL game boundary's single GAME_ERR failure path. */
#include "nn3d/runner.h"
#include "runner_internal.h"

#ifdef __EMSCRIPTEN__
/* File-driven recording is native only. Keep game registration portable. */
bool runner_requested(void)
{
    return false;
}

void runner_configure(runner_config_t config)
{
    (void)config;
}

bool runner_parse(int *argc, char **argv)
{
    (void)argc;
    (void)argv;
    return true;
}

game_status_t runner_frame(game_t *game)
{
    (void)game;
    return GAME_ERR;
}

void runner_deinit(void)
{
}

#else

#include <assert.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/host.h"
#include "nn3d/path.h"
#include "nn3d/render.h"
#include "nn3d_revision.h"

enum {
    RUNNER_OPTION = 1, RUNNER_FILE, RUNNER_CAPTURE, RUNNER_IDS, RUNNER_ARGC,
    RUNNER_DECIMAL = 10, RUNNER_GROWTH = 2, RUNNER_INITIAL = 256, RUNNER_MAX = 1048576,
    RUNNER_RGBA = 4, RUNNER_RGB = 3, RUNNER_CHUNK = 4096, RUNNER_SPACE = 32
};

static const uint64_t RUNNER_FNV_OFFSET = UINT64_C(14695981039346656037);
static const uint64_t RUNNER_FNV_PRIME = UINT64_C(1099511628211);

typedef struct {
    uint64_t hash;
    uint64_t duration;
    uint64_t swap;
    uint64_t draws;
    uint64_t triangles;
} runner_sample_t;

/* A process owns one game. Borrow argv and the game configuration until SDL_AppQuit. */
static struct {
    const char *file;
    const char *capture;
    uint32_t ids[INPUT_MAX_ACTIONS];
    uint32_t count;
    runner_config_t config;
    replay_t replay;
    runner_sample_t *samples;
    size_t index;
    int32_t width;
    int32_t height;
    uint64_t initial;
    uint64_t *assets;
} run;

/* Read a comma-separated list of decimal action IDs. replay_apply_mapped checks uniqueness. */
static bool runner_actions(const char *text);

/* Check borrowed state, load the validated fixture and hash the starting scene. */
static bool runner_start(game_t *game);

/* Reject absent callbacks or duplicate names in the borrowed settings table. */
static bool runner_is_configured(const runner_config_t *cfg);

/* Allocate one bounded playback buffer. Successful storage belongs to runner_deinit. */
static replay_status_t runner_read_fixture(replay_config_t layout, size_t capacity);

/* Load the requested recording into bounded storage owned until runner_deinit. */
static replay_status_t runner_load(replay_config_t layout);

/* Hash actual packaged file bytes using FNV-1a 64. */
static bool runner_asset(uint64_t *out, const char *name);

/* Write the last rendered framebuffer as a top-down binary PPM. */
static bool runner_capture(void);

/* Escape a UTF-8 string for a JSON name or value. */
static void runner_string(const char *text);

/* Write the identity of the measured build. Check stream errors at the final flush. */
static void runner_identity(void);

/* Write the effective display options, simulation rate and ordered input map. */
static void runner_settings(void);

/* Emit metadata and the five parallel measurement arrays after successful capture. */
static bool runner_report(void);

bool runner_requested(void)
{
    return run.file != NULL;
}

void runner_configure(runner_config_t config)
{
    assert(runner_requested());
    assert(run.index == 0);
    run.config = config;
}

bool runner_parse(int *argc, char **argv)
{
    assert(argc && argv);
    assert(!runner_requested());
    if (*argc <= RUNNER_OPTION || strcmp(argv[RUNNER_OPTION], "--nn3d-replay") != 0)
        return true;
    if (*argc < RUNNER_ARGC || !runner_actions(argv[RUNNER_IDS])) {
        fputs("Expected --nn3d-replay FILE CAPTURE.ppm ACTION_IDS\n", stderr);
        return false;
    }
    run.file = argv[RUNNER_FILE];
    run.capture = argv[RUNNER_CAPTURE];
    *argc -= RUNNER_ARGC - 1;
    memmove(argv + 1, argv + RUNNER_ARGC, (size_t)(*argc - 1) * sizeof(*argv));
    argv[*argc] = NULL;
    return true;
}

void runner_deinit(void)
{
    assert(run.index <= run.replay.count);
    free(run.replay.steps);
    free(run.samples);
    free(run.assets);
    memset(&run, 0, sizeof(run));
}

game_status_t runner_frame(game_t *game)
{
    const runner_config_t *cfg = &run.config;
    const runner_callbacks_t *callbacks = cfg->callbacks;
    if (run.index == 0 && !runner_start(game)) {
        fputs("Replay configuration, assets or fixture invalid.\n", stderr);
        return GAME_ERR;
    }
    assert(game && callbacks);
    assert(run.index < run.replay.count);
    int32_t width = 0;
    int32_t height = 0;
    window_drawable_size(cfg->window, &width, &height);
    if (width != run.width || height != run.height)
        return GAME_ERR;
    replay_look_t look = {0};
    runner_sample_t *sample = &run.samples[run.index];
    uint64_t start = host_ticks_ns();
    replay_status_t applied = replay_apply_mapped(&run.replay, game_input(game), &look,
                                                  run.index, run.ids, run.count);
    if (applied != REPLAY_OK)
        return GAME_ERR;
    if (!callbacks->step(game, run.replay.config.step_s, look))
        return GAME_ERR;
    if (!callbacks->draw(game, width, height))
        return GAME_ERR;
    window_swap(cfg->window);
    sample->swap = host_ticks_ns();
    sample->duration = sample->swap - start;
    const perf_render_t *stats = cfg->stats;
    sample->draws = stats->draw_calls;
    sample->triangles = stats->triangles;
    if (!callbacks->hash(game, &sample->hash))
        return GAME_ERR;
    run.index++;
    if (run.index < run.replay.count)
        return GAME_OK;
    if (!callbacks->draw(game, width, height) || !runner_capture() || !runner_report())
        return GAME_ERR;
    return GAME_DONE;
}

static bool runner_actions(const char *text)
{
    assert(text);
    assert(run.count == 0);
    while (run.count < INPUT_MAX_ACTIONS && *text >= '0' && *text <= '9') {
        char *end = NULL;
        unsigned long id = strtoul(text, &end, RUNNER_DECIMAL);
        if (id >= INPUT_MAX_ACTIONS)
            return false;
        run.ids[run.count++] = (uint32_t)id;
        if (*end == '\0')
            return true;
        if (*end != ',')
            return false;
        text = end + 1;
    }
    return false;
}

static bool runner_asset(uint64_t *out, const char *name)
{
    assert(out);
    char path[PATH_BYTES] = {0};
    if (!name || path_join(path, sizeof(path), host_base_path(), name) != PATH_OK)
        return false;
    FILE *file = fopen(path, "rb");
    if (!file)
        return false;
    uint64_t hash = RUNNER_FNV_OFFSET;
    uint8_t bytes[RUNNER_CHUNK] = {0};
    size_t count = 0;
    size_t remaining = SIZE_MAX;
    do {
        count = fread(bytes, 1, sizeof(bytes), file);
        remaining -= count;
        for (size_t i = 0; i < count; i++)
            hash = (hash ^ bytes[i]) * RUNNER_FNV_PRIME;
    } while (count == sizeof(bytes) && remaining >= sizeof(bytes));
    bool ok = feof(file) && !ferror(file);
    *out = hash;
    return fclose(file) == 0 && ok;
}

static bool runner_start(game_t *game)
{
    const runner_config_t *cfg = &run.config;
    const runner_callbacks_t *callbacks = cfg->callbacks;
    assert(game);
    assert(!run.samples);
    if (!runner_is_configured(cfg) || !game_input(game))
        return false;
    window_drawable_size(cfg->window, &run.width, &run.height);
    if (run.width <= 0 || run.height <= 0 || !callbacks->hash(game, &run.initial))
        return false;
    run.assets = calloc(cfg->asset_count, sizeof(*run.assets));
    for (size_t i = 0; i < cfg->asset_count; i++) {
        if (!run.assets || !runner_asset(&run.assets[i], cfg->assets[i]))
            return false;
        for (size_t j = 0; j < i; j++) {
            if (strcmp(cfg->assets[i], cfg->assets[j]) == 0)
                return false;
        }
    }
    replay_config_t layout = {.step_s = 1.0f / (float)cfg->simulation_hz, .actions = run.count};
    replay_status_t status = runner_load(layout);
    if (status != REPLAY_OK || run.replay.count == 0)
        return false;
    run.samples = calloc(run.replay.count, sizeof(*run.samples));
    return run.samples != NULL;
}

static bool runner_is_configured(const runner_config_t *cfg)
{
    assert(cfg);
    const runner_callbacks_t *callbacks = cfg->callbacks;
    if (!cfg->window || !cfg->stats || !cfg->scene || !cfg->simulation_hz ||
        !callbacks || !callbacks->step || !callbacks->draw || !callbacks->hash ||
        !cfg->asset_count || !cfg->assets || (cfg->setting_count && !cfg->settings))
        return false;
    for (size_t i = 0; i < cfg->setting_count; i++) {
        const char *name = cfg->settings[i].name;
        if (!name || !*name || !isfinite(cfg->settings[i].value) ||
            strcmp(name, "simulation_hz") == 0)
            return false;
        for (size_t j = 0; j < i; j++) {
            if (strcmp(name, cfg->settings[j].name) == 0)
                return false;
        }
    }
    return true;
}

static replay_status_t runner_load(replay_config_t layout)
{
    assert(run.file);
    assert(layout.actions == run.count);
    replay_status_t status = REPLAY_ERR_CAPACITY;
    for (size_t capacity = RUNNER_INITIAL; capacity <= RUNNER_MAX; capacity *= RUNNER_GROWTH) {
        status = runner_read_fixture(layout, capacity);
        if (status != REPLAY_ERR_CAPACITY)
            return status;
        free(run.replay.steps);
        run.replay.steps = NULL;
    }
    return status;
}

static replay_status_t runner_read_fixture(replay_config_t layout, size_t capacity)
{
    assert(!run.replay.steps);
    assert(capacity <= RUNNER_MAX);
    replay_step_t *steps = calloc(capacity, sizeof(*steps));
    if (!steps)
        return REPLAY_ERR_CAPACITY;
    replay_status_t status = replay_init(&run.replay, steps, capacity, layout);
    if (status != REPLAY_OK) {
        free(steps);
        return status;
    }
    return replay_load(&run.replay, run.file);
}

static bool runner_capture(void)
{
    assert(run.capture);
    assert(run.width > 0 && run.height > 0);
    size_t width = (size_t)run.width;
    size_t height = (size_t)run.height;
    if (width > SIZE_MAX / RUNNER_RGBA / height)
        return false;
    uint8_t *pixels = malloc(width * height * RUNNER_RGBA);
    if (!pixels || render_read_rgba(pixels, run.width, run.height) != RENDER_OK ||
        !render_device_is_ok()) {
        free(pixels);
        return false;
    }
    FILE *file = fopen(run.capture, "wbx");
    bool ok = file && fprintf(file, "P6\n%zu %zu\n%d\n", width, height, UINT8_MAX) > 0;
    for (size_t y = height; ok && y > 0; y--) {
        uint8_t *row = pixels + (y - 1) * width * RUNNER_RGBA;
        for (size_t x = 0; x < width; x++)
            memmove(row + x * RUNNER_RGB, row + x * RUNNER_RGBA, RUNNER_RGB);
        ok = fwrite(row, RUNNER_RGB, width, file) == width;
    }
    free(pixels);
    return file && fclose(file) == 0 && ok;
}

static void runner_string(const char *text)
{
    assert(text);
    size_t len = strlen(text);
    putchar('"');
    for (size_t i = 0; i < len; i++) {
        unsigned char value = (unsigned char)text[i];
        if (value < RUNNER_SPACE)
            printf("\\u%04x", (unsigned)value);
        else {
            if (value == '"' || value == '\\')
                putchar('\\');
            putchar(value);
        }
    }
    putchar('"');
}

static void runner_identity(void)
{
    assert(run.assets && run.config.scene);
    assert(run.config.window);
    const runner_config_t *cfg = &run.config;
    printf("{\"version\":1,\"revision\":");
    runner_string(NN3D_REVISION);
    printf(",\"target\":");
    runner_string(NN3D_TARGET);
    printf(",\"build\":");
    runner_string(NN3D_BUILD);
    printf(",\"device\":");
    runner_string(render_device_name());
    printf(",\"resolution_px\":[%" PRId32 ",%" PRId32 "],\"vsync\":%s,\"scene\":",
           run.width, run.height, window_has_vsync(cfg->window) ? "true" : "false");
    runner_string(cfg->scene);
    printf(",\"assets\":{");
    for (size_t i = 0; i < cfg->asset_count; i++) {
        if (i)
            putchar(',');
        runner_string(cfg->assets[i]);
        printf(":\"%016" PRIx64 "\"", run.assets[i]);
    }
    printf("},\"initial_scene_hash\":\"%016" PRIx64 "\",\"action_ids\":[", run.initial);
    for (size_t i = 0; i < run.count; i++)
        printf("%s%" PRIu32, i ? "," : "", run.ids[i]);
}

static void runner_settings(void)
{
    assert(run.config.simulation_hz);
    const runner_config_t *cfg = &run.config;
    printf("],\"settings\":{\"simulation_hz\":%" PRIu32, cfg->simulation_hz);
    for (size_t i = 0; i < cfg->setting_count; i++) {
        const runner_setting_t *setting = &cfg->settings[i];
        putchar(',');
        runner_string(setting->name);
        putchar(':');
        if (setting->boolean)
            fputs(setting->value != 0 ? "true" : "false", stdout);
        else
            printf("%.17g", setting->value);
    }
}

static bool runner_report(void)
{
    assert(run.samples);
    assert(run.index == run.replay.count);
    runner_identity();
    runner_settings();
    printf("},\"gameplay_hashes\":[");
    for (size_t i = 0; i < run.index; i++)
        printf("%s\"%016" PRIx64 "\"", i ? "," : "", run.samples[i].hash);
    printf("],\"frame_times_ns\":[");
    for (size_t i = 0; i < run.index; i++)
        printf("%s%" PRIu64, i ? "," : "", run.samples[i].duration);
    printf("],\"swap_intervals_ns\":[");
    for (size_t i = 1; i < run.index; i++)
        printf("%s%" PRIu64, i > 1 ? "," : "", run.samples[i].swap - run.samples[i - 1].swap);
    printf("],\"draw_calls\":[");
    for (size_t i = 0; i < run.index; i++)
        printf("%s%" PRIu64, i ? "," : "", run.samples[i].draws);
    printf("],\"triangles\":[");
    for (size_t i = 0; i < run.index; i++)
        printf("%s%" PRIu64, i ? "," : "", run.samples[i].triangles);
    puts("]}");
    return fflush(stdout) == 0 && !ferror(stdout);
}
#endif
