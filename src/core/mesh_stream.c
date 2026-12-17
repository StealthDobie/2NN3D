/* mesh_stream.c: bounded per-asset detail residency between draws. */

#include <math.h>

#include "nn3d/draw_queue.h"
#include "nn3d/mesh_stream.h"

/* Validate the complete table before invoking either user callback. */
static bool mesh_stream_valid(const mesh_stream_cfg_t *cfg);

/* Convert geometric error to a threshold in pixels per metre for each transition. */
static size_t mesh_stream_demand(const mesh_stream_t *stream, float scale, float tolerance);

/* Release the finest surplus pages first, retaining the requested and pinned levels. */
static void mesh_stream_trim(mesh_stream_t *stream, size_t keep, size_t limit);

/* Caller owns a live page at this level. */
static void mesh_stream_release(mesh_stream_t *stream, size_t level);

mesh_stream_status_t mesh_stream_init(mesh_stream_t *stream, mesh_stream_cfg_t cfg,
                                      size_t budget_bytes)
{
    if (!stream)
        return MESH_STREAM_ERR_ARG;
    *stream = (mesh_stream_t){0};
    if (!mesh_stream_valid(&cfg))
        return MESH_STREAM_ERR_ARG;
    size_t coarse = cfg.count - 1;
    size_t cost = cfg.levels[coarse].bytes;
    if (cost > budget_bytes)
        return MESH_STREAM_ERR_BUDGET;
    if (!cfg.load(cfg.user, coarse))
        return MESH_STREAM_ERR_LOAD;

    stream->cfg = cfg;
    stream->resident[coarse] = true;
    stream->stats = (mesh_stream_stats_t){
        .desired = coarse, .selected = coarse, .resident_bytes = cost, .loads = 1
    };
    return MESH_STREAM_OK;
}

mesh_stream_status_t mesh_stream_update(mesh_stream_t *stream, float pixels_per_m,
                                        float max_error_px, size_t budget_bytes)
{
    if (!stream || !stream->cfg.count || !(pixels_per_m >= 0) ||
        !isfinite(max_error_px) || max_error_px < 0)
        return MESH_STREAM_ERR_ARG;

    const mesh_stream_cfg_t *cfg = &stream->cfg;
    size_t coarse = cfg->count - 1;
    size_t pinned = cfg->levels[coarse].bytes;
    if (budget_bytes < pinned)
        return MESH_STREAM_ERR_BUDGET;

    /* Track demand independently of residency so a failed load or budget change
     * cannot move the hysteresis band. Subtract before comparing to avoid overflow. */
    mesh_stream_stats_t *stats = &stream->stats;
    stats->desired = mesh_stream_demand(stream, pixels_per_m, max_error_px);
    stream->has_view = true;
    size_t level = stats->desired;
    while (level < coarse && cfg->levels[level].bytes > budget_bytes - pinned)
        ++level;

    size_t cost = stream->resident[level] ? 0 : cfg->levels[level].bytes;
    mesh_stream_trim(stream, level, budget_bytes - cost);
    if (cost) {
        if (cfg->load(cfg->user, level)) {
            stream->resident[level] = true;
            stats->resident_bytes += cost;
            ++stats->loads;
        } else {
            ++stats->failures;
            while (!stream->resident[level])
                ++level;
        }
    }
    stats->selected = level;
    stats->fallback = level != stats->desired;
    return MESH_STREAM_OK;
}

void mesh_stream_deinit(mesh_stream_t *stream)
{
    if (!stream)
        return;
    for (size_t i = 0; i < stream->cfg.count; ++i) {
        if (stream->resident[i])
            mesh_stream_release(stream, i);
    }
    *stream = (mesh_stream_t){0};
}

static bool mesh_stream_valid(const mesh_stream_cfg_t *cfg)
{
    if (!cfg->count || cfg->count > SCENE_MAX_LODS || !cfg->load || !cfg->release ||
        cfg->levels[0].error_m != 0)
        return false;
    for (size_t i = 0; i < cfg->count; ++i) {
        float error = cfg->levels[i].error_m;
        if (!cfg->levels[i].bytes || !isfinite(error) ||
            (i && error <= cfg->levels[i - 1].error_m))
            return false;
    }
    return true;
}

static size_t mesh_stream_demand(const mesh_stream_t *stream, float scale, float tolerance)
{
    if (tolerance == 0 || isinf(scale))
        return 0;
    if (scale == 0)
        return stream->cfg.count - 1;
    scene_detail_t policy = {.count = stream->cfg.count - 1};
    for (size_t i = 0; i < policy.count; ++i)
        policy.levels[i].below_px = tolerance / stream->cfg.levels[i + 1].error_m;
    size_t previous = stream->has_view ? stream->stats.desired : SCENE_MAX_LODS;
    return draw_level(&policy, previous, scale);
}

static void mesh_stream_trim(mesh_stream_t *stream, size_t keep, size_t limit)
{
    for (size_t i = 0; i + 1 < stream->cfg.count && stream->stats.resident_bytes > limit; ++i) {
        if (i != keep && stream->resident[i])
            mesh_stream_release(stream, i);
    }
}

static void mesh_stream_release(mesh_stream_t *stream, size_t level)
{
    stream->cfg.release(stream->cfg.user, level);
    stream->resident[level] = false;
    stream->stats.resident_bytes -= stream->cfg.levels[level].bytes;
    ++stream->stats.releases;
}
