/* test_menu.c: navigation, live rebinding, history and bounded HUD output. */

#include <assert.h>
#include <math.h>
#include <string.h>

#include "nn3d/menu.h"
#include "test.h"

enum { MENU_TEST_VERTICES = 512 };

static const char *const MENU_WORDS[] = {"Play", "Hold", "Audio", "Mute", "Off", "On",
                                         "Mode", "Low", "High", "Jump", "Press key"};
static const menu_layout_t MENU_TEST_LAYOUT = {
    .bounds = {.x = 10, .y = 20, .width = 320, .height = 120}, .pixel_size = 2
};
static const menu_cfg_t MENU_TEST_CONFIG = {
    .strings = MENU_WORDS, .string_count = sizeof(MENU_WORDS) / sizeof(MENU_WORDS[0]),
    .capture_text = 10, .delay_s = 1, .repeat_s = 1
};

typedef struct {
    vec3_t normal[MENU_TEST_VERTICES];
    vec3_t focused[MENU_TEST_VERTICES];
    vec3_t disabled[MENU_TEST_VERTICES];
} menu_test_storage_t;

/* Runs one input frame and checks the action returned to the caller. */
static bool test_menu_frame(menu_t *menu, menu_frame_t frame, float elapsed_s, menu_event_t want);

/* Checks capture precedence, duplicate binding resolution, cancellation and keyboard mapping. */
static void test_menu_capture(void);

/* Use real input edges to navigate, swap actions and dismiss the menu. */
static void test_menu_pad(void);

/* Check every D-pad direction on press, hold and disconnect. */
static void test_menu_pad_directions(void);

/* Duplicate or unrecognised bindings must fail before the first capture. */
static void test_menu_bindings(void);

/* Build keyboard and pad rows from the same action map, including missing and repeated rows. */
static void test_menu_binding_rows(void);

/* Reject invalid rule fields, row storage and edge arrays without adding rows. */
static void test_menu_invalid_rows(void);

/* Restore saved keys only if the entire group is available. */
static void test_menu_restore(menu_cfg_t cfg, input_edge_bind_t *edges);

/* Start a restricted menu with the live edge fields and movement axis. */
static void test_menu_check_map(const menu_binding_rows_t *rows, input_edge_bind_t *edges);

/* Exercise reservation checks and live swaps on the generated binding rows. */
static void test_menu_reservations(menu_t *menu, input_edge_bind_t *edges);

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

/* Borrow three separate output buffers from the required test storage. */
static menu_layers_t test_menu_layers(menu_test_storage_t *storage);

/* Measure the glyph vertices of required text independently of the menu. */
static size_t test_menu_text_size(const char *text);

/* Check the text submitted to each layer during key capture. */
static void test_menu_rows(void);

/* Mutable rows must stay valid across changes after setup. */
static void test_menu_mutation(void);

/* Bound a circular reference in the caller's data without recursive descent. */
static void test_menu_depth(void);

void test_menu_run(void)
{
    test_menu_navigation();
    test_menu_capture();
    test_menu_pad();
    test_menu_pad_directions();
    test_menu_bindings();
    test_menu_invalid_rows();
    test_menu_binding_rows();
    test_menu_chord();
    test_menu_draw();
    test_menu_rows();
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
    menu_cfg_t cfg = MENU_TEST_CONFIG;
    cfg.delay_s = 0.5f;
    cfg.repeat_s = 0.125f;
    menu_status_t status = menu_init(&menu, cfg, &root);
    if (!test_check(status == MENU_OK, "menu setup"))
        return;
    menu_layout_t collapsed = MENU_TEST_LAYOUT;
    collapsed.bounds.width = 0;
    menu_frame_t down = {.direction = MENU_DOWN};
    menu_event_t event = MENU_NONE;
    status = menu_step(&menu, &event, down, collapsed);
    test_check(status == MENU_ERR_ARG && menu.current.focus == 0,
               "a zero-width menu cannot take input or move focus");
    collapsed = MENU_TEST_LAYOUT;
    collapsed.bounds.height = 0;
    status = menu_step(&menu, &event, down, collapsed);
    test_check(status == MENU_ERR_ARG && menu.current.focus == 0,
               "a zero-height menu cannot take input or move focus");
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
    test_check(test_menu_frame(menu, down, 0.25f, MENU_NONE) && menu->current.focus == 2 &&
               test_menu_frame(menu, down, 0.125f, MENU_NONE) && menu->current.focus == 2 &&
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
               menu_changed_binding(menu, MENU_CHANGED) == NN_NONE &&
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
    menu_frame_t invalid = {.key = (input_key_t)INPUT_DIGITAL_COUNT};
    test_check(test_menu_frame(&menu, invalid, 0, MENU_NONE) && menu.capturing &&
               edges[0].key == INPUT_KEY_A && !input_is_pressed(&input, 0),
               "a scripted out-of-range button cannot corrupt the live map");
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

static void test_menu_pad(void)
{
    input_edge_bind_t edges[] = {{.key = INPUT_KEY_A}, {.action = 1, .key = INPUT_PAD_RIGHT}};
    input_key_t *bindings[] = {&edges[0].key, &edges[1].key};
    input_map_t map = {.edges = edges, .edge_count = 2};
    menu_item_t rows[] = {{.kind = MENU_ACTION}, {.kind = MENU_BINDING, .label = 9}};
    menu_page_t page = {.items = rows, .count = 2};
    menu_cfg_t cfg = MENU_TEST_CONFIG;
    cfg.bindings = bindings;
    cfg.binding_count = 2;
    menu_t menu = {0};
    input_t input = {0};
    if (!test_check(input_init(&input, map) == INPUT_OK && menu_init(&menu, cfg, &page) == MENU_OK,
                    "configure a live pad binding"))
        return;
    input_feed_pad_button(&input, INPUT_PAD_DOWN, true);
    test_check(test_menu_frame(&menu, menu_read_input(&input), 0, MENU_NONE) &&
               menu.current.focus == 1, "D-pad selects binding");
    input_end_frame(&input);
    input_feed_pad_button(&input, INPUT_PAD_DOWN, false);
    input_feed_pad_button(&input, INPUT_PAD_SOUTH, true);
    test_check(test_menu_frame(&menu, menu_read_input(&input), 0, MENU_NONE) &&
               menu.capturing && edges[0].key == INPUT_KEY_A, "South starts capture");
    input_end_frame(&input);
    input_feed_pad_button(&input, INPUT_PAD_RIGHT, true);
    test_check(test_menu_frame(&menu, menu_read_input(&input), 0, MENU_CHANGED) &&
               !menu.capturing && input_is_pressed(&input, 0) && !input_is_pressed(&input, 1) &&
               edges[1].key == INPUT_KEY_A, "pad capture swaps live actions");
    input_clear_pad(&input);
    input_feed_pad_button(&input, INPUT_PAD_EAST, true);
    test_check(test_menu_frame(&menu, menu_read_input(&input), 0, MENU_CLOSE) &&
               !input_is_pressed(&input, 0), "East closes after a controller handoff");
}

static void test_menu_pad_directions(void)
{
    static const input_key_t buttons[] = {
        [MENU_UP] = INPUT_PAD_UP, [MENU_DOWN] = INPUT_PAD_DOWN,
        [MENU_LEFT] = INPUT_PAD_LEFT, [MENU_RIGHT] = INPUT_PAD_RIGHT
    };
    input_t input = {0};
    if (!test_check(input_init(&input, (input_map_t){0}) == INPUT_OK, "D-pad setup"))
        return;
    for (size_t i = MENU_UP; i <= MENU_RIGHT; ++i) {
        input_feed_pad_button(&input, buttons[i], true);
        menu_frame_t edge = menu_read_input(&input);
        input_end_frame(&input);
        menu_frame_t held = menu_read_input(&input);
        input_clear_pad(&input);
        menu_frame_t gone = menu_read_input(&input);
        test_check(edge.direction == (menu_direction_t)i && edge.direction_pressed &&
                   held.direction == edge.direction && !held.direction_pressed &&
                   gone.direction == MENU_STILL, "D-pad edge, hold and disconnect");
    }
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
    input_key_t *alias[] = {&first, &first};
    menu_cfg_t invalid = {.bindings = alias, .binding_count = 2};
    const input_key_t keys[] = {INPUT_KEY_B, INPUT_KEY_C};
    test_check(!menu_apply_bindings(invalid, keys, 2) && first == INPUT_KEY_A,
               "aliased slots reject the entire group without writing");
    invalid.binding_count = INPUT_DIGITAL_COUNT + 1;
    test_check(!menu_can_bind(invalid, 0, INPUT_KEY_B), "reject an oversized binding table");
    second = (input_key_t)-1;
    status = menu_init(&menu, cfg, &page);
    test_check(status == MENU_ERR_ARG, "reject an out-of-range key");
    second = (input_key_t)INPUT_DIGITAL_COUNT;
    status = menu_init(&menu, cfg, &page);
    test_check(status == MENU_ERR_ARG, "reject a button beyond the live digital array");
    second = INPUT_KEY_B;
    status = menu_init(&menu, cfg, &page);
    menu_frame_t start = {.accept = true};
    menu_frame_t same = {.key = first};
    test_check(status == MENU_OK && test_menu_frame(&menu, start, 0, MENU_NONE) &&
               test_menu_frame(&menu, same, 0, MENU_NONE) && !menu.capturing,
               "the same key ends capture without reporting a change");
}

static void test_menu_invalid_rows(void)
{
    const input_key_t keys[] = {INPUT_KEY_A};
    menu_binding_rule_t rule = {.keys = keys};
    input_edge_bind_t edge = {.key = INPUT_KEY_A};
    menu_item_t items[3] = {0};
    input_key_t b = INPUT_KEY_B;
    input_key_t c = INPUT_KEY_C;
    input_key_t *bindings[3] = {&b, &c, NULL};
    const menu_binding_rule_t *rules[3] = {&rule, &rule, NULL};
    menu_binding_rows_t rows = {
        .items = items, .bindings = bindings, .rules = rules, .capacity = 1
    };
    test_check(menu_add_binding(&rows, &edge, 1, &rule) == MENU_ERR_ARG && rows.count == 0,
               "reject empty rule keys");
    rule.key_count = 1;
    rule.action = INPUT_MAX_ACTIONS;
    test_check(menu_add_binding(&rows, &edge, 1, &rule) == MENU_ERR_ARG && rows.count == 0,
               "reject action beyond map");
    rule.action = 0;
    test_check(menu_add_binding(&rows, NULL, 1, &rule) == MENU_ERR_ARG && rows.count == 0,
               "reject missing edges");
    rows.count = 2;
    test_check(menu_add_binding(&rows, &edge, 1, &rule) == MENU_ERR_ARG && rows.count == 2,
               "reject count above capacity");
    rows.count = 1;
    bindings[0] = NULL;
    test_check(menu_add_binding(&rows, &edge, 1, &rule) == MENU_ERR_ARG && rows.count == 1,
               "reject missing existing binding");
}

static void test_menu_binding_rows(void)
{
    const input_key_t pad[] = {INPUT_PAD_NORTH, INPUT_PAD_LEFT_SHOULDER, INPUT_PAD_RIGHT_SHOULDER};
    const input_key_t keys[] = {INPUT_KEY_A, INPUT_KEY_B, INPUT_KEY_C, INPUT_KEY_D, INPUT_KEY_E};
    const menu_binding_rule_t rules[] = {
        {.action = 0, .label = 9, .keys = pad, .key_count = 3},
        {.action = 1, .label = 9, .keys = pad, .key_count = 3},
        {.action = 0, .label = 9, .keys = keys, .key_count = 5},
        {.action = 1, .label = 9, .keys = keys, .key_count = 5}
    };
    input_edge_bind_t edges[] = {
        {.key = INPUT_KEY_A}, {.action = 1, .key = INPUT_KEY_B},
        {.key = INPUT_PAD_NORTH}, {.action = 1, .key = INPUT_PAD_RIGHT_SHOULDER},
        {.key = INPUT_PAD_LEFT_SHOULDER}, {.action = 2, .key = INPUT_KEY_E}
    };
    menu_item_t items[4] = {0};
    input_key_t *bindings[4] = {0};
    const menu_binding_rule_t *selected[4] = {0};
    menu_binding_rows_t rows = {
        .items = items, .bindings = bindings, .rules = selected, .capacity = 4
    };
    test_check(menu_find_binding(edges, 6, &rules[0]) == &edges[2].key &&
               menu_find_binding(edges, 6, &rules[3]) == &edges[1].key &&
               !menu_find_binding(edges, 2, &rules[0]), "find first matching action and code");
    test_check(menu_add_binding(&rows, edges, 2, &rules[0]) == MENU_OK && !rows.count,
               "omit a missing pad binding from a keyboard-only map");
    for (size_t i = 0; i < 4; ++i) {
        if (!test_check(menu_add_binding(&rows, edges, 6, &rules[i]) == MENU_OK &&
                        rows.count == i + 1 && items[i].label == 9 && items[i].binding == i,
                        "build rows in rule order, independent of edge order"))
            return;
    }
    input_edge_bind_t extra = {.key = INPUT_KEY_B};
    test_check(menu_add_binding(&rows, &extra, 1, &rules[2]) == MENU_OK && rows.count == 4,
               "a different field with the same code is skipped");
    extra.key = INPUT_KEY_C;
    test_check(menu_add_binding(&rows, &extra, 1, &rules[2]) == MENU_ERR_LIMIT && rows.count == 4,
               "a new row needs storage");
    test_menu_check_map(&rows, edges);
}

static void test_menu_check_map(const menu_binding_rows_t *rows, input_edge_bind_t *edges)
{
    input_axis_bind_t axis = {.positive = INPUT_KEY_C, .negative = INPUT_KEY_D};
    input_map_t map = {.axes = &axis, .axis_count = 1, .edges = edges, .edge_count = 6};
    menu_page_t page = {.items = rows->items, .count = rows->count};
    menu_cfg_t cfg = MENU_TEST_CONFIG;
    cfg.bindings = rows->bindings;
    cfg.binding_count = rows->count;
    cfg.rules = rows->rules;
    menu_t menu = {0};
    test_check(menu_init(&menu, cfg, &page) == MENU_ERR_ARG, "restricted rows need a map");
    test_check(!menu_can_bind(cfg, 0, INPUT_PAD_NORTH), "reject a missing map before restore");
    cfg.map = &map;
    map.edges = NULL;
    test_check(!menu_can_bind(cfg, 0, INPUT_PAD_NORTH), "reject missing edge storage");
    map.edges = edges;
    map.axes = NULL;
    test_check(!menu_can_bind(cfg, 0, INPUT_PAD_NORTH), "reject missing axis storage");
    map.axes = &axis;
    edges[2].key = INPUT_KEY_F;
    test_check(menu_init(&menu, cfg, &page) == MENU_ERR_ARG, "reject key outside pad rule");
    edges[2].key = INPUT_PAD_NORTH;
    menu_cfg_t one = cfg;
    one.binding_count = 1;
    test_check(!menu_can_bind(one, 1, INPUT_PAD_NORTH), "slot beyond the configured count");
    const input_key_t mixed[] = {INPUT_PAD_NORTH, INPUT_KEY_NONE};
    const menu_binding_rule_t rule = {.keys = mixed, .key_count = 2};
    const menu_binding_rule_t *rules[] = {&rule};
    one.rules = rules;
    test_check(!menu_can_bind(one, 0, INPUT_KEY_NONE), "unnamed code cannot be bound");
    test_menu_restore(cfg, edges);
    test_check(menu_can_bind(cfg, 0, INPUT_PAD_RIGHT_SHOULDER) &&
               !menu_can_bind(cfg, 0, INPUT_PAD_LEFT_SHOULDER) &&
               !menu_can_bind(cfg, 2, INPUT_KEY_D) &&
               edges[2].key == INPUT_PAD_NORTH && edges[3].key == INPUT_PAD_RIGHT_SHOULDER,
               "validate saved swaps without changing edges or using reserved codes");
    if (!test_check(menu_init(&menu, cfg, &page) == MENU_OK, "configure restricted rows"))
        return;
    test_menu_reservations(&menu, edges);
}

static void test_menu_restore(menu_cfg_t cfg, input_edge_bind_t *edges)
{
    input_key_t keys[] = {INPUT_PAD_RIGHT_SHOULDER, INPUT_PAD_NORTH, INPUT_KEY_B, INPUT_KEY_A};
    test_check(!menu_apply_bindings(cfg, keys, 3) && !menu_apply_bindings(cfg, NULL, 4),
               "reject partial or missing saved groups");
    const input_key_t blocked[] = {INPUT_KEY_B, INPUT_KEY_C, INPUT_KEY_E, INPUT_PAD_SOUTH};
    for (size_t i = 0; i < 4; ++i) {
        keys[3] = blocked[i];
        test_check(!menu_apply_bindings(cfg, keys, 4) &&
                   edges[2].key == INPUT_PAD_NORTH && edges[3].key == INPUT_PAD_RIGHT_SHOULDER &&
                   edges[0].key == INPUT_KEY_A && edges[1].key == INPUT_KEY_B,
                   "a duplicate, axis, hidden edge or wrong rule rejects the entire group");
    }
    keys[3] = INPUT_KEY_A;
    test_check(menu_apply_bindings(cfg, keys, 4) && edges[2].key == INPUT_PAD_RIGHT_SHOULDER &&
               edges[3].key == INPUT_PAD_NORTH && edges[0].key == INPUT_KEY_B &&
               edges[1].key == INPUT_KEY_A, "restore keyboard and pad swaps together");
    const input_key_t original[] = {
        INPUT_PAD_NORTH, INPUT_PAD_RIGHT_SHOULDER, INPUT_KEY_A, INPUT_KEY_B
    };
    test_check(menu_apply_bindings(cfg, original, 4), "restore live map for capture");
}

static void test_menu_reservations(menu_t *menu, input_edge_bind_t *edges)
{
    menu_frame_t down = {.direction = MENU_DOWN, .direction_pressed = true};
    menu_frame_t accept = {.accept = true};
    menu_frame_t lb = {.key = INPUT_PAD_LEFT_SHOULDER};
    menu_frame_t north = {.key = INPUT_PAD_NORTH};
    menu_frame_t letter = {.key = INPUT_KEY_B};
    test_check(test_menu_frame(menu, down, 0, MENU_NONE) &&
               test_menu_frame(menu, accept, 0, MENU_NONE) &&
               test_menu_frame(menu, letter, 0, MENU_NONE) && menu->capturing &&
               test_menu_frame(menu, lb, 0, MENU_NONE) && menu->capturing &&
               edges[3].key == INPUT_PAD_RIGHT_SHOULDER && edges[4].key == lb.key,
               "reserve letters and the other action's hidden second button");
    edges[4].key = INPUT_PAD_RIGHT_SHOULDER;
    test_check(test_menu_frame(menu, north, 0, MENU_NONE) && menu->capturing &&
               edges[2].key == north.key && edges[3].key == edges[4].key,
               "a swap cannot transfer a reserved button to the other action");
    edges[4].key = INPUT_PAD_SOUTH;
    test_check(test_menu_frame(menu, north, 0, MENU_CHANGED) && !menu->capturing &&
               edges[2].key == INPUT_PAD_RIGHT_SHOULDER && edges[3].key == north.key &&
               edges[0].key == INPUT_KEY_A && edges[1].key == INPUT_KEY_B,
               "swap the visible pad fields only");
    test_check(menu_changed_binding(menu, MENU_CHANGED) == 1 &&
               menu_changed_binding(menu, MENU_NONE) == NN_NONE, "report captured slot only");
    test_check(test_menu_frame(menu, accept, 0, MENU_NONE) &&
               test_menu_frame(menu, lb, 0, MENU_CHANGED) && edges[3].key == lb.key,
               "capture a newly available button");
    test_check(test_menu_frame(menu, down, 0, MENU_NONE) &&
               test_menu_frame(menu, accept, 0, MENU_NONE) && menu->capturing,
               "capture a keyboard binding with the same label");
    const input_key_t blocked[] = {INPUT_KEY_C, INPUT_KEY_D, INPUT_KEY_E, INPUT_PAD_NORTH};
    for (size_t i = 0; i < 4; ++i) {
        menu_frame_t frame = {.key = blocked[i]};
        test_check(test_menu_frame(menu, frame, 0, MENU_NONE) && menu->capturing &&
                   edges[0].key == INPUT_KEY_A, "reserve both axis keys, outside edges and pads");
    }
    test_check(test_menu_frame(menu, letter, 0, MENU_CHANGED) &&
               menu_changed_binding(menu, MENU_CHANGED) == 2 &&
               edges[0].key == INPUT_KEY_B && edges[1].key == INPUT_KEY_A,
               "report the focused letter slot while swapping both edge fields");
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
    menu_t menu = {0};
    input_t input = {0};
    menu_status_t status = menu_init(&menu, MENU_TEST_CONFIG, &page);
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
    menu_t menu = {0};
    menu_test_storage_t storage = {0};
    menu_layers_t layers = test_menu_layers(&storage);
    menu_status_t status = menu_init(&menu, MENU_TEST_CONFIG, &page);
    if (status == MENU_OK)
        status = menu_draw(&menu, &layers, MENU_TEST_LAYOUT);
    if (!test_check(status == MENU_OK, "draw rows"))
        return;
    test_check(layers.focused.count == layers.normal.count + HUD_RECT_VERTICES &&
               test_near_vec(storage.focused[0], vec_make(10, 45, 0)),
               "focus adds a visible marker");
    layers.normal.capacity = 0;
    layers.normal.count = 0;
    layers.focused.count = 0;
    test_check(menu_draw(&menu, &layers, MENU_TEST_LAYOUT) == MENU_ERR_LIMIT &&
               layers.focused.count == 0 && layers.normal.count == 0,
               "full batch rolls back the other layers");
    items[0].disabled = true;
    items[1].disabled = true;
    status = menu_init(&menu, MENU_TEST_CONFIG, &page);
    test_check(status == MENU_ERR_ARG, "menu needs one enabled item");
}

static menu_layers_t test_menu_layers(menu_test_storage_t *storage)
{
    assert(storage != NULL);
    return (menu_layers_t){
        .normal = {.vertices = storage->normal, .capacity = MENU_TEST_VERTICES},
        .focused = {.vertices = storage->focused, .capacity = MENU_TEST_VERTICES},
        .disabled = {.vertices = storage->disabled, .capacity = MENU_TEST_VERTICES}
    };
}

static size_t test_menu_text_size(const char *text)
{
    assert(text != NULL);
    vec3_t vertices[MENU_TEST_VERTICES] = {0};
    hud_batch_t batch = {.vertices = vertices, .capacity = MENU_TEST_VERTICES};
    hud_text_style_t style = {.pixel_size = MENU_TEST_LAYOUT.pixel_size};
    hud_status_t status = hud_append_text(&batch, text, strlen(text), style);
    test_check(status == HUD_OK, "measure expected text");
    return batch.count;
}

static void test_menu_rows(void)
{
    menu_item_t items[] = {
        {.kind = MENU_ACTION, .label = 1, .disabled = true},
        {.kind = MENU_SLIDER, .label = 2, .value = 7, .maximum = 10, .step = 1},
        {.kind = MENU_CHOICE, .label = 6, .first_text = 7, .maximum = 1, .value = 1},
        {.kind = MENU_BINDING, .label = 9}
    };
    menu_page_t page = {.items = items, .count = 4};
    input_key_t key = INPUT_KEY_A;
    input_key_t *bindings[] = {&key};
    menu_cfg_t cfg = MENU_TEST_CONFIG;
    cfg.bindings = bindings;
    cfg.binding_count = 1;
    menu_t menu = {0};
    menu_status_t status = menu_init(&menu, cfg, &page);
    menu_frame_t click = {.clicked = true, .x = 50, .y = 130};
    if (!test_check(status == MENU_OK && test_menu_frame(&menu, click, 0, MENU_NONE) &&
                    menu.capturing, "click binding to start capture"))
        return;
    menu_test_storage_t storage = {0};
    menu_layers_t layers = test_menu_layers(&storage);
    status = menu_draw(&menu, &layers, MENU_TEST_LAYOUT);
    if (!test_check(status == MENU_OK, "draw mixed rows"))
        return;
    test_check(layers.disabled.count == test_menu_text_size(MENU_WORDS[1]), "disabled layer only");
    test_check(layers.normal.count == test_menu_text_size("Audio7ModeHigh"),
               "slider and selected choice use the normal layer");
    test_check(layers.focused.count == HUD_RECT_VERTICES + test_menu_text_size("JumpPress key"),
               "focus shows the capture prompt in place of the current binding");
    size_t value = test_menu_text_size(MENU_WORDS[2]);
    test_check(value < layers.normal.count && test_near_vec(storage.normal[value],
                                                          vec_make(322, 60, 0)),
               "the slider value starts one character from the right edge");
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
    menu_test_storage_t storage = {0};
    menu_layers_t layers = test_menu_layers(&storage);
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
