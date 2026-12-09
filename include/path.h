#ifndef NN_PATH_H
#define NN_PATH_H

#include <stddef.h>

#ifndef NN_ASSET_ROOT
#define NN_ASSET_ROOT "assets"
#endif

enum { PATH_BYTES = 512 };

typedef enum {
    PATH_OK = 0,
    PATH_ERR_ARG = -1,
    PATH_ERR_LIMIT = -2
} path_status_t;

/* Writes NN_ASSET_ROOT/tail into buf. Fails when the result does not fit. */
path_status_t path_join(char *buf, size_t buf_len, const char *tail);

#endif /* NN_PATH_H */
