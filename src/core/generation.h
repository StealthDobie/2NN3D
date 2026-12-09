#ifndef NN_GENERATION_H
#define NN_GENERATION_H

#include <stdint.h>

/* Issues a process-wide nonzero generation. Zero means the sequence is exhausted. */
uint64_t nn_issue_generation(void);

#endif /* NN_GENERATION_H */
