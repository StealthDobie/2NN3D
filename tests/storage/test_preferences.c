/* Exercise the preference document policy without linking a platform or host. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/core/preferences_document.h"

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "Line %d failed: %s\n", __LINE__, #condition); \
    exit(EXIT_FAILURE); \
} } while (0)

/* Borrow a short literal and produce its exact byte span in caller-owned storage. */
static preferences_text_t document(const char *text);
/* Reject damaged or conflicting documents without replacing the caller's edits. */
static void test_conflicts(preferences_t *prefs, settings_schema_t schema);
/* Reject invalid input or oversized documents without truncation. */
static void test_limits(preferences_t *prefs, settings_schema_t schema);

typedef struct {
    preferences_text_t doc;
    size_t reads;
    size_t writes;
    size_t reads_at_write;
    bool fail;
} memory_store_t;

/* Count each read of the current document. */
static bool memory_read(void *context, preferences_text_t *doc);
/* Remember the read count at each attempted write, including failures. */
static bool memory_write(void *context, const preferences_text_t *doc);
/* Exercise the same session policy used by the platform adapter. */
static void test_session(settings_schema_t schema);

int main(void)
{
    preferences_t prefs = {0};
    static const settings_rule_t rule = {.key = "level"};
    char value[] = "low";
    settings_field_t field = {.rule = &rule, .value = value, .capacity = sizeof(value)};
    settings_schema_t schema = {.fields = &field, .count = 1};
    preferences_text_t current = {0};
    preferences_text_t out = {0};
    CHECK(preferences_validate_defaults(schema) == PREFERENCES_OK);
    CHECK(preferences_parse(&prefs, schema, &current) == PREFERENCES_OK);
    CHECK(preferences_prepare(&prefs, &out, schema, &current) == PREFERENCES_OK);
    strcpy(value, "max");
    CHECK(preferences_parse(&prefs, schema, &out) == PREFERENCES_OK);
    CHECK(strcmp(value, "low") == 0);

    /* Another client updated unknown fields after load, including a key prefix. */
    current = document("version=1\nl=1\r\nlevel=low\nlevel.alt=a=b\nl=2");
    strcpy(value, "max");
    CHECK(preferences_prepare(&prefs, &out, schema, &current) == PREFERENCES_OK);
    CHECK(strcmp(value, "max") == 0);
    const char expected[] = "version=1\nlevel=max\nl=1\r\nlevel.alt=a=b\nl=2";
    CHECK(out.size == sizeof(expected) - 1 && memcmp(out.text, expected, out.size) == 0);
    CHECK(preferences_parse(&prefs, schema, &out) == PREFERENCES_OK);
    CHECK(preferences_prepare(&prefs, &current, schema, &out) == PREFERENCES_OK);
    CHECK(current.size == out.size && memcmp(current.text, out.text, out.size) == 0);
    test_conflicts(&prefs, schema);
    test_limits(&prefs, schema);
    test_session(schema);
    return EXIT_SUCCESS;
}

static preferences_text_t document(const char *text)
{
    preferences_text_t doc = {.size = strlen(text)};
    CHECK(doc.size <= PREFERENCES_BYTES);
    memcpy(doc.text, text, doc.size);
    return doc;
}

static void test_conflicts(preferences_t *prefs, settings_schema_t schema)
{
    const struct {
        const char *text;
        preferences_status_t expected;
    } changes[] = {
        {"version=2\nlevel=max\n", PREFERENCES_ERR_SETTINGS},
        {"version=1\nlevel=max\nbroken", PREFERENCES_ERR_SETTINGS},
        {"version=1\nlevel=low\n", PREFERENCES_ERR_CONFLICT},
        {"version=1\nlevel=newer\n", PREFERENCES_ERR_CONFLICT},
        {"version=1\nlevel=max\r\n", PREFERENCES_ERR_CONFLICT},
        {"", PREFERENCES_ERR_CONFLICT}
    };
    preferences_text_t initial = document("version=1\nlevel=max\n");
    CHECK(preferences_parse(prefs, schema, &initial) == PREFERENCES_OK);
    for (size_t i = 0; i < sizeof(changes) / sizeof(changes[0]); ++i) {
        preferences_text_t current = document(changes[i].text);
        preferences_text_t out = {0};
        CHECK(preferences_prepare(prefs, &out, schema, &current) == changes[i].expected);
        CHECK(strcmp(schema.fields[0].value, "max") == 0);
    }
}

static void test_limits(preferences_t *prefs, settings_schema_t schema)
{
    char *value = schema.fields[0].value;
    preferences_text_t current = document("version=2\nlevel=low\n");
    preferences_text_t out = {0};
    CHECK(preferences_parse(prefs, schema, &current) == PREFERENCES_ERR_SETTINGS);
    CHECK(strcmp(value, "max") == 0);
    current = document("version=1\nlevel=max\n");
    CHECK(preferences_parse(prefs, schema, &current) == PREFERENCES_OK);
    strcpy(value, "a\nb");
    CHECK(preferences_validate_defaults(schema) == PREFERENCES_ERR_ARG);
    CHECK(preferences_prepare(prefs, &out, schema, &current) == PREFERENCES_ERR_SETTINGS);

    /* An extra byte in the formatted field pushes the last unowned line over budget. */
    current = document("version=1\nlevel=lo\n");
    while (current.size + 3 <= PREFERENCES_BYTES) {
        memcpy(current.text + current.size, "x=\n", 3);
        current.size += 3;
    }
    CHECK(current.size == 4096);
    CHECK(preferences_parse(prefs, schema, &current) == PREFERENCES_OK);
    CHECK(preferences_prepare(prefs, &out, schema, &current) == PREFERENCES_OK);
    CHECK(out.size == 4096 && memcmp(out.text, current.text, out.size) == 0);
    strcpy(value, "low");
    CHECK(preferences_prepare(prefs, &out, schema, &current) == PREFERENCES_ERR_LIMIT);
    current.size = 4097;
    CHECK(preferences_parse(prefs, schema, &current) == PREFERENCES_ERR_LIMIT);
    CHECK(preferences_prepare(prefs, &out, schema, &current) == PREFERENCES_ERR_LIMIT);
}

static bool memory_read(void *context, preferences_text_t *doc)
{
    memory_store_t *memory = context;
    memory->reads++;
    *doc = memory->doc;
    return true;
}

static bool memory_write(void *context, const preferences_text_t *doc)
{
    memory_store_t *memory = context;
    memory->writes++;
    memory->reads_at_write = memory->reads;
    if (memory->fail)
        return false;
    memory->doc = *doc;
    return true;
}

static void test_session(settings_schema_t schema)
{
    preferences_t prefs = {.path = "memory"};
    memory_store_t memory = {0};
    preferences_store_t store = {&memory, memory_read, memory_write};
    CHECK(preferences_load_from(&prefs, schema, store) == PREFERENCES_OK);
    CHECK(!prefs.persistent && preferences_can_save(&prefs) && memory.reads == 1);
    memory.doc = document("version=1\nextra=kept\n");
    CHECK(preferences_save_to(&prefs, schema, store) == PREFERENCES_OK);
    CHECK(prefs.persistent && memory.writes == 1 && memory.reads_at_write == 2);
    CHECK(strstr(memory.doc.text, "extra=kept\n"));
    prefs = (preferences_t){.path = "memory"};
    CHECK(preferences_load_from(&prefs, schema, store) == PREFERENCES_OK);
    CHECK(prefs.persistent && memory.reads == 3);
    preferences_t rejected = prefs;
    preferences_disable(&rejected);
    CHECK(!rejected.persistent && !preferences_can_save(&rejected));
    CHECK(preferences_save_to(&rejected, schema, store) == PREFERENCES_ERR_DISABLED);
    memory.fail = true;
    CHECK(preferences_save_to(&prefs, schema, store) == PREFERENCES_ERR_STORAGE);
    CHECK(!prefs.persistent && memory.writes == 2 && memory.reads_at_write == 4);
    CHECK(preferences_save_to(&prefs, schema, store) == PREFERENCES_ERR_DISABLED);
    CHECK(memory.reads == 4 && memory.writes == 2);

    memory.fail = false;
    prefs = (preferences_t){.path = "memory"};
    CHECK(preferences_load_from(&prefs, schema, store) == PREFERENCES_OK);
    memory.doc = document("version=1\nlevel=max\n");
    CHECK(preferences_save_to(&prefs, schema, store) == PREFERENCES_ERR_CONFLICT);
    CHECK(memory.writes == 2 && !preferences_can_save(&prefs));
    prefs = (preferences_t){.path = "memory"};
    CHECK(preferences_load_from(&prefs, schema, store) == PREFERENCES_OK);
    memory.doc.size = PREFERENCES_BYTES + 1;
    CHECK(preferences_save_to(&prefs, schema, store) == PREFERENCES_ERR_LIMIT);
    CHECK(memory.writes == 2 && !preferences_can_save(&prefs));
}
