#ifndef NN_REFLECTION_H
#define NN_REFLECTION_H

#include <stdbool.h>
#include <stdint.h>

#include "nn3d/mat.h"

typedef enum {
    REFLECTION_OK = 0,
    REFLECTION_ERR_ARG
} reflection_status_t;

typedef enum {
    REFLECTION_QUALITY = 0,
    REFLECTION_PERFORMANCE,
    REFLECTION_ULTRA
} reflection_preset_t;

/* The renderer owns the last successfully captured view. Dimensions are in mirror
 * pixels. Bump revision when the reflected content changes, even with a still camera. */
typedef struct {
    reflection_preset_t preset;
    mat4_t camera_world; /* Rigid right-handed pose, including the eye position. */
    mat4_t projection; /* Centred perspective from mat_perspective, before clipping. */
    int32_t width_px;
    int32_t height_px;
    float height_m;
    uint64_t revision;
} reflection_view_t;

/* Recognize the supported reflection presets. */
bool reflection_is_valid_preset(reflection_preset_t preset);

/* Return the maximum projected drift in mirror pixels. Ultra or unknown returns zero. */
float reflection_threshold_px(reflection_preset_t preset);

/* Parse a lowercase preset name into caller storage. NULL or unknown names return
 * REFLECTION_ERR_ARG without changing the output. */
reflection_status_t reflection_parse_preset(reflection_preset_t *out, const char *name);

/* Check the current view against the last capture. Both pointers are borrowed.
 * NULL, invalid input or any change other than a subpixel rotation forces a redraw. */
bool reflection_can_reuse(const reflection_view_t *captured, const reflection_view_t *current);

#endif /* NN_REFLECTION_H */
