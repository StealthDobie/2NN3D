#ifndef NN_HOST_INTERNAL_H
#define NN_HOST_INTERNAL_H

#include "nn3d/host.h"

/* Separate the final rename so the storage test can fail that exact step. */
typedef bool (*host_replace_fn)(const char *temporary, const char *path);
host_status_t host_write_staged(const char *path, const void *data, size_t size,
                                host_replace_fn replace);

#endif /* NN_HOST_INTERNAL_H */
