/* particle.c: owns fixed-capacity ballistic emitters. */

#include <assert.h>
#include <math.h>
#include <stddef.h>

#include "nn3d/particle.h"

/* Ages a borrowed live slot under constant acceleration. */
static void particle_advance(particle_t *particle, vec3_t acceleration, float dt_s);

particle_status_t particle_init(particle_emitter_t *emitter, vec3_t acceleration)
{
    if (emitter == NULL)
        return PARTICLE_ERR_ARG;
    *emitter = (particle_emitter_t){ .acceleration = acceleration };
    return PARTICLE_OK;
}

particle_status_t particle_emit(particle_emitter_t *emitter, particle_t particle)
{
    if (emitter == NULL || !isfinite(particle.remaining_s) || particle.remaining_s <= 0)
        return PARTICLE_ERR_ARG;
    for (size_t idx = 0; idx < PARTICLE_CAPACITY; idx++) {
        if (emitter->slots[idx].remaining_s == 0) {
            emitter->slots[idx] = particle;
            return PARTICLE_OK;
        }
    }
    return PARTICLE_ERR_FULL;
}

particle_status_t particle_step(particle_emitter_t *emitter, float dt_s)
{
    if (emitter == NULL || !isfinite(dt_s) || dt_s < 0)
        return PARTICLE_ERR_ARG;
    for (size_t idx = 0; idx < PARTICLE_CAPACITY; idx++) {
        if (emitter->slots[idx].remaining_s > 0)
            particle_advance(&emitter->slots[idx], emitter->acceleration, dt_s);
    }
    return PARTICLE_OK;
}

static void particle_advance(particle_t *particle, vec3_t acceleration, float dt_s)
{
    assert(particle != NULL && particle->remaining_s > 0);
    particle->remaining_s = fmaxf(0, particle->remaining_s - dt_s);
    particle->velocity = vec_add(particle->velocity, vec_scale(acceleration, dt_s));
    particle->position = vec_add(particle->position, vec_scale(particle->velocity, dt_s));
}
