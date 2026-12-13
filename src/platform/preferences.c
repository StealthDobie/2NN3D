/* Preserve unowned settings while protecting edits to a game's own fields. */

#include <assert.h>
#include <string.h>

#include "nn3d/host.h"
#include "nn3d/preferences.h"

/* A formatted document includes space for the terminator outside the byte budget. */
typedef struct {
    char text[PREFERENCES_BYTES + 1];
    size_t size;
} preferences_text_t;

/* A borrowed validated line including its original ending, if any. */
typedef struct {
    const char *text;
    size_t size;
    bool owned;
} preferences_line_t;

/* Clear the required session's write path after an error. */
static preferences_status_t preferences_fail(preferences_t *prefs, preferences_status_t error);
/* Resolve the required session path from borrowed names. Report invalid names or host errors. */
static preferences_status_t preferences_resolve(preferences_t *prefs, preferences_cfg_t cfg);
/* Read a bounded document into required storage. Report host errors or invalid text. */
static preferences_status_t preferences_read(const preferences_t *prefs, preferences_text_t *doc,
                                             settings_schema_t schema);
/* Validate new fields before merging fresh unknown lines into the required output. */
static preferences_status_t preferences_prepare(preferences_t *prefs, preferences_text_t *out,
                                                settings_schema_t schema);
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

preferences_status_t preferences_load(preferences_t *prefs, settings_schema_t schema,
                                      preferences_cfg_t cfg)
{
    if (!prefs)
        return PREFERENCES_ERR_ARG;
    *prefs = (preferences_t){0};
    preferences_text_t doc = {0};
    settings_status_t valid = settings_format(schema, doc.text, &doc.size, sizeof(doc.text));
    if (valid != SETTINGS_OK)
        return PREFERENCES_ERR_ARG;
    preferences_status_t status = preferences_resolve(prefs, cfg);
    if (status != PREFERENCES_OK)
        return preferences_fail(prefs, status);
    status = preferences_read(prefs, &doc, schema);
    if (status != PREFERENCES_OK)
        return preferences_fail(prefs, status);
    status = preferences_partition(prefs, NULL, &doc, schema);
    if (status != PREFERENCES_OK)
        return preferences_fail(prefs, status);
    prefs->persistent = doc.size != 0;
    return PREFERENCES_OK;
}

bool preferences_can_save(const preferences_t *prefs)
{
    return prefs && prefs->path[0];
}

preferences_status_t preferences_save(preferences_t *prefs, settings_schema_t schema)
{
    if (!prefs)
        return PREFERENCES_ERR_ARG;
    if (!preferences_can_save(prefs))
        return PREFERENCES_ERR_DISABLED;
    preferences_text_t out = {0};
    preferences_status_t status = preferences_prepare(prefs, &out, schema);
    if (status != PREFERENCES_OK)
        return preferences_fail(prefs, status);
    host_status_t written = host_write_preferences(prefs->path, out.text, out.size);
    if (written != HOST_OK)
        return preferences_fail(prefs, PREFERENCES_ERR_STORAGE);
    status = preferences_partition(prefs, NULL, &out, schema);
    if (status != PREFERENCES_OK)
        return preferences_fail(prefs, status);
    prefs->persistent = true;
    return PREFERENCES_OK;
}

static preferences_status_t preferences_fail(preferences_t *prefs, preferences_status_t error)
{
    assert(prefs);
    assert(error != PREFERENCES_OK);
    prefs->path[0] = 0;
    prefs->persistent = false;
    return error;
}

static preferences_status_t preferences_resolve(preferences_t *prefs, preferences_cfg_t cfg)
{
    assert(prefs);
    assert(!prefs->path[0]);
    if (!cfg.filename || !*cfg.filename || !cfg.organization || !*cfg.organization ||
        !cfg.application || !*cfg.application)
        return PREFERENCES_ERR_ARG;
    char directory[PATH_BYTES] = {0};
    host_status_t status = host_user_path(directory, sizeof(directory), cfg.organization,
                                          cfg.application);
    if (status != HOST_OK)
        return PREFERENCES_ERR_STORAGE;
    path_status_t joined = path_join(prefs->path, sizeof(prefs->path), directory, cfg.filename);
    return joined == PATH_OK ? PREFERENCES_OK : PREFERENCES_ERR_LIMIT;
}

static preferences_status_t preferences_read(const preferences_t *prefs, preferences_text_t *doc,
                                             settings_schema_t schema)
{
    assert(prefs && prefs->path[0]);
    assert(doc);
    host_status_t read = host_read_preferences(doc->text, &doc->size, PREFERENCES_BYTES,
                                               prefs->path);
    if (read != HOST_OK)
        return PREFERENCES_ERR_STORAGE;
    size_t line = 0;
    settings_status_t parsed = settings_parse(schema, &line, doc->text, doc->size);
    return parsed == SETTINGS_OK ? PREFERENCES_OK : PREFERENCES_ERR_SETTINGS;
}

static preferences_status_t preferences_prepare(preferences_t *prefs, preferences_text_t *out,
                                                settings_schema_t schema)
{
    assert(prefs && prefs->path[0]);
    assert(out && !out->size);
    settings_status_t valid = settings_format(schema, out->text, &out->size, sizeof(out->text));
    if (valid != SETTINGS_OK)
        return PREFERENCES_ERR_SETTINGS;
    /* Validate syntax without applying old values over the requested edits. */
    preferences_text_t current = {0};
    preferences_status_t status = preferences_read(prefs, &current, (settings_schema_t){0});
    if (status != PREFERENCES_OK)
        return status;
    return preferences_partition(prefs, out, &current, schema);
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
