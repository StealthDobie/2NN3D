#ifndef NN_TEST_ANIMATION_FIXTURE_H
#define NN_TEST_ANIMATION_FIXTURE_H

#include "nn3d/animation.h"

enum { ANIM_TEST_JOINTS = 2 };

/* Model transforms and skin matrices use the same parent-first slot order. */
typedef struct {
    mat4_t model[ANIM_TEST_JOINTS];
    mat4_t skin[ANIM_TEST_JOINTS];
} test_anim_matrices_t;

/* Borrow two distinct matrix spans from the fixture. */
anim_palette_t test_anim_palette(test_anim_matrices_t *storage);

/* Compare every matrix entry with the corresponding identity element. */
bool test_anim_is_identity(mat4_t matrix);

#endif /* NN_TEST_ANIMATION_FIXTURE_H */
