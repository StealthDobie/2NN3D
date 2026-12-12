#ifndef NN_QUAT_H
#define NN_QUAT_H

#include "nn3d/mat.h"

/* Unit quaternion. imaginary holds XYZ and w is the real part. */
typedef struct {
    vec3_t imaginary;
    float w;
} quat_t;

typedef enum {
    QUAT_OK = 0,
    QUAT_ERR_ARG = -1
} quat_status_t;

/* Writes a unit rotation. Rejects NULL output or a zero or non-finite magnitude. */
quat_status_t quat_normalize(quat_t *out, quat_t rotation);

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

/* Compose T * R * S with a unit rotation and local-axis scale. */
mat4_t quat_matrix_trs(vec3_t position, quat_t rotation, vec3_t scale);

#endif /* NN_QUAT_H */
