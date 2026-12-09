#ifndef ROVER_SELFTEST_H
#define ROVER_SELFTEST_H

#include "rover.h"

typedef enum {
    SELFTEST_OK = 0,
    SELFTEST_ERR_ARG = -1,
    SELFTEST_ERR_RUN = -2,
    SELFTEST_ERR_MOTION = -3,
    SELFTEST_ERR_PICTURE = -4,
    SELFTEST_ERR_FILE = -5
} selftest_status_t;

/* Drives a started rover with scripted input and checks the result:
 * forward moves along -Z with the chase camera behind, strafe moves along
 * +X, driving forward pushes the crate, a drawn frame shows sky above
 * ground, and a few real presented frames run cleanly. frame_path, when
 * not NULL, receives the drawn frame as a PPM.
 * Prints each measurement on stderr.
 * Fails with SELFTEST_ERR_ARG on a NULL rover, SELFTEST_ERR_RUN when a
 * step or draw fails, SELFTEST_ERR_MOTION or SELFTEST_ERR_PICTURE when a
 * check fails, SELFTEST_ERR_FILE when the PPM cannot be written. */
selftest_status_t selftest_run(rover_t *rover, const char *frame_path);

#endif /* ROVER_SELFTEST_H */
