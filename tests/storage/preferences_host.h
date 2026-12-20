#ifndef TEST_PREFERENCES_HOST_H
#define TEST_PREFERENCES_HOST_H

#include "nn3d/preferences.h"

/* A slot large enough for a write one byte beyond the document budget and its terminator. */
typedef struct {
    char text[PREFERENCES_BYTES + 2];
    int reads;
    int writes;
    bool fail_read;
    bool fail_write;
} test_host_t;

extern test_host_t slot;

#endif
