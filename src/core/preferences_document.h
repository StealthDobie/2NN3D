#ifndef NN_PREFERENCES_DOCUMENT_H
#define NN_PREFERENCES_DOCUMENT_H

#include "nn3d/preferences.h"

/* A formatted document includes space for the terminator outside the byte budget. */
typedef struct {
    char text[PREFERENCES_BYTES + 1];
    size_t size;
} preferences_text_t;

/* Borrow the context for one call. Read reports the full size, even when over budget. */
typedef struct {
    void *context;
    bool (*read)(void *context, preferences_text_t *doc);
    bool (*write)(void *context, const preferences_text_t *doc);
} preferences_store_t;

/* Load validated defaults from a store after the platform resolves the session path. */
preferences_status_t preferences_load_from(preferences_t *prefs, settings_schema_t schema,
                                           preferences_store_t store);

/* Recheck the stored document before committing changes. Failure disables writes. */
preferences_status_t preferences_save_to(preferences_t *prefs, settings_schema_t schema,
                                         preferences_store_t store);

/* Validate the supplied defaults before the host tries to resolve or read a file. */
preferences_status_t preferences_validate_defaults(settings_schema_t schema);

/* Apply a bounded document and remember its owned lines in the required session.
 * Failure leaves all caller values intact. The document is borrowed for this call. */
preferences_status_t preferences_parse(preferences_t *prefs, settings_schema_t schema,
                                       const preferences_text_t *doc);

/* Format edits and preserve fresh unknown lines without applying old values.
 * The two documents and session must be distinct. Only use the output on success. */
preferences_status_t preferences_prepare(preferences_t *prefs, preferences_text_t *out,
                                         settings_schema_t schema,
                                         const preferences_text_t *current);

#endif /* NN_PREFERENCES_DOCUMENT_H */
