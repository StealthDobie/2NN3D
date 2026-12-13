/* test_quat.c: checks rotations reconstructed from Euler angles, including at poles. */

#include "test.h"

static const float QUAT_QUARTER_TURN_RAD = 1.57079632679f;

void test_quat_run(void)
{
    const vec3_t angles[] = { {0.4f, -0.8f, 0.3f}, {QUAT_QUARTER_TURN_RAD, 0.8f, 0.3f},
                              {-QUAT_QUARTER_TURN_RAD, 0.8f, -0.3f} };
    for (size_t idx = 0; idx < sizeof(angles) / sizeof(angles[0]); idx++) {
        mat4_t expected = mat_from_trs(vec_zero(), angles[idx], vec_make(1, 1, 1));
        quat_t rotation = quat_from_euler(angles[idx]);
        mat4_t actual = quat_matrix(quat_from_euler(quat_euler(rotation)));
        test_check(test_near_vec(mat_right(expected), mat_right(actual)), "Euler round trip right");
        test_check(test_near_vec(mat_forward(expected), mat_forward(actual)), "round trip forward");
    }
    quat_t turn = quat_from_euler(vec_make(0, 0, QUAT_QUARTER_TURN_RAD));
    mat4_t trs = quat_matrix_trs(vec_make(1, 2, 3), turn, vec_make(-2, 3, 0.5f));
    vec3_t moved = mat_mul_point(trs, vec_make(1, 2, 4));
    test_check(test_near_vec(moved, vec_make(-5, 0, 5)), "apply mirrored scale in local axes");
}
