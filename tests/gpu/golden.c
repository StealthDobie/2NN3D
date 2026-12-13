/* Compares an opaque reference with an RGBA readback and writes a visible error map. */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu.h"

enum {
    GOLDEN_SOFT_DELTA = 1,
    GOLDEN_HARD_DELTA = 8,
    GOLDEN_PIXEL_BUDGET = 24,
    GOLDEN_DIFF_GAIN = 16,
    GOLDEN_ALPHA = 3,
    GOLDEN_HEADER_BYTES = 32
};

#define GOLDEN_DRIVER "llvmpipe"

/* Keep each capture paired with all of its file names. */
typedef struct {
    gpu_day_case_t which;
    const char *reference;
    const char *recording;
    const char *difference;
} golden_case_t;

static const golden_case_t GOLDEN_CASES[] = {
    {.which = GPU_DAY_OFF, .reference = "assets/llvmpipe.ppm",
     .recording = "llvmpipe-new.ppm", .difference = "llvmpipe-diff.ppm"},
    {.which = GPU_DAY_NOON, .reference = "assets/noon.ppm",
     .recording = "noon-new.ppm", .difference = "noon-diff.ppm"},
    {.which = GPU_DAY_MIDNIGHT, .reference = "assets/midnight.ppm",
     .recording = "midnight-new.ppm", .difference = "midnight-diff.ppm"}
};

/* The checked-in P6 file uses this canonical header and top-down RGB rows. */
typedef struct {
    uint8_t pixels[GPU_HEIGHT][GPU_WIDTH][GPU_RGB];
} golden_image_t;

typedef struct {
    unsigned maximum;
    size_t above_soft_limit;
} golden_difference_t;

/* Identifies the desktop reference driver. An explicit llvmpipe request must be honored. */
static gpu_status_t golden_detect_driver(bool *out_llvmpipe);

/* Capture the requested case in the fixture's candidate buffer, propagating render errors. */
static gpu_status_t golden_capture(game_t *game, gpu_day_case_t which);

/* Run the selected file operation with a borrowed top-down image for one captured case. */
static gpu_status_t golden_process(game_t *game, golden_image_t *image, bool llvmpipe,
                                   const golden_case_t *paths);

/* Writes the capture to a review copy. A non-opaque capture cannot be represented. */
static gpu_status_t golden_record(golden_image_t *image, const gpu_frame_t *frame,
                                  const char *path);

/* Enforces both thresholds if strict, otherwise reports an advisory mismatch. */
static gpu_status_t golden_compare(golden_image_t *image, const gpu_frame_t *frame, bool strict,
                                   const char *path);

/* Reads exactly one canonical PPM into image. */
static gpu_status_t golden_read(golden_image_t *image, const char *reference);

/* Saves one canonical PPM. Reports deferred close errors as write failures. */
static gpu_status_t golden_write(const golden_image_t *image, const char *path);

/* Writes the dimension-dependent P6 header into caller space. Returns its byte count. */
static size_t golden_header(char *out, size_t capacity);

/* Replaces each reference pixel with its amplified absolute error while collecting the maxima. */
static golden_difference_t golden_measure(golden_image_t *image, const gpu_frame_t *frame);

/* Replaces an RGB pixel with the amplified error, including the implicit opaque alpha. */
static unsigned golden_pixel(uint8_t *reference, const uint8_t *actual);

gpu_status_t gpu_check_golden(game_t *game)
{
    if (game == NULL)
        return GPU_ERR_ARG;
    bool llvmpipe = false;
    gpu_status_t status = golden_detect_driver(&llvmpipe);
    if (status != GPU_OK)
        return status;
    golden_image_t *image = malloc(sizeof(*image));
    if (image == NULL)
        return GPU_ERR_ALLOC;
    for (size_t i = 0; i < sizeof(GOLDEN_CASES) / sizeof(GOLDEN_CASES[0]); i++) {
        const golden_case_t *entry = &GOLDEN_CASES[i];
        status = golden_capture(game, entry->which);
        if (status != GPU_OK)
            break;
        status = golden_process(game, image, llvmpipe, entry);
        if (status != GPU_OK)
            break;
    }
    free(image);
    return status;
}

static gpu_status_t golden_detect_driver(bool *out_llvmpipe)
{
    assert(out_llvmpipe != NULL);
#ifdef __EMSCRIPTEN__
    *out_llvmpipe = false;
#else
    const char *actual = render_device_name();
    *out_llvmpipe = strstr(actual, GOLDEN_DRIVER) != NULL;
    const char *requested = getenv("GALLIUM_DRIVER");
    if (requested != NULL && strcmp(requested, GOLDEN_DRIVER) == 0 && !*out_llvmpipe) {
        fprintf(stderr, "FAIL requested %s but GL reports '%s'\n", requested, actual);
        return GPU_ERR_RENDER;
    }
#endif
    return GPU_OK;
}

static gpu_status_t golden_capture(game_t *game, gpu_day_case_t which)
{
    assert(game != NULL);
    if (which == GPU_DAY_OFF)
        return gpu_capture(game, &game->candidate, GPU_SHADOW | GPU_FOG, 1);
    return gpu_day_capture(game, &game->candidate, which);
}

static gpu_status_t golden_process(game_t *game, golden_image_t *image, bool llvmpipe,
                                   const golden_case_t *paths)
{
    assert(game && image && paths);
    if (game->write_golden) {
        if (!llvmpipe) {
            fprintf(stderr, "FAIL recording requires desktop Mesa llvmpipe\n");
            return GPU_ERR_ARG;
        }
        return golden_record(image, &game->candidate, paths->recording);
    }
    gpu_status_t status = golden_read(image, paths->reference);
    if (status != GPU_OK) {
        fprintf(stderr, "FAIL reading %s\n", paths->reference);
        return status;
    }
    printf("%s ", paths->reference);
    return golden_compare(image, &game->candidate, llvmpipe || game->strict, paths->difference);
}

static gpu_status_t golden_record(golden_image_t *image, const gpu_frame_t *frame,
                                  const char *path)
{
    assert(image != NULL && frame != NULL);
    for (size_t idx = 0; idx < GPU_PIXELS; idx++) {
        if (frame->pixels[idx][GOLDEN_ALPHA] != UINT8_MAX)
            return GPU_ERR_PICTURE;
        size_t row = GPU_HEIGHT - 1 - idx / GPU_WIDTH;
        memcpy(image->pixels[row][idx % GPU_WIDTH], frame->pixels[idx], GPU_RGB);
    }
    printf("Recording %s\n", path);
    return golden_write(image, path);
}

static gpu_status_t golden_compare(golden_image_t *image, const gpu_frame_t *frame, bool strict,
                                   const char *path)
{
    golden_difference_t difference = golden_measure(image, frame);
    bool within = difference.maximum <= GOLDEN_HARD_DELTA &&
                  difference.above_soft_limit <= GOLDEN_PIXEL_BUDGET;
    const char *mismatch = strict ? "FAIL" : "WARN";
    printf("%s golden (%s): max channel delta %u, %zu pixels above %d\n",
           within ? "PASS" : mismatch, strict ? "strict" : "advisory",
           difference.maximum, difference.above_soft_limit, GOLDEN_SOFT_DELTA);
    if (within || !strict)
        return GPU_OK;
    printf("Writing %s\n", path);
    gpu_status_t status = golden_write(image, path);
    if (status != GPU_OK)
        return status;
    return GPU_ERR_PICTURE;
}

static gpu_status_t golden_read(golden_image_t *image, const char *reference)
{
    assert(image != NULL);
    char path[PATH_BYTES] = {0};
    gpu_status_t status = gpu_asset_path(path, sizeof(path), reference);
    if (status != GPU_OK)
        return status;
    FILE *file = fopen(path, "rb");
    if (file == NULL)
        return GPU_ERR_FILE;
    char expected[GOLDEN_HEADER_BYTES] = {0};
    size_t len = golden_header(expected, sizeof(expected));
    char header[sizeof(expected)] = {0};
    bool valid = fread(header, 1, len, file) == len && memcmp(header, expected, len) == 0;
    bool complete = valid && fread(image->pixels, 1, sizeof(image->pixels), file)
                             == sizeof(image->pixels) && fgetc(file) == EOF && !ferror(file);
    bool closed = fclose(file) == 0;
    return complete && closed ? GPU_OK : GPU_ERR_FILE;
}

static gpu_status_t golden_write(const golden_image_t *image, const char *path)
{
    assert(image != NULL && path != NULL);
    FILE *file = fopen(path, "wb");
    if (file == NULL)
        return GPU_ERR_FILE;
    char header[GOLDEN_HEADER_BYTES] = {0};
    size_t len = golden_header(header, sizeof(header));
    bool wrote = fwrite(header, 1, len, file) == len &&
                 fwrite(image->pixels, 1, sizeof(image->pixels), file) == sizeof(image->pixels);
    bool closed = fclose(file) == 0;
    return wrote && closed ? GPU_OK : GPU_ERR_FILE;
}

static size_t golden_header(char *out, size_t capacity)
{
    assert(out != NULL);
    int len = snprintf(out, capacity, "P6\n%d %d\n%d\n", GPU_WIDTH, GPU_HEIGHT, UINT8_MAX);
    assert(len > 0 && (size_t)len < capacity);
    return (size_t)len;
}

static golden_difference_t golden_measure(golden_image_t *image, const gpu_frame_t *frame)
{
    assert(image != NULL && frame != NULL);
    golden_difference_t result = {0};
    for (size_t idx = 0; idx < GPU_PIXELS; idx++) {
        size_t row = GPU_HEIGHT - 1 - idx / GPU_WIDTH;
        unsigned delta = golden_pixel(image->pixels[row][idx % GPU_WIDTH], frame->pixels[idx]);
        if (delta > result.maximum)
            result.maximum = delta;
        if (delta > GOLDEN_SOFT_DELTA)
            result.above_soft_limit++;
    }
    return result;
}

static unsigned golden_pixel(uint8_t *reference, const uint8_t *actual)
{
    assert(reference != NULL && actual != NULL);
    unsigned alpha = (unsigned)UINT8_MAX - actual[GOLDEN_ALPHA];
    unsigned maximum = alpha;
    for (size_t channel = 0; channel < GPU_RGB; channel++) {
        unsigned delta = (unsigned)abs(reference[channel] - actual[channel]);
        unsigned visible = (delta > alpha ? delta : alpha) * GOLDEN_DIFF_GAIN;
        reference[channel] = (uint8_t)(visible > UINT8_MAX ? UINT8_MAX : visible);
        if (delta > maximum)
            maximum = delta;
    }
    return maximum;
}
