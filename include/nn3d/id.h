#ifndef NN_ID_H
#define NN_ID_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A generation identifies one allocation across graph resets and separate worlds.
 * Keep a reference across edits. Resolve it immediately before using its index. */
typedef struct {
    size_t slot;
    uint64_t generation;
} nn_ref_t;

/* Sentinel for an optional node, body, or other index. One definition in id.c. */
extern const size_t NN_NONE;

/* True when id is the shared sentinel. */
bool nn_is_none(size_t id);

#endif /* NN_ID_H */
