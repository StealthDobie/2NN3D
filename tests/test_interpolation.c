/* test_interpolation.c: checks which poses a rendered frame may borrow from simulation. */

#include <math.h>

#include "test.h"

/* Verifies midpoint and endpoints of fixed-step translation, scale and orientation. */
static void test_interpolation_poses(void);

/* Verifies that changes of parent, pose mode and slot identity discard stale history. */
static void test_interpolation_history(void);

/* Rejects invalid alpha and overlapping simulation and presentation graphs. */
static void test_interpolation_errors(void);

/* Equivalent quaternion signs produce the same orientation throughout the blend. */
static void test_interpolation_antipodes(void);

/* A pooled slot appears at its new position and resumes interpolation on its next step. */
static void test_interpolation_visibility(void);

void test_interpolation_run(void)
{
    test_interpolation_poses();
    test_interpolation_history();
    test_interpolation_visibility();
    test_interpolation_errors();
    test_interpolation_antipodes();
}

static void test_interpolation_poses(void)
{
    scene_t scene = {0};
    scene_t view = {0};
    size_t root = NN_NONE;
    size_t child = NN_NONE;
    bool added = test_add_root(&scene, &root, vec_zero());
    scene_status_t status = scene_add(&scene, &child, root);
    if (!test_check(added && status == SCENE_OK, "interpolation hierarchy"))
        return;
    scene_set_position(&scene, child, vec_make(0, 2, 0));
    scene_snapshot(&scene);
    scene_set_position(&scene, root, vec_make(4, 0, 0));
    scene_set_scale(&scene, root, vec_make(1, 3, 1));
    scene_set_rotation(&scene, root, (quat_t){ .imaginary = {0, 1, 0} });
    const float alphas[] = {0, 0.5f, 1};
    const vec3_t forwards[] = {{0, 0, -1}, {-1, 0, 0}, {0, 0, 1}};
    for (size_t i = 0; i < sizeof(alphas) / sizeof(alphas[0]); i++) {
        float t = alphas[i];
        status = scene_interpolate(&scene, &view, t);
        test_check(status == SCENE_OK, "presentation pose");
        vec3_t child_pos = mat_translation(view.nodes[child].world);
        test_check(test_near_vec(child_pos, vec_make(4 * t, 2 + 4 * t, 0)), "child inherits blend");
        test_check(test_near_vec(mat_forward(view.nodes[root].world), forwards[i]), "rotation arc");
    }
    test_check(scene.nodes[root].position.x == 4 && scene.nodes[root].previous.position.x == 0,
               "rendering preserves both simulation endpoints");
}

static void test_interpolation_history(void)
{
    scene_t scene = {0};
    scene_t view = {0};
    size_t root = NN_NONE;
    size_t child = NN_NONE;
    bool added = test_add_root(&scene, &root, vec_make(10, 0, 0));
    scene_status_t status = scene_add(&scene, &child, root);
    if (!test_check(added && status == SCENE_OK, "history hierarchy"))
        return;
    scene_snapshot(&scene);
    scene_set_position(&scene, child, vec_make(2, 0, 0));
    scene_set_parent(&scene, child, NN_NONE);
    scene_interpolate(&scene, &view, 0);
    test_check(mat_translation(view.nodes[child].world).x == 2, "reparent discards history");
    scene_snapshot(&scene);
    scene_set_local(&scene, child, mat_translate(vec_make(7, 0, 0)));
    scene_interpolate(&scene, &view, 0);
    test_check(mat_translation(view.nodes[child].world).x == 7, "manual matrix is immediate");
    scene_set_pose(&scene, child, SCENE_POSE_TRS);
    scene_set_position(&scene, child, vec_make(4, 0, 0));
    scene_interpolate(&scene, &view, 0);
    test_check(mat_translation(view.nodes[child].world).x == 4, "TRS starts with fresh history");
    scene_snapshot(&scene);
    scene_remove(&scene, child);
    size_t slot = NN_NONE;
    added = test_add_root(&scene, &slot, vec_make(9, 0, 0));
    if (!test_check(added && slot == child, "reused former child slot"))
        return;
    scene_interpolate(&scene, &view, 0);
    test_check(mat_translation(view.nodes[slot].world).x == 9, "new occupant has no history");
}

static void test_interpolation_errors(void)
{
    scene_t scene = {0};
    scene_t view = {0};
    const float invalid[] = {-0.1f, 1.1f, NAN};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        scene_status_t status = scene_interpolate(&scene, &view, invalid[i]);
        test_check(status == SCENE_ERR_ARG, "reject invalid alpha");
    }
    scene_status_t status = scene_interpolate(&scene, &scene, 0);
    test_check(status == SCENE_ERR_ARG, "reject aliased scene");
}

static void test_interpolation_antipodes(void)
{
    quat_t from = quat_from_euler(vec_make(0, 1, 0));
    quat_t to = { .imaginary = vec_scale(from.imaginary, -1), .w = -from.w };
    quat_t half = quat_nlerp(from, to, 0.5f);
    test_check(test_near_vec(mat_forward(quat_matrix(half)), mat_forward(quat_matrix(from))),
               "opposite quaternion signs do not cause a full turn");
    float squared = vec_dot(half.imaginary, half.imaginary) + half.w * half.w;
    test_check(test_near(squared, 1), "unit blend");
}

static void test_interpolation_visibility(void)
{
    scene_t scene = {0};
    scene_t view = {0};
    size_t slot = NN_NONE;
    bool added = test_add_root(&scene, &slot, vec_zero());
    if (!test_check(added, "pooled node"))
        return;
    scene_snapshot(&scene);
    scene_set_visible(&scene, slot, true);
    scene_set_position(&scene, slot, vec_make(10, 0, 0));
    scene_interpolate(&scene, &view, 0.5f);
    test_check(view.nodes[slot].visible && view.nodes[slot].position.x == 10, "new spawn is whole");
    scene_snapshot(&scene);
    scene_set_visible(&scene, slot, true);
    scene_set_position(&scene, slot, vec_make(12, 0, 0));
    scene_interpolate(&scene, &view, 0.5f);
    test_check(view.nodes[slot].position.x == 11, "continuously visible motion interpolates");
    scene_set_position_immediate(&scene, slot, vec_make(20, 0, 0));
    scene_set_rotation_immediate(&scene, slot, (quat_t){ .imaginary = {0, 1, 0} });
    scene_interpolate(&scene, &view, 0);
    test_check(view.nodes[slot].position.x == 20 && view.nodes[slot].rotation.imaginary.y == 1,
               "frame-driven position and quaternion are immediate");
}
