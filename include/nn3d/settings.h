#ifndef NN_SETTINGS_H
#define NN_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>

/* Maximum encoded line length, excluding the line ending. */
enum { SETTINGS_LINE_MAX = 255 };

typedef enum {
    SETTINGS_OK = 0,
    SETTINGS_ERR_ARG = -1,
    SETTINGS_ERR_LIMIT = -2,
    SETTINGS_ERR_LINE = -3,
    SETTINGS_ERR_VERSION = -4,
    SETTINGS_ERR_VALUE = -5
} settings_status_t;

/* Keys are unique ASCII letters, digits, '.', '-' and '_'. "version" is reserved.
 * Supply independent writable value buffers. Capacity includes the terminating zero.
 * An optional pure validator checks a borrowed, terminated value on read and write. */
typedef struct {
    const char *key;
    char *value;
    size_t capacity;
    bool (*accept)(const char *value);
} settings_field_t;

/* Borrows the field table and its buffers for each call. A zero count permits NULL
 * fields. Parsing writes the value buffers, never the field descriptions. */
typedef struct {
    const settings_field_t *fields;
    size_t count;
} settings_schema_t;

/* Read exactly size bytes of version=1 UTF-8 text without a terminating zero. Accept LF
 * or CRLF, ignore unknown keys and keep the last valid occurrence of repeated keys.
 * Start with defaults. Missing keys and an empty file leave them alone. Any error
 * leaves ALL values unchanged and sets line to the first bad line, starting at 1
 * (0 for argument errors). text may be NULL for size zero. Do not overlap inputs. */
settings_status_t settings_parse(settings_schema_t schema, const char *text, size_t size,
                                 size_t *line);

/* Write version=1 and one key=value line per field, each followed by LF. UTF-8 values
 * preserve spaces and '=' but cannot contain ASCII control bytes. Output is terminated.
 * On success, written excludes the terminator. On failure no output bytes change.
 * Output storage must be separate from the keys and values. */
settings_status_t settings_format(settings_schema_t schema, char *out, size_t capacity,
                                  size_t *written);

#endif /* NN_SETTINGS_H */
