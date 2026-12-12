/* turf.c: optional ground cover for the Rover course. */

#include <assert.h>
#include <math.h>
#include <stdlib.h>

#include "nn3d/grass.h"
#include "turf.h"

enum {
    TURF_SIDE = 160,
    TURF_CELL_SIDE = 16,
    TURF_CELLS = TURF_SIDE / TURF_CELL_SIDE
};

static const float TURF_SPAWN_M = 2;
static const float TURF_HALF = 0.5f;
static const float TURF_CUTOFF = 0.45f;
static const float TURF_DISTANCE_M = 24;
static const float TURF_WIND_M = 0.3f;
static const scatter_kind_t TURF_KIND = {
    .seed = 2026, .cell_side = TURF_CELL_SIDE, .density_m2 = 6.25f, .min_gap_m = 0.2f,
    .min_height_m = 0, .max_height_m = 6, .min_up = 0.9f, .max_up = 1,
    .min_scale = 0.15f, .max_scale = 0.4f, .tint = {.x = 0.55f, .y = 0.84f, .z = 0.35f}
};

struct turf {
    grass_t tuft;
    render_batch_t batch;
    instance_t items[TURF_SIDE * TURF_SIDE];
    instance_cell_t cells[TURF_CELLS * TURF_CELLS];
};

/* Reserve space around the player and authored props. The budget fits the 64 m course. */
static bool turf_fill(turf_t *turf, const course_t *course, const terrain_t *terrain);

turf_status_t turf_create(turf_t **out, const course_t *course, const terrain_t *terrain)
{
    if (out == NULL)
        return TURF_ERR_ARG;
    *out = NULL;
    if (course == NULL || terrain == NULL || course->prop_count > COURSE_MAX_PROPS)
        return TURF_ERR_ARG;
    turf_t *turf = calloc(1, sizeof(*turf));
    if (turf == NULL)
        return TURF_ERR_ALLOC;
    bool filled = turf_fill(turf, course, terrain);
    if (!filled) {
        free(turf);
        return TURF_ERR_SCATTER;
    }
    render_status_t uploaded = grass_init(&turf->tuft);
    if (uploaded != RENDER_OK) {
        free(turf);
        return TURF_ERR_UPLOAD;
    }
    turf->batch.mesh = turf->tuft.mesh;
    turf->batch.texture = turf->tuft.texture;
    *out = turf;
    return TURF_OK;
}

void turf_apply(const turf_t *turf, render_pass_t *pass, float elapsed_s)
{
    assert(turf && pass);
    pass->env.wind_dir = vec_make(1, 0, 1);
    pass->env.wind_strength_m = TURF_WIND_M;
    pass->env.wind_time_s = elapsed_s;
    pass->batches = &turf->batch;
    pass->batch_count = 1;
}

void turf_destroy(turf_t *turf)
{
    if (turf == NULL)
        return;
    grass_deinit(&turf->tuft);
    free(turf);
}

static bool turf_fill(turf_t *turf, const course_t *course, const terrain_t *terrain)
{
    assert(turf && course && terrain);
    scatter_exclusion_t avoid[COURSE_MAX_PROPS + 1];
    avoid[0] = (scatter_exclusion_t){
        .point = {.x = course->player_x, .z = course->player_z}, .radius_m = TURF_SPAWN_M
    };
    for (size_t i = 0; i < course->prop_count; ++i) {
        const course_prop_t *p = &course->props[i];
        float radius = TURF_HALF * hypotf(p->size_m.x, p->size_m.z);
        avoid[i + 1] = (scatter_exclusion_t){
            .point = {.x = p->x_m, .z = p->z_m}, .radius_m = radius
        };
    }
    scatter_kind_t kind = TURF_KIND;
    kind.exclusions = avoid;
    kind.exclusion_count = course->prop_count + 1;
    scatter_buffer_t buf = {
        .instances = turf->items, .capacity = TURF_SIDE * TURF_SIDE,
        .cells = turf->cells, .cell_capacity = TURF_CELLS * TURF_CELLS
    };
    scatter_status_t status = scatter_generate(&buf, terrain, kind);
    if (status != SCATTER_OK)
        return false;
    turf->batch = (render_batch_t){
        .instances = buf.instances, .count = buf.count,
        .cells = buf.cells, .cell_count = buf.cell_count,
        .material = {
            .tint = {.x = 1, .y = 1, .z = 1}, .blend = SCENE_CUTOUT, .cutoff = TURF_CUTOFF
        },
        .grass = true, .max_distance_m = TURF_DISTANCE_M
    };
    return true;
}
