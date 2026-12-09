/* id.c: owns index identity across graphs and slot reuse. */

#include <stdatomic.h>
#include <stddef.h>

#include "generation.h"
#include "nn3d/id.h"

/* Initializing a graph must work even on uninitialized caller storage. Keeping this
 * counter outside graphs also prevents equal indices in independent graphs from aliasing. */
static _Atomic uint64_t nn_last_generation;

const size_t NN_NONE = (size_t)-1;

bool nn_is_none(size_t id)
{
    return id == NN_NONE;
}

uint64_t nn_issue_generation(void)
{
    uint64_t last = atomic_load_explicit(&nn_last_generation, memory_order_relaxed);
    /* Each failed strong exchange observes a strictly greater value, bounded by UINT64_MAX. */
    while (last < UINT64_MAX) {
        uint64_t next = last + 1;
        bool issued = atomic_compare_exchange_strong_explicit(&nn_last_generation, &last, next,
                                                               memory_order_relaxed,
                                                               memory_order_relaxed);
        if (issued)
            return next;
    }
    return 0;
}
