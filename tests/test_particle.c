/* test_particle.c: finite lifetimes, pool capacity and invalid emitter input. */

#include <math.h>

#include "nn3d/particle.h"
#include "test.h"

void test_particle_run(void)
{
    particle_emitter_t emitter = {0};
    particle_t seed = { .velocity = {1, 0, 0}, .remaining_s = 1 };
    test_check(particle_init(&emitter, vec_up()) == PARTICLE_OK, "init emitter");
    test_check(particle_init(NULL, vec_up()) == PARTICLE_ERR_ARG, "reject NULL emitter");
    test_check(particle_emit(&emitter, (particle_t){0}) == PARTICLE_ERR_ARG, "reject expired seed");
    test_check(particle_step(&emitter, -1) == PARTICLE_ERR_ARG, "reject negative duration");
    test_check(particle_step(&emitter, NAN) == PARTICLE_ERR_ARG, "reject non-finite duration");
    for (size_t idx = 0; idx < PARTICLE_CAPACITY; idx++)
        test_check(particle_emit(&emitter, seed) == PARTICLE_OK, "fill emitter");
    test_check(particle_emit(&emitter, seed) == PARTICLE_ERR_FULL, "emitter full");
    test_check(particle_step(&emitter, 0.5f) == PARTICLE_OK, "advance emitter");
    test_check(test_near_vec(emitter.slots[0].position, vec_make(0.5f, 0.25f, 0)), "ballistic");
    test_check(particle_step(&emitter, 0.5f) == PARTICLE_OK, "expire");
    test_check(particle_emit(&emitter, seed) == PARTICLE_OK, "reuse expired slot");
}
