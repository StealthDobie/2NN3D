#ifndef TEST_PREFERENCES_HOST_H
#define TEST_PREFERENCES_HOST_H

#include "nn3d/preferences.h"

/* Single in-memory slot. One extra byte models an oversized value from another client. */
typedef struct {
    char text[PREFERENCES_BYTES + 2];
    int reads;
    int writes;
    bool fail_read;
    bool fail_write;
} test_host_t;

extern test_host_t slot;

#endif
