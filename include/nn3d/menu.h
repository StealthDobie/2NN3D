#ifndef NN_MENU_H
#define NN_MENU_H

#include "nn3d/hud.h"
#include "nn3d/id.h"

enum { MENU_MAX_DEPTH = 8 };

typedef enum {
    MENU_OK = 0,
    MENU_ERR_ARG,
    MENU_ERR_LIMIT
} menu_status_t;

typedef enum {
    MENU_ACTION,
    MENU_TOGGLE,
    MENU_SLIDER,
    MENU_CHOICE,
    MENU_SUBMENU,
    MENU_BINDING
} menu_kind_t;

typedef enum {
    MENU_STILL,
    MENU_UP,
    MENU_DOWN,
    MENU_LEFT,
    MENU_RIGHT
} menu_direction_t;

/* ACTIVATED and CHANGED refer to the current focused item. CLOSE is Back at the root. */
typedef enum {
    MENU_NONE,
    MENU_ACTIVATED,
    MENU_CHANGED,
    MENU_CLOSE
} menu_event_t;

typedef struct menu_page menu_page_t;

/* Labels index the strings table. Toggles use value 0 or 1. Choices use 0 through maximum.
 * Their displayed values index strings[first_text + value]. Sliders use inclusive integer
 * limits and a positive step. Submenus borrow child. Binding items index bindings. */
typedef struct {
    menu_kind_t kind;
    size_t label;
    bool disabled;
    int32_t value;
    int32_t minimum;
    int32_t maximum;
    int32_t step;
    size_t first_text;
    const menu_page_t *child;
    size_t binding;
} menu_item_t;

/* Prefer five or fewer choices per level. Group settings into short pages.
 * Each page needs an enabled item. Storage and strings remain caller-owned. */
struct menu_page {
    menu_item_t *items;
    size_t count;
};

/* A row edits the first edge for action whose code is in the borrowed keys array. */
typedef struct {
    size_t action;
    size_t label;
    const input_key_t *keys;
    size_t key_count;
} menu_binding_rule_t;

/* Start at count zero. Each writable array has capacity slots. Items may point
 * into a larger page. Bindings and rules start at index zero in the menu config. */
typedef struct {
    menu_item_t *items;
    input_key_t **bindings;
    const menu_binding_rule_t **rules;
    size_t capacity;
    size_t count;
} menu_binding_rows_t;

/* Point bindings at mutable key fields of the arrays borrowed by the live input map.
 * Include each named key once. Unknown codes fail setup and are ignored during capture.
 * Capture swaps with the holder of a conflicting key. For restricted rows, supply
 * one rule per binding and the map borrowing the same edges. Axis keys and edges
 * outside the editable fields stay reserved. Both rows must allow a swap.
 * Keep the strings and page structure live until the menu is closed. */
typedef struct {
    const char *const *strings;
    size_t string_count;
    size_t capture_text;
    input_key_t *const *bindings;
    size_t binding_count;
    float delay_s;
    float repeat_s;
    const menu_binding_rule_t *const *rules;
    const input_map_t *map;
} menu_cfg_t;

typedef struct {
    const menu_page_t *page;
    size_t focus;
} menu_level_t;

/* Depth counts saved levels. Only the current binding may be capturing. */
typedef struct {
    menu_cfg_t cfg;
    menu_level_t current;
    menu_level_t history[MENU_MAX_DEPTH - 1];
    size_t depth;
    bool capturing;
    bool wait_release;
    menu_direction_t held;
    double until_repeat_s;
} menu_t;

/* Feed a held direction every frame and one-frame edges for accept, back, click and key.
 * Mouse coordinates and bounds use the same logical units as the HUD. Set elapsed_s
 * to the time since the preceding frame, including on frames with no fresh presses. */
typedef struct {
    menu_direction_t direction;
    bool accept;
    bool back;
    float elapsed_s;
    /* Set on every fresh direction press, independently of the capture key. */
    bool direction_pressed;
    input_key_t key;
    bool moved;
    bool clicked;
    float x;
    float y;
} menu_frame_t;

typedef struct {
    hud_rect_t bounds;
    float pixel_size;
} menu_layout_t;

/* Submit each nonempty batch with its own colour. The focused row also carries a solid bar. */
typedef struct {
    hud_batch_t normal;
    hud_batch_t focused;
    hud_batch_t disabled;
} menu_layers_t;

/* Borrow the first matching edge key, or return NULL for invalid input or no match. */
input_key_t *menu_find_binding(input_edge_bind_t *edges, size_t edge_count,
                               const menu_binding_rule_t *rule);

/* Append one row, borrowing the rule and mutable edge field until the menu closes.
 * A missing action or already displayed key adds nothing and returns MENU_OK.
 * An invalid argument or insufficient space leaves the rows unchanged. */
menu_status_t menu_add_binding(menu_binding_rows_t *rows, input_edge_bind_t *edges,
                               size_t edge_count, const menu_binding_rule_t *rule);

/* Check one proposed code without changing the map. Only bindings, binding_count,
 * rules and map are needed. Another editable slot may hold this code during a swap. */
bool menu_can_bind(menu_cfg_t cfg, size_t binding, input_key_t key);

/* Restore exactly binding_count codes in slot order. Supply rules and map for reserved
 * inputs. Invalid codes, duplicates and missing or aliased slots leave all fields intact. */
bool menu_apply_bindings(menu_cfg_t cfg, const input_key_t *keys, size_t count);

/* Immediately after menu_step, report only the focused slot changed by capture, or NN_NONE.
 * A swap also updates the slot that held the captured code. Its rule must allow the focused
 * slot's old code, which it receives. Save both slots when persisting a swap. */
size_t menu_changed_binding(const menu_t *menu, menu_event_t event);

/* Write the first enabled row of borrowed root to menu. NULL, malformed tables or
 * nonpositive repeat intervals fail with MENU_ERR_ARG. No resources to release. */
menu_status_t menu_init(menu_t *menu, menu_cfg_t cfg, const menu_page_t *root);

/* Arrows or the D-pad move focus. Enter or South accepts. Escape or East goes back.
 * Cursor coordinates initially use input units. Scale x and y by
 * window_hud_units_per_point when using window_display_scale for the HUD. Pass a custom
 * frame to remap navigation or supply scripted input. A NULL input gives an empty
 * frame. This snapshot leaves elapsed_s at zero for the host to set. */
menu_frame_t menu_read_input(const input_t *in);

/* Advance elapsed time once per frame. A caller can send a separate Back event with
 * zero elapsed time for a Back row. Capture ignores the initiating press. Back cancels.
 * A direction held across capture, activation or Back must change or release before moving.
 * Clicking the left or right half of a slider steps it accordingly. A caller can update
 * item values or disabled flags between frames. Keep all other fields intact. Pass a live
 * menu plus a writable event. Invalid frames or pages return MENU_ERR_ARG. Entering too
 * many submenus returns MENU_ERR_LIMIT. Step before drawing after changing an item. */
menu_status_t menu_step(menu_t *menu, menu_event_t *out, menu_frame_t frame,
                        menu_layout_t layout);

/* Appends all rows using the same rectangles as hit testing. On error no counts change.
 * Borrow the live menu with one enabled focus. Supply distinct writable storage per used
 * layer. MENU_ERR_ARG covers invalid state or arguments. MENU_ERR_LIMIT covers insufficient
 * geometry storage or text too large for the bounds. */
menu_status_t menu_draw(const menu_t *menu, menu_layers_t *layers, menu_layout_t layout);

#endif /* NN_MENU_H */
