#ifndef NN_HUD_H
#define NN_HUD_H

#include "nn3d/render.h"

/* Pixel positions start at the top left of the current render viewport. */
typedef struct {
    float x;
    float y;
    float width;
    float height;
} hud_rect_t;

typedef struct {
    float x;
    float y;
    float pixel_size;
    vec3_t color;
} hud_text_t;

/* Paints an opaque rectangle after render_draw. Fails on NULL or nonpositive dimensions. */
render_status_t hud_quad(renderer_t *renderer, hud_rect_t rect, vec3_t color);

/* Paints a single line of block text. Supports letters, digits, spaces and hyphens.
 * Returns RENDER_ERR_ARG on NULL, nonpositive pixel size or a line over 120 characters. */
render_status_t hud_text(renderer_t *renderer, const char *text, hud_text_t style);

#endif /* NN_HUD_H */
