#ifndef NN_REPLAY_INTERNAL_H
#define NN_REPLAY_INTERNAL_H

#include "nn3d/replay.h"

/* Checks the invariants shared by recording and file I/O. */
bool replay_is_ready(const replay_t *replay);

/* Checks every serialized field against the action layout. Requires 1..32 actions. */
bool replay_is_valid_step(const replay_step_t *step, uint32_t actions);

/* Returns the binary32 encoding without aliasing the float. */
uint32_t replay_float_bits(float value);

#endif /* NN_REPLAY_INTERNAL_H */
