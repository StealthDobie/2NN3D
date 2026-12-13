/* Builds the performance readout from bounded decimal strings and caller-owned HUD storage. */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "nn3d/perf.h"

enum {
    PERF_OVERLAY_ROWS = 5,
    PERF_ROW_PARTS = 7,
    PERF_LINE_HEIGHT = HUD_ROWS + 2,
    PERF_DECIMAL_BASE = 10,
    PERF_DECIMAL_BYTES = 22, /* 20 digits of a uint64_t, a point, and the terminator. */
    PERF_MS_PLACES = 2,
    PERF_FPS_PLACES = 1,
    PERF_RATE_PLACES = 2,
    PERF_ERROR_PLACES = 6
};
static const char PERF_UNAVAILABLE[] = "N/A";
static const double PERF_NS_PER_HUNDREDTH_MS = 10000.0;
static const double PERF_TENTH_FPS_NUMERATOR = 1.0e10;
static const double PERF_RATE_SCALE = 100.0;
static const double PERF_ERROR_SCALE = 1.0e6;

typedef struct {
    char text[PERF_DECIMAL_BYTES];
} perf_decimal_t;

/* Add complete rows to the caller's batch or roll back the starting count. */
static perf_status_t perf_append_rows(hud_batch_t *batch,
                                      const char *rows[][PERF_ROW_PARTS],
                                      const perf_render_t *draw, hud_text_style_t style);

/* Format the three optional post times at the next row. Rollback belongs to the caller. */
static perf_status_t perf_append_stages(hud_batch_t *batch, const perf_render_t *draw,
                                        hud_text_style_t style);

/* Rounds a nonnegative measurement to the display precision without overflowing a cast. */
static uint64_t perf_round(double value);

/* Writes a fixed-point decimal without libc floating-point formatting or heap storage. */
static perf_decimal_t perf_decimal(uint64_t scaled, size_t fraction);

/* Formats a duration in milliseconds with two digits after the decimal point. */
static perf_decimal_t perf_milliseconds(double ns);

/* Appends adjacent text runs at the row origin. The caller rolls back the batch on error. */
static perf_status_t perf_append_row(hud_batch_t *batch, const char *const *parts,
                                     hud_text_style_t style);

perf_status_t perf_format_stages(char *out, size_t capacity, const perf_render_t *draw)
{
    if (out == NULL || draw == NULL)
        return PERF_ERR_ARG;
    perf_decimal_t times[PERF_POST_GROUPS] = {0};
    const char *labels[PERF_POST_GROUPS] = {0};
    for (size_t i = 0; i < PERF_POST_GROUPS; i++) {
        times[i] = perf_milliseconds((double)draw->stages[i].ns);
        labels[i] = draw->stages[i].available ? times[i].text : PERF_UNAVAILABLE;
    }
    char row[HUD_MAX_CHARS + 1] = {0};
    int length = snprintf(row, sizeof(row), "BLOOM %s OUT %s FX %s MS",
                          labels[PERF_BLOOM], labels[PERF_OUTPUT], labels[PERF_EFFECTS]);
    if (length < 0 || (size_t)length >= sizeof(row) || (size_t)length >= capacity)
        return PERF_ERR_CAPACITY;
    memcpy(out, row, (size_t)length + 1);
    return PERF_OK;
}

perf_status_t perf_build_overlay(hud_batch_t *batch, const perf_summary_t *summary,
                                 hud_text_style_t style)
{
    if (batch == NULL || summary == NULL || !isfinite(summary->mean_ns) || summary->mean_ns < 0)
        return PERF_ERR_ARG;
    const perf_frame_t *frame = &summary->latest;
    if (frame->scope_ns[PERF_PRESENT] > frame->total_ns)
        return PERF_ERR_ARG;
    const perf_render_t *draw = &frame->render;
    uint64_t cpu_ns = frame->total_ns - frame->scope_ns[PERF_PRESENT];
    perf_decimal_t mean = perf_milliseconds(summary->mean_ns);
    perf_decimal_t p99 = perf_milliseconds((double)summary->p99_ns);
    perf_decimal_t worst = perf_milliseconds((double)summary->worst_ns);
    double rate = summary->mean_ns > 0 ? PERF_TENTH_FPS_NUMERATOR / summary->mean_ns : 0;
    perf_decimal_t fps = perf_decimal(perf_round(rate), PERF_FPS_PLACES);
    perf_decimal_t steps = perf_decimal(frame->fixed_steps, 0);
    perf_decimal_t cpu = perf_milliseconds((double)cpu_ns);
    perf_decimal_t gpu = perf_milliseconds((double)draw->gpu_ns);
    perf_decimal_t calls = perf_decimal(draw->draw_calls, 0);
    perf_decimal_t triangles = perf_decimal(draw->triangles, 0);
    perf_decimal_t instances = perf_decimal(draw->instances_drawn, 0);
    perf_decimal_t cells = perf_decimal(draw->cells_visible, 0);
    const char *rows[PERF_OVERLAY_ROWS][PERF_ROW_PARTS] = {
        { "MEAN ", mean.text, " P99 ", p99.text, " WORST ", worst.text, " MS" },
        { "FPS ", fps.text, "  STEPS ", steps.text },
        { "CPU ", cpu.text, " MS  GPU ", draw->gpu_available ? gpu.text : PERF_UNAVAILABLE,
          draw->gpu_available ? " MS" : NULL },
        { "DRAWS ", calls.text, "  TRIS ", triangles.text },
        { "INSTANCES ", instances.text, "  CELLS ", cells.text }
    };
    return perf_append_rows(batch, rows, draw, style);
}

perf_status_t perf_build_prediction_overlay(hud_batch_t *batch, const perf_summary_t *summary,
                                            const prediction_stats_t *sample,
                                            hud_text_style_t style)
{
    if (!sample)
        return perf_build_overlay(batch, summary, style);
    if (!batch || (!sample->has_client && !sample->has_server))
        return PERF_ERR_ARG;
    double rate = sample->has_client ? sample->corrections_per_s * PERF_RATE_SCALE : 0;
    double error = sample->has_client ? sample->mean_error * PERF_ERROR_SCALE : 0;
    if (!(rate >= 0 && rate < (double)UINT64_MAX && error >= 0 && error < (double)UINT64_MAX))
        return PERF_ERR_ARG;
    size_t start = batch->count;
    perf_status_t status = perf_build_overlay(batch, summary, style);
    if (status != PERF_OK)
        return status;
    perf_decimal_t corrections = perf_decimal(perf_round(rate), PERF_RATE_PLACES);
    perf_decimal_t mean = perf_decimal(perf_round(error), PERF_ERROR_PLACES);
    perf_decimal_t repeats = perf_decimal(sample->repeats, 0);
    const char *row[PERF_ROW_PARTS] = {
        "CORR/S ", sample->has_client ? corrections.text : PERF_UNAVAILABLE,
        " MEAN ERR ", sample->has_client ? mean.text : PERF_UNAVAILABLE,
        " REPEATS ", sample->has_server ? repeats.text : PERF_UNAVAILABLE
    };
    size_t rows = PERF_OVERLAY_ROWS;
    if (summary->latest.render.stages_requested)
        rows++;
    style.y += (float)(rows * PERF_LINE_HEIGHT) * style.pixel_size;
    status = perf_append_row(batch, row, style);
    if (status != PERF_OK)
        batch->count = start;
    return status;
}

static perf_status_t perf_append_rows(hud_batch_t *batch,
                                      const char *rows[][PERF_ROW_PARTS],
                                      const perf_render_t *draw, hud_text_style_t style)
{
    assert(batch && rows && draw);
    size_t start = batch->count;
    perf_status_t status = PERF_OK;
    for (size_t i = 0; i < PERF_OVERLAY_ROWS && status == PERF_OK; i++) {
        status = perf_append_row(batch, rows[i], style);
        style.y += (float)PERF_LINE_HEIGHT * style.pixel_size;
    }
    if (status == PERF_OK && draw->stages_requested)
        status = perf_append_stages(batch, draw, style);
    if (status != PERF_OK)
        batch->count = start;
    return status;
}

static perf_status_t perf_append_stages(hud_batch_t *batch, const perf_render_t *draw,
                                        hud_text_style_t style)
{
    assert(batch != NULL && draw != NULL);
    char label[HUD_MAX_CHARS + 1] = {0};
    perf_status_t status = perf_format_stages(label, sizeof(label), draw);
    if (status != PERF_OK)
        return status;
    const char *parts[PERF_ROW_PARTS] = {label};
    return perf_append_row(batch, parts, style);
}

static uint64_t perf_round(double value)
{
    assert(value >= 0);
    return value >= (double)UINT64_MAX ? UINT64_MAX : (uint64_t)round(value);
}

static perf_decimal_t perf_decimal(uint64_t scaled, size_t fraction)
{
    assert(fraction <= PERF_ERROR_PLACES);
    perf_decimal_t number = {0};
    size_t pos = sizeof(number.text) - 1;
    for (size_t digit = 0; digit < PERF_DECIMAL_BYTES - 1; digit++) {
        if (fraction != 0 && digit == fraction)
            number.text[--pos] = '.';
        number.text[--pos] = (char)('0' + scaled % PERF_DECIMAL_BASE);
        scaled /= PERF_DECIMAL_BASE;
        if (scaled == 0 && digit >= fraction)
            break;
    }
    memmove(number.text, number.text + pos, sizeof(number.text) - pos);
    return number;
}

static perf_decimal_t perf_milliseconds(double ns)
{
    return perf_decimal(perf_round(ns / PERF_NS_PER_HUNDREDTH_MS), PERF_MS_PLACES);
}

static perf_status_t perf_append_row(hud_batch_t *batch, const char *const *parts,
                                     hud_text_style_t style)
{
    assert(batch != NULL && parts != NULL);
    for (size_t i = 0; i < PERF_ROW_PARTS && parts[i] != NULL; i++) {
        size_t length = strlen(parts[i]);
        hud_status_t status = hud_append_text(batch, parts[i], length, style);
        if (status != HUD_OK)
            return status == HUD_ERR_LIMIT ? PERF_ERR_CAPACITY : PERF_ERR_ARG;
        style.x += (float)(length * HUD_ADVANCE) * style.pixel_size;
    }
    return PERF_OK;
}
