#ifndef NN_MESH_STREAM_H
#define NN_MESH_STREAM_H

#include "nn3d/scene.h"

typedef enum {
    MESH_STREAM_OK = 0,
    MESH_STREAM_ERR_ARG,
    MESH_STREAM_ERR_BUDGET,
    MESH_STREAM_ERR_LOAD
} mesh_stream_status_t;

typedef struct {
    size_t bytes; /* Positive incremental cost of this page in the caller's budget. */
    float error_m; /* Maximum displacement from the source in metres. */
} mesh_stream_level_t;

typedef struct {
    /* One to SCENE_MAX_LODS pages, finest first. Errors increase strictly from zero. */
    mesh_stream_level_t levels[SCENE_MAX_LODS];
    size_t count;
    /* Callbacks run synchronously. Do not reenter this stream. Store page handles
     * in user. Return false with nothing acquired if a load fails or is pending.
     * Each successful load is paired with exactly one release. */
    bool (*load)(void *user, size_t level);
    void (*release)(void *user, size_t level);
    void *user;
} mesh_stream_cfg_t;

typedef struct {
    size_t desired; /* Requested by the view before considering the byte limit. */
    size_t selected; /* Live page to bind for this frame. */
    size_t resident_bytes;
    size_t loads; /* Successful admissions since init, including the coarse page. */
    size_t releases;
    size_t failures; /* Unsuccessful load attempts since init. */
    bool fallback; /* The selected page has less detail than requested. */
} mesh_stream_stats_t;

/* Caller-owned presentation state for one asset. Read stats but do not copy or
 * modify a live stream. Keep user and the page resources alive through deinit. */
typedef struct {
    mesh_stream_cfg_t cfg;
    mesh_stream_stats_t stats;
    bool resident[SCENE_MAX_LODS];
    bool has_view;
} mesh_stream_t;

/* Initialize unused storage and pin the coarsest page. An invalid configuration,
 * insufficient initial budget or failed first load leaves zeroed storage. */
mesh_stream_status_t mesh_stream_init(mesh_stream_t *stream, mesh_stream_cfg_t cfg,
                                      size_t budget_bytes);

/* Update between draws. Pass a nonnegative projected scale (e.g. draw_radius_px
 * divided by the radius in metres). Positive infinity or zero error requests
 * finest detail. Otherwise the finite pixel tolerance uses draw_level's five
 * percent hysteresis. A budget below the pinned cost or invalid input returns
 * an error without changing the stream.
 *
 * At most one page loads per update. Eviction precedes admission. If that load
 * fails, update still succeeds, selects a resident coarser page and retries at
 * the next matching request. Rebind stats.selected before any scene access that
 * uses a borrowed page handle, since a previous selection may now be released. */
mesh_stream_status_t mesh_stream_update(mesh_stream_t *stream, float pixels_per_m,
                                        float max_error_px, size_t budget_bytes);

/* Release all pages after removing any scene references. Accept NULL or zeroed storage. */
void mesh_stream_deinit(mesh_stream_t *stream);

#endif /* NN_MESH_STREAM_H */
