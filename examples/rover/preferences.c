/* Map the active course's camera and pause menu bindings to durable preferences. */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "rover.h"

enum { ROVER_KEY_TEXT_BYTES = sizeof("A") };

enum {
    ROVER_FIELD_CAMERA = 0,
    ROVER_FIELD_BIND_CAMERA,
    ROVER_FIELD_BIND_RESET,
    ROVER_SETTINGS_FIELDS
};

typedef struct {
    char mode[sizeof(ROVER_CHASE)];
    char camera_key[ROVER_KEY_TEXT_BYTES];
    char reset_key[ROVER_KEY_TEXT_BYTES];
    settings_field_t fields[ROVER_SETTINGS_FIELDS];
} rover_settings_t;

/* Seed from the required course bindings with the current camera mode. */
static settings_schema_t rover_settings_schema(course_t *course, rover_settings_t *values,
                                                bool chase);

/* Decode a saved letter key. Return INPUT_KEY_NONE for invalid text. */
static input_key_t rover_decode_key(const char *text);

/* Encode a letter key and its terminator into the required buffer. */
static void rover_encode_key(char text[ROVER_KEY_TEXT_BYTES], input_key_t key);

/* A saved binding is one uppercase ASCII letter. */
static bool rover_is_letter(const char *key);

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
    if (schema.count == ROVER_SETTINGS_FIELDS) {
        input_key_t camera = rover_decode_key(values.camera_key);
        input_key_t reset = rover_decode_key(values.reset_key);
        if (!rover_pause_keys_available(course, camera, reset)) {
            rover->preferences = (preferences_t){0};
            return ROVER_ERR_SETTINGS;
        }
        /* Input borrows these two fields. Restore both before the first poll. */
        *rover_pause_binding(course, DEMO_ACTION_TOGGLE) = camera;
        *rover_pause_binding(course, DEMO_ACTION_RESET) = reset;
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
    if (schema.count == ROVER_SETTINGS_FIELDS &&
        !rover_pause_keys_available(&rover->demo.course, rover_decode_key(values.camera_key),
                                    rover_decode_key(values.reset_key))) {
        rover->preferences = (preferences_t){0};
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
        [ROVER_FIELD_BIND_CAMERA] = {.key = "bind.camera", .is_valid = rover_is_letter},
        [ROVER_FIELD_BIND_RESET] = {.key = "bind.reset", .is_valid = rover_is_letter}
    };
    assert(course && values);
    const char *name = chase ? ROVER_CHASE : ROVER_FREE;
    memcpy(values->mode, name, strlen(name) + 1);
    values->fields[ROVER_FIELD_CAMERA] = (settings_field_t){
        .rule = &rules[ROVER_FIELD_CAMERA], .value = values->mode, .capacity = sizeof(values->mode)
    };
    settings_schema_t schema = {.fields = values->fields, .count = 1};
    const input_key_t *camera = rover_pause_binding(course, DEMO_ACTION_TOGGLE);
    const input_key_t *reset = rover_pause_binding(course, DEMO_ACTION_RESET);
    if (!camera || !reset)
        return schema;
    rover_encode_key(values->camera_key, *camera);
    rover_encode_key(values->reset_key, *reset);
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

static input_key_t rover_decode_key(const char *text)
{
    assert(text);
    if (text[0] < 'A' || text[0] > 'Z' || text[1])
        return INPUT_KEY_NONE;
    return (input_key_t)(INPUT_KEY_A + text[0] - 'A');
}

static void rover_encode_key(char text[ROVER_KEY_TEXT_BYTES], input_key_t key)
{
    assert(text);
    assert(key >= INPUT_KEY_A && key <= INPUT_KEY_Z);
    text[0] = (char)('A' + key - INPUT_KEY_A);
    text[1] = 0;
}

static bool rover_is_letter(const char *key)
{
    return rover_decode_key(key) != INPUT_KEY_NONE;
}

static bool rover_is_camera_mode(const char *mode)
{
    assert(mode);
    return strcmp(mode, ROVER_CHASE) == 0 || strcmp(mode, ROVER_FREE) == 0;
}
