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

/* The absent node or body reference. It never names an allocated slot. */
extern const nn_ref_t NN_REF_NONE;

/* True when ref has no slot. Resolving a nonempty reference still checks its generation. */
bool nn_ref_is_none(nn_ref_t ref);

/* True when id is the shared sentinel. */
bool nn_is_none(size_t id);

#endif /* NN_ID_H */
