#ifndef ROVER_TURF_H
#define ROVER_TURF_H

#include "course.h"
#include "nn3d/render.h"

typedef struct turf turf_t;

typedef enum {
    TURF_OK = 0,
    TURF_ERR_ARG,
    TURF_ERR_ALLOC,
    TURF_ERR_SCATTER,
    TURF_ERR_UPLOAD
} turf_status_t;

/* Build the preview once from a loaded course and terrain in the current GL context.
 * On failure *out stays NULL. Does not retain either input. */
turf_status_t turf_create(turf_t **out, const course_t *course, const terrain_t *terrain);

/* Supply a borrowed batch and wind for this pass. Both pointers are required. */
void turf_apply(const turf_t *turf, render_pass_t *pass, float elapsed_s);

/* Release the preview in its original context. Safe on NULL. */
void turf_destroy(turf_t *turf);

#endif /* ROVER_TURF_H */
