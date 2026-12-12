/* test_menu.c: navigation, live rebinding, history and bounded HUD output. */

#include <math.h>
#include <string.h>

#include "nn3d/menu.h"
#include "test.h"

static const char *const MENU_WORDS[] = {"Play", "Hold", "Audio", "Mute", "Off", "On",
                                         "Mode", "Low", "High", "Jump", "Press key"};
static const menu_layout_t MENU_TEST_LAYOUT = { {10, 20, 320, 120}, 2 };

/* Runs one input frame and checks the action returned to the caller. */
static bool test_menu_frame(menu_t *menu, menu_frame_t frame, float dt, menu_event_t want);

/* Checks capture precedence, duplicate binding resolution, cancellation and keyboard mapping. */
static void test_menu_capture(void);

/* Checks wrap, repeat timing, disabled items, submenu focus and pointer selection. */
static void test_menu_navigation(void);

/* Verifies transactional output and the extra non-colour focus marker. */
static void test_menu_draw(void);

void test_menu_run(void)
{
    test_menu_navigation();
    test_menu_capture();
    test_menu_draw();
}

static bool test_menu_frame(menu_t *menu, menu_frame_t frame, float dt, menu_event_t want)
{
    menu_event_t got;
    return menu_step(menu, &got, frame, MENU_TEST_LAYOUT, dt) == MENU_OK && got == want;
}

static void test_menu_navigation(void)
{
    menu_item_t settings[] = {
        {.kind = MENU_TOGGLE, .label = 3, .first_text = 4},
        {.kind = MENU_CHOICE, .label = 6, .first_text = 7, .maximum = 1}
    };
    menu_page_t child = {settings, 2};
    menu_item_t items[] = {
        {.kind = MENU_ACTION}, {.kind = MENU_ACTION, .label = 1, .disabled = true},
        {.kind = MENU_SLIDER, .label = 2, .value = 9, .minimum = 0, .maximum = 10, .step = 3},
        {.kind = MENU_SUBMENU, .label = 6, .child = &child}
    };
    menu_page_t root = {items, 4};
    menu_t menu;
    menu_cfg_t cfg = {.strings = MENU_WORDS, .string_count = 11, .delay_s = 0.5f,
                      .repeat_s = 0.125f};
    if (!test_check(menu_init(&menu, cfg, &root) == MENU_OK, "menu setup"))
        return;
    menu_frame_t down = {.direction = MENU_DOWN}, up = {.direction = MENU_UP};
    menu_frame_t accept = {.accept = true}, back = {.back = true};
    test_check(test_menu_frame(&menu, down, 0, MENU_NONE) && menu.current.focus == 2,
               "down skips the disabled row");
    test_check(test_menu_frame(&menu, down, 0.375f, MENU_NONE) && menu.current.focus == 2 &&
               test_menu_frame(&menu, down, 0.125f, MENU_NONE) && menu.current.focus == 3 &&
               test_menu_frame(&menu, down, 0.125f, MENU_NONE) && menu.current.focus == 0,
               "repeat starts at the delay then follows the interval and wraps");
    test_check(test_menu_frame(&menu, up, 0, MENU_NONE) && menu.current.focus == 3 &&
               test_menu_frame(&menu, (menu_frame_t){.accept = true, .direction = MENU_UP},
                               0, MENU_NONE) && menu.current.page == &child &&
               menu.current.focus == 0, "up wraps and opens the submenu");
    if (!test_check(test_menu_frame(&menu, up, 1, MENU_NONE) && menu.current.focus == 0,
                    "the direction held entering a page does not skip its first row"))
        return;
    test_check(test_menu_frame(&menu, accept, 0, MENU_CHANGED) && settings[0].value == 1 &&
               test_menu_frame(&menu, down, 0, MENU_NONE) &&
               test_menu_frame(&menu, accept, 0, MENU_CHANGED) && settings[1].value == 1 &&
               test_menu_frame(&menu, accept, 0, MENU_CHANGED) && settings[1].value == 0,
               "toggle and choice cycle");
    test_check(test_menu_frame(&menu, (menu_frame_t){.back = true, .direction = MENU_DOWN},
                               0, MENU_NONE) && menu.current.page == &root &&
               menu.current.focus == 3 && test_menu_frame(&menu, down, 1, MENU_NONE) &&
               menu.current.focus == 3, "back restores focus despite a held direction");
    menu_frame_t click = {.clicked = true, .x = 300, .y = 90};
    test_check(test_menu_frame(&menu, click, 0, MENU_CHANGED) && menu.current.focus == 2 &&
               items[2].value == 10, "right half of slider clamps to maximum");
    menu_frame_t left = {.direction = MENU_LEFT};
    test_check(test_menu_frame(&menu, left, 0, MENU_CHANGED) && items[2].value == 7 &&
               test_menu_frame(&menu, left, 0.75f, MENU_CHANGED) && items[2].value == 0,
               "slider steps and catches up without going below minimum");
    click.y = 55;
    test_check(test_menu_frame(&menu, click, 0, MENU_NONE) && menu.current.focus == 2,
               "disabled click does not activate a different row");
    click.y = 20;
    test_check(test_menu_frame(&menu, click, 0, MENU_ACTIVATED) && menu.current.focus == 0 &&
               test_menu_frame(&menu, back, 0, MENU_CLOSE), "action and root back");
    test_check(test_menu_frame(&menu, up, 0, MENU_NONE) &&
               test_menu_frame(&menu, accept, 0, MENU_NONE), "open child again");
    items[3].disabled = true;
    test_check(test_menu_frame(&menu, back, 0, MENU_NONE) && menu.current.focus == 0,
               "back skips a parent entry disabled while the child was open");
    menu_event_t event;
    test_check(menu_step(&menu, &event, down, MENU_TEST_LAYOUT, NAN) == MENU_ERR_ARG,
               "invalid time rejected");
}

static void test_menu_capture(void)
{
    input_edge_bind_t edges[] = {{0, INPUT_KEY_A}, {1, INPUT_KEY_B}};
    input_key_t *bindings[] = {&edges[0].key, &edges[1].key};
    input_map_t map = {.edges = edges, .edge_count = 2};
    input_t input;
    menu_item_t items[] = {{.kind = MENU_BINDING, .label = 9}, {.kind = MENU_ACTION}};
    menu_page_t page = {items, 2};
    menu_cfg_t cfg = {.strings = MENU_WORDS, .string_count = 11, .capture_text = 10,
                      .bindings = bindings, .binding_count = 2, .delay_s = 1, .repeat_s = 1};
    menu_t menu;
    if (!test_check(input_init(&input, map) == INPUT_OK &&
                    menu_init(&menu, cfg, &page) == MENU_OK, "capture setup"))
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
    input_end_frame(&input);
    test_check(test_menu_frame(&menu, (menu_frame_t){.accept = true}, 0, MENU_NONE),
               "start directional key capture");
    input_feed_key(&input, INPUT_KEY_DOWN, true);
    test_check(test_menu_frame(&menu, menu_read_input(&input), 0, MENU_CHANGED) &&
               edges[0].key == INPUT_KEY_DOWN, "capture the down arrow");
    input_end_frame(&input);
    if (!test_check(test_menu_frame(&menu, menu_read_input(&input), 2, MENU_NONE) &&
                    menu.current.focus == 0, "a captured direction cannot navigate while held"))
        return;
    menu_t captured = menu;
    input_feed_key(&input, INPUT_KEY_DOWN, false);
    test_check(test_menu_frame(&menu, menu_read_input(&input), 0, MENU_NONE), "release down");
    input_feed_key(&input, INPUT_KEY_DOWN, true);
    test_check(test_menu_frame(&menu, menu_read_input(&input), 0, MENU_NONE) &&
               menu.current.focus == 1, "the next press navigates normally");
    test_check(test_menu_frame(&captured, menu_read_input(&input), 0, MENU_NONE) &&
               captured.current.focus == 1, "a fresh press after capture needs no idle frame");
    input_end_frame(&input);
    input_feed_key(&input, INPUT_KEY_DOWN, false);
    input_feed_key(&input, INPUT_KEY_DOWN, true);
    if (!test_check(test_menu_frame(&menu, menu_read_input(&input), 0, MENU_NONE) &&
                    menu.current.focus == 0, "a quick second press has no intervening frame"))
        return;
    input_end_frame(&input);
    input_feed_key(&input, INPUT_KEY_A, true);
    test_check(test_menu_frame(&menu, menu_read_input(&input), 0.5f, MENU_NONE) &&
               menu.current.focus == 0, "an unrelated key does not restart a held direction");
    input_end_frame(&input);
    test_check(test_menu_frame(&menu, menu_read_input(&input), 0.5f, MENU_NONE) &&
               menu.current.focus == 1, "the repeat delay starts with the new press");
}

static void test_menu_draw(void)
{
    menu_item_t items[] = {{.kind = MENU_ACTION}, {.kind = MENU_ACTION}};
    menu_page_t page = {items, 2};
    menu_cfg_t cfg = {.strings = MENU_WORDS, .string_count = 11, .delay_s = 1, .repeat_s = 1};
    menu_t menu;
    vec3_t plain[512], focus[512];
    menu_layers_t layers = {.normal = {plain, 512, 0}, .focused = {focus, 512, 0}};
    if (!test_check(menu_init(&menu, cfg, &page) == MENU_OK &&
                    menu_draw(&menu, &layers, MENU_TEST_LAYOUT) == MENU_OK, "draw rows"))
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
