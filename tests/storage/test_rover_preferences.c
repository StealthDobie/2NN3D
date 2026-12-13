/* Exercise Rover's keyboard capture and save triggers with the shipped course. */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "preferences_host.h"
#include "rover.h"

enum { TEST_WIDTH = 1280, TEST_HEIGHT = 720 };

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "Line %d failed: %s\n", __LINE__, #condition); \
    exit(EXIT_FAILURE); \
} } while (0)

struct window {
    int32_t width;
    int32_t height;
};

static rover_t rover;

/* Test stored letters against the loaded course without changing its defaults. */
static void test_invalid_bindings(void);
/* Drive live pause menu capture, including a swap and cancellation. */
static void test_capture(void);
/* Deliver one key edge to the production menu with the expected rebind event. */
static void test_press(input_key_t key, bool expected);

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    window_t window = {.width = TEST_WIDTH, .height = TEST_HEIGHT};
    rover.window = &window;
    size_t line = 0;
    course_t *course = &rover.demo.course;
    CHECK(course_load(course, &line, argv[1]) == COURSE_OK);
    rover_update_settings(&rover, true, false, false);
    CHECK(slot.reads == 0 && slot.writes == 0);
    test_invalid_bindings();
    test_capture();

    CHECK(course_load(course, &line, argv[1]) == COURSE_OK);
    bool chase = false;
    CHECK(rover_load_settings(&rover, &chase) == ROVER_OK && chase);
    CHECK(*rover_pause_binding(course, DEMO_ACTION_TOGGLE) == INPUT_KEY_R);
    CHECK(*rover_pause_binding(course, DEMO_ACTION_RESET) == INPUT_KEY_C);
    rover_update_settings(&rover, true, false, false);
    CHECK(slot.writes == 2 && strstr(slot.text, "camera=free\n"));
    slot.fail_write = true;
    rover_update_settings(&rover, false, true, false);
    CHECK(slot.writes == 3 && !rover.preferences.persistent);
    CHECK(strstr(slot.text, "camera=free\n"));
    slot = (test_host_t){.text = "version=1\ncamera=chase\n"};
    CHECK(rover_load_settings(&rover, &chase) == ROVER_OK);
    *rover_pause_binding(course, DEMO_ACTION_RESET) = INPUT_KEY_G;
    rover_update_settings(&rover, true, true, true);
    CHECK(!rover.preferences.persistent && slot.writes == 0);
    return EXIT_SUCCESS;
}

static void test_invalid_bindings(void)
{
    const char *invalid[] = {"", "a", "AB", "9", "@", "[", "A", "D", "G", "S", "W", "R"};
    course_t *course = &rover.demo.course;
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        slot = (test_host_t){0};
        int written = snprintf(slot.text, sizeof(slot.text),
                               "version=1\ncamera=free\nbind.camera=%s\n", invalid[i]);
        CHECK(written > 0 && (size_t)written < sizeof(slot.text));
        bool chase = true;
        CHECK(rover_load_settings(&rover, &chase) == ROVER_ERR_SETTINGS);
        CHECK(chase && !rover.preferences.persistent);
        CHECK(*rover_pause_binding(course, DEMO_ACTION_TOGGLE) == INPUT_KEY_C);
        rover_update_settings(&rover, true, false, false);
        CHECK(slot.writes == 0);
    }
    CHECK(!rover_pause_keys_available(course, INPUT_KEY_TAB, INPUT_KEY_R));
    CHECK(!rover_pause_keys_available(course, INPUT_KEY_ESCAPE, INPUT_KEY_R));
    CHECK(!rover_pause_keys_available(course, INPUT_KEY_C, INPUT_PAD_START));
    CHECK(!rover_pause_keys_available(course, INPUT_KEY_C, INPUT_KEY_1));
    CHECK(!rover_pause_keys_available(course, INPUT_KEY_C, INPUT_KEY_NONE));
    for (input_key_t key = INPUT_KEY_A; key <= INPUT_KEY_Z; ++key) {
        char letter = (char)('A' + key - INPUT_KEY_A);
        bool available = strchr("ABDGHLMRSVWY", letter) == NULL;
        CHECK(rover_pause_keys_available(course, key, INPUT_KEY_R) == available);
    }
}

static void test_capture(void)
{
    slot = (test_host_t){.text = "version=1\ncamera=chase\n"};
    bool chase = false;
    CHECK(rover_load_settings(&rover, &chase) == ROVER_OK && chase);
    CHECK(rover.preferences.persistent);
    test_press(INPUT_KEY_TAB, false);
    test_press(INPUT_KEY_DOWN, false);
    test_press(INPUT_KEY_ENTER, false);
    test_press(INPUT_KEY_W, false);
    test_press(INPUT_KEY_G, false);
    test_press(INPUT_KEY_1, false);
    CHECK(rover.pause.menu.capturing);
    test_press(INPUT_KEY_ESCAPE, false);
    CHECK(!rover.pause.menu.capturing && rover.pause.open && slot.writes == 0);
    test_press(INPUT_KEY_ENTER, false);
    test_press(INPUT_KEY_C, false);
    CHECK(!rover.pause.menu.capturing && slot.writes == 0);
    test_press(INPUT_KEY_ENTER, false);
    test_press(INPUT_KEY_R, true);
    test_press(INPUT_KEY_TAB, false);
    CHECK(!rover.pause.open && slot.writes == 1 && slot.reads == 2);
    CHECK(strcmp(slot.text, "version=1\ncamera=chase\nbind.camera=R\nbind.reset=C\n") == 0);
}

static void test_press(input_key_t key, bool expected)
{
    assert(key > INPUT_KEY_NONE);
    rover.input = (input_t){0};
    rover.input.pressed[key] = true;
    bool rebound = false;
    CHECK(rover_pause_step(&rover, &rebound, 0) == ROVER_OK);
    CHECK(rebound == expected);
    rover_update_settings(&rover, true, true, rebound);
}

void window_drawable_size(const window_t *window, int32_t *width, int32_t *height)
{
    assert(window && width && height);
    *width = window->width;
    *height = window->height;
}

float window_display_scale(const window_t *window)
{
    (void)window;
    return 1;
}

/* The menu reads window geometry even without drawing. Rendering must never run. */
hud_insets_t window_safe_insets(const window_t *window)
{
    (void)window;
    return (hud_insets_t){0};
}

float window_hud_units_per_point(const window_t *window)
{
    (void)window;
    return 1;
}

render_status_t render_draw_hud_rect(renderer_t *renderer, hud_view_t view, hud_rect_t rect,
                                     vec3_t color)
{
    (void)renderer;
    (void)view;
    (void)rect;
    (void)color;
    abort();
}

render_status_t render_draw_hud_text(renderer_t *renderer, hud_view_t view, const char *text,
                                     hud_text_style_t style)
{
    (void)renderer;
    (void)view;
    (void)text;
    (void)style;
    abort();
}

render_status_t render_draw_hud_batch(renderer_t *renderer, hud_view_t view,
                                      const hud_batch_t *batch, vec3_t color)
{
    (void)renderer;
    (void)view;
    (void)batch;
    (void)color;
    abort();
}
