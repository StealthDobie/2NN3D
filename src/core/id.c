/* id.c: owns the shared invalid-index sentinel. */

#include <stddef.h>

#include "nn3d/id.h"

const size_t NN_NONE = (size_t)-1;

bool nn_is_none(size_t id)
{
    return id == NN_NONE;
}
