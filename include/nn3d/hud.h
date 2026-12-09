#ifndef NN_HUD_H
#define NN_HUD_H

#include <stdint.h>

#include "nn3d/mat.h"

enum {
    HUD_ROWS = 5,
    HUD_COLS = 3,
    HUD_ADVANCE = HUD_COLS + 1,
    HUD_RECT_VERTICES = 6,
    HUD_GLYPH_VERTICES = HUD_ROWS * HUD_COLS * HUD_RECT_VERTICES,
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

/* Maps logical coordinates to clip space. Requires positive dimensions and display scale. */
hud_status_t hud_make_projection(mat4_t *out, hud_view_t view);

/* Appends two triangles, or leaves the batch unchanged on invalid dimensions or overflow. */
hud_status_t hud_append_rect(hud_batch_t *batch, hud_rect_t rect);

/* Appends at most HUD_MAX_CHARS characters. Unsupported characters advance as spaces.
 * On failure count is unchanged. The caller may reuse the remaining storage. */
hud_status_t hud_append_text(hud_batch_t *batch, const char *text, size_t length,
                             hud_text_style_t style);

#endif /* NN_HUD_H */
