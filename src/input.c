/* input.c: owns keyboard, mouse, and action axes. SDL stays in this file. */

#include <assert.h>
#include <stddef.h>
#include <string.h>

#include <SDL.h>

#include "input.h"
#include "vec.h"

enum { INPUT_MAX_EVENTS = 256 };

typedef struct {
    input_action_t action;
    SDL_Scancode positive;
    SDL_Scancode negative;
    bool has_negative;
} input_bind_t;

typedef struct {
    input_action_t action;
    SDL_Scancode key;
} input_edge_t;

static const input_bind_t INPUT_BINDS[] = {
    { INPUT_ACTION_FORWARD, SDL_SCANCODE_W, SDL_SCANCODE_S, true },
    { INPUT_ACTION_FORWARD, SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, true },
    { INPUT_ACTION_STRAFE, SDL_SCANCODE_D, SDL_SCANCODE_A, true },
    { INPUT_ACTION_STRAFE, SDL_SCANCODE_RIGHT, SDL_SCANCODE_LEFT, true },
    { INPUT_ACTION_RISE, SDL_SCANCODE_SPACE, SDL_SCANCODE_LCTRL, true }
};

static const input_edge_t INPUT_EDGES[] = {
    { INPUT_ACTION_JUMP, SDL_SCANCODE_SPACE },
    { INPUT_ACTION_TOGGLE, SDL_SCANCODE_C },
    { INPUT_ACTION_RESET, SDL_SCANCODE_R },
    { INPUT_ACTION_DEBUG, SDL_SCANCODE_F1 },
    { INPUT_ACTION_QUIT, SDL_SCANCODE_ESCAPE }
};

/* Clears one-frame edges and mouse deltas. */
static void input_clear_frame(input_t *in);

/* Applies one platform event. */
static void input_apply_event(input_t *in, const SDL_Event *event);

/* Records a key edge. Repeat events do not count as a fresh press. */
static void input_apply_key(input_t *in, const SDL_KeyboardEvent *key);

/* Records a mouse button edge. */
static void input_apply_button(input_t *in, const SDL_MouseButtonEvent *button);

/* Accumulates relative mouse motion. */
static void input_apply_motion(input_t *in, const SDL_MouseMotionEvent *motion);

/* Accumulates the wheel. */
static void input_apply_wheel(input_t *in, const SDL_MouseWheelEvent *wheel);

/* Marks matching edge actions on a fresh key-down. */
static void input_mark_edges(input_t *in, SDL_Scancode code);

/* Sums key binds for one action into [-1, 1]. */
static float input_key_axis(const input_t *in, input_action_t action);

/* True when a fresh key-down matches an edge bind. */
static bool input_edge_down(const input_t *in, input_action_t action);

static void input_clear_frame(input_t *in)
{
    assert(in != NULL);
    memset(in->pressed, 0, sizeof(in->pressed));
    memset(in->mouse_pressed, 0, sizeof(in->mouse_pressed));
    in->delta_x = 0.0f;
    in->delta_y = 0.0f;
    in->scroll_y = 0.0f;
}

static void input_mark_edges(input_t *in, SDL_Scancode code)
{
    size_t idx = 0;

    for (idx = 0; idx < sizeof(INPUT_EDGES) / sizeof(INPUT_EDGES[0]); idx++) {
        if (INPUT_EDGES[idx].key == code)
            in->pressed[code] = true;
    }
}

static void input_apply_key(input_t *in, const SDL_KeyboardEvent *key)
{
    SDL_Scancode code = key->keysym.scancode;

    if ((size_t)code >= (size_t)INPUT_KEY_COUNT)
        return;
    if (key->repeat != 0)
        return;
    if (key->type == SDL_KEYDOWN) {
        in->held[code] = true;
        in->pressed[code] = true;
        input_mark_edges(in, code);
        return;
    }
    in->held[code] = false;
}

static void input_apply_button(input_t *in, const SDL_MouseButtonEvent *button)
{
    size_t index = 0;

    if (button->button < 1)
        return;
    if ((size_t)button->button > (size_t)INPUT_MOUSE_BUTTONS)
        return;
    index = (size_t)button->button - 1;
    if (button->type == SDL_MOUSEBUTTONDOWN) {
        in->mouse_held[index] = true;
        in->mouse_pressed[index] = true;
        return;
    }
    in->mouse_held[index] = false;
}

static void input_apply_motion(input_t *in, const SDL_MouseMotionEvent *motion)
{
    in->cursor_x = (float)motion->x;
    in->cursor_y = (float)motion->y;
    in->delta_x += (float)motion->xrel;
    in->delta_y += (float)motion->yrel;
}

static void input_apply_wheel(input_t *in, const SDL_MouseWheelEvent *wheel)
{
    in->scroll_y += wheel->preciseY;
}

static void input_apply_event(input_t *in, const SDL_Event *event)
{
    switch (event->type) {
    case SDL_QUIT:
        in->quit = true;
        break;
    case SDL_KEYDOWN:
        input_apply_key(in, &event->key);
        break;
    case SDL_KEYUP:
        input_apply_key(in, &event->key);
        break;
    case SDL_MOUSEBUTTONDOWN:
        input_apply_button(in, &event->button);
        break;
    case SDL_MOUSEBUTTONUP:
        input_apply_button(in, &event->button);
        break;
    case SDL_MOUSEMOTION:
        input_apply_motion(in, &event->motion);
        break;
    case SDL_MOUSEWHEEL:
        input_apply_wheel(in, &event->wheel);
        break;
    default:
        break;
    }
}

static float input_bind_value(const input_t *in, const input_bind_t *bind)
{
    float value = 0.0f;

    assert((size_t)bind->positive < (size_t)INPUT_KEY_COUNT);
    if (in->held[bind->positive])
        value += 1.0f;
    if (!bind->has_negative)
        return value;
    assert((size_t)bind->negative < (size_t)INPUT_KEY_COUNT);
    if (in->held[bind->negative])
        value -= 1.0f;
    return value;
}

static float input_key_axis(const input_t *in, input_action_t action)
{
    float value = 0.0f;
    size_t idx = 0;

    for (idx = 0; idx < sizeof(INPUT_BINDS) / sizeof(INPUT_BINDS[0]); idx++) {
        if (INPUT_BINDS[idx].action == action)
            value += input_bind_value(in, &INPUT_BINDS[idx]);
    }
    return vec_clampf(value, -1.0f, 1.0f);
}

static bool input_edge_down(const input_t *in, input_action_t action)
{
    size_t idx = 0;

    for (idx = 0; idx < sizeof(INPUT_EDGES) / sizeof(INPUT_EDGES[0]); idx++) {
        SDL_Scancode code = INPUT_EDGES[idx].key;

        if (INPUT_EDGES[idx].action != action)
            continue;
        if ((size_t)code >= (size_t)INPUT_KEY_COUNT)
            return false;
        if (in->pressed[code])
            return true;
    }
    return false;
}

void input_init(input_t *in)
{
    assert(in != NULL);
    assert(SDL_NUM_SCANCODES <= INPUT_KEY_COUNT);
    memset(in, 0, sizeof(*in));
}

void input_poll(input_t *in)
{
    SDL_Event event;
    size_t count = 0;

    assert(in != NULL);
    input_clear_frame(in);
    /* Bounded drain of the platform queue. Leftover events wait for the next frame. */
    while (count < (size_t)INPUT_MAX_EVENTS && SDL_PollEvent(&event) != 0) {
        input_apply_event(in, &event);
        count += 1;
    }
}

float input_axis(const input_t *in, input_action_t action)
{
    assert(in != NULL);
    assert((size_t)action < (size_t)INPUT_ACTION_COUNT);
    if (in->scripted)
        return in->script_axis[action];
    if (action == INPUT_ACTION_LOOK_X)
        return in->delta_x;
    if (action == INPUT_ACTION_LOOK_Y)
        return in->delta_y;
    return input_key_axis(in, action);
}

bool input_pressed(const input_t *in, input_action_t action)
{
    assert(in != NULL);
    assert((size_t)action < (size_t)INPUT_ACTION_COUNT);
    if (in->scripted)
        return in->script_pressed[action];
    return input_edge_down(in, action);
}

bool input_quit(const input_t *in)
{
    assert(in != NULL);
    return in->quit;
}

void input_script_enable(input_t *in, bool enabled)
{
    assert(in != NULL);
    in->scripted = enabled;
}

void input_script_axis(input_t *in, input_action_t action, float value)
{
    assert(in != NULL);
    assert((size_t)action < (size_t)INPUT_ACTION_COUNT);
    in->script_axis[action] = value;
}

void input_script_press(input_t *in, input_action_t action, bool pressed)
{
    assert(in != NULL);
    assert((size_t)action < (size_t)INPUT_ACTION_COUNT);
    in->script_pressed[action] = pressed;
}
