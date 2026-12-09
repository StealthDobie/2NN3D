#ifndef NN_QUAT_H
#define NN_QUAT_H

#include "nn3d/mat.h"

/* Unit quaternion. xyz is the imaginary part, w the real part. */
typedef struct {
    vec3_t axis;
    float w;
} quat_t;

/* Rotation that leaves every vector unchanged. */
quat_t quat_identity(void);

/* Composes unit rotations, applying right first. */
quat_t quat_mul(quat_t left, quat_t right);

/* Normalized linear blend on the shorter arc. Requires unit rotations and alpha in [0, 1]. */
quat_t quat_nlerp(quat_t previous, quat_t current, float alpha);

/* Builds a rotation from pitch, yaw, roll, in Ry * Rx * Rz order. */
quat_t quat_from_euler(vec3_t radians);

/* Returns equivalent Euler angles, choosing zero roll at the poles. */
vec3_t quat_euler(quat_t rotation);

/* Builds a rigid orientation matrix from a unit quaternion. */
mat4_t quat_matrix(quat_t rotation);

#endif /* NN_QUAT_H */
