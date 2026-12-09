/* id.c: owns the shared invalid-index sentinel. */

#include "nn3d/id.h"

const size_t NN_NONE = SIZE_MAX;
const nn_ref_t NN_REF_NONE = { .slot = SIZE_MAX };

bool nn_ref_is_none(nn_ref_t ref)
{
    return nn_is_none(ref.slot);
}

bool nn_is_none(size_t id)
{
    return id == NN_NONE;
}
