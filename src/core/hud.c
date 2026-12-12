/* hud.c: builds triangles for rectangles and fixed-width text in logical units. */

#include <assert.h>
#include <float.h>
#include <math.h>

#include "nn3d/hud.h"

static const float HUD_CLIP_SPAN = 2.0f;
static const float HUD_HALF = 0.5f;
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

/* Emits one rectangle per vertical stroke. On error the caller rolls back count. */
static hud_status_t hud_append_glyph(hud_batch_t *batch, char letter, hud_text_style_t style);

/* Checks the invariants of borrowed triangle storage. */
static bool hud_is_valid_batch(const hud_batch_t *batch);

/* True if the rectangle is finite with positive dimensions. */
static bool hud_is_rect(hud_rect_t rect);

/* Tests whether a projected component is indistinguishable from zero at float precision. */
static bool hud_axis_zero(const float *row, vec3_t position, float value, float w);

hud_status_t hud_layout_init(hud_layout_t *out, hud_view_t view, hud_layout_cfg_t cfg)
{
    hud_insets_t in = cfg.inset;
    if (out == NULL || view.width_px <= 0 || view.height_px <= 0 || !(view.scale > 0) ||
        !(cfg.reference_width > 0 && cfg.reference_height > 0 && cfg.user_scale > 0) ||
        !(in.left >= 0 && in.top >= 0 && in.right >= 0 && in.bottom >= 0))
        return HUD_ERR_ARG;
    float width = (float)view.width_px / view.scale;
    float height = (float)view.height_px / view.scale;
    hud_rect_t safe = {in.left, in.top, width - in.left - in.right, height - in.top - in.bottom};
    float scale = fminf(width / cfg.reference_width, height / cfg.reference_height);
    scale *= cfg.user_scale;
    if (!hud_is_rect(safe) || !isfinite(scale) || scale <= 0)
        return HUD_ERR_ARG;
    *out = (hud_layout_t){safe, width, height, scale, view.scale};
    return HUD_OK;
}

hud_status_t hud_anchor(hud_rect_t *out, const hud_layout_t *layout, hud_anchor_t anchor,
                         hud_rect_t rect)
{
    enum { COLUMNS = 3 };
    if (out == NULL || layout == NULL || anchor < HUD_TOP_LEFT || anchor > HUD_BOTTOM_RIGHT ||
        !hud_is_rect(rect) || !hud_is_rect(layout->safe) || !(layout->scale > 0))
        return HUD_ERR_ARG;
    hud_rect_t area = layout->safe;
    float width = rect.width * layout->scale, height = rect.height * layout->scale;
    float dx = rect.x * layout->scale, dy = rect.y * layout->scale;
    int col = (int)anchor % COLUMNS, row = (int)anchor / COLUMNS;
    float x = area.x + (area.width - width) * (float)col * HUD_HALF;
    float y = area.y + (area.height - height) * (float)row * HUD_HALF;
    hud_rect_t placed = {x + (col == COLUMNS - 1 ? -dx : dx),
                         y + (row == COLUMNS - 1 ? -dy : dy), width, height};
    if (!hud_is_rect(placed))
        return HUD_ERR_ARG;
    *out = placed;
    return HUD_OK;
}

float hud_pixel_size(const hud_layout_t *layout, float reference)
{
    if (layout == NULL || !(layout->density > 0 && layout->scale > 0 && reference > 0))
        return 0;
    float pixels = reference * layout->scale * layout->density;
    return isfinite(pixels) ? fmaxf(1, roundf(pixels)) / layout->density : 0;
}

static bool hud_axis_zero(const float *row, vec3_t position, float value, float w)
{
    enum { Y = MAT_ORDER, Z = Y + MAT_ORDER, T = Z + MAT_ORDER };
    /* The composed view and projection round in float. Allow for cancellation in the
     * dot product and for small errors in camera orientation that grow with depth. */
    const double roundoff = 2 * FLT_EPSILON;
    double scale = fabs((double)row[0] * position.x) + fabs((double)row[Y] * position.y)
                 + fabs((double)row[Z] * position.z) + fabs(row[T]) + fabs(w);
    return fabs(value) <= roundoff * scale;
}

hud_status_t hud_project(hud_marker_t *out, const hud_layout_t *layout, mat4_t clip,
                          vec3_t position, float padding)
{
    if (out == NULL || layout == NULL || !hud_is_rect(layout->safe) || !(padding >= 0) ||
        !isfinite(layout->width) || !isfinite(layout->height) ||
        layout->width <= 0 || layout->height <= 0)
        return HUD_ERR_ARG;
    hud_rect_t area = layout->safe;
    float rx = area.width * HUD_HALF - padding, ry = area.height * HUD_HALF - padding;
    if (rx <= 0 || ry <= 0)
        return HUD_ERR_ARG;
    vec3_t p = mat_mul_point(clip, position);
    enum { W = MAT_ORDER - 1 };
    float w = clip.m[W] * position.x + clip.m[MAT_ORDER + W] * position.y
            + clip.m[MAT_FLOATS - MAT_ORDER - 1] * position.z + clip.m[MAT_FLOATS - 1];
    if (!isfinite(w) || !isfinite(p.x) || !isfinite(p.y))
        return HUD_ERR_ARG;
    float cx = area.x + area.width * HUD_HALF, cy = area.y + area.height * HUD_HALF;
    /* Keep the direction homogeneous until after clipping. A negative w must not reverse it. */
    double dx = (double)p.x * layout->width * HUD_HALF;
    double dy = -(double)p.y * layout->height * HUD_HALF;
    if (w > 0) {
        dx += (double)w * (layout->width * HUD_HALF - cx);
        dy += (double)w * (layout->height * HUD_HALF - cy);
    } else if (hud_axis_zero(&clip.m[0], position, p.x, w) &&
               hud_axis_zero(&clip.m[1], position, p.y, w)) {
        dx = 0;
        dy = 1;
    }
    double edge = fmax(fabs(dx) / rx, fabs(dy) / ry);
    hud_marker_t marker = { .behind = w <= 0, .clamped = w <= 0 || edge > w };
    double divisor = marker.clamped ? edge : w;
    marker.x = cx + (float)(dx / divisor);
    marker.y = cy + (float)(dy / divisor);
    if (marker.clamped) {
        double length = hypot(dx, dy);
        marker.arrow_x = (float)(dx / length);
        marker.arrow_y = (float)(dy / length);
    }
    *out = marker;
    return HUD_OK;
}

float hud_bearing(vec3_t eye, vec3_t forward, vec3_t target)
{
    vec3_t delta = vec_sub(target, eye);
    double cross = (double)forward.x * delta.z - (double)forward.z * delta.x;
    double dot = (double)forward.x * delta.x + (double)forward.z * delta.z;
    return cross == 0 && dot == 0 ? 0 : (float)atan2(cross, dot);
}

const char *hud_key_name(input_key_t key)
{
    /* Digital pad buttons follow the reserved keyboard range in input_key_t. */
    static const char *const keys[] = {
        [INPUT_KEY_A] = "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
        "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z",
        [INPUT_KEY_1] = "1", "2", "3", "4", "5", "6", "7", "8", "9", "0",
        [INPUT_KEY_ENTER] = "Enter", "Escape", "Backspace", "Tab", "Space",
        [INPUT_KEY_F1] = "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10",
        "F11", "F12",
        [INPUT_KEY_RIGHT] = "Right", "Left", "Down", "Up",
        [INPUT_KEY_LCTRL] = "Left Ctrl", "Left Shift", "Left Alt",
        [INPUT_KEY_RCTRL] = "Right Ctrl", "Right Shift", "Right Alt",
        [INPUT_KEY_COUNT] = "Pad South", "Pad East", "Pad West", "Pad North", "Pad Back",
        "Pad Guide", "Pad Start", "Left Stick", "Right Stick", "Left Shoulder", "Right Shoulder",
        "Pad Up", "Pad Down", "Pad Left", "Pad Right"
    };
    return (size_t)key < sizeof(keys) / sizeof(keys[0]) ? keys[key] : NULL;
}

const char *hud_binding_label(const input_map_t *map, size_t action)
{
    if (map == NULL || action >= INPUT_MAX_ACTIONS ||
        (map->edge_count && !map->edges) || (map->axis_count && !map->axes))
        return NULL;
    for (size_t i = 0; i < map->edge_count; i++) {
        const input_edge_bind_t *bind = &map->edges[i];
        if (bind->action == action && hud_key_name(bind->key) != NULL)
            return hud_key_name(bind->key);
    }
    for (size_t i = 0; i < map->axis_count; i++) {
        const input_axis_bind_t *bind = &map->axes[i];
        if (bind->action == action && bind->source == INPUT_SOURCE_KEYS) {
            const char *key = hud_key_name(bind->positive);
            if (key != NULL || hud_key_name(bind->negative) != NULL)
                return key != NULL ? key : hud_key_name(bind->negative);
        }
    }
    return NULL;
}

static bool hud_is_rect(hud_rect_t rect)
{
    return isfinite(rect.x) && isfinite(rect.y) && isfinite(rect.width) &&
           isfinite(rect.height) && rect.width > 0 && rect.height > 0;
}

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
    if (!hud_is_valid_batch(batch) || !hud_is_rect(rect))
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
    for (size_t col = 0; col < HUD_COLS; col++) {
        unsigned bit = 1u << (HUD_COLS - 1 - col);
        for (size_t row = 0; row < HUD_ROWS; row++) {
            if ((rows[row] & bit) == 0)
                continue;
            size_t first = row;
            while (row + 1 < HUD_ROWS && (rows[row + 1] & bit))
                row++;
            hud_rect_t rect = { .x = style.x + (float)col * style.pixel_size,
                                .y = style.y + (float)first * style.pixel_size,
                                .width = style.pixel_size,
                                .height = (float)(row - first + 1) * style.pixel_size };
            hud_status_t status = hud_append_rect(batch, rect);
            if (status != HUD_OK)
                return status;
        }
    }
    return HUD_OK;
}

static bool hud_is_valid_batch(const hud_batch_t *batch)
{
    return batch != NULL && batch->vertices != NULL && batch->count <= batch->capacity;
}
