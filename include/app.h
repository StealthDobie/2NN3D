#ifndef NN_APP_H
#define NN_APP_H

#include <stdbool.h>

#include "demo.h"
#include "render.h"
#include "window.h"

enum { APP_ERROR_BYTES = 256 };

typedef enum {
    APP_OK = 0,
    APP_ERR_ARG = -1,
    APP_ERR_WINDOW = -2,
    APP_ERR_BOOT = -3,
    APP_ERR_CHECK = -4
} app_status_t;

/* The playable process. window is owned. The other objects live in this struct. */
typedef struct {
    window_t *window;
    input_t input;
    scene_t scene;
    physics_world_t physics;
    camera_t camera;
    control_t control;
    renderer_t renderer;
    demo_t demo;
    float accumulator_s;
    bool self_test;
    bool quit;
    bool renderer_ready;
    char error[APP_ERROR_BYTES];
} app_t;

/* Opens the window and loads the demo. self_test leaves the mouse free.
 * Fails with APP_ERR_ARG on NULL. Fails with APP_ERR_WINDOW or APP_ERR_BOOT
 * when startup fails. app_last_error describes the failure. */
app_status_t app_init(app_t *app, bool self_test);

/* Presents frames until the user quits. The loop is intentionally nonterminating
 * until quit. Returns APP_OK after a normal quit. */
app_status_t app_run(app_t *app);

/* Scripts forward, strafe, and a crate push, then reads a frame.
 * Fails with APP_ERR_CHECK when a motion or picture check fails. */
app_status_t app_self_test(app_t *app);

/* Releases everything app_init acquired. Safe after a failed init. */
void app_shutdown(app_t *app);

/* Text for the last init or check failure. */
const char *app_last_error(const app_t *app);

#endif /* NN_APP_H */
