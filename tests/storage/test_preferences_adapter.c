/* Exercise path resolution and host error translation with a bounded in-memory slot. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "preferences_host.h"

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "Line %d failed: %s\n", __LINE__, #condition); \
    exit(EXIT_FAILURE); \
} } while (0)

static const preferences_cfg_t cfg = {
    .organization = "org", .application = "game", .filename = "save"
};

/* Verify save attempts re-read the slot, respect conflicts and fail closed on I/O errors. */
static void test_storage(void);
/* One extra byte in an edited field must stop the write before the host sees it. */
static void test_write_limit(settings_schema_t schema);
int main(void)
{
    test_storage();
    return EXIT_SUCCESS;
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
    slot.fail_read = false;
    slot.fail_write = true;
    CHECK(preferences_load(&prefs, schema, cfg) == PREFERENCES_OK && prefs.persistent);
    strcpy(value, "low");
    CHECK(preferences_save(&prefs, schema) == PREFERENCES_ERR_STORAGE);
    CHECK(!prefs.persistent && !preferences_can_save(&prefs) && slot.writes == 2);
    CHECK(strcmp(slot.text, "version=1\nlevel=max\n") == 0);
    slot.fail_write = false;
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
