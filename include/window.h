#ifndef NN_WINDOW_H
#define NN_WINDOW_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    WINDOW_OK = 0,
    WINDOW_ERR_ARG = -1,
    WINDOW_ERR_ALLOC = -2,
    WINDOW_ERR_VIDEO = -3
} window_status_t;

typedef struct window window_t;

typedef struct {
    const char *title;
    int32_t width_px;
    int32_t height_px;
    bool grab_mouse;
} window_cfg_t;

/* Opens a GL 3.2 core window. Fails with WINDOW_ERR_ARG on a bad config.
 * Fails with WINDOW_ERR_ALLOC when the struct cannot be stored.
 * Fails with WINDOW_ERR_VIDEO when the platform refuses the window.
 * On failure *out_window is NULL. window_last_error describes the video failure. */
window_status_t window_create(window_t **out_window, window_cfg_t cfg);

/* Closes the window. Safe on NULL. */
void window_destroy(window_t *window);

/* Drawable size in pixels. Writes 0 when the platform reports an empty surface. */
void window_drawable_size(const window_t *window, int32_t *out_width_px, int32_t *out_height_px);

/* Presents the back buffer. */
void window_swap(window_t *window);

/* Monotonic platform counter. */
uint64_t window_counter(void);

/* Counter ticks per second. */
uint64_t window_frequency(void);

/* Replaces the title bar text. */
void window_set_title(window_t *window, const char *title);

/* Platform text for the last video failure. Empty when the last call succeeded. */
const char *window_last_error(void);

#endif /* NN_WINDOW_H */
