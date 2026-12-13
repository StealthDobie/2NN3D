#ifndef NN_ENTRY_H
#define NN_ENTRY_H

#include <stdint.h>

typedef enum {
    ENTRY_OK = 0,
    ENTRY_ERR_ARG = -1,
    ENTRY_ERR_NO_PAD = -2,
    ENTRY_ERR_UNSUPPORTED = -3,
    ENTRY_ERR_RUMBLE = -4
} entry_status_t;

/* Request rumble on the active pad from a game callback linked with nn3d_main.
 * Clamp finite strengths and scale to [0,1]. Zero scale or duration stops the motors.
 * Nonfinite values, disconnection, missing support and submission failure are distinct.
 * Web requires one visible pad. ENTRY_OK means submitted, the browser can still deny it. */
entry_status_t entry_rumble(float low, float high, uint32_t duration_ms, float scale);

#endif
