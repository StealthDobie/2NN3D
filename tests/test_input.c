/* test_input.c: game-supplied bindings, one-frame edges, and scripted input. */

#include "nn3d/input.h"
#include "test.h"

enum {
    INPUT_TEST_MOVE = 0,
    INPUT_TEST_LOOK = 1,
    INPUT_TEST_FIRE = 2,
    INPUT_TEST_AXES = 3,
    INPUT_TEST_EDGES = 1
};

static const float INPUT_TEST_MOUSE_PX = 12.0f;
static const float INPUT_TEST_SCRIPT = 0.5f;

static const input_axis_bind_t INPUT_TEST_AXIS_BINDS[INPUT_TEST_AXES] = {
    { INPUT_TEST_MOVE, INPUT_SOURCE_KEYS, INPUT_KEY_W, INPUT_KEY_S },
    { INPUT_TEST_MOVE, INPUT_SOURCE_KEYS, INPUT_KEY_UP, INPUT_KEY_DOWN },
    { INPUT_TEST_LOOK, INPUT_SOURCE_MOUSE_X, INPUT_KEY_NONE, INPUT_KEY_NONE }
};

static const input_edge_bind_t INPUT_TEST_EDGE_BINDS[INPUT_TEST_EDGES] = {
    { INPUT_TEST_FIRE, INPUT_KEY_SPACE }
};

/* The bindings above as a map. */
static input_map_t test_input_map(void);

/* Held keys drive an axis; two binds for one action clamp to 1. */
static void test_input_axes(void);

/* An edge fires on press and clears at end of frame while still held. */
static void test_input_edges(void);

/* Mouse motion accumulates within a frame and clears after it. */
static void test_input_mouse(void);

/* The script replaces devices while enabled. */
static void test_input_script(void);

/* Maps naming unknown actions or keys are rejected. */
static void test_input_errors(void);

void test_input_run(void)
{
    test_input_axes();
    test_input_edges();
    test_input_mouse();
    test_input_script();
    test_input_errors();
}

static input_map_t test_input_map(void)
{
    return (input_map_t){
        .axes = INPUT_TEST_AXIS_BINDS,
        .axis_count = (size_t)INPUT_TEST_AXES,
        .edges = INPUT_TEST_EDGE_BINDS,
        .edge_count = (size_t)INPUT_TEST_EDGES
    };
}

static void test_input_axes(void)
{
    input_t in;

    if (!test_check(input_init(&in, test_input_map()) == INPUT_OK, "input init"))
        return;
    test_check(test_near(input_axis(&in, INPUT_TEST_MOVE), 0.0f), "idle axis is zero");
    input_feed_key(&in, INPUT_KEY_W, true);
    test_check(test_near(input_axis(&in, INPUT_TEST_MOVE), 1.0f), "held key drives axis");
    input_feed_key(&in, INPUT_KEY_UP, true);
    test_check(test_near(input_axis(&in, INPUT_TEST_MOVE), 1.0f), "two binds clamp to one");
    input_feed_key(&in, INPUT_KEY_W, false);
    input_feed_key(&in, INPUT_KEY_UP, false);
    input_feed_key(&in, INPUT_KEY_S, true);
    test_check(test_near(input_axis(&in, INPUT_TEST_MOVE), -1.0f), "negative key");
    input_end_frame(&in);
    test_check(test_near(input_axis(&in, INPUT_TEST_MOVE), -1.0f), "held key survives the frame");
}

static void test_input_edges(void)
{
    input_t in;

    if (!test_check(input_init(&in, test_input_map()) == INPUT_OK, "input init"))
        return;
    test_check(!input_is_pressed(&in, INPUT_TEST_FIRE), "no edge at rest");
    input_feed_key(&in, INPUT_KEY_SPACE, true);
    test_check(input_is_pressed(&in, INPUT_TEST_FIRE), "edge on press");
    input_end_frame(&in);
    test_check(!input_is_pressed(&in, INPUT_TEST_FIRE), "edge lasts one frame while held");
    input_feed_quit(&in);
    test_check(input_has_quit(&in), "quit is recorded");
    input_feed_key(&in, (size_t)INPUT_KEY_COUNT, true);
    test_check(!input_is_pressed(&in, INPUT_TEST_FIRE), "unknown key is ignored");
}

static void test_input_mouse(void)
{
    input_t in;
    input_motion_t motion = { .delta_x = INPUT_TEST_MOUSE_PX };

    if (!test_check(input_init(&in, test_input_map()) == INPUT_OK, "input init"))
        return;
    input_feed_motion(&in, motion);
    input_feed_motion(&in, motion);
    float moved_px = INPUT_TEST_MOUSE_PX + INPUT_TEST_MOUSE_PX;
    test_check(test_near(input_axis(&in, INPUT_TEST_LOOK), moved_px), "mouse motion accumulates");
    input_end_frame(&in);
    test_check(test_near(input_axis(&in, INPUT_TEST_LOOK), 0.0f), "mouse delta clears");
}

static void test_input_script(void)
{
    input_t in;

    if (!test_check(input_init(&in, test_input_map()) == INPUT_OK, "input init"))
        return;
    input_feed_key(&in, INPUT_KEY_W, true);
    input_script_enable(&in, true);
    input_script_axis(&in, INPUT_TEST_MOVE, INPUT_TEST_SCRIPT);
    input_script_press(&in, INPUT_TEST_FIRE, true);
    test_check(test_near(input_axis(&in, INPUT_TEST_MOVE), INPUT_TEST_SCRIPT),
               "script overrides keys");
    test_check(input_is_pressed(&in, INPUT_TEST_FIRE), "scripted edge");
    input_script_enable(&in, false);
    test_check(test_near(input_axis(&in, INPUT_TEST_MOVE), 1.0f), "devices return");
}

static void test_input_errors(void)
{
    input_t in;
    input_axis_bind_t bad_axis = { INPUT_MAX_ACTIONS, INPUT_SOURCE_KEYS, INPUT_KEY_W, INPUT_KEY_S };
    input_edge_bind_t bad_edge = { INPUT_TEST_FIRE, INPUT_KEY_NONE };
    input_map_t map = { .axes = &bad_axis, .axis_count = 1 };

    test_check(input_init(NULL, test_input_map()) == INPUT_ERR_ARG, "init null");
    test_check(input_init(&in, map) == INPUT_ERR_MAP, "unknown action rejected");
    map = (input_map_t){ .edges = &bad_edge, .edge_count = 1 };
    test_check(input_init(&in, map) == INPUT_ERR_MAP, "edge without a key rejected");
    map = (input_map_t){ .axes = NULL, .axis_count = 1 };
    test_check(input_init(&in, map) == INPUT_ERR_ARG, "missing table rejected");
    test_check(test_near(input_axis(NULL, INPUT_TEST_MOVE), 0.0f), "axis null");
    test_check(!input_is_pressed(&in, INPUT_MAX_ACTIONS), "pressed unknown action");
}
