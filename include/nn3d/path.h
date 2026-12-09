#ifndef NN_PATH_H
#define NN_PATH_H

#include <stddef.h>

enum { PATH_BYTES = 512 };

typedef enum {
    PATH_OK = 0,
    PATH_ERR_ARG = -1,
    PATH_ERR_LIMIT = -2
} path_status_t;

/* Writes root joined with tail into buf. root may end with a separator.
 * An empty root yields tail alone. All pointers are borrowed.
 * Fails with PATH_ERR_ARG on a NULL pointer or an empty buffer.
 * Fails with PATH_ERR_LIMIT when the result does not fit. */
path_status_t path_join(char *buf, size_t buf_len, const char *root, const char *tail);

#endif /* NN_PATH_H */
