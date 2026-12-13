#ifndef ROVER_LOD_H
#define ROVER_LOD_H

#include "rover.h"

typedef struct lod lod_t;

typedef enum {
    LOD_OK = 0,
    LOD_DONE,
    LOD_ERR_ARG,
    LOD_ERR_ALLOC,
    LOD_ERR_SCENE,
    LOD_ERR_FRAME
} lod_status_t;

/* Starts a fixed camera tour in a fresh, non-interactive rover. The rover must outlive
 * the tour. Set hold to NN_NONE for a timed run or a zero-based sample to stop there.
 * On failure *out is NULL. Requires the course to contain a stationary crate. */
lod_status_t lod_create(lod_t **out, rover_t *rover, size_t hold);

/* Runs one ordinary game callback. A resize invalidates the comparison. Returns
 * LOD_DONE on quit or after printing a complete timing sample. NULL is invalid. */
lod_status_t lod_frame(lod_t *run);

/* Releases a tour. Safe on NULL. */
void lod_destroy(lod_t *run);

#endif /* ROVER_LOD_H */
