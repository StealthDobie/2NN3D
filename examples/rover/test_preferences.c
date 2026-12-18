/* Exercise Rover's keyboard and controller remaps with the shipped course. */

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
static const preferences_cfg_t cfg = {
    .organization = "org", .application = "game", .filename = "save"
};

/* Load the shipped bindings and point the input map at their live fields. */
static void test_load_course(const char *path);
/* Verify save attempts re-read the slot, respect conflicts and fail closed on I/O errors. */
static void test_storage(void);
/* One extra byte in an edited field must stop the write before the host sees it. */
static void test_write_limit(settings_schema_t schema);
/* Test stored letters against the loaded course without changing its defaults. */
static void test_invalid_bindings(void);
/* Drive live pause menu capture, including a swap and cancellation. */
static void test_capture(void);
/* Remap and swap pad buttons without touching the keyboard settings or storage. */
static void test_pad_capture(void);
/* Check both actions through the live map and reject duplicate assignments. */
static void test_actions(input_key_t camera, input_key_t reset);
/* Feed a complete physical press while keeping its edge until the end of the frame. */
static void test_tap(input_key_t key);
/* Deliver one key edge to the production menu with the expected rebind event. */
static void test_press(input_key_t key, bool expected);

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    window_t window = {.width = TEST_WIDTH, .height = TEST_HEIGHT};
    rover.window = &window;
    course_t *course = &rover.demo.course;
    test_load_course(argv[1]);
    rover_update_settings(&rover, true, false, false);
    CHECK(slot.reads == 0 && slot.writes == 0);
    test_storage();
    test_invalid_bindings();
    test_capture();

    test_load_course(argv[1]);
    bool chase = false;
    CHECK(rover_load_settings(&rover, &chase) == ROVER_OK && chase);
    test_actions(INPUT_KEY_R, INPUT_KEY_C);
    test_actions(INPUT_PAD_NORTH, INPUT_PAD_RIGHT_SHOULDER);
    rover_update_settings(&rover, true, false, false);
    CHECK(slot.writes == 2 && strstr(slot.text, "camera=free\n"));
    slot.fail_write = true;
    rover_update_settings(&rover, false, true, false);
    CHECK(slot.writes == 3 && !rover.preferences.persistent);
    CHECK(strstr(slot.text, "camera=free\n"));
    CHECK(rover_load_settings(&rover, &chase) == ROVER_OK && !chase);
    slot = (test_host_t){.text = "version=1\ncamera=chase\n"};
    CHECK(rover_load_settings(&rover, &chase) == ROVER_OK);
    *rover_pause_binding(course, DEMO_ACTION_RESET) = INPUT_KEY_G;
    rover_update_settings(&rover, true, true, true);
    CHECK(!rover.preferences.persistent && slot.writes == 0);
    return EXIT_SUCCESS;
}

static void test_load_course(const char *path)
{
    size_t line = 0;
    course_t *course = &rover.demo.course;
    CHECK(course_load(course, &line, path) == COURSE_OK);
    input_map_t map = {
        .axes = course->axes, .axis_count = course->axis_count,
        .edges = course->edges, .edge_count = course->edge_count
    };
    CHECK(input_init(&rover.input, map) == INPUT_OK);
}

static void test_storage(void)
{
    preferences_t prefs = {0};
    static const settings_rule_t rule = {.key = "level"};
    char value[] = "a\nb";
    settings_field_t field = {.rule = &rule, .value = value, .capacity = sizeof(value)};
    settings_schema_t schema = {.fields = &field, .count = 1};
    CHECK(preferences_load(&prefs, schema, cfg) == PREFERENCES_ERR_ARG);
    CHECK(!preferences_can_save(&prefs) && slot.reads == 0);
    strcpy(value, "low");
    CHECK(preferences_load(&prefs, schema, cfg) == PREFERENCES_OK);
    CHECK(!prefs.persistent && slot.reads == 1 && slot.writes == 0);
    CHECK(strcmp(prefs.path, "/org/game/save") == 0);
    CHECK(preferences_save(&prefs, schema) == PREFERENCES_OK);
    CHECK(prefs.persistent && slot.reads == 2 && slot.writes == 1);
    strcpy(slot.text, "version=1\nlevel=max\n");
    CHECK(preferences_save(&prefs, schema) == PREFERENCES_ERR_CONFLICT);
    CHECK(!prefs.persistent && slot.reads == 3 && slot.writes == 1);
    CHECK(strcmp(slot.text, "version=1\nlevel=max\n") == 0);
    CHECK(preferences_load(&prefs, schema, cfg) == PREFERENCES_OK);
    CHECK(strcmp(value, "max") == 0);
    slot.fail_read = true;
    CHECK(preferences_save(&prefs, schema) == PREFERENCES_ERR_STORAGE);
    CHECK(!prefs.persistent && slot.writes == 1);
    CHECK(preferences_save(&prefs, schema) == PREFERENCES_ERR_DISABLED);
    CHECK(slot.writes == 1);
    test_write_limit(schema);
}

static void test_write_limit(settings_schema_t schema)
{
    preferences_t prefs = {0};
    slot = (test_host_t){.text = "version=1\nlevel=lo\n"};
    const char filler[] = "x=\n";
    size_t used = strlen(slot.text);
    while (used + sizeof(filler) - 1 <= PREFERENCES_BYTES) {
        memcpy(slot.text + used, filler, sizeof(filler));
        used += sizeof(filler) - 1;
    }
    CHECK(used == 4096);
    CHECK(preferences_load(&prefs, schema, cfg) == PREFERENCES_OK);
    CHECK(preferences_save(&prefs, schema) == PREFERENCES_OK);
    CHECK(slot.writes == 1 && strlen(slot.text) == 4096);
    strcpy(schema.fields[0].value, "low");
    CHECK(preferences_save(&prefs, schema) == PREFERENCES_ERR_LIMIT);
    CHECK(!prefs.persistent && slot.writes == 1 && strlen(slot.text) == 4096);
    memset(slot.text, 'x', PREFERENCES_BYTES + 1);
    CHECK(preferences_load(&prefs, schema, cfg) == PREFERENCES_ERR_STORAGE);
    CHECK(!prefs.persistent && slot.writes == 1);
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
    test_pad_capture();
    test_press(INPUT_KEY_TAB, false);
    test_press(INPUT_KEY_DOWN, false);
    test_press(INPUT_KEY_ENTER, false);
    test_press(INPUT_PAD_NORTH, false);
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
    test_actions(INPUT_KEY_R, INPUT_KEY_C);
    test_actions(INPUT_PAD_RIGHT_SHOULDER, INPUT_PAD_LEFT_SHOULDER);
}

static void test_pad_capture(void)
{
    test_press(INPUT_PAD_START, false);
    CHECK(rover.pause.open);
    test_press(INPUT_PAD_DOWN, false);
    test_press(INPUT_PAD_DOWN, false);
    test_press(INPUT_PAD_DOWN, false);
    test_press(INPUT_PAD_SOUTH, false);
    test_press(INPUT_KEY_F, false);
    CHECK(rover.pause.menu.capturing);
    test_press(INPUT_PAD_EAST, false);
    CHECK(!rover.pause.menu.capturing && rover.pause.open);
    test_press(INPUT_PAD_SOUTH, false);
    test_press(INPUT_PAD_LEFT_SHOULDER, false);
    CHECK(!rover.pause.menu.capturing);
    test_actions(INPUT_PAD_LEFT_SHOULDER, INPUT_PAD_RIGHT_SHOULDER);
    test_press(INPUT_PAD_SOUTH, false);
    test_press(INPUT_PAD_RIGHT_SHOULDER, false);
    test_press(INPUT_PAD_START, false);
    CHECK(!rover.pause.open && slot.reads == 1 && slot.writes == 0);
    CHECK(rover.preferences.persistent && strcmp(slot.text, "version=1\ncamera=chase\n") == 0);
    test_actions(INPUT_PAD_RIGHT_SHOULDER, INPUT_PAD_LEFT_SHOULDER);
    test_actions(INPUT_KEY_C, INPUT_KEY_R);
}

static void test_actions(input_key_t camera, input_key_t reset)
{
    test_tap(camera);
    CHECK(input_is_pressed(&rover.input, DEMO_ACTION_TOGGLE));
    CHECK(!input_is_pressed(&rover.input, DEMO_ACTION_RESET));
    input_end_frame(&rover.input);
    test_tap(reset);
    CHECK(input_is_pressed(&rover.input, DEMO_ACTION_RESET));
    CHECK(!input_is_pressed(&rover.input, DEMO_ACTION_TOGGLE));
    input_end_frame(&rover.input);
}

static void test_tap(input_key_t key)
{
    assert(key > INPUT_KEY_NONE);
    if (key >= INPUT_PAD_SOUTH) {
        input_feed_pad_button(&rover.input, key, true);
        input_feed_pad_button(&rover.input, key, false);
    } else {
        input_feed_key(&rover.input, (size_t)key, true);
        input_feed_key(&rover.input, (size_t)key, false);
    }
}

static void test_press(input_key_t key, bool expected)
{
    test_tap(key);
    bool rebound = false;
    CHECK(rover_pause_step(&rover, &rebound, 0) == ROVER_OK);
    CHECK(rebound == expected);
    rover_update_settings(&rover, true, true, rebound);
    input_end_frame(&rover.input);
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
