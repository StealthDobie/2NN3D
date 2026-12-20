/* hud.c: builds triangles for rectangles and fixed-width text in logical units. */

#include <assert.h>
#include <float.h>
#include <math.h>

#include "nn3d/hud.h"

enum {
    HUD_ANCHOR_COLUMNS = 3,
    HUD_CLIP_W = MAT_ORDER - 1,
    HUD_COLUMN_Y = MAT_ORDER,
    HUD_COLUMN_Z = HUD_COLUMN_Y + MAT_ORDER,
    HUD_COLUMN_T = HUD_COLUMN_Z + MAT_ORDER
};

static const double HUD_ROUNDOFF = 2 * FLT_EPSILON;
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

/* Preserve signs until clipping. Points behind the eye must never mirror the arrow. */
typedef struct {
    double x;
    double y;
    float w;
} hud_direction_t;

/* Check logical viewport inputs before deriving size or display scale. */
static bool hud_is_layout_view(hud_view_t view, hud_layout_cfg_t cfg);

/* Form the homogeneous direction in the required layout's logical coordinates. */
static hud_direction_t hud_project_direction(const hud_layout_t *layout, mat4_t clip,
                                             vec3_t position);

/* Recognise float cancellation in a required matrix row near the camera axis. */
static bool hud_is_axis_zero(const float *row, vec3_t position, float value, float w);

/* Clip an optical projection to the inset border without reversing its sign. */
static hud_marker_t hud_place_marker(hud_rect_t safe, hud_direction_t direction, double border);

/* Check the bounds of borrowed triangle storage. */
static bool hud_is_valid_batch(const hud_batch_t *batch);

/* Resolve a character to immutable bitmap rows. */
static const uint8_t *hud_find_glyph(char letter);

/* Emit one rectangle per vertical stroke. A full batch propagates HUD_ERR_LIMIT. */
static hud_status_t hud_append_glyph(hud_batch_t *batch, char letter, hud_text_style_t style);

/* Append one column from required rows. On overflow the caller rolls back. */
static hud_status_t hud_append_column(hud_batch_t *batch, hud_text_style_t style,
                                      const uint8_t *rows, uint32_t bit);

/* Return the row just after a stroke in a borrowed glyph column. */
static size_t hud_stroke_end(const uint8_t *rows, uint32_t bit, size_t first);

bool hud_is_rect(hud_rect_t rect)
{
    return rect.width > 0 && rect.height > 0 && isfinite(rect.x) && isfinite(rect.y) &&
           isfinite(rect.x + rect.width) && isfinite(rect.y + rect.height);
}

hud_status_t hud_layout_init(hud_layout_t *out, hud_view_t view, hud_layout_cfg_t cfg)
{
    if (!out || !hud_is_layout_view(view, cfg))
        return HUD_ERR_ARG;
    float width = (float)view.width_px / view.scale;
    float height = (float)view.height_px / view.scale;
    hud_insets_t inset = cfg.inset;
    hud_rect_t safe = {
        .x = inset.left, .y = inset.top,
        .width = width - inset.left - inset.right,
        .height = height - inset.top - inset.bottom
    };
    float scale = fminf(width / cfg.reference_width, height / cfg.reference_height);
    scale *= cfg.user_scale;
    if (!hud_is_rect(safe) || !isfinite(scale) || scale <= 0)
        return HUD_ERR_ARG;
    *out = (hud_layout_t){
        .safe = safe, .width = width, .height = height, .scale = scale, .density = view.scale
    };
    assert(out->scale > 0);
    assert(out->density > 0);
    return HUD_OK;
}

hud_status_t hud_anchor(hud_rect_t *out, const hud_layout_t *layout, hud_anchor_t anchor,
                         hud_rect_t rect)
{
    if (!out || !layout || anchor < HUD_TOP_LEFT || anchor > HUD_BOTTOM_RIGHT ||
        !hud_is_rect(rect) || !hud_is_rect(layout->safe) || !(layout->scale > 0))
        return HUD_ERR_ARG;
    hud_rect_t area = layout->safe;
    float width = rect.width * layout->scale;
    float height = rect.height * layout->scale;
    float horizontal = rect.x * layout->scale;
    float vertical = rect.y * layout->scale;
    size_t column = (size_t)anchor % HUD_ANCHOR_COLUMNS;
    size_t row = (size_t)anchor / HUD_ANCHOR_COLUMNS;
    float x = area.x + (area.width - width) * (float)column * HUD_HALF;
    float y = area.y + (area.height - height) * (float)row * HUD_HALF;
    hud_rect_t placed = {
        .x = x + (column == HUD_ANCHOR_COLUMNS - 1 ? -horizontal : horizontal),
        .y = y + (row == HUD_ANCHOR_COLUMNS - 1 ? -vertical : vertical),
        .width = width, .height = height
    };
    if (!hud_is_rect(placed))
        return HUD_ERR_ARG;
    *out = placed;
    assert(out->width > 0);
    assert(out->height > 0);
    return HUD_OK;
}

float hud_pixel_size(const hud_layout_t *layout, float reference)
{
    if (!layout || !(layout->density > 0 && layout->scale > 0 && reference > 0))
        return 0;
    float pixels = reference * layout->scale * layout->density;
    if (!isfinite(pixels))
        return 0;
    float size = fmaxf(1, roundf(pixels)) / layout->density;
    return isfinite(size) ? size : 0;
}

hud_status_t hud_project(hud_marker_t *out, const hud_layout_t *layout, hud_marker_view_t view,
                         vec3_t position)
{
    if (!out || !layout || !hud_is_rect(layout->safe) || !(view.padding >= 0) ||
        !isfinite(layout->width) || !isfinite(layout->height) ||
        layout->width <= 0 || layout->height <= 0)
        return HUD_ERR_ARG;
    hud_rect_t safe = layout->safe;
    float radius_x = safe.width * HUD_HALF - view.padding;
    float radius_y = safe.height * HUD_HALF - view.padding;
    if (radius_x <= 0 || radius_y <= 0)
        return HUD_ERR_ARG;
    hud_direction_t direction = hud_project_direction(layout, view.clip, position);
    if (!isfinite(direction.x) || !isfinite(direction.y) || !isfinite(direction.w))
        return HUD_ERR_ARG;
    double border = fmax(fabs(direction.x) / radius_x, fabs(direction.y) / radius_y);
    *out = hud_place_marker(safe, direction, border);
    assert(isfinite(out->x));
    assert(isfinite(out->y));
    return HUD_OK;
}

float hud_bearing(vec3_t eye, vec3_t forward, vec3_t target)
{
    double x = (double)target.x - eye.x;
    double z = (double)target.z - eye.z;
    double cross = (double)forward.z * x - (double)forward.x * z;
    double dot = (double)forward.x * x + (double)forward.z * z;
    if (!isfinite(cross) || !isfinite(dot) || (cross == 0 && dot == 0))
        return 0;
    return (float)atan2(cross, dot);
}

const char *hud_key_name(input_key_t key)
{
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
        [INPUT_PAD_SOUTH] = "South", [INPUT_PAD_EAST] = "East",
        [INPUT_PAD_WEST] = "West", [INPUT_PAD_NORTH] = "North",
        [INPUT_PAD_BACK] = "Back", [INPUT_PAD_GUIDE] = "Guide", [INPUT_PAD_START] = "Start",
        [INPUT_PAD_LEFT_STICK] = "Left Stick", [INPUT_PAD_RIGHT_STICK] = "Right Stick",
        [INPUT_PAD_LEFT_SHOULDER] = "LB", [INPUT_PAD_RIGHT_SHOULDER] = "RB",
        [INPUT_PAD_UP] = "Pad Up", [INPUT_PAD_DOWN] = "Pad Down",
        [INPUT_PAD_LEFT] = "Pad Left", [INPUT_PAD_RIGHT] = "Pad Right"
    };
    _Static_assert(sizeof(keys) / sizeof(keys[0]) <= INPUT_DIGITAL_COUNT,
                   "Every named binding must fit the live input array");
    return (size_t)key < sizeof(keys) / sizeof(keys[0]) ? keys[key] : NULL;
}

const char *hud_binding_label(const input_map_t *map, size_t action)
{
    if (!map || action >= INPUT_MAX_ACTIONS ||
        (map->edge_count && !map->edges) || (map->axis_count && !map->axes))
        return NULL;
    for (size_t i = 0; i < map->edge_count; ++i) {
        const input_edge_bind_t *bind = &map->edges[i];
        const char *name = bind->action == action ? hud_key_name(bind->key) : NULL;
        if (name != NULL)
            return name;
    }
    for (size_t i = 0; i < map->axis_count; ++i) {
        const input_axis_bind_t *bind = &map->axes[i];
        if (bind->action != action || bind->source != INPUT_SOURCE_KEYS)
            continue;
        const char *positive = hud_key_name(bind->positive);
        const char *name = positive ? positive : hud_key_name(bind->negative);
        if (name != NULL)
            return name;
    }
    return NULL;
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

static bool hud_is_layout_view(hud_view_t view, hud_layout_cfg_t cfg)
{
    hud_insets_t inset = cfg.inset;
    return view.width_px > 0 && view.height_px > 0 && view.scale > 0 &&
           cfg.reference_width > 0 && cfg.reference_height > 0 && cfg.user_scale > 0 &&
           inset.left >= 0 && inset.top >= 0 && inset.right >= 0 && inset.bottom >= 0;
}

static hud_direction_t hud_project_direction(const hud_layout_t *layout, mat4_t clip,
                                             vec3_t position)
{
    assert(layout != NULL);
    assert(hud_is_rect(layout->safe));
    vec3_t projected = mat_mul_point(clip, position);
    float w = clip.m[HUD_CLIP_W] * position.x + clip.m[HUD_COLUMN_Y + HUD_CLIP_W] * position.y
            + clip.m[HUD_COLUMN_Z + HUD_CLIP_W] * position.z + clip.m[MAT_FLOATS - 1];
    double x = (double)projected.x * layout->width * HUD_HALF;
    double y = -(double)projected.y * layout->height * HUD_HALF;
    hud_rect_t safe = layout->safe;
    if (w > 0) {
        x += (double)w * ((layout->width - safe.width) * HUD_HALF - safe.x);
        y += (double)w * ((layout->height - safe.height) * HUD_HALF - safe.y);
    } else if (hud_is_axis_zero(&clip.m[0], position, projected.x, w) &&
               hud_is_axis_zero(&clip.m[1], position, projected.y, w)) {
        x = 0;
        y = 1;
    }
    return (hud_direction_t){.x = x, .y = y, .w = w};
}

static bool hud_is_axis_zero(const float *row, vec3_t position, float value, float w)
{
    assert(row != NULL);
    if (!isfinite(value))
        return false;
    double scale = fabs((double)row[0] * position.x) + fabs((double)row[HUD_COLUMN_Y] * position.y)
                 + fabs((double)row[HUD_COLUMN_Z] * position.z) + fabs(row[HUD_COLUMN_T]) + fabs(w);
    return fabs(value) <= HUD_ROUNDOFF * scale;
}

static hud_marker_t hud_place_marker(hud_rect_t safe, hud_direction_t direction, double border)
{
    assert(hud_is_rect(safe));
    assert(border > 0 || direction.w > 0);
    bool behind = direction.w <= 0;
    bool clamped = behind || border > direction.w;
    double divisor = clamped ? border : direction.w;
    hud_marker_t marker = {
        .behind = behind, .clamped = clamped,
        .x = safe.x + safe.width * HUD_HALF + (float)(direction.x / divisor),
        .y = safe.y + safe.height * HUD_HALF + (float)(direction.y / divisor)
    };
    if (clamped) {
        double length = hypot(direction.x, direction.y);
        marker.arrow_x = (float)(direction.x / length);
        marker.arrow_y = (float)(direction.y / length);
    }
    return marker;
}

static bool hud_is_valid_batch(const hud_batch_t *batch)
{
    return batch != NULL && batch->vertices != NULL && batch->count <= batch->capacity;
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
    assert(rows != NULL);
    for (size_t index = 0; index < HUD_COLS; ++index) {
        uint32_t bit = 1u << (HUD_COLS - 1 - index);
        hud_text_style_t column = style;
        column.x += (float)index * style.pixel_size;
        hud_status_t status = hud_append_column(batch, column, rows, bit);
        if (status != HUD_OK)
            return status;
    }
    return HUD_OK;
}

static hud_status_t hud_append_column(hud_batch_t *batch, hud_text_style_t style,
                                      const uint8_t *rows, uint32_t bit)
{
    assert(hud_is_valid_batch(batch));
    assert(rows && bit);
    float cell = style.pixel_size;
    size_t row = 0;
    while (row < HUD_ROWS) {
        size_t first = row++;
        if ((rows[first] & bit) == 0)
            continue;
        row = hud_stroke_end(rows, bit, first);
        hud_rect_t rect = {.x = style.x, .y = style.y + (float)first * cell,
                           .width = cell, .height = (float)(row - first) * cell};
        hud_status_t status = hud_append_rect(batch, rect);
        if (status != HUD_OK)
            return status;
    }
    return HUD_OK;
}

static size_t hud_stroke_end(const uint8_t *rows, uint32_t bit, size_t first)
{
    assert(rows && first < HUD_ROWS);
    assert(rows[first] & bit);
    size_t row = first + 1;
    while (row < HUD_ROWS && (rows[row] & bit)) {
        ++row;
    }
    return row;
}
