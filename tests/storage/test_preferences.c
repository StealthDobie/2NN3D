/* Verify durable preference handling against a controlled host. */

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

/* Verify failed writes keep the last durable data. */
static void test_write_failure(preferences_t *prefs, settings_schema_t schema);
/* Verify fresh reads prevent writes over concurrent changes. */
static void test_conflicts(preferences_t *prefs, settings_schema_t schema);
/* Reject invalid input or oversized documents without truncation. */
static void test_limits(preferences_t *prefs, settings_schema_t schema);

/* Exercise storage without constructing a window or touching the user's files. */
int main(void)
{
    preferences_t prefs = {0};
    static const settings_rule_t rule = {.key = "level"};
    char value[] = "low";
    settings_field_t field = {.rule = &rule, .value = value, .capacity = sizeof(value)};
    settings_schema_t schema = {.fields = &field, .count = 1};
    CHECK(preferences_load(&prefs, schema, cfg) == PREFERENCES_OK);
    CHECK(!prefs.persistent && slot.reads == 1 && slot.writes == 0);
    CHECK(strcmp(prefs.path, "/org/game/save") == 0);
    CHECK(preferences_save(&prefs, schema) == PREFERENCES_OK);
    CHECK(prefs.persistent && slot.reads == 2 && slot.writes == 1);
    strcpy(value, "max");
    CHECK(preferences_load(&prefs, schema, cfg) == PREFERENCES_OK);
    CHECK(prefs.persistent && strcmp(value, "low") == 0);

    /* Another client updated unknown fields after load, including a key prefix. */
    strcpy(slot.text, "version=1\nl=1\r\nlevel=low\nlevel.alt=a=b\nl=2");
    strcpy(value, "max");
    CHECK(preferences_save(&prefs, schema) == PREFERENCES_OK);
    CHECK(slot.reads == 4 && slot.writes == 2 && strcmp(value, "max") == 0);
    CHECK(strcmp(slot.text, "version=1\nlevel=max\nl=1\r\nlevel.alt=a=b\nl=2") == 0);
    CHECK(preferences_save(&prefs, schema) == PREFERENCES_OK);
    CHECK(slot.reads == 5 && slot.writes == 3);
    test_write_failure(&prefs, schema);
    test_conflicts(&prefs, schema);
    test_limits(&prefs, schema);
    return EXIT_SUCCESS;
}

static void test_write_failure(preferences_t *prefs, settings_schema_t schema)
{
    char *value = schema.fields[0].value;
    slot.fail_write = true;
    strcpy(value, "low");
    CHECK(preferences_save(prefs, schema) == PREFERENCES_ERR_STORAGE && !prefs->persistent);
    CHECK(slot.reads == 6 && slot.writes == 4);
    CHECK(strcmp(slot.text, "version=1\nlevel=max\nl=1\r\nlevel.alt=a=b\nl=2") == 0);
    slot.fail_write = false;
    CHECK(preferences_save(prefs, schema) == PREFERENCES_ERR_DISABLED && slot.writes == 4);
}

static void test_conflicts(preferences_t *prefs, settings_schema_t schema)
{
    const char *changes[] = {
        "version=2\nlevel=max\n", "version=1\nlevel=low\n",
        "version=1\nlevel=max\nbroken", "version=1\nlevel=newer\n", ""
    };
    for (size_t i = 0; i < sizeof(changes) / sizeof(changes[0]); ++i) {
        slot = (test_host_t){.text = "version=1\nlevel=max\n"};
        CHECK(preferences_load(prefs, schema, cfg) == PREFERENCES_OK);
        strcpy(slot.text, changes[i]);
        CHECK(preferences_save(prefs, schema) != PREFERENCES_OK && !prefs->persistent);
        CHECK(slot.reads == 2 && slot.writes == 0 && strcmp(slot.text, changes[i]) == 0);
    }
}

static void test_limits(preferences_t *prefs, settings_schema_t schema)
{
    char *value = schema.fields[0].value;
    slot = (test_host_t){.text = "version=2\nlevel=low\n"};
    CHECK(preferences_load(prefs, schema, cfg) != PREFERENCES_OK);
    CHECK(!prefs->persistent && strcmp(value, "max") == 0);
    CHECK(preferences_save(prefs, schema) != PREFERENCES_OK && slot.writes == 0);
    slot = (test_host_t){0};
    CHECK(preferences_load(prefs, schema, cfg) == PREFERENCES_OK);
    slot.fail_read = true;
    CHECK(preferences_save(prefs, schema) != PREFERENCES_OK);
    CHECK(!prefs->persistent && slot.writes == 0);

    slot = (test_host_t){.text = "version=1\nlevel=max\n"};
    CHECK(preferences_load(prefs, schema, cfg) == PREFERENCES_OK);
    strcpy(value, "a\nb");
    CHECK(preferences_save(prefs, schema) != PREFERENCES_OK);
    CHECK(!prefs->persistent && slot.writes == 0);
    CHECK(strcmp(slot.text, "version=1\nlevel=max\n") == 0);
    strcpy(value, "low");

    /* A valid file fills the budget with unknown fields. Refuse to truncate it. */
    slot = (test_host_t){.text = "version=1\n"};
    while (strlen(slot.text) + 3 <= PREFERENCES_BYTES)
        strcat(slot.text, "x=\n");
    CHECK(preferences_load(prefs, schema, cfg) == PREFERENCES_OK);
    CHECK(preferences_save(prefs, schema) != PREFERENCES_OK);
    CHECK(!prefs->persistent && slot.writes == 0);
    memset(slot.text, 'x', PREFERENCES_BYTES + 1);
    CHECK(preferences_load(prefs, schema, cfg) != PREFERENCES_OK);
    CHECK(!prefs->persistent && slot.writes == 0);
}
