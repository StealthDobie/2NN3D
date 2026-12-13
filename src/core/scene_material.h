#ifndef NN_SCENE_MATERIAL_H
#define NN_SCENE_MATERIAL_H

#include <stdbool.h>

/* True for finite material factors in [0, 1] from scene or asset input. */
bool scene_is_unit_factor(float value);

#endif /* NN_SCENE_MATERIAL_H */
