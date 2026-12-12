/* test_menu.c: navigation, live rebinding, history and bounded HUD output. */

#include <assert.h>
#include <math.h>
#include <string.h>

#include "nn3d/menu.h"
#include "test.h"

enum { MENU_TEST_PAD_RIGHT = INPUT_KEY_COUNT + 14 };

static const char *const MENU_WORDS[] = {"Play", "Hold", "Audio", "Mute", "Off", "On",
                                         "Mode", "Low", "High", "Jump", "Press key"};
static const menu_layout_t MENU_TEST_LAYOUT = {
    .bounds = {.x = 10, .y = 20, .width = 320, .height = 120}, .pixel_size = 2
};
static const menu_cfg_t MENU_TEST_CONFIG = {
    .strings = MENU_WORDS, .string_count = sizeof(MENU_WORDS) / sizeof(MENU_WORDS[0]),
    .capture_text = 10, .delay_s = 0.5f, .repeat_s = 0.125f
};

/* Runs one input frame and checks the action returned to the caller. */
static bool test_menu_frame(menu_t *menu, menu_frame_t frame, float elapsed_s, menu_event_t want);

/* Checks capture precedence, duplicate binding resolution, cancellation and keyboard mapping. */
static void test_menu_capture(void);

/* Duplicate or unrecognised bindings must fail before the first capture. */
static void test_menu_bindings(void);

/* Checks wrap, repeat timing, disabled items, submenu focus and pointer selection. */
static void test_menu_navigation(void);

/* Advance through a child page and back, exercising held-direction repeat. */
static void test_menu_repeat(menu_t *menu, const menu_page_t *root, const menu_page_t *child);

/* Check slider bounds, disabled items and parent focus restoration. */
static void test_menu_slider(menu_t *menu, menu_item_t *items);

/* Capture a direction and release it with and without an intervening idle frame. */
static void test_menu_direction(menu_t *menu, input_t *input);

/* Keeps the chosen direction independent of a simultaneous key for binding capture. */
static void test_menu_chord(void);

/* Verifies transactional output and the extra non-colour focus marker. */
static void test_menu_draw(void);

/* Mutable rows must stay valid across changes after setup. */
static void test_menu_mutation(void);

/* Bound a circular reference in the caller's data without recursive descent. */
static void test_menu_depth(void);

void test_menu_run(void)
{
    test_menu_navigation();
    test_menu_capture();
    test_menu_bindings();
    test_menu_chord();
    test_menu_draw();
    test_menu_mutation();
    test_menu_depth();
}

static bool test_menu_frame(menu_t *menu, menu_frame_t frame, float elapsed_s, menu_event_t want)
{
    assert(menu != NULL);
    assert(elapsed_s >= 0);
    frame.elapsed_s = elapsed_s;
    menu_event_t got = MENU_NONE;
    menu_status_t status = menu_step(menu, &got, frame, MENU_TEST_LAYOUT);
    return status == MENU_OK && got == want;
}

static void test_menu_navigation(void)
{
    menu_item_t settings[] = {
        {.kind = MENU_TOGGLE, .label = 3, .first_text = 4},
        {.kind = MENU_CHOICE, .label = 6, .first_text = 7, .maximum = 1}
    };
    menu_page_t child = {.items = settings, .count = 2};
    menu_item_t items[] = {
        {.kind = MENU_ACTION}, {.kind = MENU_ACTION, .label = 1, .disabled = true},
        {.kind = MENU_SLIDER, .label = 2, .value = 9, .minimum = 0, .maximum = 10, .step = 3},
        {.kind = MENU_SUBMENU, .label = 6, .child = &child}
    };
    menu_page_t root = {.items = items, .count = 4};
    menu_t menu = {0};
    menu_status_t status = menu_init(&menu, MENU_TEST_CONFIG, &root);
    if (!test_check(status == MENU_OK, "menu setup"))
        return;
    test_menu_repeat(&menu, &root, &child);
    test_menu_slider(&menu, items);
}

static void test_menu_repeat(menu_t *menu, const menu_page_t *root, const menu_page_t *child)
{
    menu_frame_t down = {.direction = MENU_DOWN};
    menu_frame_t up = {.direction = MENU_UP};
    menu_frame_t accept = {.accept = true};
    test_check(test_menu_frame(menu, down, 0, MENU_NONE) && menu->current.focus == 2,
               "down skips the disabled row");
    test_check(test_menu_frame(menu, down, 0.375f, MENU_NONE) && menu->current.focus == 2 &&
               test_menu_frame(menu, down, 0.125f, MENU_NONE) && menu->current.focus == 3 &&
               test_menu_frame(menu, down, 0.125f, MENU_NONE) && menu->current.focus == 0,
               "repeat starts at the delay then follows the interval and wraps");
    test_check(test_menu_frame(menu, up, 0, MENU_NONE) && menu->current.focus == 3 &&
               test_menu_frame(menu, (menu_frame_t){.accept = true, .direction = MENU_UP},
                               0, MENU_NONE) && menu->current.page == child &&
               menu->current.focus == 0, "up wraps and opens the submenu");
    if (!test_check(test_menu_frame(menu, up, 1, MENU_NONE) && menu->current.focus == 0,
                    "the direction held entering a page does not skip its first row"))
        return;
    test_check(test_menu_frame(menu, accept, 0, MENU_CHANGED) && child->items[0].value == 1 &&
               test_menu_frame(menu, down, 0, MENU_NONE) &&
               test_menu_frame(menu, accept, 0, MENU_CHANGED) && child->items[1].value == 1 &&
               test_menu_frame(menu, accept, 0, MENU_CHANGED) && child->items[1].value == 0,
               "toggle and choice cycle");
    test_check(test_menu_frame(menu, (menu_frame_t){.back = true, .direction = MENU_DOWN},
                               0, MENU_NONE) && menu->current.page == root &&
               menu->current.focus == 3 && test_menu_frame(menu, down, 1, MENU_NONE) &&
               menu->current.focus == 3, "back restores focus despite a held direction");
}

static void test_menu_slider(menu_t *menu, menu_item_t *items)
{
    menu_frame_t down = {.direction = MENU_DOWN};
    menu_frame_t up = {.direction = MENU_UP};
    menu_frame_t accept = {.accept = true};
    menu_frame_t back = {.back = true};
    menu_frame_t click = {.clicked = true, .x = 300, .y = 90};
    test_check(test_menu_frame(menu, click, 0, MENU_CHANGED) && menu->current.focus == 2 &&
               items[2].value == 10, "right half of slider clamps to maximum");
    menu_frame_t left = {.direction = MENU_LEFT};
    test_check(test_menu_frame(menu, left, 0, MENU_CHANGED) && items[2].value == 7 &&
               test_menu_frame(menu, left, 0.75f, MENU_CHANGED) && items[2].value == 0,
               "slider steps and catches up without going below minimum");
    click.y = 55;
    test_check(test_menu_frame(menu, click, 0, MENU_NONE) && menu->current.focus == 2,
               "disabled click does not activate a different row");
    click.y = 20;
    test_check(test_menu_frame(menu, click, 0, MENU_ACTIVATED) && menu->current.focus == 0 &&
               test_menu_frame(menu, back, 0, MENU_CLOSE), "action and root back");
    test_check(test_menu_frame(menu, up, 0, MENU_NONE) &&
               test_menu_frame(menu, accept, 0, MENU_NONE), "open child again");
    items[3].disabled = true;
    test_check(test_menu_frame(menu, back, 0, MENU_NONE) && menu->current.focus == 0,
               "back skips a parent entry disabled while the child was open");
    menu_event_t event = MENU_NONE;
    down.elapsed_s = NAN;
    menu_status_t status = menu_step(menu, &event, down, MENU_TEST_LAYOUT);
    test_check(status == MENU_ERR_ARG, "invalid time rejected");
}

static void test_menu_capture(void)
{
    input_edge_bind_t edges[] = {{.key = INPUT_KEY_A}, {.action = 1, .key = INPUT_KEY_B}};
    input_key_t *bindings[] = {&edges[0].key, &edges[1].key};
    input_map_t map = {.edges = edges, .edge_count = 2};
    input_t input = {0};
    menu_item_t items[] = {{.kind = MENU_BINDING, .label = 9}, {.kind = MENU_ACTION}};
    menu_page_t page = {.items = items, .count = 2};
    menu_cfg_t cfg = MENU_TEST_CONFIG;
    cfg.bindings = bindings;
    cfg.binding_count = 2;
    cfg.delay_s = 1;
    cfg.repeat_s = 1;
    menu_t menu = {0};
    input_status_t ready = input_init(&input, map);
    menu_status_t status = menu_init(&menu, cfg, &page);
    if (!test_check(ready == INPUT_OK && status == MENU_OK, "capture setup"))
        return;
    input_feed_key(&input, INPUT_KEY_ENTER, true);
    test_check(test_menu_frame(&menu, menu_read_input(&input), 0, MENU_NONE) &&
               menu.capturing && edges[0].key == INPUT_KEY_A, "ignore initiating accept");
    input_end_frame(&input);
    test_check(test_menu_frame(&menu, menu_read_input(&input), 0, MENU_NONE) &&
               menu.capturing, "held accept is not a fresh key");
    input_feed_key(&input, INPUT_KEY_B, true);
    test_check(test_menu_frame(&menu, menu_read_input(&input), 0, MENU_CHANGED) &&
               !menu.capturing && edges[1].key == INPUT_KEY_A &&
               strcmp(hud_binding_label(&input.map, 0), "B") == 0 &&
               input_is_pressed(&input, 0), "conflict swaps the live bindings");
    test_check(test_menu_frame(&menu, (menu_frame_t){.accept = true}, 0, MENU_NONE) &&
               test_menu_frame(&menu, (menu_frame_t){.back = true}, 0, MENU_NONE) &&
               !menu.capturing && edges[0].key == INPUT_KEY_B, "back cancels capture");
    test_menu_direction(&menu, &input);
}

static void test_menu_bindings(void)
{
    menu_item_t item = {.kind = MENU_BINDING, .label = 9};
    menu_page_t page = {.items = &item, .count = 1};
    input_key_t first = INPUT_KEY_A;
    input_key_t second = INPUT_KEY_A;
    input_key_t *bindings[] = {&first, &second};
    menu_cfg_t cfg = MENU_TEST_CONFIG;
    cfg.bindings = bindings;
    cfg.binding_count = 2;
    menu_t menu = {0};
    menu_status_t status = menu_init(&menu, cfg, &page);
    test_check(status == MENU_ERR_ARG, "duplicate bindings have no unique swap target");
    second = (input_key_t)-1;
    status = menu_init(&menu, cfg, &page);
    test_check(status == MENU_ERR_ARG, "reject an out-of-range key");
    second = (input_key_t)MENU_TEST_PAD_RIGHT;
    status = menu_init(&menu, cfg, &page);
    test_check(status == MENU_OK && strcmp(hud_key_name(second), "Pad Right") == 0,
               "last digital button can participate in swaps");
}

static void test_menu_direction(menu_t *menu, input_t *input)
{
    input_end_frame(input);
    test_check(test_menu_frame(menu, (menu_frame_t){.accept = true}, 0, MENU_NONE),
               "start directional key capture");
    input_feed_key(input, INPUT_KEY_DOWN, true);
    test_check(test_menu_frame(menu, menu_read_input(input), 0, MENU_CHANGED) &&
               input->map.edges[0].key == INPUT_KEY_DOWN, "capture the down arrow");
    input_end_frame(input);
    if (!test_check(test_menu_frame(menu, menu_read_input(input), 2, MENU_NONE) &&
                    menu->current.focus == 0, "a captured direction cannot navigate while held"))
        return;
    menu_t captured = *menu;
    input_feed_key(input, INPUT_KEY_DOWN, false);
    test_check(test_menu_frame(menu, menu_read_input(input), 0, MENU_NONE), "release down");
    input_feed_key(input, INPUT_KEY_DOWN, true);
    test_check(test_menu_frame(menu, menu_read_input(input), 0, MENU_NONE) &&
               menu->current.focus == 1, "the next press navigates normally");
    test_check(test_menu_frame(&captured, menu_read_input(input), 0, MENU_NONE) &&
               captured.current.focus == 1, "a fresh press after capture needs no idle frame");
    input_end_frame(input);
    input_feed_key(input, INPUT_KEY_DOWN, false);
    input_feed_key(input, INPUT_KEY_DOWN, true);
    if (!test_check(test_menu_frame(menu, menu_read_input(input), 0, MENU_NONE) &&
                    menu->current.focus == 0, "a quick second press has no intervening frame"))
        return;
    input_end_frame(input);
    input_feed_key(input, INPUT_KEY_A, true);
    test_check(test_menu_frame(menu, menu_read_input(input), 0.5f, MENU_NONE) &&
               menu->current.focus == 0, "an unrelated key does not restart a held direction");
    input_end_frame(input);
    test_check(test_menu_frame(menu, menu_read_input(input), 0.5f, MENU_NONE) &&
               menu->current.focus == 1, "the repeat delay starts with the new press");
}

static void test_menu_chord(void)
{
    menu_item_t items[] = {{.kind = MENU_ACTION}, {.kind = MENU_ACTION}};
    menu_page_t page = {.items = items, .count = 2};
    menu_cfg_t cfg = MENU_TEST_CONFIG;
    cfg.delay_s = 1;
    cfg.repeat_s = 1;
    menu_t menu = {0};
    input_t input = {0};
    menu_status_t status = menu_init(&menu, cfg, &page);
    input_status_t ready = input_init(&input, (input_map_t){0});
    if (!test_check(status == MENU_OK && ready == INPUT_OK, "chord setup"))
        return;

    input_feed_key(&input, INPUT_KEY_DOWN, true);
    bool moved = test_menu_frame(&menu, menu_read_input(&input), 0, MENU_NONE);
    test_check(moved && menu.current.focus == 1, "first tap moves once");
    input_end_frame(&input);
    input_feed_key(&input, INPUT_KEY_DOWN, false);
    input_feed_key(&input, INPUT_KEY_A, true);
    input_feed_key(&input, INPUT_KEY_DOWN, true);
    menu_frame_t frame = menu_read_input(&input);
    test_check(frame.key == INPUT_KEY_A, "the first named code still wins binding capture");
    moved = test_menu_frame(&menu, frame, 0, MENU_NONE);
    test_check(moved && menu.current.focus == 0, "a simultaneous key cannot hide a repeat tap");
    input_end_frame(&input);
    input_feed_key(&input, INPUT_KEY_B, true);
    moved = test_menu_frame(&menu, menu_read_input(&input), 0.5f, MENU_NONE);
    test_check(moved && menu.current.focus == 0, "unrelated press cannot advance the repeat");
    input_end_frame(&input);
    moved = test_menu_frame(&menu, menu_read_input(&input), 0.5f, MENU_NONE);
    test_check(moved && menu.current.focus == 1, "repeat waits one full delay after a chord");
}

static void test_menu_draw(void)
{
    menu_item_t items[] = {{.kind = MENU_ACTION}, {.kind = MENU_ACTION}};
    menu_page_t page = {.items = items, .count = 2};
    menu_cfg_t cfg = MENU_TEST_CONFIG;
    cfg.delay_s = 1;
    cfg.repeat_s = 1;
    menu_t menu = {0};
    vec3_t plain[512] = {0};
    vec3_t focus[512] = {0};
    menu_layers_t layers = {.normal = {.vertices = plain, .capacity = 512},
                            .focused = {.vertices = focus, .capacity = 512}};
    menu_status_t status = menu_init(&menu, cfg, &page);
    if (status == MENU_OK)
        status = menu_draw(&menu, &layers, MENU_TEST_LAYOUT);
    if (!test_check(status == MENU_OK, "draw rows"))
        return;
    test_check(layers.focused.count == layers.normal.count + HUD_RECT_VERTICES &&
               test_near_vec(focus[0], vec_make(10, 45, 0)), "focus adds a visible marker");
    layers.normal.capacity = 0;
    layers.normal.count = 0;
    layers.focused.count = 0;
    test_check(menu_draw(&menu, &layers, MENU_TEST_LAYOUT) == MENU_ERR_LIMIT &&
               layers.focused.count == 0 && layers.normal.count == 0,
               "full batch rolls back the other layers");
    items[0].disabled = true;
    items[1].disabled = true;
    test_check(menu_init(&menu, cfg, &page) == MENU_ERR_ARG, "menu needs one enabled item");
}

static void test_menu_mutation(void)
{
    menu_item_t items[] = {
        {.kind = MENU_ACTION},
        {.kind = MENU_CHOICE, .label = 6, .first_text = 7, .maximum = 1}
    };
    menu_page_t page = {.items = items, .count = 2};
    menu_t menu = {0};
    menu_status_t status = menu_init(&menu, MENU_TEST_CONFIG, &page);
    if (!test_check(status == MENU_OK, "mutable item setup"))
        return;
    vec3_t normal[512] = {0};
    vec3_t focused[512] = {0};
    menu_layers_t layers = {.normal = {.vertices = normal, .capacity = 512},
                            .focused = {.vertices = focused, .capacity = 512}};
    items[1].value = 2;
    status = menu_draw(&menu, &layers, MENU_TEST_LAYOUT);
    test_check(status == MENU_ERR_ARG && !layers.focused.count && !layers.normal.count,
               "reject changed choice before indexing its label or committing rows");
    menu_frame_t down = {.direction = MENU_DOWN};
    menu_event_t event = MENU_NONE;
    status = menu_step(&menu, &event, down, MENU_TEST_LAYOUT);
    test_check(status == MENU_ERR_ARG && menu.current.focus == 0,
               "invalid live item cannot change focus");
    items[1].value = 1;
    items[0].disabled = true;
    status = menu_step(&menu, &event, (menu_frame_t){0}, MENU_TEST_LAYOUT);
    test_check(status == MENU_OK && menu.current.focus == 1,
               "restore focus after mutation");
    menu.current.focus = page.count;
    status = menu_draw(&menu, &layers, MENU_TEST_LAYOUT);
    test_check(status == MENU_ERR_ARG, "reject out of range focus before reading rows");
}

static void test_menu_depth(void)
{
    menu_item_t row = {.kind = MENU_SUBMENU};
    menu_page_t page = {.items = &row, .count = 1};
    row.child = &page;
    menu_t menu = {0};
    menu_status_t status = menu_init(&menu, MENU_TEST_CONFIG, &page);
    if (!test_check(status == MENU_OK, "bounded depth setup"))
        return;
    menu_frame_t enter = {.accept = true};
    menu_event_t event = MENU_NONE;
    for (size_t i = 1; i < MENU_MAX_DEPTH; ++i) {
        status = menu_step(&menu, &event, enter, MENU_TEST_LAYOUT);
        test_check(status == MENU_OK && menu.depth == i, "bounded submenu push");
    }
    status = menu_step(&menu, &event, enter, MENU_TEST_LAYOUT);
    test_check(status == MENU_ERR_LIMIT && menu.depth == MENU_MAX_DEPTH - 1,
               "submenu depth limit leaves history intact");
    for (size_t i = 1; i < MENU_MAX_DEPTH; ++i) {
        menu_frame_t back = {.back = true};
        status = menu_step(&menu, &event, back, MENU_TEST_LAYOUT);
        test_check(status == MENU_OK && menu.depth == MENU_MAX_DEPTH - 1 - i,
                   "bounded submenu pop");
    }
}
