#ifndef SPACESHIP_COURSE_H
#define SPACESHIP_COURSE_H

#include "nn3d/scene.h"
#include "pilot.h"

typedef struct {
    mesh_t hull;
    mesh_t rail;
    texture_t white;
    size_t ship;
} spaceship_course_t;

extern const vec3_t SPACESHIP_GATES[SPACESHIP_GATE_COUNT];

/* Add the ship and six course gates. The caller retains the owned GPU resources. */
bool spaceship_course_init(spaceship_course_t *course, scene_t *scene);

/* Release uploaded geometry and its shared texture before the window closes. */
void spaceship_course_deinit(spaceship_course_t *course);

#endif
