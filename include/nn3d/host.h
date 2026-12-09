#ifndef NN_HOST_H
#define NN_HOST_H

#include <stdint.h>

/* Directory the program was started from, ending in a separator, so a
 * game finds the files shipped beside it without a compiled-in path.
 * Borrowed and valid for the life of the process. "" when unknown. */
const char *host_base_path(void);

/* Monotonic nanoseconds since the platform started. */
uint64_t host_ticks_ns(void);

#endif /* NN_HOST_H */
