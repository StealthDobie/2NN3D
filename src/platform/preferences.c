/* Resolve the user path and transfer bounded preference documents through the host. */

#include <assert.h>

#include "nn3d/host.h"
#include "../core/preferences_document.h"

/* Resolve the required session path from borrowed names. Report invalid names or host errors. */
static preferences_status_t preferences_resolve(preferences_t *prefs, preferences_cfg_t cfg);
/* Transfer the resolved path's bytes without interpreting the document. */
static bool preferences_read(void *context, preferences_text_t *doc);
/* Write an already validated and bounded document to the resolved path. */
static bool preferences_write(void *context, const preferences_text_t *doc);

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
    if (status != PREFERENCES_OK) {
        prefs->path[0] = 0;
        return status;
    }
    preferences_store_t store = {prefs->path, preferences_read, preferences_write};
    return preferences_load_from(prefs, schema, store);
}

preferences_status_t preferences_save(preferences_t *prefs, settings_schema_t schema)
{
    if (!prefs)
        return PREFERENCES_ERR_ARG;
    preferences_store_t store = {prefs->path, preferences_read, preferences_write};
    return preferences_save_to(prefs, schema, store);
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

static bool preferences_read(void *context, preferences_text_t *doc)
{
    return host_read_preferences(doc->text, &doc->size, PREFERENCES_BYTES, context) == HOST_OK;
}

static bool preferences_write(void *context, const preferences_text_t *doc)
{
    return host_write_preferences(context, doc->text, doc->size) == HOST_OK;
}
