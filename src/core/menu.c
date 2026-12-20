/* menu.c: bounded focus history, input capture and immediate-mode HUD output. */

#include <assert.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "nn3d/menu.h"

enum {
    MENU_REPEAT_LIMIT = 16,
    MENU_VALUE_BYTES = 12 /* Signed decimal int32_t including terminator. */
};

static const float MENU_HALF = 0.5f;

/* Both sources feed a single repeat timer for each direction. */
typedef struct {
    input_key_t key;
    input_key_t pad;
} menu_keys_t;

static const menu_keys_t MENU_DIRECTIONS[] = {
    [MENU_UP] = {.key = INPUT_KEY_UP, .pad = INPUT_PAD_UP},
    [MENU_DOWN] = {.key = INPUT_KEY_DOWN, .pad = INPUT_PAD_DOWN},
    [MENU_LEFT] = {.key = INPUT_KEY_LEFT, .pad = INPUT_PAD_LEFT},
    [MENU_RIGHT] = {.key = INPUT_KEY_RIGHT, .pad = INPUT_PAD_RIGHT}
};

/* The scratch buffer outlives the label returned for numeric values. */
typedef struct {
    char decimal[MENU_VALUE_BYTES];
    const char *text;
} menu_value_t;

/* Both strings remain live until the pending batch consumes the row. */
typedef struct {
    const char *label;
    const char *value;
    bool focused;
} menu_column_t;

/* Validate borrowed immutable labels plus distinct mutable binding slots. */
static bool menu_is_configured(menu_cfg_t cfg);

/* Check the rule and edge array before looking for a matching field. */
static bool menu_has_rule(input_edge_bind_t *edges, size_t count, const menu_binding_rule_t *rule);

/* Accept a named code from a game's nonempty list of eligible inputs. */
static bool menu_allows(const menu_binding_rule_t *rule, input_key_t key);

/* Restricted rows need a map with all its borrowed arrays available. */
static bool menu_has_binding_storage(menu_cfg_t cfg);

/* Reserve both sides of every axis and every edge outside the editable fields. */
static bool menu_is_reserved(menu_cfg_t cfg, input_key_t key);

/* Match the actual mutable edge slot, including when an action has other edges. */
static bool menu_has_field(menu_cfg_t cfg, const input_key_t *field);

/* Choose the first enabled item. Invalid borrowed pages leave level untouched. */
static menu_status_t menu_select_page(menu_level_t *level, const menu_page_t *page, menu_cfg_t cfg);

/* Check the active fields of a required item against its borrowed tables. */
static bool menu_is_item(const menu_item_t *item, menu_cfg_t cfg);

/* Return the first named fresh code in a required snapshot, or NONE. */
static input_key_t menu_capture_key(const input_t *in);

/* Fill the required frame from the required snapshot in fixed priority order. */
static void menu_read_direction(menu_frame_t *frame, const input_t *in);

/* Reject missing storage, invalid cursors or unusable geometry before indexing. */
static bool menu_is_ready(const menu_t *menu, menu_layout_t layout);

/* Require valid elapsed time plus finite coordinates for pointer events. */
static bool menu_is_frame(menu_frame_t frame);

/* Restore focus if disabled. Invalid mutable items fail before consuming input. */
static menu_status_t menu_refresh(menu_t *menu);

/* Keep a consumed direction inert until a fresh press, change or release. */
static void menu_defer(menu_t *menu, menu_direction_t direction);

/* Consume one fresh key for the live binding or cancel with Back. */
static menu_event_t menu_capture(menu_t *menu, menu_frame_t frame);

/* Return to a valid saved focus or report root close through required out. */
static menu_status_t menu_back(menu_t *menu, menu_event_t *out);

/* Select an enabled row on a pointer event in the live level. A miss changes nothing. */
static bool menu_point(menu_level_t *level, menu_layout_t layout, menu_frame_t frame);

/* Use the same row edges for pointer events as for rendering. */
static hud_rect_t menu_row(menu_layout_t layout, size_t count, size_t index);

/* The left half of a slider steps towards the smaller value. */
static bool menu_is_left_half(menu_layout_t layout, float x);

/* Activate focus. A malformed child or depth limit fails without entering it. */
static menu_status_t menu_accept(menu_t *menu, menu_event_t *out, bool left);

/* Apply the first move immediately, then repeat on a bounded frame-time budget. */
static menu_event_t menu_repeat(menu_t *menu, menu_frame_t frame);

/* Apply one direction to a live level. Emit CHANGED only for value edits. */
static menu_event_t menu_move(menu_level_t *level, menu_direction_t direction);

/* Wrap one live level past disabled rows. Its current row is always enabled. */
static void menu_shift_focus(menu_level_t *level, bool up);

/* Step a required live value. Widen slider arithmetic before clamping. */
static int32_t menu_next_value(const menu_item_t *item, bool left);

/* Resolve one row into borrowed layers. Invalid values fail before lookup. */
static menu_status_t menu_draw_row(const menu_t *menu, menu_layers_t *layers,
                                   menu_layout_t layout, size_t index);

/* Write the displayed value of a required item or report invalid text. */
static menu_status_t menu_resolve_value(const menu_t *menu, menu_value_t *out,
                                        const menu_item_t *item, bool focused);

/* Write one labelled row to a required pending batch. Propagate size failures. */
static menu_status_t menu_append_row(hud_batch_t *batch, menu_layout_t layout,
                                     menu_column_t column);

static bool menu_has_rule(input_edge_bind_t *edges, size_t count, const menu_binding_rule_t *rule)
{
    return (!count || edges) && rule && rule->action < INPUT_MAX_ACTIONS &&
           rule->keys && rule->key_count;
}

input_key_t *menu_find_binding(input_edge_bind_t *edges, size_t edge_count,
                               const menu_binding_rule_t *rule)
{
    if (!menu_has_rule(edges, edge_count, rule))
        return NULL;
    for (size_t i = 0; i < edge_count; ++i) {
        input_edge_bind_t *edge = &edges[i];
        if (edge->action == rule->action && menu_allows(rule, edge->key))
            return &edge->key;
    }
    return NULL;
}

menu_status_t menu_add_binding(menu_binding_rows_t *rows, input_edge_bind_t *edges,
                               size_t edge_count, const menu_binding_rule_t *rule)
{
    if (!rows || !rows->items || !rows->bindings || !rows->rules ||
        rows->count > rows->capacity || !menu_has_rule(edges, edge_count, rule))
        return MENU_ERR_ARG;
    input_key_t *field = menu_find_binding(edges, edge_count, rule);
    if (!field)
        return MENU_OK;
    size_t slot = rows->count;
    for (size_t i = 0; i < slot; ++i) {
        if (!rows->bindings[i])
            return MENU_ERR_ARG;
        if (*rows->bindings[i] == *field)
            return MENU_OK;
    }
    if (slot == rows->capacity)
        return MENU_ERR_LIMIT;
    rows->bindings[slot] = field;
    rows->rules[slot] = rule;
    rows->items[slot] = (menu_item_t){
        .kind = MENU_BINDING, .label = rule->label, .binding = slot
    };
    ++rows->count;
    return MENU_OK;
}

bool menu_apply_bindings(menu_cfg_t cfg, const input_key_t *keys, size_t count)
{
    if (!keys || count != cfg.binding_count || !menu_has_binding_storage(cfg))
        return false;
    input_key_t pending[INPUT_DIGITAL_COUNT];
    for (size_t i = 0; i < count; ++i) {
        if (!menu_can_bind(cfg, i, keys[i]))
            return false;
        for (size_t j = 0; j < i; ++j) {
            if (pending[j] == keys[i] || cfg.bindings[j] == cfg.bindings[i])
                return false;
        }
        pending[i] = keys[i];
    }
    for (size_t i = 0; i < count; ++i)
        *cfg.bindings[i] = pending[i];
    return true;
}

size_t menu_changed_binding(const menu_t *menu, menu_event_t event)
{
    if (event != MENU_CHANGED || !menu || !menu->current.page)
        return NN_NONE;
    const menu_page_t *page = menu->current.page;
    if (!page->items || menu->current.focus >= page->count)
        return NN_NONE;
    const menu_item_t *item = &page->items[menu->current.focus];
    return item->kind == MENU_BINDING ? item->binding : NN_NONE;
}

menu_status_t menu_init(menu_t *menu, menu_cfg_t cfg, const menu_page_t *root)
{
    if (menu == NULL || !menu_is_configured(cfg))
        return MENU_ERR_ARG;
    menu_level_t level = {0};
    menu_status_t status = menu_select_page(&level, root, cfg);
    if (status != MENU_OK)
        return status;
    *menu = (menu_t){.cfg = cfg, .current = level};
    assert(menu->depth == 0);
    assert(menu->current.page == root);
    return MENU_OK;
}

menu_frame_t menu_read_input(const input_t *in)
{
    if (in == NULL)
        return (menu_frame_t){0};
    menu_frame_t frame = {
        .accept = in->pressed[INPUT_KEY_ENTER] || in->pressed[INPUT_PAD_SOUTH],
        .back = in->pressed[INPUT_KEY_ESCAPE] || in->pressed[INPUT_PAD_EAST],
        .key = menu_capture_key(in),
        .moved = in->delta_x != 0 || in->delta_y != 0,
        .clicked = in->mouse_pressed[0],
        .x = in->cursor_x,
        .y = in->cursor_y
    };
    menu_read_direction(&frame, in);
    return frame;
}

menu_status_t menu_step(menu_t *menu, menu_event_t *out, menu_frame_t frame,
                        menu_layout_t layout)
{
    if (!menu_is_ready(menu, layout) || out == NULL || !menu_is_frame(frame))
        return MENU_ERR_ARG;
    menu_status_t status = menu_refresh(menu);
    if (status != MENU_OK)
        return status;
    *out = MENU_NONE;
    if (menu->capturing || frame.back) {
        menu_defer(menu, frame.direction);
        if (menu->capturing) {
            *out = menu_capture(menu, frame);
            return MENU_OK;
        }
        return menu_back(menu, out);
    }
    bool hit = menu_point(&menu->current, layout, frame);
    if (frame.accept || (frame.clicked && hit)) {
        menu_defer(menu, frame.direction);
        bool left = frame.clicked && hit && menu_is_left_half(layout, frame.x);
        return menu_accept(menu, out, left);
    }
    *out = menu_repeat(menu, frame);
    return MENU_OK;
}

menu_status_t menu_draw(const menu_t *menu, menu_layers_t *layers, menu_layout_t layout)
{
    if (!menu_is_ready(menu, layout) || layers == NULL)
        return MENU_ERR_ARG;
    const menu_page_t *page = menu->current.page;
    if (page->items[menu->current.focus].disabled)
        return MENU_ERR_ARG;
    menu_layers_t pending = *layers;
    for (size_t i = 0; i < page->count; ++i) {
        menu_status_t status = menu_draw_row(menu, &pending, layout, i);
        if (status != MENU_OK)
            return status;
    }
    *layers = pending;
    return MENU_OK;
}

static bool menu_has_binding_storage(menu_cfg_t cfg)
{
    if (cfg.binding_count > INPUT_DIGITAL_COUNT || (cfg.binding_count && !cfg.bindings))
        return false;
    return !cfg.rules || (cfg.map && (!cfg.map->edge_count || cfg.map->edges) &&
                          (!cfg.map->axis_count || cfg.map->axes));
}

static bool menu_is_configured(menu_cfg_t cfg)
{
    if (!cfg.strings || !menu_has_binding_storage(cfg) ||
        !isfinite(cfg.delay_s) || cfg.delay_s <= 0 || !isfinite(cfg.repeat_s) || cfg.repeat_s <= 0)
        return false;
    for (size_t i = 0; i < cfg.string_count; ++i) {
        if (!cfg.strings[i] || strlen(cfg.strings[i]) > HUD_MAX_CHARS)
            return false;
    }
    bool assigned[INPUT_DIGITAL_COUNT] = {false};
    for (size_t i = 0; i < cfg.binding_count; ++i) {
        if (!cfg.bindings[i])
            return false;
        input_key_t key = *cfg.bindings[i];
        if (!hud_key_name(key) || assigned[key] || (cfg.rules && !menu_allows(cfg.rules[i], key)))
            return false;
        assigned[key] = true;
    }
    return true;
}

static bool menu_allows(const menu_binding_rule_t *rule, input_key_t key)
{
    if (!rule || !rule->keys || !hud_key_name(key))
        return false;
    for (size_t i = 0; i < rule->key_count; ++i) {
        if (rule->keys[i] == key)
            return true;
    }
    return false;
}

bool menu_can_bind(menu_cfg_t cfg, size_t binding, input_key_t key)
{
    if (!menu_has_binding_storage(cfg) || binding >= cfg.binding_count || !cfg.bindings[binding])
        return false;
    if (!cfg.rules)
        return hud_key_name(key) != NULL;
    return menu_allows(cfg.rules[binding], key) && !menu_is_reserved(cfg, key);
}

static bool menu_is_reserved(menu_cfg_t cfg, input_key_t key)
{
    assert(cfg.map != NULL);
    for (size_t i = 0; i < cfg.map->axis_count; ++i) {
        const input_axis_bind_t *axis = &cfg.map->axes[i];
        if (axis->positive == key || axis->negative == key)
            return true;
    }
    for (size_t i = 0; i < cfg.map->edge_count; ++i) {
        const input_key_t *field = &cfg.map->edges[i].key;
        if (*field == key && !menu_has_field(cfg, field))
            return true;
    }
    return false;
}

static bool menu_has_field(menu_cfg_t cfg, const input_key_t *field)
{
    assert(field != NULL);
    for (size_t i = 0; i < cfg.binding_count; ++i) {
        if (cfg.bindings[i] == field)
            return true;
    }
    return false;
}

static menu_status_t menu_select_page(menu_level_t *level, const menu_page_t *page, menu_cfg_t cfg)
{
    assert(level != NULL);
    if (!page || !page->items)
        return MENU_ERR_ARG;
    size_t focus = page->count;
    for (size_t i = 0; i < page->count; ++i) {
        const menu_item_t *item = &page->items[i];
        if (!menu_is_item(item, cfg))
            return MENU_ERR_ARG;
        if (!item->disabled && focus == page->count)
            focus = i;
    }
    if (focus == page->count)
        return MENU_ERR_ARG;
    *level = (menu_level_t){.page = page, .focus = focus};
    assert(!page->items[focus].disabled);
    return MENU_OK;
}

static bool menu_is_item(const menu_item_t *item, menu_cfg_t cfg)
{
    assert(item != NULL);
    assert(cfg.strings != NULL);
    if (item->label >= cfg.string_count)
        return false;
    if (item->kind == MENU_ACTION)
        return true;
    if (item->kind == MENU_SUBMENU)
        return item->child != NULL;
    if (item->kind == MENU_BINDING)
        return item->binding < cfg.binding_count && cfg.capture_text < cfg.string_count &&
               cfg.bindings[item->binding] != NULL;
    if (item->kind == MENU_SLIDER)
        return item->minimum <= item->value && item->value <= item->maximum && item->step > 0;
    if (item->kind != MENU_CHOICE && item->kind != MENU_TOGGLE)
        return false;
    int32_t last = item->kind == MENU_TOGGLE ? 1 : item->maximum;
    return item->value >= 0 && item->value <= last && item->first_text < cfg.string_count &&
           (size_t)last < cfg.string_count - item->first_text;
}

static input_key_t menu_capture_key(const input_t *in)
{
    assert(in != NULL);
    for (size_t i = 1; i < INPUT_DIGITAL_COUNT; ++i) {
        if (in->pressed[i] && hud_key_name((input_key_t)i))
            return (input_key_t)i;
    }
    return INPUT_KEY_NONE;
}

static void menu_read_direction(menu_frame_t *frame, const input_t *in)
{
    assert(frame != NULL);
    assert(in != NULL);
    for (size_t i = MENU_UP; i <= MENU_RIGHT; ++i) {
        menu_keys_t keys = MENU_DIRECTIONS[i];
        bool pressed = in->pressed[keys.key] || in->pressed[keys.pad];
        if (pressed || in->held[keys.key] || in->held[keys.pad]) {
            frame->direction = (menu_direction_t)i;
            frame->direction_pressed = pressed;
            return;
        }
    }
}

static bool menu_is_ready(const menu_t *menu, menu_layout_t layout)
{
    if (!menu || !menu->current.page || !menu->cfg.strings || menu->depth >= MENU_MAX_DEPTH ||
        (menu->cfg.binding_count && !menu->cfg.bindings))
        return false;
    const menu_page_t *page = menu->current.page;
    if (!page->items || menu->current.focus >= page->count)
        return false;
    if (menu->capturing && page->items[menu->current.focus].kind != MENU_BINDING)
        return false;
    return hud_is_rect(layout.bounds) &&
           isfinite(layout.pixel_size) && layout.pixel_size > 0;
}

static bool menu_is_frame(menu_frame_t frame)
{
    if (frame.direction < MENU_STILL || frame.direction > MENU_RIGHT ||
        !isfinite(frame.elapsed_s) || frame.elapsed_s < 0)
        return false;
    return (!frame.clicked && !frame.moved) || (isfinite(frame.x) && isfinite(frame.y));
}

static menu_status_t menu_refresh(menu_t *menu)
{
    assert(menu != NULL);
    const menu_page_t *page = menu->current.page;
    assert(page != NULL);
    menu_level_t first = {0};
    menu_status_t status = menu_select_page(&first, page, menu->cfg);
    if (status != MENU_OK)
        return status;
    if (page->items[menu->current.focus].disabled) {
        menu->current = first;
        menu->capturing = false;
    }
    return MENU_OK;
}

static void menu_defer(menu_t *menu, menu_direction_t direction)
{
    assert(menu != NULL);
    assert(direction >= MENU_STILL && direction <= MENU_RIGHT);
    menu->held = direction;
    menu->wait_release = direction != MENU_STILL;
}

static menu_event_t menu_capture(menu_t *menu, menu_frame_t frame)
{
    assert(menu && menu->capturing);
    const menu_page_t *page = menu->current.page;
    const menu_item_t *item = &page->items[menu->current.focus];
    assert(item->kind == MENU_BINDING);
    if (frame.back) {
        menu->capturing = false;
        return MENU_NONE;
    }
    if (!menu_can_bind(menu->cfg, item->binding, frame.key))
        return MENU_NONE;
    input_key_t *target = menu->cfg.bindings[item->binding];
    if (*target == frame.key) {
        menu->capturing = false;
        return MENU_NONE;
    }
    for (size_t i = 0; i < menu->cfg.binding_count; ++i) {
        input_key_t *other = menu->cfg.bindings[i];
        if (*other == frame.key) {
            if (!menu_can_bind(menu->cfg, i, *target))
                return MENU_NONE;
            *other = *target;
            break;
        }
    }
    *target = frame.key;
    menu->capturing = false;
    return MENU_CHANGED;
}

static menu_status_t menu_back(menu_t *menu, menu_event_t *out)
{
    assert(menu != NULL);
    assert(out != NULL);
    if (menu->depth == 0) {
        *out = MENU_CLOSE;
        return MENU_OK;
    }
    menu_level_t saved = menu->history[menu->depth - 1];
    menu_level_t first = {0};
    menu_status_t status = menu_select_page(&first, saved.page, menu->cfg);
    if (status != MENU_OK)
        return status;
    const menu_page_t *page = saved.page;
    if (saved.focus >= page->count || page->items[saved.focus].disabled)
        saved = first;
    --menu->depth;
    menu->current = saved;
    return MENU_OK;
}

static bool menu_point(menu_level_t *level, menu_layout_t layout, menu_frame_t frame)
{
    assert(level != NULL);
    assert(level->page != NULL);
    if (!frame.clicked && !frame.moved)
        return false;
    const menu_page_t *page = level->page;
    for (size_t i = 0; i < page->count; ++i) {
        hud_rect_t row = menu_row(layout, page->count, i);
        if (!page->items[i].disabled && frame.x >= row.x && frame.x < row.x + row.width &&
            frame.y >= row.y && frame.y < row.y + row.height) {
            level->focus = i;
            return true;
        }
    }
    return false;
}

static hud_rect_t menu_row(menu_layout_t layout, size_t count, size_t index)
{
    assert(count > 0);
    assert(index < count);
    hud_rect_t row = layout.bounds;
    row.height /= (float)count;
    row.y += row.height * (float)index;
    return row;
}

static bool menu_is_left_half(menu_layout_t layout, float x)
{
    assert(layout.bounds.width > 0);
    assert(isfinite(x));
    return x < layout.bounds.x + layout.bounds.width * MENU_HALF;
}

static menu_status_t menu_accept(menu_t *menu, menu_event_t *out, bool left)
{
    assert(menu != NULL);
    assert(out != NULL);
    const menu_page_t *page = menu->current.page;
    const menu_item_t *item = &page->items[menu->current.focus];
    if (item->kind == MENU_SUBMENU) {
        if (menu->depth == MENU_MAX_DEPTH - 1)
            return MENU_ERR_LIMIT;
        menu_level_t child = {0};
        menu_status_t status = menu_select_page(&child, item->child, menu->cfg);
        if (status != MENU_OK)
            return status;
        menu->history[menu->depth] = menu->current;
        ++menu->depth;
        menu->current = child;
        return MENU_OK;
    }
    if (item->kind == MENU_ACTION) {
        *out = MENU_ACTIVATED;
    } else if (item->kind == MENU_BINDING) {
        menu->capturing = true;
    } else {
        *out = menu_move(&menu->current, left ? MENU_LEFT : MENU_RIGHT);
    }
    return MENU_OK;
}

static menu_event_t menu_repeat(menu_t *menu, menu_frame_t frame)
{
    assert(menu != NULL);
    assert(frame.elapsed_s >= 0);
    menu_direction_t direction = frame.direction;
    if (direction == MENU_STILL || direction != menu->held || frame.direction_pressed) {
        menu->wait_release = false;
        menu->held = direction;
        menu->until_repeat_s = menu->cfg.delay_s;
        if (direction == MENU_STILL)
            return MENU_NONE;
        return menu_move(&menu->current, direction);
    }
    if (menu->wait_release)
        return MENU_NONE;
    menu_event_t event = MENU_NONE;
    menu->until_repeat_s -= frame.elapsed_s;
    for (size_t i = 0; i < MENU_REPEAT_LIMIT && menu->until_repeat_s <= 0; ++i) {
        menu_event_t moved = menu_move(&menu->current, direction);
        if (moved == MENU_CHANGED)
            event = moved;
        menu->until_repeat_s += menu->cfg.repeat_s;
    }
    if (menu->until_repeat_s <= 0)
        menu->until_repeat_s = menu->cfg.repeat_s;
    return event;
}

static menu_event_t menu_move(menu_level_t *level, menu_direction_t direction)
{
    assert(level != NULL);
    assert(level->page != NULL);
    if (direction == MENU_UP || direction == MENU_DOWN) {
        menu_shift_focus(level, direction == MENU_UP);
        return MENU_NONE;
    }
    const menu_page_t *page = level->page;
    menu_item_t *item = &page->items[level->focus];
    int32_t before = item->value;
    item->value = menu_next_value(item, direction == MENU_LEFT);
    return before != item->value ? MENU_CHANGED : MENU_NONE;
}

static void menu_shift_focus(menu_level_t *level, bool up)
{
    assert(level != NULL);
    const menu_page_t *page = level->page;
    assert(!page->items[level->focus].disabled);
    for (size_t i = 0; i < page->count; ++i) {
        size_t next = level->focus + 1;
        if (up) {
            level->focus = level->focus == 0 ? page->count - 1 : level->focus - 1;
        } else {
            level->focus = next == page->count ? 0 : next;
        }
        if (!page->items[level->focus].disabled)
            break;
    }
}

static int32_t menu_next_value(const menu_item_t *item, bool left)
{
    assert(item != NULL);
    assert(!item->disabled);
    if (item->kind == MENU_SLIDER) {
        int64_t step = item->step;
        int64_t next = (int64_t)item->value + (left ? -step : step);
        if (next < item->minimum)
            return item->minimum;
        return next > item->maximum ? item->maximum : (int32_t)next;
    }
    if (item->kind == MENU_TOGGLE)
        return 1 - item->value;
    if (item->kind != MENU_CHOICE)
        return item->value;
    if (left)
        return item->value == 0 ? item->maximum : item->value - 1;
    return item->value == item->maximum ? 0 : item->value + 1;
}

static menu_status_t menu_draw_row(const menu_t *menu, menu_layers_t *layers,
                                   menu_layout_t layout, size_t index)
{
    assert(menu != NULL);
    assert(layers != NULL);
    const menu_page_t *page = menu->current.page;
    const menu_item_t *item = &page->items[index];
    if (!menu_is_item(item, menu->cfg))
        return MENU_ERR_ARG;
    bool focused = index == menu->current.focus;
    menu_value_t value = {0};
    menu_status_t status = menu_resolve_value(menu, &value, item, focused);
    if (status != MENU_OK)
        return status;
    menu_column_t column = {
        .label = menu->cfg.strings[item->label],
        .value = value.text,
        .focused = focused
    };
    menu_layout_t row = {.bounds = menu_row(layout, page->count, index),
                         .pixel_size = layout.pixel_size};
    hud_batch_t *batch = focused ? &layers->focused : &layers->normal;
    if (item->disabled)
        batch = &layers->disabled;
    return menu_append_row(batch, row, column);
}

static menu_status_t menu_resolve_value(const menu_t *menu, menu_value_t *out,
                                        const menu_item_t *item, bool focused)
{
    assert(menu && item);
    assert(out != NULL);
    out->text = "";
    if (item->kind == MENU_SLIDER) {
        /* The C library returns int for the count or a negative encoding error. */
        int length = snprintf(out->decimal, sizeof(out->decimal), "%" PRId32, item->value);
        if (length < 0 || (size_t)length >= sizeof(out->decimal))
            return MENU_ERR_LIMIT;
        out->text = out->decimal;
    } else if (item->kind == MENU_TOGGLE || item->kind == MENU_CHOICE) {
        out->text = menu->cfg.strings[item->first_text + (size_t)item->value];
    } else if (item->kind == MENU_BINDING) {
        const input_key_t *key = menu->cfg.bindings[item->binding];
        assert(key != NULL);
        out->text = menu->capturing && focused ? menu->cfg.strings[menu->cfg.capture_text] :
                    hud_key_name(*key);
    }
    return out->text ? MENU_OK : MENU_ERR_ARG;
}

static menu_status_t menu_append_row(hud_batch_t *batch, menu_layout_t layout,
                                     menu_column_t column)
{
    assert(batch != NULL);
    assert(column.label && column.value);
    hud_rect_t row = layout.bounds;
    float pixel = layout.pixel_size;
    float advance = pixel * (float)HUD_ADVANCE;
    float height = pixel * (float)HUD_ROWS;
    size_t left = strlen(column.label);
    size_t right = strlen(column.value);
    float width = (float)(left + right + 1 + (right > 0)) * advance;
    if (height > row.height || width > row.width)
        return MENU_ERR_LIMIT;
    float y = row.y + (row.height - height) * MENU_HALF;
    if (column.focused) {
        hud_rect_t marker = {.x = row.x, .y = y, .width = pixel, .height = height};
        hud_status_t status = hud_append_rect(batch, marker);
        if (status != HUD_OK)
            return MENU_ERR_LIMIT;
    }
    hud_text_style_t text = {.x = row.x + advance, .y = y, .pixel_size = pixel};
    hud_status_t status = hud_append_text(batch, column.label, left, text);
    if (status != HUD_OK)
        return MENU_ERR_LIMIT;
    if (right == 0)
        return MENU_OK;
    text.x = row.x + row.width - (float)right * advance;
    status = hud_append_text(batch, column.value, right, text);
    return status == HUD_OK ? MENU_OK : MENU_ERR_LIMIT;
}
