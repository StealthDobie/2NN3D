/* hud.c: builds triangles for rectangles and fixed-width text in logical units. */

#include <assert.h>
#include <math.h>

#include "nn3d/hud.h"

static const float HUD_CLIP_SPAN = 2.0f;
static const uint8_t HUD_FONT[][HUD_ROWS] = {
    {2,5,7,5,5}, {6,5,6,5,6}, {3,4,4,4,3}, {6,5,5,5,6}, {7,4,6,4,7},
    {7,4,6,4,4}, {3,4,5,5,3}, {5,5,7,5,5}, {7,2,2,2,7}, {1,1,1,5,2},
    {5,5,6,5,5}, {4,4,4,4,7}, {5,7,7,5,5}, {5,7,7,7,5}, {2,5,5,5,2},
    {6,5,6,4,4}, {2,5,5,7,3}, {6,5,6,5,5}, {3,4,2,1,6}, {7,2,2,2,2},
    {5,5,5,5,7}, {5,5,5,5,2}, {5,5,7,7,5}, {5,5,2,5,5}, {5,5,2,2,2},
    {7,1,2,4,7}, {7,5,5,5,7}, {2,6,2,2,7}, {6,1,2,4,7}, {6,1,2,1,6},
    {5,5,7,1,1}, {7,4,6,1,6}, {3,4,6,5,2}, {7,1,2,2,2}, {2,5,2,5,2},
    {2,5,3,1,6}, {0,0,7,0,0}, {0,0,0,0,2}, {1,1,2,4,4}, {0,0,0,0,0}
};

/* Resolves a character to five bitmap rows. */
static const uint8_t *hud_find_glyph(char letter);

/* Emits the lit cells of one glyph. On error the caller rolls back count. */
static hud_status_t hud_append_glyph(hud_batch_t *batch, char letter, hud_text_style_t style);

/* Checks the invariants of borrowed triangle storage. */
static bool hud_is_valid_batch(const hud_batch_t *batch);

hud_status_t hud_make_projection(mat4_t *out, hud_view_t view)
{
    if (out == NULL || view.width_px <= 0 || view.height_px <= 0 ||
        !isfinite(view.scale) || view.scale <= 0)
        return HUD_ERR_ARG;
    float x = HUD_CLIP_SPAN * (view.scale / (float)view.width_px);
    float y = -HUD_CLIP_SPAN * (view.scale / (float)view.height_px);
    *out = mat_mul(mat_translate(vec_make(-1, 1, 0)), mat_scale(vec_make(x, y, 1)));
    return HUD_OK;
}

hud_status_t hud_append_rect(hud_batch_t *batch, hud_rect_t rect)
{
    static const vec3_t corners[HUD_RECT_VERTICES] = {
        {0,0,0}, {0,1,0}, {1,1,0}, {0,0,0}, {1,1,0}, {1,0,0}
    };
    if (!hud_is_valid_batch(batch) || !isfinite(rect.x) || !isfinite(rect.y) ||
        !isfinite(rect.width) || !isfinite(rect.height) || rect.width <= 0 || rect.height <= 0)
        return HUD_ERR_ARG;
    if (batch->capacity - batch->count < HUD_RECT_VERTICES)
        return HUD_ERR_LIMIT;
    for (size_t i = 0; i < HUD_RECT_VERTICES; i++) {
        batch->vertices[batch->count++] = vec_make(rect.x + corners[i].x * rect.width,
                                                   rect.y + corners[i].y * rect.height, 0);
    }
    assert(batch->count <= batch->capacity);
    return HUD_OK;
}

hud_status_t hud_append_text(hud_batch_t *batch, const char *text, size_t length,
                             hud_text_style_t style)
{
    if (!hud_is_valid_batch(batch) || text == NULL || length > HUD_MAX_CHARS ||
        !isfinite(style.x) || !isfinite(style.y) || !isfinite(style.pixel_size) ||
        style.pixel_size <= 0)
        return HUD_ERR_ARG;
    size_t start = batch->count;
    for (size_t i = 0; i < length && text[i] != '\0'; i++) {
        hud_status_t status = hud_append_glyph(batch, text[i], style);
        if (status != HUD_OK) {
            batch->count = start;
            return status;
        }
        style.x += (float)HUD_ADVANCE * style.pixel_size;
    }
    return HUD_OK;
}

static const uint8_t *hud_find_glyph(char letter)
{
    enum {
        HUD_DIGITS = 'Z' - 'A' + 1,
        HUD_DASH = HUD_DIGITS + '9' - '0' + 1,
        HUD_POINT = HUD_DASH + 1,
        HUD_SLASH = HUD_POINT + 1,
        HUD_BLANK = HUD_SLASH + 1
    };
    if (letter >= 'a' && letter <= 'z')
        letter = (char)(letter - 'a' + 'A');
    if (letter >= 'A' && letter <= 'Z')
        return HUD_FONT[letter - 'A'];
    if (letter >= '0' && letter <= '9')
        return HUD_FONT[HUD_DIGITS + letter - '0'];
    if (letter == '.')
        return HUD_FONT[HUD_POINT];
    if (letter == '/')
        return HUD_FONT[HUD_SLASH];
    return HUD_FONT[letter == '-' ? HUD_DASH : HUD_BLANK];
}

static hud_status_t hud_append_glyph(hud_batch_t *batch, char letter, hud_text_style_t style)
{
    assert(hud_is_valid_batch(batch));
    const uint8_t *rows = hud_find_glyph(letter);
    for (size_t cell = 0; cell < HUD_ROWS * HUD_COLS; cell++) {
        size_t row = cell / HUD_COLS;
        size_t col = cell % HUD_COLS;
        if ((rows[row] & (1u << (HUD_COLS - 1 - col))) == 0)
            continue;
        hud_rect_t rect = { .x = style.x + (float)col * style.pixel_size,
                            .y = style.y + (float)row * style.pixel_size,
                            .width = style.pixel_size, .height = style.pixel_size };
        hud_status_t status = hud_append_rect(batch, rect);
        if (status != HUD_OK)
            return status;
    }
    return HUD_OK;
}

static bool hud_is_valid_batch(const hud_batch_t *batch)
{
    return batch != NULL && batch->vertices != NULL && batch->count <= batch->capacity;
}
