/* menu.c: bounded focus history, input capture and immediate-mode HUD output. */

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "nn3d/menu.h"

enum { MENU_REPEAT_LIMIT = 16, MENU_VALUE_BYTES = 12 };
static const float MENU_HALF = 0.5f;

/* Match menu_direction_t order. Digital pad buttons follow the keyboard range. */
enum { MENU_PAD_SOUTH = INPUT_KEY_COUNT, MENU_PAD_EAST, MENU_PAD_UP = MENU_PAD_SOUTH + 11,
       MENU_PAD_DOWN, MENU_PAD_LEFT, MENU_PAD_RIGHT };
static const size_t MENU_KEYS[] = {INPUT_KEY_UP, INPUT_KEY_DOWN, INPUT_KEY_LEFT, INPUT_KEY_RIGHT};
static const size_t MENU_BUTTONS[] = {MENU_PAD_UP, MENU_PAD_DOWN, MENU_PAD_LEFT, MENU_PAD_RIGHT};

/* Checks a page when entered. Child pages are checked lazily, without recursion. */
static bool menu_open(menu_level_t *level, const menu_page_t *page, menu_cfg_t cfg);

/* Validates the active fields of an item against its caller-owned tables. */
static bool menu_valid_item(const menu_item_t *item, menu_cfg_t cfg);

/* Maps a keyboard or appended controller code to an input bit when that slot exists. */
static bool menu_down(const bool *bits, size_t count, size_t code);

/* Accepts a finite rectangle and text size in logical units. */
static bool menu_valid_layout(menu_layout_t layout);

/* The sole source of row geometry for both hit testing and rendering. */
static hud_rect_t menu_row(menu_layout_t layout, size_t count, size_t index);

/* Selects the hovered enabled row. A stationary pointer never overrides keyboard focus. */
static bool menu_point(menu_level_t *level, menu_layout_t layout, menu_frame_t frame);

/* Consumes only a fresh key after the capture has started. */
static menu_event_t menu_capture(menu_t *menu, menu_frame_t frame);

/* Processes a single direction, wrapping around disabled entries or changing a value. */
static menu_event_t menu_move(menu_level_t *level, menu_direction_t direction);

/* Repeats the held direction on a frame-time schedule with bounded work after stalls. */
static menu_event_t menu_repeat(menu_t *menu, menu_direction_t direction, float dt);

/* Enters a page, starts capture or activates a focused value. */
static menu_status_t menu_accept(menu_t *menu, menu_event_t *out, bool left);

/* Resolves the right-aligned value from live state or formats an integer into scratch. */
static const char *menu_value(const menu_t *menu, const menu_item_t *item, char *scratch);

/* Emits one row. The caller commits batch counts only after every row succeeds. */
static menu_status_t menu_draw_row(const menu_t *menu, menu_layers_t *layers,
                                   menu_layout_t layout, size_t index);

menu_status_t menu_init(menu_t *menu, menu_cfg_t cfg, const menu_page_t *root)
{
    if (menu == NULL || cfg.strings == NULL || (cfg.binding_count && !cfg.bindings) ||
        !isfinite(cfg.delay_s) || !isfinite(cfg.repeat_s) || cfg.delay_s <= 0 || cfg.repeat_s <= 0)
        return MENU_ERR_ARG;
    for (size_t i = 0; i < cfg.string_count; i++)
        if (cfg.strings[i] == NULL || strlen(cfg.strings[i]) > HUD_MAX_CHARS)
            return MENU_ERR_ARG;
    for (size_t i = 0; i < cfg.binding_count; i++) {
        if (cfg.bindings[i] == NULL || hud_key_name(*cfg.bindings[i]) == NULL)
            return MENU_ERR_ARG;
        for (size_t j = 0; j < i; j++)
            if (*cfg.bindings[i] == *cfg.bindings[j])
                return MENU_ERR_ARG;
    }
    menu_level_t level;
    if (!menu_open(&level, root, cfg))
        return MENU_ERR_ARG;
    *menu = (menu_t){ .cfg = cfg, .current = level };
    return MENU_OK;
}

static bool menu_open(menu_level_t *level, const menu_page_t *page, menu_cfg_t cfg)
{
    if (page == NULL || page->items == NULL)
        return false;
    size_t focus = page->count;
    for (size_t i = 0; i < page->count; i++) {
        if (!menu_valid_item(&page->items[i], cfg))
            return false;
        if (!page->items[i].disabled && focus == page->count)
            focus = i;
    }
    if (focus == page->count)
        return false;
    *level = (menu_level_t){page, focus};
    return true;
}

static bool menu_valid_item(const menu_item_t *item, menu_cfg_t cfg)
{
    if (item->label >= cfg.string_count)
        return false;
    switch (item->kind) {
    case MENU_ACTION:
        return true;
    case MENU_SUBMENU:
        return item->child != NULL;
    case MENU_BINDING:
        return item->binding < cfg.binding_count && cfg.capture_text < cfg.string_count;
    case MENU_SLIDER:
        return item->minimum <= item->value && item->value <= item->maximum && item->step > 0;
    case MENU_CHOICE:
    case MENU_TOGGLE: {
        int32_t last = item->kind == MENU_TOGGLE ? 1 : item->maximum;
        return 0 <= item->value && item->value <= last && item->first_text < cfg.string_count &&
               (size_t)last < cfg.string_count - item->first_text;
    }
    default:
        return false;
    }
}

static bool menu_down(const bool *bits, size_t count, size_t code)
{
    return code < count && bits[code];
}

menu_frame_t menu_read_input(const input_t *in)
{
    menu_frame_t frame = {0};
    if (in == NULL)
        return frame;
    size_t count = sizeof(in->pressed) / sizeof(in->pressed[0]);
    for (size_t i = 0; i < sizeof(MENU_KEYS) / sizeof(MENU_KEYS[0]); i++) {
        size_t key = MENU_KEYS[i], button = MENU_BUTTONS[i];
        if (in->held[key] || in->pressed[key] ||
            menu_down(in->held, count, button) || menu_down(in->pressed, count, button)) {
            frame.direction = (menu_direction_t)(MENU_UP + i);
            break;
        }
    }
    frame.accept = in->pressed[INPUT_KEY_ENTER] || menu_down(in->pressed, count, MENU_PAD_SOUTH);
    frame.back = in->pressed[INPUT_KEY_ESCAPE] || menu_down(in->pressed, count, MENU_PAD_EAST);
    for (size_t i = 1; i < count; i++)
        if (in->pressed[i] && hud_key_name((input_key_t)i) != NULL) {
            frame.key = (input_key_t)i;
            break;
        }
    frame.moved = in->delta_x != 0 || in->delta_y != 0;
    frame.clicked = in->mouse_pressed[0];
    frame.x = in->cursor_x;
    frame.y = in->cursor_y;
    return frame;
}

static bool menu_valid_layout(menu_layout_t layout)
{
    hud_rect_t r = layout.bounds;
    return r.width > 0 && r.height > 0 && isfinite(r.x) && isfinite(r.y) &&
           isfinite(r.x + r.width) && isfinite(r.y + r.height) &&
           isfinite(layout.pixel_size) && layout.pixel_size > 0;
}

static hud_rect_t menu_row(menu_layout_t layout, size_t count, size_t index)
{
    hud_rect_t row = layout.bounds;
    row.height /= (float)count;
    row.y += row.height * (float)index;
    return row;
}

static bool menu_point(menu_level_t *level, menu_layout_t layout, menu_frame_t frame)
{
    for (size_t i = 0; i < level->page->count; i++) {
        hud_rect_t r = menu_row(layout, level->page->count, i);
        if (!level->page->items[i].disabled && frame.x >= r.x && frame.x < r.x + r.width &&
            frame.y >= r.y && frame.y < r.y + r.height) {
            level->focus = i;
            return true;
        }
    }
    return false;
}

static menu_event_t menu_capture(menu_t *menu, menu_frame_t frame)
{
    if (frame.back) {
        menu->capturing = false;
        return MENU_NONE;
    }
    if (hud_key_name(frame.key) == NULL)
        return MENU_NONE;
    size_t index = menu->current.page->items[menu->current.focus].binding;
    input_key_t *target = menu->cfg.bindings[index];
    menu->capturing = false;
    if (*target == frame.key)
        return MENU_NONE;
    for (size_t i = 0; i < menu->cfg.binding_count; i++) {
        input_key_t *other = menu->cfg.bindings[i];
        if (*other == frame.key) {
            *other = *target;
            break;
        }
    }
    *target = frame.key;
    return MENU_CHANGED;
}

static menu_event_t menu_move(menu_level_t *level, menu_direction_t direction)
{
    const menu_page_t *page = level->page;
    if (direction == MENU_UP || direction == MENU_DOWN) {
        for (size_t i = 0; i < page->count; i++) {
            if (direction == MENU_UP)
                level->focus = level->focus == 0 ? page->count - 1 : level->focus - 1;
            else
                level->focus = level->focus + 1 == page->count ? 0 : level->focus + 1;
            if (!page->items[level->focus].disabled)
                break;
        }
        return MENU_NONE;
    }
    menu_item_t *item = &page->items[level->focus];
    int32_t old = item->value;
    bool left = direction == MENU_LEFT;
    if (item->kind == MENU_SLIDER) {
        int64_t value = (int64_t)old + (left ? -item->step : item->step);
        if (value < item->minimum)
            value = item->minimum;
        if (value > item->maximum)
            value = item->maximum;
        item->value = (int32_t)value;
    } else if (item->kind == MENU_TOGGLE) {
        item->value = 1 - old;
    } else if (item->kind == MENU_CHOICE) {
        if (left)
            item->value = old == 0 ? item->maximum : old - 1;
        else
            item->value = old == item->maximum ? 0 : old + 1;
    }
    return old != item->value ? MENU_CHANGED : MENU_NONE;
}

static menu_event_t menu_repeat(menu_t *menu, menu_direction_t direction, float dt)
{
    if (direction == MENU_STILL || direction != menu->held) {
        menu->wait_release = false;
        menu->held = direction;
        menu->until_repeat_s = menu->cfg.delay_s;
        return direction == MENU_STILL ? MENU_NONE : menu_move(&menu->current, direction);
    }
    if (menu->wait_release)
        return MENU_NONE;
    menu_event_t event = MENU_NONE;
    menu->until_repeat_s -= dt;
    for (size_t i = 0; i < MENU_REPEAT_LIMIT && menu->until_repeat_s <= 0; i++) {
        if (menu_move(&menu->current, direction) == MENU_CHANGED)
            event = MENU_CHANGED;
        menu->until_repeat_s += menu->cfg.repeat_s;
    }
    if (menu->until_repeat_s <= 0)
        menu->until_repeat_s = menu->cfg.repeat_s;
    return event;
}

static menu_status_t menu_accept(menu_t *menu, menu_event_t *out, bool left)
{
    const menu_item_t *item = &menu->current.page->items[menu->current.focus];
    if (item->kind == MENU_ACTION) {
        *out = MENU_ACTIVATED;
    } else if (item->kind == MENU_BINDING) {
        menu->capturing = true;
    } else if (item->kind == MENU_SUBMENU) {
        if (menu->depth == MENU_MAX_DEPTH - 1)
            return MENU_ERR_LIMIT;
        menu_level_t child;
        if (!menu_open(&child, item->child, menu->cfg))
            return MENU_ERR_ARG;
        menu->history[menu->depth++] = menu->current;
        menu->current = child;
    } else {
        *out = menu_move(&menu->current, left ? MENU_LEFT : MENU_RIGHT);
    }
    return MENU_OK;
}

menu_status_t menu_step(menu_t *menu, menu_event_t *out, menu_frame_t frame,
                        menu_layout_t layout, float elapsed_s)
{
    if (menu == NULL || out == NULL || menu->current.page == NULL ||
        frame.direction < MENU_STILL || frame.direction > MENU_RIGHT ||
        !isfinite(elapsed_s) || elapsed_s < 0 || !menu_valid_layout(layout))
        return MENU_ERR_ARG;
    *out = MENU_NONE;
    menu_level_t *level = &menu->current;
    if (level->page->items[level->focus].disabled) {
        if (!menu_open(level, level->page, menu->cfg))
            return MENU_ERR_ARG;
        menu->capturing = false;
    }
    bool hit = !menu->capturing && !frame.back && (frame.clicked || frame.moved) &&
               menu_point(level, layout, frame);
    bool activate = frame.accept || (frame.clicked && hit);
    if (menu->capturing || frame.back || activate) {
        menu->held = frame.direction;
        menu->wait_release = frame.direction != MENU_STILL;
    }
    if (menu->capturing) {
        *out = menu_capture(menu, frame);
        return MENU_OK;
    }
    if (frame.back) {
        if (menu->depth == 0)
            *out = MENU_CLOSE;
        else {
            menu_level_t previous = menu->history[menu->depth - 1];
            if (previous.page->items[previous.focus].disabled &&
                !menu_open(&previous, previous.page, menu->cfg))
                return MENU_ERR_ARG;
            menu->depth--;
            menu->current = previous;
        }
        return MENU_OK;
    }
    if (activate) {
        bool left = frame.clicked && hit && frame.x < layout.bounds.x +
                    layout.bounds.width * MENU_HALF;
        return menu_accept(menu, out, left);
    }
    /* A release and fresh press can both arrive between consecutive frames. */
    if (frame.direction != MENU_STILL) {
        size_t i = (size_t)(frame.direction - MENU_UP);
        if ((size_t)frame.key == MENU_KEYS[i] || (size_t)frame.key == MENU_BUTTONS[i])
            menu->held = MENU_STILL;
    }
    *out = menu_repeat(menu, frame.direction, elapsed_s);
    return MENU_OK;
}

static const char *menu_value(const menu_t *menu, const menu_item_t *item, char *scratch)
{
    if (item->kind == MENU_SLIDER) {
        snprintf(scratch, MENU_VALUE_BYTES, "%" PRId32, item->value);
        return scratch;
    }
    if (item->kind == MENU_TOGGLE || item->kind == MENU_CHOICE)
        return menu->cfg.strings[item->first_text + (size_t)item->value];
    if (item->kind == MENU_BINDING) {
        const menu_item_t *current = &menu->current.page->items[menu->current.focus];
        if (menu->capturing && item == current)
            return menu->cfg.strings[menu->cfg.capture_text];
        return hud_key_name(*menu->cfg.bindings[item->binding]);
    }
    return "";
}

static menu_status_t menu_draw_row(const menu_t *menu, menu_layers_t *layers,
                                   menu_layout_t layout, size_t index)
{
    const menu_page_t *page = menu->current.page;
    const menu_item_t *item = &page->items[index];
    hud_rect_t row = menu_row(layout, page->count, index);
    bool focused = index == menu->current.focus;
    hud_batch_t *batch = focused ? &layers->focused : &layers->normal;
    if (item->disabled)
        batch = &layers->disabled;
    float pixel = layout.pixel_size;
    float advance = pixel * (float)HUD_ADVANCE, height = pixel * (float)HUD_ROWS;
    const char *label = menu->cfg.strings[item->label];
    char scratch[MENU_VALUE_BYTES];
    const char *value = menu_value(menu, item, scratch);
    if (value == NULL)
        return MENU_ERR_ARG;
    size_t left = strlen(label), right = strlen(value);
    float width = (float)(left + right + 1 + (right > 0)) * advance;
    if (height > row.height || width > row.width)
        return MENU_ERR_LIMIT;
    float y = row.y + (row.height - height) * MENU_HALF;
    hud_rect_t marker = {row.x, y, pixel, height};
    if (focused && hud_append_rect(batch, marker) != HUD_OK)
        return MENU_ERR_LIMIT;
    hud_text_style_t text = { .x = row.x + advance, .y = y, .pixel_size = pixel };
    if (hud_append_text(batch, label, left, text) != HUD_OK)
        return MENU_ERR_LIMIT;
    text.x = row.x + row.width - (float)right * advance;
    if (right && hud_append_text(batch, value, right, text) != HUD_OK)
        return MENU_ERR_LIMIT;
    return MENU_OK;
}

menu_status_t menu_draw(const menu_t *menu, menu_layers_t *layers, menu_layout_t layout)
{
    if (menu == NULL || layers == NULL || !menu_valid_layout(layout) || menu->current.page == NULL)
        return MENU_ERR_ARG;
    menu_layers_t pending = *layers;
    for (size_t i = 0; i < menu->current.page->count; i++) {
        menu_status_t status = menu_draw_row(menu, &pending, layout, i);
        if (status != MENU_OK)
            return status;
    }
    *layers = pending;
    return MENU_OK;
}
