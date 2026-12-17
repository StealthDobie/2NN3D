/* Exercise page lifetime and peak residency through the public callbacks. */

#include <math.h>
#include <stdint.h>
#include <stdio.h>

#include "nn3d/draw_queue.h"
#include "nn3d/mesh_stream.h"

typedef struct {
    size_t costs[SCENE_MAX_LODS];
    bool live[SCENE_MAX_LODS];
    bool reject[SCENE_MAX_LODS];
    size_t attempts;
    size_t releases;
    size_t bytes;
    size_t limit;
    bool invalid;
} store_t;

/* Refuse unready pages. Detect duplicate admissions and transient budget overruns. */
static bool acquire(void *user, size_t level);

/* Flag attempted double releases. */
static void drop(void *user, size_t level);

/* Prepare a three-level object with projected thresholds of 100 and 25 pixels per metre. */
static mesh_stream_cfg_t fixture(store_t *store);

/* Check caller-visible state and independent resource accounting after every step. */
static bool frame(mesh_stream_t *stream, float scale, float tolerance, size_t budget,
                  size_t desired, size_t selected);

/* Move toward and away from the object, including jitter near the transition. */
static bool movement(void);

/* Change the budget and simulate missing data with a pinned fallback. */
static bool pressure(void);

/* Reject invalid inputs without leaks and test whole-address-space costs. */
static bool boundaries(void);

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "mesh stream line %d: %s\n", __LINE__, #expr); return false; \
} } while (0)

int main(void)
{
    return movement() && pressure() && boundaries() ? 0 : 1;
}

static bool acquire(void *user, size_t level)
{
    store_t *store = user;
    ++store->attempts;
    if (level >= SCENE_MAX_LODS || store->live[level] || store->bytes > store->limit ||
        store->costs[level] > store->limit - store->bytes) {
        store->invalid = true;
        return false;
    }
    if (store->reject[level])
        return false;
    store->bytes += store->costs[level];
    store->live[level] = true;
    return true;
}

static void drop(void *user, size_t level)
{
    store_t *store = user;
    if (level >= SCENE_MAX_LODS || !store->live[level]) {
        store->invalid = true;
        return;
    }
    ++store->releases;
    store->live[level] = false;
    store->bytes -= store->costs[level];
}

static mesh_stream_cfg_t fixture(store_t *store)
{
    mesh_stream_cfg_t cfg = {
        .levels = {{80, 0}, {40, 0.01f}, {10, 0.04f}},
        .count = 3, .user = store, .load = acquire, .release = drop
    };
    *store = (store_t){.limit = 130};
    for (size_t i = 0; i < cfg.count; ++i)
        store->costs[i] = cfg.levels[i].bytes;
    return cfg;
}

static bool frame(mesh_stream_t *stream, float scale, float tolerance, size_t budget,
                  size_t desired, size_t selected)
{
    store_t *store = stream->cfg.user;
    store->limit = budget;
    size_t attempts = store->attempts;
    CHECK(mesh_stream_update(stream, scale, tolerance, budget) == MESH_STREAM_OK);
    mesh_stream_stats_t stats = stream->stats;
    CHECK(!store->invalid && store->attempts <= attempts + 1);
    CHECK(stats.desired == desired && stats.selected == selected);
    CHECK(stats.fallback == (desired != selected));
    CHECK(store->live[selected] && store->live[stream->cfg.count - 1]);
    CHECK(stats.resident_bytes == store->bytes && store->bytes <= budget);
    CHECK(stats.loads + stats.failures == store->attempts && stats.releases == store->releases);
    return true;
}

static bool movement(void)
{
    mesh_stream_t stream;
    store_t store;
    mesh_stream_cfg_t cfg = fixture(&store);
    CHECK(mesh_stream_init(&stream, cfg, 130) == MESH_STREAM_OK);
    CHECK(store.live[2] && store.attempts == 1 && stream.stats.selected == 2);
    /* A fresh request just inside the middle band is not biased by the pinned page. */
    CHECK(frame(&stream, 26, 1, 130, 1, 1));
    CHECK(frame(&stream, 24, 1, 130, 1, 1));
    CHECK(frame(&stream, 104, 1, 130, 1, 1));
    CHECK(frame(&stream, 106, 1, 130, 0, 0));
    CHECK(frame(&stream, 96, 1, 130, 0, 0));
    CHECK(frame(&stream, 94, 1, 130, 1, 1));
    CHECK(frame(&stream, 23, 1, 130, 2, 2));
    float scale = draw_radius_px((vec3_t){0, 0, -1}, 1, 800);
    CHECK(frame(&stream, scale, 1, 130, 0, 0));
    CHECK(frame(&stream, 100, 5, 130, 2, 2));
    CHECK(frame(&stream, 0, 0, 130, 0, 0));
    CHECK(store.attempts == 3 && store.releases == 0);
    mesh_stream_deinit(&stream);
    mesh_stream_deinit(&stream);
    CHECK(!store.invalid && store.bytes == 0 && store.releases == 3);
    return true;
}

static bool pressure(void)
{
    mesh_stream_t stream;
    store_t store;
    mesh_stream_cfg_t cfg = fixture(&store);
    CHECK(mesh_stream_init(&stream, cfg, 10) == MESH_STREAM_OK);
    CHECK(frame(&stream, 120, 1, 10, 0, 2));
    CHECK(frame(&stream, 120, 1, 50, 0, 1));
    store.reject[0] = true;
    CHECK(frame(&stream, 120, 1, 130, 0, 1));
    CHECK(stream.stats.failures == 1);
    /* The old medium page cannot coexist with the upload at the lower limit. */
    CHECK(frame(&stream, 120, 1, 90, 0, 2));
    CHECK(stream.stats.failures == 2 && store.bytes == 10 && store.releases == 1);
    store.reject[0] = false;
    CHECK(frame(&stream, 120, 1, 90, 0, 0));
    CHECK(frame(&stream, 120, 1, 90, 0, 0));
    CHECK(store.attempts == 5);
    CHECK(frame(&stream, 120, 1, 50, 0, 1));
    CHECK(frame(&stream, 120, 1, 49, 0, 2));
    CHECK(store.bytes == 10 && store.releases == 3);
    mesh_stream_deinit(&stream);
    CHECK(!store.invalid && store.bytes == 0 && store.releases == 4);
    return true;
}

static bool boundaries(void)
{
    mesh_stream_t stream;
    store_t store;
    mesh_stream_cfg_t cfg = fixture(&store);
    CHECK(mesh_stream_init(&stream, cfg, 9) == MESH_STREAM_ERR_BUDGET);
    cfg.levels[2].error_m = cfg.levels[1].error_m;
    CHECK(mesh_stream_init(&stream, cfg, 130) == MESH_STREAM_ERR_ARG);
    cfg.levels[2].error_m = NAN;
    CHECK(mesh_stream_init(&stream, cfg, 130) == MESH_STREAM_ERR_ARG);
    cfg.count = SCENE_MAX_LODS + 1;
    CHECK(mesh_stream_init(&stream, cfg, 130) == MESH_STREAM_ERR_ARG);
    CHECK(store.attempts == 0);
    cfg.count = 1;
    store.reject[0] = true;
    CHECK(mesh_stream_init(&stream, cfg, 130) == MESH_STREAM_ERR_LOAD);
    mesh_stream_deinit(&stream);
    CHECK(!store.invalid && store.releases == 0);
    store.reject[0] = false;
    CHECK(mesh_stream_init(&stream, cfg, 80) == MESH_STREAM_OK);
    CHECK(mesh_stream_update(&stream, 1, 1, 79) == MESH_STREAM_ERR_BUDGET);
    CHECK(mesh_stream_update(&stream, 1, INFINITY, 80) == MESH_STREAM_ERR_ARG);
    CHECK(mesh_stream_update(&stream, NAN, 1, 80) == MESH_STREAM_ERR_ARG);
    CHECK(mesh_stream_update(&stream, -1, 1, 80) == MESH_STREAM_ERR_ARG);
    CHECK(!stream.has_view && store.bytes == 80);
    mesh_stream_deinit(&stream);
    CHECK(!store.invalid && store.bytes == 0);
    cfg = fixture(&store);
    cfg.levels[0].bytes = store.costs[0] = SIZE_MAX;
    CHECK(mesh_stream_init(&stream, cfg, SIZE_MAX) == MESH_STREAM_OK);
    CHECK(frame(&stream, 120, 1, SIZE_MAX, 0, 1));
    mesh_stream_deinit(&stream);
    CHECK(!store.invalid && store.bytes == 0);
    return true;
}
