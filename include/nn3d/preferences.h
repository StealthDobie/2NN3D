#ifndef NN_PREFERENCES_H
#define NN_PREFERENCES_H

#include "nn3d/path.h"
#include "nn3d/settings.h"

enum { PREFERENCES_BYTES = 4096 };

typedef enum {
    PREFERENCES_OK = 0,
    PREFERENCES_ERR_ARG,
    PREFERENCES_ERR_STORAGE,
    PREFERENCES_ERR_SETTINGS,
    PREFERENCES_ERR_CONFLICT,
    PREFERENCES_ERR_LIMIT,
    PREFERENCES_ERR_DISABLED
} preferences_status_t;

/* Trusted nonempty names borrowed only during load. */
typedef struct {
    const char *organization;
    const char *application;
    const char *filename;
} preferences_cfg_t;

/* Caller-owned session. Read persistent for a nonempty load or successful save.
 * An empty path disables writes. known holds the last accepted owned lines verbatim. */
typedef struct {
    bool persistent;
    char path[PATH_BYTES];
    char known[PREFERENCES_BYTES];
    size_t known_size;
} preferences_t;

/* Start with valid defaults in the borrowed schema. Missing storage allows saving.
 * Failure leaves the values intact and disables writes in the required session. */
preferences_status_t preferences_load(preferences_t *prefs, settings_schema_t schema,
                                      preferences_cfg_t cfg);

/* Reject an incompatible group of values. Disable writes until the next load.
 * A NULL session is ignored. */
void preferences_disable(preferences_t *prefs);

/* True for a loaded session that can still attempt writes. NULL returns false. */
bool preferences_can_save(const preferences_t *prefs);

/* Supply updated values with the same rules. Re-read before each write to preserve
 * unknown fields. Fail closed on a newer format, changed known lines or I/O error.
 * The required session owns no schema buffers. Concurrent writes are not locked. */
preferences_status_t preferences_save(preferences_t *prefs, settings_schema_t schema);

#endif /* NN_PREFERENCES_H */
