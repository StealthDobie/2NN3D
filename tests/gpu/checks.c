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
    { "shadows", GPU_SHADOW }, { "fog", GPU_FOG }, { "post-processing", GPU_POST },
    { "MSAA", GPU_MSAA }, { "FXAA", GPU_FXAA }, { "anisotropy", GPU_ANISOTROPY }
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
static const gpu_patch_t GPU_SKY = { .x = 16, .y = 154, .width = 50, .height = 16 };
static const gpu_patch_t GPU_BOX_EDGE = { .x = 144, .y = 86, .width = 10, .height = 22 };
static const vec3_t GPU_LUMA = { 0.2126f, 0.7152f, 0.0722f };

/* Exercises every switch, then restores bypass at this viewport size. */
static gpu_status_t gpu_check_size(game_t *game, unsigned divisor);

/* Checks every submission counter from the bypass capture, including disabled GPU timing. */
static bool gpu_check_bypass_stats(const perf_render_t *stats, bool resize);

/* Reports the actual and expected values of one named bypass metric. */
static bool gpu_expect_count(const char *label, uint64_t actual, uint64_t expected);

/* Checks one independent enabled capture against the previously captured bypass. */
static gpu_status_t gpu_check_switch(game_t *game, gpu_switch_t feature, unsigned divisor);

/* Compare the block's left silhouette with the two solid colours on either side. */
static bool gpu_check_msaa(const game_t *game, unsigned divisor);

/* Set, clamp and read back anisotropy on the fixture's mipmapped white texture. */
static bool gpu_check_anisotropy(texture_t texture);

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
    gpu_status_t bloom = gpu_check_bloom(game);
    if (bloom != GPU_OK)
        return bloom;
    gpu_status_t output = gpu_check_output(game);
    if (output != GPU_OK)
        return output;
    /* The second size forces reallocation of the post framebuffer. */
    gpu_status_t full = gpu_check_size(game, 1);
    gpu_status_t half = gpu_check_size(game, GPU_HALF_SIZE_DIVISOR);
    return full != GPU_OK ? full : half;
}

static gpu_status_t gpu_check_size(game_t *game, unsigned divisor)
{
    assert(game != NULL && divisor > 0);
    printf("Viewport %u x %u\n", GPU_WIDTH / divisor, GPU_HEIGHT / divisor);
    const render_target_t *target = &game->renderer.scene_target;
    bool resize = target->width_px != GPU_WIDTH / (int32_t)divisor ||
                  target->floating != game->renderer.float_supported;
    gpu_status_t status = gpu_capture(game, &game->baseline, GPU_OFF, divisor);
    if (status != GPU_OK)
        return status;
    bool counters = gpu_check_bypass_stats(&game->renderer.stats, resize);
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

static bool gpu_check_bypass_stats(const perf_render_t *stats, bool resize)
{
    assert(stats != NULL);
    bool draws = gpu_expect_count("draw calls", stats->draw_calls, 3);
    bool triangles = gpu_expect_count("triangles", stats->triangles, 25);
    bool programs = gpu_expect_count("program binds", stats->program_binds, 2);
    bool textures = gpu_expect_count("texture binds", stats->texture_binds, resize ? 5u : 4u);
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
    bool anisotropy = feature.effect == GPU_ANISOTROPY;
    bool passed = !anisotropy || gpu_check_anisotropy(game->white);
    gpu_status_t status = gpu_capture(game, &game->candidate, feature.effect, divisor);
    if (anisotropy && (texture_set_anisotropy(game->white, 0) != TEXTURE_OK ||
                       texture_anisotropy(game->white) != 1))
        return GPU_ERR_RENDER;
    if (status != GPU_OK)
        return status;
    size_t pixels = GPU_PIXELS / (divisor * divisor);
    size_t changed = gpu_changed(&game->baseline, &game->candidate, pixels);
    /* The white texture is constant. Filtering it must not change the image. */
    bool same = anisotropy || (feature.effect == GPU_MSAA && !game->renderer.scene_samples);
    passed = gpu_report(feature.name, same ? changed == 0 : changed > 0, changed) && passed;
    if (feature.effect == GPU_MSAA)
        passed = gpu_check_msaa(game, divisor) && passed;
    if (feature.effect == GPU_FXAA) {
        size_t flat = gpu_patch_changes(game, GPU_SKY, divisor);
        passed = gpu_report("FXAA changes below 10%", changed < pixels / 10, changed) && passed;
        passed = gpu_report("FXAA flat sky changes", flat == 0, flat) && passed;
    }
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
    if (game->renderer.scene_samples || !render_device_ok())
        return GPU_ERR_RENDER;
    return passed && restored ? GPU_OK : GPU_ERR_PICTURE;
}

static bool gpu_check_msaa(const game_t *game, unsigned divisor)
{
    int32_t samples = game->renderer.scene_samples;
    int32_t limit = game->renderer.max_samples;
    bool clean = render_device_ok();
    printf("MSAA request 4, GL_SAMPLES %d, GL_MAX_SAMPLES %d, GL error %s\n",
           (int)samples, (int)limit, clean ? "none" : "present");
    if (!clean || samples > limit)
        return false;
    if (limit < RENDER_MSAA_2X)
        return samples == 0;
    if (!samples) {
        printf("SKIP MSAA silhouette, no compatible sample count for scene format\n");
        return game->renderer.scene_target.floating;
    }
    if (limit >= RENDER_MSAA_4X && samples != RENDER_MSAA_4X &&
        !game->renderer.scene_target.floating)
        return false;
    size_t off = 0, on = 0;
    size_t left = GPU_BOX_EDGE.x / divisor;
    size_t right = (GPU_BOX_EDGE.x + GPU_BOX_EDGE.width) / divisor;
    size_t bottom = GPU_BOX_EDGE.y / divisor;
    size_t top = (GPU_BOX_EDGE.y + GPU_BOX_EDGE.height) / divisor;
    for (size_t y = bottom; y < top; y++) {
        size_t row = y * (GPU_WIDTH / divisor);
        /* The ground is green, the block red. Leave margin for display dither. */
        int hi = game->baseline.pixels[row + left][1] - 2;
        int lo = game->baseline.pixels[row + right][1] + 2;
        if (hi <= lo)
            return false;
        for (size_t x = left; x < right; x++) {
            int a = game->baseline.pixels[row + x][1];
            int b = game->candidate.pixels[row + x][1];
            off += a > lo && a < hi;
            on += b > lo && b < hi;
        }
    }
    bool hard = gpu_report("intermediate box pixels off", off == 0, off);
    bool mixed = gpu_report("intermediate box pixels on", on > 0, on);
    return hard && mixed;
}

static bool gpu_check_anisotropy(texture_t texture)
{
    float limit = texture_anisotropy_limit();
    if (texture_anisotropy(texture) != 1 ||
        texture_set_anisotropy(texture, -1) != TEXTURE_ERR_ARG ||
        texture_set_anisotropy(texture, NAN) != TEXTURE_ERR_ARG ||
        texture_set_anisotropy(texture_empty(), 1) != TEXTURE_ERR_ARG ||
        texture_set_anisotropy(texture, limit + 1) != TEXTURE_OK ||
        texture_anisotropy(texture) != limit ||
        texture_set_anisotropy(texture, 8) != TEXTURE_OK)
        return false;
    float actual = texture_anisotropy(texture);
    printf("anisotropy request 8, limit %.1f, readback %.1f%s\n", limit, actual,
           limit == 1 ? " (extension unavailable)" : "");
    return actual == fminf(8, limit) && render_device_ok();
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
        /* A clear-only frame may vary by one code after display dithering. */
        for (size_t c = 0; c < GPU_RGB; c++) {
            int difference = frame->pixels[i][c] - sky[c];
            if (difference < -1 || difference > 1) {
                foreground++;
                break;
            }
        }
    }
    return gpu_report("all off, foreground pixels", foreground > 0, foreground);
}
