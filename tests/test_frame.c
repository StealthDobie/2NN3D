/* test_frame.c: pins the coordinate frame: -Z forward, +Y up, CCW yaw. */

#include "nn3d/camera.h"
#include "nn3d/control.h"
#include "nn3d/particle.h"
#include "nn3d/path.h"
#include "test.h"

static const float FRAME_QUARTER_TURN_RAD = 1.57079632f;
static const float FRAME_NEAR_M = 0.1f;
static const float FRAME_FAR_M = 100.0f;
static const float FRAME_EYE_Z = 6.0f;
static const float FRAME_BOOM_DISTANCE_M = 6.5f;
static const float FRAME_BOOM_HEIGHT_M = 1.8f;

/* Yaw, the right-hand cross product, and the euler round trip. */
static void test_frame_axes(void);

/* Wish directions and the chase boom offset. */
static void test_frame_motion(void);

/* View and projection of points on the camera axis. */
static void test_frame_view(void);

/* path_join separators and limits. */
static void test_frame_paths(void);

/* A particle moves, expires, then releases its slot. */
static void test_frame_emitter(void);

/* Tests the clip planes against inside, outside and crossing spheres. */
static void test_frame_culling(void);

/* Composed rotations preserve the existing Euler convention, including at a pole. */
static void test_frame_quaternions(void);

void test_frame_run(void)
{
    test_frame_axes();
    test_frame_quaternions();
    test_frame_motion();
    test_frame_view();
    test_frame_paths();
    test_frame_emitter();

    test_frame_culling();
}

static void test_frame_axes(void)
{
    vec3_t unit = vec_make(1.0f, 1.0f, 1.0f);
    vec3_t forward = vec_make(0.0f, 0.0f, -1.0f);
    vec3_t left = vec_make(-1.0f, 0.0f, 0.0f);
    mat4_t rest = mat_from_trs(vec_zero(), vec_zero(), unit);
    mat4_t yawed = mat_from_trs(vec_zero(), vec_make(0.0f, FRAME_QUARTER_TURN_RAD, 0.0f), unit);
    mat4_t round_trip = mat_from_trs(vec_zero(), camera_euler_from_forward(left), unit);

    test_check(test_near_vec(mat_forward(rest), forward), "yaw 0 looks along -Z");
    test_check(test_near_vec(vec_cross(forward, vec_up()), vec_make(1.0f, 0.0f, 0.0f)),
               "forward cross up is right");
    test_check(test_near_vec(mat_forward(yawed), left), "positive yaw turns left");
    test_check(test_near_vec(mat_forward(round_trip), left), "euler round trip");
}

static void test_frame_motion(void)
{
    vec3_t forward = vec_make(0.0f, 0.0f, -1.0f);
    vec3_t right = vec_make(1.0f, 0.0f, 0.0f);
    vec3_t boom = camera_boom(0.0f, FRAME_BOOM_DISTANCE_M, FRAME_BOOM_HEIGHT_M);
    vec3_t diagonal = control_wish_dir(forward, 1.0f, 1.0f);

    test_check(test_near_vec(control_wish_dir(forward, 1.0f, 0.0f), forward), "wish forward");
    test_check(test_near_vec(control_wish_dir(forward, 0.0f, 1.0f), right), "wish strafe");
    test_check(test_near(vec_length(diagonal), 1.0f), "diagonal wish is unit length");
    test_check(test_near_vec(control_fly_dir(forward, 0.0f, 0.0f, 1.0f), vec_up()),
               "fly rise is world up");
    test_check(test_near_vec(boom, vec_make(0.0f, FRAME_BOOM_HEIGHT_M, FRAME_BOOM_DISTANCE_M)),
               "boom sits behind");
}

static void test_frame_view(void)
{
    mat4_t world = mat_identity();
    mat4_t view = mat_identity();
    mat4_t projection = mat_identity();
    mat_perspective_t frustum = {
        .fov_y_rad = 1.0f, .aspect = 1.0f, .near_m = FRAME_NEAR_M, .far_m = FRAME_FAR_M
    };
    vec3_t eye = vec_make(0.0f, 0.0f, FRAME_EYE_Z);

    test_check(mat_camera_world(&world, eye, vec_zero(), vec_up()) == MAT_OK, "camera world");
    test_check(mat_rigid_inverse(&view, world) == MAT_OK, "camera inverse");
    test_check(test_near_vec(mat_mul_point(view, vec_zero()), vec_make(0.0f, 0.0f, -FRAME_EYE_Z)),
               "origin is in front of the eye");
    test_check(mat_perspective(&projection, frustum) == MAT_OK, "perspective");

    vec3_t clip = mat_mul_point(projection, vec_make(0.0f, 0.0f, -FRAME_NEAR_M));
    test_check(test_near(clip.z / FRAME_NEAR_M, -1.0f), "near plane maps to ndc -1");
    frustum.aspect = 0.0f;
    test_check(mat_perspective(&projection, frustum) != MAT_OK, "zero aspect is rejected");
}

static void test_frame_paths(void)
{
    char buf[PATH_BYTES];
    char tiny[2];

    test_check(path_join(buf, sizeof(buf), "root", "a.txt") == PATH_OK, "join adds separator");
    test_check(buf[4] == '/' && buf[5] == 'a', "separator placed");
    test_check(path_join(buf, sizeof(buf), "root/", "a.txt") == PATH_OK, "join keeps separator");
    test_check(buf[5] == 'a', "separator not doubled");
    test_check(path_join(buf, sizeof(buf), "", "a.txt") == PATH_OK && buf[0] == 'a',
               "empty root yields tail");
    test_check(path_join(tiny, sizeof(tiny), "root", "a.txt") == PATH_ERR_LIMIT, "join limit");
    test_check(path_join(NULL, sizeof(buf), "root", "a.txt") == PATH_ERR_ARG, "join null");
}

static void test_frame_emitter(void)
{
    particle_emitter_t emitter = {0};
    particle_t seed = { .velocity = {1, 0, 0}, .remaining_s = 1 };
    test_check(particle_init(&emitter, vec_up()) == PARTICLE_OK, "init emitter");
    for (size_t idx = 0; idx < PARTICLE_CAPACITY; idx++)
        test_check(particle_emit(&emitter, seed) == PARTICLE_OK, "fill emitter");
    test_check(particle_emit(&emitter, seed) == PARTICLE_ERR_FULL, "emitter full");
    test_check(particle_step(&emitter, 0.5f) == PARTICLE_OK, "advance emitter");
    test_check(test_near_vec(emitter.slots[0].position, vec_make(0.5f, 0.25f, 0)), "ballistic");
    test_check(particle_step(&emitter, 0.5f) == PARTICLE_OK, "expire");
    test_check(particle_emit(&emitter, seed) == PARTICLE_OK, "reuse expired slot");
}

static void test_frame_culling(void)
{
    mat4_t clip = mat_identity();
    test_check(mat_sphere_visible(clip, 0.5f), "inside clip volume");
    const vec3_t outside[] = {{2,0,0}, {-2,0,0}, {0,2,0}, {0,-2,0}, {0,0,2}, {0,0,-2}};
    for (size_t idx = 0; idx < sizeof(outside) / sizeof(outside[0]); idx++) {
        clip = mat_translate(outside[idx]);
        test_check(!mat_sphere_visible(clip, 0.5f), "sphere beyond clip plane");
        test_check(mat_sphere_visible(clip, 1.5f), "sphere straddles clip plane");
    }
    clip = mat_mul(mat_translate(vec_make(2, 0, 0)), mat_scale(vec_make(3, 1, 1)));
    test_check(mat_sphere_visible(clip, 0.5f), "nonuniform scale reaches the frustum");
}

static void test_frame_quaternions(void)
{
    const vec3_t angles[] = { {0.4f, -0.8f, 0.3f}, {FRAME_QUARTER_TURN_RAD, 0.8f, 0.3f},
                              {-FRAME_QUARTER_TURN_RAD, 0.8f, -0.3f} };
    for (size_t idx = 0; idx < sizeof(angles) / sizeof(angles[0]); idx++) {
        mat4_t expected = mat_from_trs(vec_zero(), angles[idx], vec_make(1, 1, 1));
        quat_t rotation = quat_from_euler(angles[idx]);
        mat4_t actual = quat_matrix(quat_from_euler(quat_euler(rotation)));
        test_check(test_near_vec(mat_right(expected), mat_right(actual)), "Euler round trip right");
        test_check(test_near_vec(mat_forward(expected), mat_forward(actual)), "round trip forward");
    }
}
