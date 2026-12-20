#ifndef NN_HUD_H
#define NN_HUD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nn3d/input.h"
#include "nn3d/mat.h"

enum {
    HUD_ROWS = 5,
    HUD_COLS = 3,
    HUD_ADVANCE = HUD_COLS + 1,
    HUD_RECT_VERTICES = 6,
    /* Alternating lit and blank cells give the most vertical strokes in one column. */
    HUD_COLUMN_STROKES = (HUD_ROWS + 1) / 2,
    HUD_GLYPH_VERTICES = HUD_COLUMN_STROKES * HUD_COLS * HUD_RECT_VERTICES,
    HUD_MAX_CHARS = 120
};

typedef enum {
    HUD_OK = 0,
    HUD_ERR_ARG,
    HUD_ERR_LIMIT
} hud_status_t;

/* Position and size in logical units from the viewport's top left. */
typedef struct {
    float x;
    float y;
    float width;
    float height;
} hud_rect_t;

typedef struct {
    float x;
    float y;
    float pixel_size; /* Logical width and height of one font cell. */
    vec3_t color;
} hud_text_style_t;

typedef struct {
    int32_t width_px;
    int32_t height_px;
    float scale; /* Drawable pixels per logical unit. */
} hud_view_t;

/* Caller-owned triangle storage. count never exceeds capacity. */
typedef struct {
    vec3_t *vertices;
    size_t capacity;
    size_t count;
} hud_batch_t;

typedef enum {
    HUD_TOP_LEFT,
    HUD_TOP,
    HUD_TOP_RIGHT,
    HUD_LEFT,
    HUD_CENTER,
    HUD_RIGHT,
    HUD_BOTTOM_LEFT,
    HUD_BOTTOM,
    HUD_BOTTOM_RIGHT
} hud_anchor_t;

/* Insets are logical distances inward from each window edge. Zero means no inset. */
typedef struct {
    float left;
    float top;
    float right;
    float bottom;
} hud_insets_t;

typedef struct {
    float reference_width;
    float reference_height;
    float user_scale;
    hud_insets_t inset;
} hud_layout_cfg_t;

/* Coordinates returned by layout and projection are ready for the same view's HUD batch. */
typedef struct {
    hud_rect_t safe;
    float width;
    float height;
    float scale;
    float density;
} hud_layout_t;

/* Reuse projection * view with a logical margin for a group of world markers. */
typedef struct {
    mat4_t clip;
    float padding;
} hud_marker_view_t;

/* Unit arrow on the border, zero inside. Positive Y is down. */
typedef struct {
    float x;
    float y;
    float arrow_x;
    float arrow_y;
    bool behind;
    bool clamped;
} hud_marker_t;

/* True for positive dimensions with finite bounds on both axes. */
bool hud_is_rect(hud_rect_t rect);

/* Write the smaller viewport/reference ratio times user_scale to the layout.
 * NULL output or invalid dimensions including an empty safe area give HUD_ERR_ARG. */
hud_status_t hud_layout_init(hud_layout_t *out, hud_view_t view, hud_layout_cfg_t cfg);

/* rect is in reference units. Its x and y are inward margins at edges and signed offsets
 * on centred axes. Align out to that anchor on the borrowed layout's safe area.
 * NULL pointers or invalid geometry give HUD_ERR_ARG. */
hud_status_t hud_anchor(hud_rect_t *out, const hud_layout_t *layout, hud_anchor_t anchor,
                         hud_rect_t rect);

/* Snaps each font cell to a whole number of drawable pixels. Returns zero on invalid input.
 * Xbox Accessibility Guideline 101 at 1080p and density one calls for 26 px on console and
 * 18 px on PC. Five rows need pixel_size 6 (30 px) and 4 (20 px) respectively. */
float hud_pixel_size(const hud_layout_t *layout, float reference);

/* Project using projection * view. Clamp off-screen and behind-camera points along their
 * screen direction to the safe border minus padding in logical units. Directly behind
 * points down. A nonpositive homogeneous w counts as behind. Write to out using the
 * borrowed layout. NULL pointers or invalid geometry give HUD_ERR_ARG. */
hud_status_t hud_project(hud_marker_t *out, const hud_layout_t *layout, hud_marker_view_t view,
                         vec3_t position);

/* Signed XZ angle in radians from forward to target - eye. Positive is left, like yaw. A missing
 * horizontal direction or nonfinite XZ component returns zero. */
float hud_bearing(vec3_t eye, vec3_t forward, vec3_t target);

/* Static label of a named key or pad button. Codes outside the input array return NULL. */
const char *hud_key_name(input_key_t key);

/* Borrow the live map. Return the first named edge in map order, even if a pad button
 * precedes a keyboard key. Fall back to a positive or negative axis key. Labels are static.
 * Missing bindings, invalid actions or a NULL map give NULL. */
const char *hud_binding_label(const input_map_t *map, size_t action);

/* Maps logical coordinates to clip space. Requires positive dimensions and display scale. */
hud_status_t hud_make_projection(mat4_t *out, hud_view_t view);

/* Appends two triangles, or leaves the batch unchanged on invalid dimensions or overflow. */
hud_status_t hud_append_rect(hud_batch_t *batch, hud_rect_t rect);

/* Appends at most HUD_MAX_CHARS characters. Unsupported characters advance as spaces.
 * On failure count is unchanged. The caller may reuse the remaining storage. */
hud_status_t hud_append_text(hud_batch_t *batch, const char *text, size_t length,
                             hud_text_style_t style);

#endif /* NN_HUD_H */
