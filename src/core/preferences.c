/* Validate, compare and merge preference documents in memory. */

#include <assert.h>
#include <string.h>

#include "preferences_document.h"

/* A borrowed validated line including its original ending, if any. */
typedef struct {
    const char *text;
    size_t size;
    bool owned;
} preferences_line_t;

/* Remember validated owned lines on load. With non-null output, check those lines
 * against the required session, appending only unknown fields within the budget. */
static preferences_status_t preferences_partition(preferences_t *prefs, preferences_text_t *out,
                                                  const preferences_text_t *doc,
                                                  settings_schema_t schema);
/* Keep an owned line in the required session or compare it during a save.
 * Unknown lines go to the optional output unless they would exceed the limit. */
static preferences_status_t preferences_merge(preferences_t *prefs, preferences_text_t *out,
                                              size_t *offset, preferences_line_t line);
/* Return the byte count through the next newline or the end of a nonempty span. */
static size_t preferences_line_size(const char *text, size_t size);
/* True if the required validated line's key belongs to this schema. */
static bool preferences_is_owned(settings_schema_t schema, const char *line, size_t size);

/* Clear the required session's write path after an error. */
static preferences_status_t preferences_fail(preferences_t *prefs, preferences_status_t error);

preferences_status_t preferences_load_from(preferences_t *prefs, settings_schema_t schema,
                                           preferences_store_t store)
{
    if (!preferences_can_save(prefs) || !store.read || !store.write)
        return PREFERENCES_ERR_ARG;
    preferences_text_t doc = {0};
    if (!store.read(store.context, &doc))
        return preferences_fail(prefs, PREFERENCES_ERR_STORAGE);
    preferences_status_t status = preferences_parse(prefs, schema, &doc);
    if (status != PREFERENCES_OK)
        return preferences_fail(prefs, status);
    prefs->persistent = doc.size != 0;
    return PREFERENCES_OK;
}

void preferences_disable(preferences_t *prefs)
{
    if (!prefs)
        return;
    prefs->path[0] = 0;
    prefs->persistent = false;
}

bool preferences_can_save(const preferences_t *prefs)
{
    return prefs && prefs->path[0];
}

preferences_status_t preferences_save_to(preferences_t *prefs, settings_schema_t schema,
                                         preferences_store_t store)
{
    if (!prefs || !store.read || !store.write)
        return PREFERENCES_ERR_ARG;
    if (!preferences_can_save(prefs))
        return PREFERENCES_ERR_DISABLED;
    preferences_text_t current = {0};
    if (!store.read(store.context, &current))
        return preferences_fail(prefs, PREFERENCES_ERR_STORAGE);
    preferences_text_t out = {0};
    preferences_status_t status = preferences_prepare(prefs, &out, schema, &current);
    if (status != PREFERENCES_OK)
        return preferences_fail(prefs, status);
    if (!store.write(store.context, &out))
        return preferences_fail(prefs, PREFERENCES_ERR_STORAGE);
    status = preferences_parse(prefs, schema, &out);
    if (status != PREFERENCES_OK)
        return preferences_fail(prefs, status);
    prefs->persistent = true;
    return PREFERENCES_OK;
}

static preferences_status_t preferences_fail(preferences_t *prefs, preferences_status_t error)
{
    assert(prefs);
    assert(error != PREFERENCES_OK);
    preferences_disable(prefs);
    return error;
}

preferences_status_t preferences_validate_defaults(settings_schema_t schema)
{
    preferences_text_t doc = {0};
    settings_status_t valid = settings_format(schema, doc.text, &doc.size, sizeof(doc.text));
    return valid == SETTINGS_OK ? PREFERENCES_OK : PREFERENCES_ERR_ARG;
}

preferences_status_t preferences_parse(preferences_t *prefs, settings_schema_t schema,
                                       const preferences_text_t *doc)
{
    assert(prefs && doc);
    if (doc->size > PREFERENCES_BYTES)
        return PREFERENCES_ERR_LIMIT;
    size_t line = 0;
    if (settings_parse(schema, &line, doc->text, doc->size) != SETTINGS_OK)
        return PREFERENCES_ERR_SETTINGS;
    return preferences_partition(prefs, NULL, doc, schema);
}

preferences_status_t preferences_prepare(preferences_t *prefs, preferences_text_t *out,
                                         settings_schema_t schema,
                                         const preferences_text_t *current)
{
    assert(prefs && out && current && out != current);
    if (current->size > PREFERENCES_BYTES)
        return PREFERENCES_ERR_LIMIT;
    settings_status_t valid = settings_format(schema, out->text, &out->size, sizeof(out->text));
    if (valid != SETTINGS_OK)
        return PREFERENCES_ERR_SETTINGS;
    /* Validate syntax without applying old values over the requested edits. */
    size_t line = 0;
    settings_schema_t empty = {0};
    if (settings_parse(empty, &line, current->text, current->size) != SETTINGS_OK)
        return PREFERENCES_ERR_SETTINGS;
    return preferences_partition(prefs, out, current, schema);
}

static preferences_status_t preferences_partition(preferences_t *prefs, preferences_text_t *out,
                                                  const preferences_text_t *doc,
                                                  settings_schema_t schema)
{
    assert(prefs && prefs->known_size <= PREFERENCES_BYTES);
    assert(doc && doc->size <= PREFERENCES_BYTES);
    size_t offset = 0;
    size_t cursor = doc->size ? preferences_line_size(doc->text, doc->size) : 0;
    while (cursor < doc->size) {
        const char *line = doc->text + cursor;
        size_t bytes = preferences_line_size(line, doc->size - cursor);
        cursor += bytes;
        preferences_line_t entry = {
            .text = line, .size = bytes, .owned = preferences_is_owned(schema, line, bytes)
        };
        preferences_status_t status = preferences_merge(prefs, out, &offset, entry);
        if (status != PREFERENCES_OK)
            return status;
    }
    if (out && offset != prefs->known_size)
        return PREFERENCES_ERR_CONFLICT;
    prefs->known_size = offset;
    return PREFERENCES_OK;
}

static preferences_status_t preferences_merge(preferences_t *prefs, preferences_text_t *out,
                                              size_t *offset, preferences_line_t line)
{
    assert(prefs && offset && line.text);
    assert(*offset + line.size <= PREFERENCES_BYTES);
    if (!line.owned) {
        if (!out)
            return PREFERENCES_OK;
        if (line.size > PREFERENCES_BYTES - out->size)
            return PREFERENCES_ERR_LIMIT;
        memcpy(out->text + out->size, line.text, line.size);
        out->size += line.size;
        return PREFERENCES_OK;
    }
    if (out && (line.size > prefs->known_size - *offset ||
                memcmp(prefs->known + *offset, line.text, line.size) != 0))
        return PREFERENCES_ERR_CONFLICT;
    if (!out)
        memcpy(prefs->known + *offset, line.text, line.size);
    *offset += line.size;
    return PREFERENCES_OK;
}

static size_t preferences_line_size(const char *text, size_t size)
{
    assert(text);
    assert(size > 0);
    const char *end = memchr(text, '\n', size);
    return end ? (size_t)(end - text) + 1 : size;
}

static bool preferences_is_owned(settings_schema_t schema, const char *line, size_t size)
{
    assert(line && size);
    const char *separator = memchr(line, '=', size);
    assert(separator);
    size_t length = (size_t)(separator - line);
    for (size_t i = 0; i < schema.count; ++i) {
        const settings_rule_t *rule = schema.fields[i].rule;
        if (strlen(rule->key) == length && memcmp(line, rule->key, length) == 0)
            return true;
    }
    return false;
}
