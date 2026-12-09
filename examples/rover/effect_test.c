/* effect_test.c: compares enabled and bypassed renders of a single rover pose. */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "effect_test.h"

enum {
    EFFECT_TEST_WIDTH_PX = 320,
    EFFECT_TEST_HEIGHT_PX = 180,
    EFFECT_TEST_LARGE_SCALE = 2,
    EFFECT_TEST_CHANNELS = 4,
    EFFECT_TEST_FRAME_COUNT = 2,
    EFFECT_TEST_MIN_DARKENING = 4,
    EFFECT_TEST_GREEN = 1,
    EFFECT_TEST_BLUE = 2,
    EFFECT_TEST_MIN_MATCH_PERCENT = 98,
    EFFECT_TEST_PERCENT = 100
};

static const float EFFECT_TEST_BYTE_TOLERANCE = 2.0f;

/* The two images share an allocation. Each holds bytes of bottom-up RGBA. */
typedef struct {
    uint8_t *baseline;
    uint8_t *candidate;
    size_t bytes;
} effect_images_t;

/* Runs the framebuffer comparisons at the given drawable resolution. */
static selftest_status_t effect_test_size(rover_t *rover, int32_t scale);

/* Checks shadow darkening, untouched pixels and exact restoration on bypass. */
static selftest_status_t effect_test_shadow(renderer_t *renderer, effect_images_t images,
                                            render_pass_t pass);

/* Compares the game shader with the independently calculated luminance of the bypass image. */
static selftest_status_t effect_test_post(rover_t *rover, effect_images_t images,
                                          render_pass_t pass);

/* Allows rounding at the framebuffer boundary. Every output colour must be neutral. */
static size_t effect_test_gray_pixels(effect_images_t images);

/* Draws one pass and copies its colour attachment before the next draw. */
static selftest_status_t effect_test_capture(renderer_t *renderer, uint8_t *out,
                                             const render_pass_t *pass);

/* Counts pixels whose red channel darkened. A brighter channel invalidates the effect. */
static size_t effect_test_darkened(effect_images_t images);

selftest_status_t effect_test_run(rover_t *rover)
{
    if (rover == NULL)
        return SELFTEST_ERR_RUN;
    bool had_grayscale = rover->grayscale.shader.program != 0;
    if (rover_enable_grayscale(rover) != ROVER_OK)
        return SELFTEST_ERR_RUN;
    selftest_status_t status = effect_test_size(rover, 1);
    if (status == SELFTEST_OK)
        status = effect_test_size(rover, EFFECT_TEST_LARGE_SCALE);
    if (!had_grayscale)
        render_post_deinit(&rover->grayscale);
    return status;
}

static selftest_status_t effect_test_size(rover_t *rover, int32_t scale)
{
    assert(rover != NULL && scale >= 1 && scale <= EFFECT_TEST_LARGE_SCALE);
    render_pass_t pass = {
        .scene = &rover->scene, .camera = &rover->camera, .sky = &rover->demo.sky,
        .env = demo_env(), .width_px = EFFECT_TEST_WIDTH_PX * scale,
        .height_px = EFFECT_TEST_HEIGHT_PX * scale
    };
    size_t bytes = (size_t)pass.width_px * (size_t)pass.height_px * EFFECT_TEST_CHANNELS;
    uint8_t *storage = calloc(EFFECT_TEST_FRAME_COUNT, bytes);
    if (storage == NULL)
        return SELFTEST_ERR_RUN;
    effect_images_t images = { .baseline = storage, .candidate = storage + bytes, .bytes = bytes };
    selftest_status_t status = effect_test_shadow(&rover->renderer, images, pass);
    if (status == SELFTEST_OK)
        status = effect_test_post(rover, images, pass);
    free(storage);
    return status;
}

static selftest_status_t effect_test_shadow(renderer_t *renderer, effect_images_t images,
                                            render_pass_t pass)
{
    assert(renderer != NULL);
    float strength = pass.env.shadow.strength;
    pass.env.shadow.strength = 0;
    if (effect_test_capture(renderer, images.baseline, &pass) != SELFTEST_OK)
        return SELFTEST_ERR_RUN;
    pass.env.shadow.strength = strength;
    if (effect_test_capture(renderer, images.candidate, &pass) != SELFTEST_OK)
        return SELFTEST_ERR_RUN;
    size_t darker = effect_test_darkened(images);
    printf("Shadow at %d x %d: %zu darker pixels\n", pass.width_px, pass.height_px, darker);
    if (darker == 0 || darker >= images.bytes / EFFECT_TEST_CHANNELS)
        return SELFTEST_ERR_PICTURE;
    pass.env.shadow.strength = 0;
    if (effect_test_capture(renderer, images.candidate, &pass) != SELFTEST_OK)
        return SELFTEST_ERR_RUN;
    if (memcmp(images.baseline, images.candidate, images.bytes) != 0)
        return SELFTEST_ERR_PICTURE;
    return SELFTEST_OK;
}

static selftest_status_t effect_test_post(rover_t *rover, effect_images_t images,
                                          render_pass_t pass)
{
    assert(rover != NULL);
    if (effect_test_capture(&rover->renderer, images.baseline, &pass) != SELFTEST_OK)
        return SELFTEST_ERR_RUN;
    pass.post = &rover->grayscale;
    if (effect_test_capture(&rover->renderer, images.candidate, &pass) != SELFTEST_OK)
        return SELFTEST_ERR_RUN;
    size_t matches = effect_test_gray_pixels(images);
    size_t pixels = images.bytes / EFFECT_TEST_CHANNELS;
    printf("Grayscale at %d x %d: %zu/%zu matched\n", pass.width_px, pass.height_px,
           matches, pixels);
    if (matches * EFFECT_TEST_PERCENT < pixels * EFFECT_TEST_MIN_MATCH_PERCENT)
        return SELFTEST_ERR_PICTURE;
    pass.post = NULL;
    if (effect_test_capture(&rover->renderer, images.candidate, &pass) != SELFTEST_OK)
        return SELFTEST_ERR_RUN;
    if (memcmp(images.baseline, images.candidate, images.bytes) != 0)
        return SELFTEST_ERR_PICTURE;
    return SELFTEST_OK;
}

static size_t effect_test_gray_pixels(effect_images_t images)
{
    assert(images.baseline != NULL && images.candidate != NULL);
    /* Rec. 709 luminance of the unprocessed scene. */
    static const vec3_t weights = { .x = 0.2126f, .y = 0.7152f, .z = 0.0722f };
    size_t matches = 0;
    for (size_t idx = 0; idx < images.bytes; idx += EFFECT_TEST_CHANNELS) {
        const uint8_t *color = &images.baseline[idx];
        const uint8_t *gray = &images.candidate[idx];
        if (gray[0] != gray[EFFECT_TEST_GREEN] || gray[0] != gray[EFFECT_TEST_BLUE])
            return 0;
        vec3_t rgb = vec_make(color[0], color[EFFECT_TEST_GREEN], color[EFFECT_TEST_BLUE]);
        if (fabsf((float)gray[0] - vec_dot(weights, rgb)) <= EFFECT_TEST_BYTE_TOLERANCE)
            matches++;
    }
    return matches;
}

static selftest_status_t effect_test_capture(renderer_t *renderer, uint8_t *out,
                                             const render_pass_t *pass)
{
    assert(renderer != NULL && out != NULL && pass != NULL);
    if (render_draw(renderer, pass) != RENDER_OK)
        return SELFTEST_ERR_RUN;
    if (render_read_rgba(out, pass->width_px, pass->height_px) != RENDER_OK)
        return SELFTEST_ERR_RUN;
    return SELFTEST_OK;
}

static size_t effect_test_darkened(effect_images_t images)
{
    assert(images.baseline != NULL && images.candidate != NULL);
    size_t darker = 0;
    for (size_t idx = 0; idx < images.bytes; idx += EFFECT_TEST_CHANNELS) {
        int32_t change = images.baseline[idx] - images.candidate[idx];
        if (change < 0)
            return 0;
        if (change >= EFFECT_TEST_MIN_DARKENING)
            darker++;
    }
    return darker;
}
