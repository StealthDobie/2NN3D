/* input.c: owns key, mouse, and action state fed by the platform layer. */

#include <assert.h>
#include <string.h>

#include "nn3d/input.h"
#include "nn3d/vec.h"

enum { INPUT_MAX_BINDS = 64 };

/* Propagates any non-OK status. Permitted only in functions that acquire nothing. */
#define INPUT_TRY(expr)                       \
    do {                                      \
        input_status_t input_try_s_ = (expr); \
        if (input_try_s_ != INPUT_OK)         \
            return input_try_s_;              \
    } while (0)

/* Rejects a NULL input or a NULL array with a non-zero count.
 * Fails with INPUT_ERR_ARG. */
static input_status_t input_validate_args(const input_t *in, input_map_t map);

/* Rejects a map with too many binds or a bind out of range.
 * Fails with INPUT_ERR_MAP. */
static input_status_t input_validate_map(input_map_t map);

/* True when every axis bind names a known action and usable keys. */
static bool input_axes_are_valid(input_map_t map);

/* True when every edge bind names a known action and a real key. */
static bool input_edges_are_valid(input_map_t map);

/* True when key indexes the held and pressed arrays. */
static bool input_is_key(size_t key);

/* Sum of every bind of one source kind for an action. */
static float input_sum(const input_t *in, size_t action, input_source_t source);

/* Current value of one bind. The bind was validated by input_init. */
static float input_bind_value(const input_t *in, const input_axis_bind_t *bind);

/* +1, -1, or 0 from the two keys of a key bind. */
static float input_key_pair(const input_t *in, input_key_t positive, input_key_t negative);

input_status_t input_init(input_t *in, input_map_t map)
{
    INPUT_TRY(input_validate_args(in, map));
    INPUT_TRY(input_validate_map(map));

    memset(in, 0, sizeof(*in));
    in->map = map;
    return INPUT_OK;
}

void input_feed_key(input_t *in, size_t key, bool down)
{
    if (in == NULL || !input_is_key(key))
        return;
    in->held[key] = down;
    if (down)
        in->pressed[key] = true;
}

void input_feed_button(input_t *in, size_t button, bool down)
{
    if (in == NULL || button < 1 || button > (size_t)INPUT_MOUSE_BUTTONS)
        return;

    size_t idx = button - 1;
    in->mouse_held[idx] = down;
    if (down)
        in->mouse_pressed[idx] = true;
}

void input_feed_motion(input_t *in, input_motion_t motion)
{
    if (in == NULL)
        return;
    in->cursor_x = motion.x;
    in->cursor_y = motion.y;
    in->delta_x += motion.delta_x;
    in->delta_y += motion.delta_y;
}

void input_feed_scroll(input_t *in, float delta_y)
{
    if (in == NULL)
        return;
    in->scroll_y += delta_y;
}

void input_feed_quit(input_t *in)
{
    if (in == NULL)
        return;
    in->quit = true;
}

void input_end_frame(input_t *in)
{
    if (in == NULL)
        return;
    memset(in->pressed, 0, sizeof(in->pressed));
    memset(in->mouse_pressed, 0, sizeof(in->mouse_pressed));
    in->delta_x = 0.0f;
    in->delta_y = 0.0f;
    in->scroll_y = 0.0f;
}

float input_axis(const input_t *in, size_t action)
{
    if (in == NULL || action >= (size_t)INPUT_MAX_ACTIONS)
        return 0.0f;
    if (in->scripted)
        return in->script_axis[action];

    float keys = vec_clampf(input_sum(in, action, INPUT_SOURCE_KEYS), -1.0f, 1.0f);
    float mouse = input_sum(in, action, INPUT_SOURCE_MOUSE_X)
                + input_sum(in, action, INPUT_SOURCE_MOUSE_Y);
    return keys + mouse;
}

bool input_is_pressed(const input_t *in, size_t action)
{
    if (in == NULL || action >= (size_t)INPUT_MAX_ACTIONS)
        return false;
    if (in->scripted)
        return in->script_pressed[action];

    assert(in->map.edge_count <= (size_t)INPUT_MAX_BINDS);
    for (size_t idx = 0; idx < in->map.edge_count; idx++) {
        const input_edge_bind_t *bind = &in->map.edges[idx];

        if (bind->action == action && in->pressed[bind->key])
            return true;
    }
    return false;
}

bool input_has_quit(const input_t *in)
{
    if (in == NULL)
        return false;
    return in->quit;
}

void input_script_enable(input_t *in, bool enabled)
{
    if (in == NULL)
        return;
    in->scripted = enabled;
}

void input_script_axis(input_t *in, size_t action, float value)
{
    if (in == NULL || action >= (size_t)INPUT_MAX_ACTIONS)
        return;
    in->script_axis[action] = value;
}

void input_script_press(input_t *in, size_t action, bool pressed)
{
    if (in == NULL || action >= (size_t)INPUT_MAX_ACTIONS)
        return;
    in->script_pressed[action] = pressed;
}

static input_status_t input_validate_args(const input_t *in, input_map_t map)
{
    bool axes_missing = map.axes == NULL && map.axis_count != 0;
    bool edges_missing = map.edges == NULL && map.edge_count != 0;

    if (in == NULL || axes_missing || edges_missing)
        return INPUT_ERR_ARG;
    return INPUT_OK;
}

static input_status_t input_validate_map(input_map_t map)
{
    bool fits = map.axis_count <= (size_t)INPUT_MAX_BINDS
             && map.edge_count <= (size_t)INPUT_MAX_BINDS;

    if (!fits || !input_axes_are_valid(map) || !input_edges_are_valid(map))
        return INPUT_ERR_MAP;
    return INPUT_OK;
}

static bool input_axes_are_valid(input_map_t map)
{
    assert(map.axis_count <= (size_t)INPUT_MAX_BINDS);
    for (size_t idx = 0; idx < map.axis_count; idx++) {
        const input_axis_bind_t *bind = &map.axes[idx];

        if (bind->action >= (size_t)INPUT_MAX_ACTIONS)
            return false;
        if (!input_is_key((size_t)bind->positive) || !input_is_key((size_t)bind->negative))
            return false;
    }
    return true;
}

static bool input_edges_are_valid(input_map_t map)
{
    assert(map.edge_count <= (size_t)INPUT_MAX_BINDS);
    for (size_t idx = 0; idx < map.edge_count; idx++) {
        const input_edge_bind_t *bind = &map.edges[idx];

        if (bind->action >= (size_t)INPUT_MAX_ACTIONS)
            return false;
        if (bind->key == INPUT_KEY_NONE || !input_is_key((size_t)bind->key))
            return false;
    }
    return true;
}

static bool input_is_key(size_t key)
{
    return key < (size_t)INPUT_KEY_COUNT;
}

static float input_sum(const input_t *in, size_t action, input_source_t source)
{
    float value = 0.0f;

    assert(in->map.axis_count <= (size_t)INPUT_MAX_BINDS);
    for (size_t idx = 0; idx < in->map.axis_count; idx++) {
        const input_axis_bind_t *bind = &in->map.axes[idx];

        if (bind->action == action && bind->source == source)
            value += input_bind_value(in, bind);
    }
    return value;
}

static float input_bind_value(const input_t *in, const input_axis_bind_t *bind)
{
    assert(in != NULL);
    assert(bind != NULL);
    switch (bind->source) {
    case INPUT_SOURCE_KEYS:
        return input_key_pair(in, bind->positive, bind->negative);
    case INPUT_SOURCE_MOUSE_X:
        return in->delta_x;
    case INPUT_SOURCE_MOUSE_Y:
        return in->delta_y;
    default:
        return 0.0f;
    }
}

static float input_key_pair(const input_t *in, input_key_t positive, input_key_t negative)
{
    float value = 0.0f;

    assert(input_is_key((size_t)positive));
    assert(input_is_key((size_t)negative));
    if (positive != INPUT_KEY_NONE && in->held[positive])
        value += 1.0f;
    if (negative != INPUT_KEY_NONE && in->held[negative])
        value -= 1.0f;
    return value;
}
