/* Resolve the user path and transfer bounded preference documents through the host. */

#include <assert.h>

#include "nn3d/host.h"
#include "../core/preferences_document.h"

/* Clear the required session's write path after an error. */
static preferences_status_t preferences_fail(preferences_t *prefs, preferences_status_t error);
/* Resolve the required session path from borrowed names. Report invalid names or host errors. */
static preferences_status_t preferences_resolve(preferences_t *prefs, preferences_cfg_t cfg);
/* Read a bounded document into required storage. Report host errors. */
static preferences_status_t preferences_read(const preferences_t *prefs, preferences_text_t *doc);

preferences_status_t preferences_load(preferences_t *prefs, settings_schema_t schema,
                                      preferences_cfg_t cfg)
{
    if (!prefs)
        return PREFERENCES_ERR_ARG;
    *prefs = (preferences_t){0};
    preferences_status_t status = preferences_validate_defaults(schema);
    if (status != PREFERENCES_OK)
        return status;
    status = preferences_resolve(prefs, cfg);
    if (status != PREFERENCES_OK)
        return preferences_fail(prefs, status);
    preferences_text_t doc = {0};
    status = preferences_read(prefs, &doc);
    if (status != PREFERENCES_OK)
        return preferences_fail(prefs, status);
    status = preferences_parse(prefs, schema, &doc);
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
    preferences_text_t current = {0};
    preferences_status_t status = preferences_read(prefs, &current);
    if (status != PREFERENCES_OK)
        return preferences_fail(prefs, status);
    preferences_text_t out = {0};
    status = preferences_prepare(prefs, &out, schema, &current);
    if (status != PREFERENCES_OK)
        return preferences_fail(prefs, status);
    host_status_t written = host_write_preferences(prefs->path, out.text, out.size);
    if (written != HOST_OK)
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

static preferences_status_t preferences_read(const preferences_t *prefs, preferences_text_t *doc)
{
    assert(prefs && prefs->path[0]);
    assert(doc);
    host_status_t read = host_read_preferences(doc->text, &doc->size, PREFERENCES_BYTES,
                                               prefs->path);
    return read == HOST_OK ? PREFERENCES_OK : PREFERENCES_ERR_STORAGE;
}
