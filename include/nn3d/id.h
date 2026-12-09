#ifndef NN_ID_H
#define NN_ID_H

#include <stdbool.h>
#include <stddef.h>

/* Sentinel for an optional node, body, or other index. One definition in id.c. */
extern const size_t NN_NONE;

/* True when id is the shared sentinel. */
bool nn_is_none(size_t id);

#endif /* NN_ID_H */
