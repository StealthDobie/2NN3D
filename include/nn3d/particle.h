#ifndef NN_PARTICLE_H
#define NN_PARTICLE_H

#include "nn3d/vec.h"

#ifndef NN3D_PARTICLE_CAPACITY
#define NN3D_PARTICLE_CAPACITY 16
#endif

enum { PARTICLE_CAPACITY = NN3D_PARTICLE_CAPACITY };

typedef struct {
    vec3_t position;
    vec3_t velocity;
    float remaining_s;
} particle_t;

/* The emitter owns the current state. Slots with zero lifetime are reusable. */
typedef struct {
    particle_t slots[PARTICLE_CAPACITY];
    vec3_t acceleration;
} particle_emitter_t;

typedef enum {
    PARTICLE_OK = 0,
    PARTICLE_ERR_ARG = -1,
    PARTICLE_ERR_FULL = -2
} particle_status_t;

/* Clears caller-owned storage. Fails with PARTICLE_ERR_ARG on NULL. */
particle_status_t particle_init(particle_emitter_t *emitter, vec3_t acceleration);

/* Starts a particle. Fails on a nonpositive lifetime or a full emitter. */
particle_status_t particle_emit(particle_emitter_t *emitter, particle_t particle);

/* Advances all live particles by a finite nonnegative duration. */
particle_status_t particle_step(particle_emitter_t *emitter, float dt_s);

#endif /* NN_PARTICLE_H */
