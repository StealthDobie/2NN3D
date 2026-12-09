#ifndef NN_INPUT_H
#define NN_INPUT_H

#include <stdbool.h>
#include <stddef.h>

enum {
    INPUT_KEY_COUNT = 512,
    INPUT_MOUSE_BUTTONS = 3
};

typedef enum {
    INPUT_ACTION_FORWARD = 0,
    INPUT_ACTION_STRAFE = 1,
    INPUT_ACTION_RISE = 2,
    INPUT_ACTION_LOOK_X = 3,
    INPUT_ACTION_LOOK_Y = 4,
    INPUT_ACTION_JUMP = 5,
    INPUT_ACTION_TOGGLE = 6,
    INPUT_ACTION_RESET = 7,
    INPUT_ACTION_DEBUG = 8,
    INPUT_ACTION_QUIT = 9,
    INPUT_ACTION_COUNT = 10
} input_action_t;

/* held/pressed are indexed by SDL scancode. scripted replaces device axes
 * until input_script_enable clears it. */
typedef struct {
    bool held[INPUT_KEY_COUNT];
    bool pressed[INPUT_KEY_COUNT];
    bool mouse_held[INPUT_MOUSE_BUTTONS];
    bool mouse_pressed[INPUT_MOUSE_BUTTONS];
    float cursor_x;
    float cursor_y;
    float delta_x;
    float delta_y;
    float scroll_y;
    bool quit;
    bool scripted;
    float script_axis[INPUT_ACTION_COUNT];
    bool script_pressed[INPUT_ACTION_COUNT];
} input_t;

/* Clears device state. Does not open a window. */
void input_init(input_t *in);

/* Polls the platform queue. Bounded each frame. Sets quit on close. */
void input_poll(input_t *in);

/* Axis in [-1, 1] for keys. Mouse axes are pixel deltas since the last poll. */
float input_axis(const input_t *in, input_action_t action);

/* True on the frame an edge action was pressed. */
bool input_pressed(const input_t *in, input_action_t action);

/* True after a close request. */
bool input_quit(const input_t *in);

/* When enabled, axis and pressed read the script values instead of devices. */
void input_script_enable(input_t *in, bool enabled);

/* Sets one scripted axis. Ignored until the script is enabled. */
void input_script_axis(input_t *in, input_action_t action, float value);

/* Sets one scripted edge. The caller clears it on the next step. */
void input_script_press(input_t *in, input_action_t action, bool pressed);

#endif /* NN_INPUT_H */
