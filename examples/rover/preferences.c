/* Map the active course's camera and pause menu bindings to durable preferences. */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "rover.h"

enum {
    ROVER_FIELD_CAMERA = 0,
    ROVER_FIELD_BIND_CAMERA,
    ROVER_FIELD_BIND_RESET,
    ROVER_SETTINGS_FIELDS
};

typedef struct {
    char mode[sizeof(ROVER_CHASE)];
    char camera_key[INPUT_LETTER_BYTES];
    char reset_key[INPUT_LETTER_BYTES];
    input_key_t *bindings[ROVER_PAUSE_KEYS];
    settings_field_t fields[ROVER_SETTINGS_FIELDS];
} rover_settings_t;

/* Seed from the required course bindings with the current camera mode. */
static settings_schema_t rover_settings_schema(course_t *course, rover_settings_t *values,
                                                bool chase);

/* Restore the two saved rules as one group against the live course map. */
static bool rover_apply_bindings(rover_t *rover, const rover_settings_t *values);

/* Only the two playable camera modes can be round-tripped. */
static bool rover_is_camera_mode(const char *mode);

rover_status_t rover_load_settings(rover_t *rover, bool *chase)
{
    if (!rover || !chase)
        return ROVER_ERR_ARG;
    const preferences_cfg_t cfg = {
        .organization = "nn3d", .application = "rover", .filename = "settings.txt"
    };
    rover_settings_t values = {0};
    course_t *course = &rover->demo.course;
    settings_schema_t schema = rover_settings_schema(course, &values, *chase);
    preferences_status_t status = preferences_load(&rover->preferences, schema, cfg);
    if (status != PREFERENCES_OK)
        return ROVER_ERR_SETTINGS;
    if (!rover_apply_bindings(rover, &values)) {
        preferences_disable(&rover->preferences);
        return ROVER_ERR_SETTINGS;
    }
    *chase = strcmp(values.mode, ROVER_CHASE) == 0;
    return ROVER_OK;
}

void rover_update_settings(rover_t *rover, bool before, bool chase, bool rebound)
{
    assert(rover);
    if (!preferences_can_save(&rover->preferences) || (before == chase && !rebound))
        return;
    rover_settings_t values = {0};
    settings_schema_t schema = rover_settings_schema(&rover->demo.course, &values, chase);
    if (!rover_apply_bindings(rover, &values)) {
        preferences_disable(&rover->preferences);
        return;
    }
    preferences_status_t status = preferences_save(&rover->preferences, schema);
    if (status != PREFERENCES_OK)
        fputs("rover: settings changes apply to this session only\n", stderr);
}

static settings_schema_t rover_settings_schema(course_t *course, rover_settings_t *values,
                                                bool chase)
{
    static const settings_rule_t rules[ROVER_SETTINGS_FIELDS] = {
        [ROVER_FIELD_CAMERA] = {.key = "camera", .is_valid = rover_is_camera_mode},
        [ROVER_FIELD_BIND_CAMERA] = {.key = "bind.camera", .is_valid = input_is_letter},
        [ROVER_FIELD_BIND_RESET] = {.key = "bind.reset", .is_valid = input_is_letter}
    };
    assert(course && values);
    const char *name = chase ? ROVER_CHASE : ROVER_FREE;
    memcpy(values->mode, name, strlen(name) + 1);
    values->fields[ROVER_FIELD_CAMERA] = (settings_field_t){
        .rule = &rules[ROVER_FIELD_CAMERA], .value = values->mode, .capacity = sizeof(values->mode)
    };
    settings_schema_t schema = {.fields = values->fields, .count = 1};
    for (size_t i = 0; i < ROVER_PAUSE_KEYS; ++i) {
        values->bindings[i] = menu_find_binding(course->edges, course->edge_count,
                                                 &ROVER_PAUSE_RULES[i]);
        if (!values->bindings[i])
            return schema;
    }
    input_encode_letter(values->camera_key, *values->bindings[0]);
    input_encode_letter(values->reset_key, *values->bindings[1]);
    values->fields[ROVER_FIELD_BIND_CAMERA] = (settings_field_t){
        .rule = &rules[ROVER_FIELD_BIND_CAMERA],
        .value = values->camera_key,
        .capacity = sizeof(values->camera_key)
    };
    values->fields[ROVER_FIELD_BIND_RESET] = (settings_field_t){
        .rule = &rules[ROVER_FIELD_BIND_RESET],
        .value = values->reset_key,
        .capacity = sizeof(values->reset_key)
    };
    schema.count = ROVER_SETTINGS_FIELDS;
    return schema;
}

static bool rover_apply_bindings(rover_t *rover, const rover_settings_t *values)
{
    assert(rover && values);
    if (!values->bindings[0] || !values->bindings[1])
        return true; /* Courses without both bindings save just the camera mode. */
    const menu_binding_rule_t *rules[] = {&ROVER_PAUSE_RULES[0], &ROVER_PAUSE_RULES[1]};
    const input_key_t keys[] = {
        input_decode_letter(values->camera_key), input_decode_letter(values->reset_key)
    };
    menu_cfg_t cfg = {
        .bindings = values->bindings, .binding_count = ROVER_PAUSE_KEYS,
        .rules = rules, .map = &rover->input.map
    };
    return menu_apply_bindings(cfg, keys, ROVER_PAUSE_KEYS);
}

static bool rover_is_camera_mode(const char *mode)
{
    assert(mode);
    return strcmp(mode, ROVER_CHASE) == 0 || strcmp(mode, ROVER_FREE) == 0;
}
