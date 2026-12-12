/* Checks each renderer switch against the same bypass image at a fixed camera pose. */

#include <assert.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "gpu.h"

typedef struct {
    const char *name;
    unsigned effect;
} gpu_switch_t;

/* Each row enables just one feature. GPU_OFF is their common bypass. */
static const gpu_switch_t GPU_SWITCHES[] = {
    { "shadows", GPU_SHADOW }, { "fog", GPU_FOG }, { "post-processing", GPU_POST }
};

typedef struct {
    size_t x;
    size_t y;
    size_t width;
    size_t height;
} gpu_patch_t;

/* Bottom-left coordinates. The crest patch straddles the terrain silhouette. */
static const gpu_patch_t GPU_SLOPE = { .x = 65, .y = 63, .width = 28, .height = 12 };
static const gpu_patch_t GPU_CREST = { .x = 52, .y = 99, .width = 42, .height = 36 };
static const vec3_t GPU_LUMA = { 0.2126f, 0.7152f, 0.0722f };

/* Compare the exact same receiver and occluder after a world translation. */
static gpu_status_t gpu_check_cascades(game_t *game);

/* Exercises every switch, then restores bypass at this viewport size. */
static gpu_status_t gpu_check_size(game_t *game, unsigned divisor);

/* Checks every submission counter from the bypass capture, including disabled GPU timing. */
static bool gpu_check_bypass_stats(const perf_render_t *stats);

/* Reports the actual and expected values of one named bypass metric. */
static bool gpu_expect_count(const char *label, uint64_t actual, uint64_t expected);

/* Checks one independent enabled capture against the previously captured bypass. */
static gpu_status_t gpu_check_switch(game_t *game, gpu_switch_t feature, unsigned divisor);

/* Checks that a named metric meets its condition. Logs the measured count on every platform. */
static bool gpu_report(const char *label, bool passed, size_t count);

/* Counts unequal RGBA pixels over the active part of the frame. */
static size_t gpu_changed(const gpu_frame_t *before, const gpu_frame_t *after, size_t count);

/* Counts shadow-acne pixels in the projected subrectangle, scaled with the viewport. */
static size_t gpu_patch_changes(const game_t *game, gpu_patch_t patch, unsigned divisor);

/* Checks open receivers and a sample of the block's cast shadow. */
static bool gpu_check_shadow(const game_t *game, unsigned divisor);

/* Counts pixels that got brighter under a shadow. Only direct light may be removed. */
static size_t gpu_brighter_pixels(const game_t *game, size_t count);

/* Counts pixels whose neutral output disagrees with Rec. 709 luminance. */
static size_t gpu_gray_errors(const game_t *game, size_t count);

/* Reports the contents of the bypass image to reject a clear-only render. */
static bool gpu_has_geometry(const gpu_frame_t *frame, size_t count);

gpu_status_t gpu_check_switches(game_t *game)
{
    if (game == NULL)
        return GPU_ERR_ARG;
    /* The second size forces reallocation of the post framebuffer. */
    gpu_status_t full = gpu_check_size(game, 1);
    gpu_status_t half = gpu_check_size(game, GPU_HALF_SIZE_DIVISOR);
    if (full != GPU_OK || half != GPU_OK)
        return full != GPU_OK ? full : half;
    return gpu_check_cascades(game);
}

static gpu_status_t gpu_check_size(game_t *game, unsigned divisor)
{
    assert(game != NULL && divisor > 0);
    printf("Viewport %u x %u\n", GPU_WIDTH / divisor, GPU_HEIGHT / divisor);
    gpu_status_t status = gpu_capture(game, &game->baseline, GPU_OFF, divisor);
    if (status != GPU_OK)
        return status;
    bool counters = gpu_check_bypass_stats(&game->renderer.stats);
    size_t pixels = GPU_PIXELS / (divisor * divisor);
    bool geometry = gpu_has_geometry(&game->baseline, pixels);
    gpu_status_t verdict = counters && geometry ? GPU_OK : GPU_ERR_PICTURE;
    for (size_t i = 0; i < sizeof(GPU_SWITCHES) / sizeof(GPU_SWITCHES[0]); i++) {
        status = gpu_check_switch(game, GPU_SWITCHES[i], divisor);
        if (status != GPU_OK) {
            fprintf(stderr, "FAIL %s at divisor %u (status %d)\n",
                    GPU_SWITCHES[i].name, divisor, status);
            verdict = status;
        }
    }
    return verdict;
}

static bool gpu_check_bypass_stats(const perf_render_t *stats)
{
    assert(stats != NULL);
    bool draws = gpu_expect_count("draw calls", stats->draw_calls, 2);
    bool triangles = gpu_expect_count("triangles", stats->triangles, 24);
    bool programs = gpu_expect_count("program binds", stats->program_binds, 1);
    bool textures = gpu_expect_count("texture binds", stats->texture_binds, 2);
    bool timing = gpu_expect_count("GPU timing available", stats->gpu_available, 0);
    return draws && triangles && programs && textures && timing;
}

static bool gpu_expect_count(const char *label, uint64_t actual, uint64_t expected)
{
    assert(label != NULL);
    bool passed = actual == expected;
    printf("%s all off, %s (got %" PRIu64 ", expected %" PRIu64 ")\n",
           passed ? "PASS" : "FAIL", label, actual, expected);
    return passed;
}

static gpu_status_t gpu_check_switch(game_t *game, gpu_switch_t feature, unsigned divisor)
{
    assert(game != NULL && divisor > 0);
    gpu_status_t status = gpu_capture(game, &game->candidate, feature.effect, divisor);
    if (status != GPU_OK)
        return status;
    size_t pixels = GPU_PIXELS / (divisor * divisor);
    size_t changed = gpu_changed(&game->baseline, &game->candidate, pixels);
    bool passed = gpu_report(feature.name, changed > 0, changed);
    if (feature.effect == GPU_SHADOW)
        passed = gpu_check_shadow(game, divisor) && passed;
    if (feature.effect == GPU_POST) {
        size_t errors = gpu_gray_errors(game, pixels);
        passed = gpu_report("grayscale mismatches", errors == 0, errors) && passed;
    }
    status = gpu_capture(game, &game->candidate, GPU_OFF, divisor);
    if (status != GPU_OK)
        return status;
    size_t residual = gpu_changed(&game->baseline, &game->candidate, pixels);
    bool restored = gpu_report("repeat after bypass", residual == 0, residual);
    return passed && restored ? GPU_OK : GPU_ERR_PICTURE;
}

static bool gpu_report(const char *label, bool passed, size_t count)
{
    printf("%s %s (%zu)\n", passed ? "PASS" : "FAIL", label, count);
    return passed;
}

static size_t gpu_changed(const gpu_frame_t *before, const gpu_frame_t *after, size_t count)
{
    assert(before != NULL && after != NULL && count <= GPU_PIXELS);
    size_t changed = 0;
    for (size_t i = 0; i < count; i++) {
        if (memcmp(before->pixels[i], after->pixels[i], GPU_RGBA) != 0)
            changed++;
    }
    return changed;
}

static size_t gpu_patch_changes(const game_t *game, gpu_patch_t patch, unsigned divisor)
{
    assert(game != NULL && divisor > 0);
    size_t changes = 0;
    for (size_t y = patch.y / divisor; y < (patch.y + patch.height) / divisor; y++) {
        for (size_t x = patch.x / divisor; x < (patch.x + patch.width) / divisor; x++) {
            size_t idx = y * (GPU_WIDTH / divisor) + x;
            if (memcmp(game->baseline.pixels[idx], game->candidate.pixels[idx], GPU_RGBA) != 0)
                changes++;
        }
    }
    return changes;
}

static bool gpu_check_shadow(const game_t *game, unsigned divisor)
{
    assert(game != NULL && divisor > 0);
    size_t slope = gpu_patch_changes(game, GPU_SLOPE, divisor);
    size_t crest = gpu_patch_changes(game, GPU_CREST, divisor);
    bool open = gpu_report("open slope changes", slope == 0, slope);
    bool edge = gpu_report("crest changes", crest == 0, crest);
    size_t sample = (90 / divisor) * (GPU_WIDTH / divisor) + 188 / divisor;
    int32_t drop = game->baseline.pixels[sample][0] - game->candidate.pixels[sample][0];
    bool shade = gpu_report("cast shadow red drop", drop >= 4, drop > 0 ? (size_t)drop : 0);
    size_t brighter = gpu_brighter_pixels(game, GPU_PIXELS / (divisor * divisor));
    bool darkened = gpu_report("pixels brightened by shadows", brighter == 0, brighter);
    return open && edge && shade && darkened;
}

static size_t gpu_brighter_pixels(const game_t *game, size_t count)
{
    assert(game != NULL && count <= GPU_PIXELS);
    size_t brighter = 0;
    for (size_t i = 0; i < count; i++) {
        const uint8_t *before = game->baseline.pixels[i];
        const uint8_t *after = game->candidate.pixels[i];
        if (after[0] > before[0] || after[1] > before[1] || after[2] > before[2])
            brighter++;
    }
    return brighter;
}

static size_t gpu_gray_errors(const game_t *game, size_t count)
{
    assert(game != NULL && count <= GPU_PIXELS);
    size_t errors = 0;
    for (size_t i = 0; i < count; i++) {
        const uint8_t *rgb = game->baseline.pixels[i];
        const uint8_t *gray = game->candidate.pixels[i];
        float expected = vec_dot(GPU_LUMA, vec_make(rgb[0], rgb[1], rgb[2]));
        if (gray[0] != gray[1] || gray[0] != gray[2] || fabsf(gray[0] - expected) > 2)
            errors++;
    }
    return errors;
}

static bool gpu_has_geometry(const gpu_frame_t *frame, size_t count)
{
    assert(frame != NULL && count > 0 && count <= GPU_PIXELS);
    const uint8_t *sky = frame->pixels[count - 1];
    size_t foreground = 0;
    for (size_t i = 0; i < count; i++) {
        if (memcmp(frame->pixels[i], sky, GPU_RGBA) != 0)
            foreground++;
    }
    return gpu_report("all off, foreground pixels", foreground > 0, foreground);
}

static gpu_status_t gpu_check_cascades(game_t *game)
{
    const unsigned effects = GPU_SHADOW | GPU_CASCADES;
    gpu_status_t status = GPU_OK;
    mat4_t shift = mat_translate(vec_make(200, 0, 0));
    for (unsigned step = 0; step < 2; ++step) {
        if (step) {
            for (size_t i = 0; i < game->scene.count; ++i) {
                scene_node_t *node = &game->scene.nodes[i];
                if (node->occupied)
                    node->world = mat_mul(shift, node->world);
            }
        }
        status = gpu_capture(game, &game->baseline, GPU_OFF, 1);
        if (status != GPU_OK)
            break;
        status = gpu_capture(game, &game->candidate, effects, 1);
        if (status != GPU_OK)
            break;
        printf("Cascade offset %u m, draws %" PRIu64 ", triangles %" PRIu64 "\n",
               step * 200, (uint64_t)game->renderer.stats.draw_calls,
               (uint64_t)game->renderer.stats.triangles);
        if (!gpu_check_shadow(game, 1)) {
            status = GPU_ERR_PICTURE;
            break;
        }
        status = gpu_capture(game, &game->baseline, effects | GPU_CASCADE_TINT, 1);
        if (status != GPU_OK)
            break;
        if (!memcmp(&game->candidate, &game->baseline, sizeof(game->candidate))) {
            status = GPU_ERR_PICTURE;
            break;
        }
    }
    scene_update(&game->scene);
    return status;
}
