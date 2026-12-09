/* test_main.c: checks frames, scene parenting, physics contacts, and file loads. */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "camera.h"
#include "control.h"
#include "id.h"
#include "mesh.h"
#include "path.h"
#include "physics.h"
#include "terrain.h"

enum {
    TEST_DROP_STEPS = 180,
    TEST_SIM_HZ = 60
};

static const float TEST_EPS = 0.02f;
static const float TEST_PI = 3.14159265f;
static const float TEST_NEAR_M = 0.1f;
static const float TEST_FAR_M = 100.0f;
static const float TEST_EYE_Z = 6.0f;
static const float TEST_BOOM_DISTANCE_M = 6.5f;
static const float TEST_BOOM_HEIGHT_M = 1.8f;
static const float TEST_RADIUS_M = 0.5f;
static const float TEST_STEP_S = 1.0f / (float)TEST_SIM_HZ;
static const float TEST_DROP_Y = 3.0f;
static const float TEST_PAIR_X = 0.6f;
static const float TEST_SEPARATION_M = 0.99f;
static const float TEST_FRICTION = 0.2f;
static const float TEST_LANE_MIN_M = 0.9f;
static const float TEST_LANE_MAX_M = 1.1f;
static const float TEST_OUTSIDE_X = 100.0f;
static const float TEST_ROVER_BOTTOM_Y = -0.55f;

static int test_failed = 0;

/* Records one failed check. */
static void test_fail(const char *name);

/* True when two vectors match within TEST_EPS. */
static bool test_near(vec3_t value, vec3_t expect);

/* Adds a root node at position. */
static scene_status_t test_root(scene_t *scene, size_t *out_node, vec3_t position);

/* Adds one body. */
static physics_status_t test_body(physics_world_t *world, size_t *out_body, size_t node,
                                  physics_shape_t shape, float radius_m, vec3_t half_m,
                                  float inverse_mass);

/* Checks yaw, strafe, chase boom, and the near-plane NDC z. */
static void test_frame(void);

/* Checks a parented child's world translation. */
static void test_scene_parent(void);

/* Checks a sphere landing on a flat heightfield. */
static void test_drop(void);

/* Checks separation of an overlapping pair. */
static void test_separate(physics_shape_t shape_a, physics_shape_t shape_b, const char *name);

/* Checks the generated OBJ files and the lane height. */
static void test_files(void);

static void test_fail(const char *name)
{
    fprintf(stderr, "FAIL %s\n", name);
    test_failed += 1;
}

static bool test_near(vec3_t value, vec3_t expect)
{
    return vec_near(value, expect, TEST_EPS);
}

static scene_status_t test_root(scene_t *scene, size_t *out_node, vec3_t position)
{
    scene_status_t status = scene_add(scene, out_node, NN_NONE);

    if (status != SCENE_OK)
        return status;
    return scene_set_position(scene, *out_node, position);
}

static physics_status_t test_body(physics_world_t *world, size_t *out_body, size_t node,
                                  physics_shape_t shape, float radius_m, vec3_t half_m,
                                  float inverse_mass)
{
    physics_desc_t desc;

    desc.node = node;
    desc.shape = shape;
    desc.radius_m = radius_m;
    desc.half_m = half_m;
    desc.inverse_mass = inverse_mass;
    desc.restitution = 0.0f;
    desc.friction = TEST_FRICTION;
    desc.max_horizontal_mps = 0.0f;
    return physics_add(world, out_body, desc);
}

static void test_frame(void)
{
    mat4_t identity_pose = mat_from_trs(vec_zero(), vec_zero(), vec_make(1.0f, 1.0f, 1.0f));
    mat4_t yaw_pose = mat_from_trs(vec_zero(), vec_make(0.0f, TEST_PI * 0.5f, 0.0f),
                                   vec_make(1.0f, 1.0f, 1.0f));
    vec3_t forward = vec_make(0.0f, 0.0f, -1.0f);
    vec3_t side = vec_make(-1.0f, 0.0f, 0.0f);
    vec3_t euler = camera_euler_from_forward(side);
    mat4_t round_trip = mat_from_trs(vec_zero(), euler, vec_make(1.0f, 1.0f, 1.0f));
    mat4_t world = mat_identity();
    mat4_t view = mat_identity();
    mat4_t projection = mat_identity();
    mat_perspective_t frustum;
    vec3_t boom = camera_boom(0.0f, TEST_BOOM_DISTANCE_M, TEST_BOOM_HEIGHT_M);
    vec3_t wish = control_wish_dir(forward, 0.0f, 1.0f);
    vec3_t clip = vec_zero();

    if (!test_near(mat_forward(identity_pose), forward))
        test_fail("yaw 0 forward");
    if (!test_near(vec_cross(forward, vec_up()), vec_make(1.0f, 0.0f, 0.0f)))
        test_fail("forward cross up");
    if (!test_near(mat_forward(yaw_pose), side))
        test_fail("yaw +pi/2 forward");
    if (!test_near(mat_forward(round_trip), side))
        test_fail("euler round trip");
    if (!test_near(control_wish_dir(forward, 1.0f, 0.0f), forward))
        test_fail("wish forward");
    if (!test_near(wish, vec_make(1.0f, 0.0f, 0.0f)))
        test_fail("wish strafe");
    if (!test_near(boom, vec_make(0.0f, TEST_BOOM_HEIGHT_M, TEST_BOOM_DISTANCE_M)))
        test_fail("boom behind");
    if (mat_camera_world(&world, vec_make(0.0f, 0.0f, TEST_EYE_Z), vec_zero(), vec_up()) != MAT_OK)
        test_fail("camera world");
    if (mat_rigid_inverse(&view, world) != MAT_OK)
        test_fail("camera inverse");
    if (!test_near(mat_mul_point(view, vec_zero()), vec_make(0.0f, 0.0f, -TEST_EYE_Z)))
        test_fail("view origin");
    frustum.fov_y_rad = 1.0f;
    frustum.aspect = 1.0f;
    frustum.near_m = TEST_NEAR_M;
    frustum.far_m = TEST_FAR_M;
    if (mat_perspective(&projection, frustum) != MAT_OK)
        test_fail("perspective");
    clip = mat_mul_point(projection, vec_make(0.0f, 0.0f, -TEST_NEAR_M));
    if (fabsf(clip.z / TEST_NEAR_M + 1.0f) > TEST_EPS)
        test_fail("near ndc");
}

static void test_scene_parent(void)
{
    scene_t scene;
    size_t root = 0;
    size_t child = 0;
    vec3_t world = vec_zero();

    if (scene_init(&scene) != SCENE_OK)
        test_fail("scene init");
    if (test_root(&scene, &root, vec_make(1.0f, 2.0f, 3.0f)) != SCENE_OK)
        test_fail("scene root");
    if (scene_add(&scene, &child, root) != SCENE_OK)
        test_fail("scene child");
    if (scene_set_position(&scene, child, vec_make(4.0f, 0.0f, 0.0f)) != SCENE_OK)
        test_fail("scene child position");
    scene_update(&scene);
    if (scene_world_position(&scene, &world, child) != SCENE_OK)
        test_fail("scene world");
    if (!test_near(world, vec_make(5.0f, 2.0f, 3.0f)))
        test_fail("scene parent translation");
}

static void test_drop(void)
{
    scene_t scene;
    physics_world_t world;
    terrain_t terrain;
    size_t node = 0;
    size_t body = 0;
    vec3_t position = vec_zero();
    bool grounded = false;
    size_t step = 0;
    vec3_t half = vec_zero();

    if (scene_init(&scene) != SCENE_OK || physics_init(&world, &scene) != PHYSICS_OK)
        test_fail("drop init");
    if (terrain_init_flat(&terrain, 0.0f) != TERRAIN_OK)
        test_fail("drop terrain");
    if (test_root(&scene, &node, vec_make(0.0f, TEST_DROP_Y, 0.0f)) != SCENE_OK)
        test_fail("drop node");
    if (test_body(&world, &body, node, PHYSICS_SHAPE_SPHERE, TEST_RADIUS_M, half, 1.0f) != PHYSICS_OK)
        test_fail("drop body");
    for (step = 0; step < (size_t)TEST_DROP_STEPS; step++) {
        if (physics_step(&world, &terrain, TEST_STEP_S) != PHYSICS_OK)
            test_fail("drop step");
    }
    if (scene_position(&scene, &position, node) != SCENE_OK)
        test_fail("drop position");
    if (physics_grounded(&world, &grounded, body) != PHYSICS_OK || !grounded)
        test_fail("drop grounded");
    if (fabsf(position.y - TEST_RADIUS_M) > TEST_EPS)
        test_fail("drop height");
}

static void test_separate(physics_shape_t shape_a, physics_shape_t shape_b, const char *name)
{
    scene_t scene;
    physics_world_t world;
    size_t node_a = 0;
    size_t node_b = 0;
    size_t body_a = 0;
    size_t body_b = 0;
    vec3_t half = vec_make(TEST_RADIUS_M, TEST_RADIUS_M, TEST_RADIUS_M);
    vec3_t pos_a = vec_zero();
    vec3_t pos_b = vec_zero();
    float radius_a = shape_a == PHYSICS_SHAPE_SPHERE ? TEST_RADIUS_M : 0.0f;
    float radius_b = shape_b == PHYSICS_SHAPE_SPHERE ? TEST_RADIUS_M : 0.0f;
    float inverse_b = 0.0f;

    if (scene_init(&scene) != SCENE_OK || physics_init(&world, &scene) != PHYSICS_OK)
        test_fail(name);
    world.gravity_mps2 = vec_zero();
    if (test_root(&scene, &node_a, vec_zero()) != SCENE_OK)
        test_fail(name);
    if (test_root(&scene, &node_b, vec_make(TEST_PAIR_X, 0.0f, 0.0f)) != SCENE_OK)
        test_fail(name);
    if (shape_b == PHYSICS_SHAPE_SPHERE || shape_a == PHYSICS_SHAPE_SPHERE)
        inverse_b = 1.0f;
    if (shape_a == PHYSICS_SHAPE_AABB && shape_b == PHYSICS_SHAPE_AABB)
        inverse_b = 1.0f;
    if (test_body(&world, &body_a, node_a, shape_a, radius_a, half, 1.0f) != PHYSICS_OK)
        test_fail(name);
    if (test_body(&world, &body_b, node_b, shape_b, radius_b, half, inverse_b) != PHYSICS_OK)
        test_fail(name);
    if (physics_step(&world, NULL, TEST_STEP_S) != PHYSICS_OK)
        test_fail(name);
    if (scene_position(&scene, &pos_a, node_a) != SCENE_OK)
        test_fail(name);
    if (scene_position(&scene, &pos_b, node_b) != SCENE_OK)
        test_fail(name);
    if (pos_b.x - pos_a.x < TEST_SEPARATION_M)
        test_fail(name);
}

static void test_files(void)
{
    char path[PATH_BYTES];
    mesh_cpu_t cpu;
    terrain_t terrain;
    float height_m = 0.0f;
    float min_y = 0.0f;
    size_t idx = 0;

    memset(&cpu, 0, sizeof(cpu));
    if (path_join(path, (size_t)PATH_BYTES, "meshes/crate.obj") != PATH_OK)
        test_fail("crate path");
    if (mesh_cpu_parse_obj(&cpu, path) != MESH_OK)
        test_fail("crate parse");
    if (cpu.vertex_count == 0 || cpu.index_count == 0)
        test_fail("crate empty");
    mesh_cpu_destroy(&cpu);
    if (path_join(path, (size_t)PATH_BYTES, "meshes/rover.obj") != PATH_OK)
        test_fail("rover path");
    if (mesh_cpu_parse_obj(&cpu, path) != MESH_OK)
        test_fail("rover parse");
    min_y = cpu.vertices[0].py;
    for (idx = 0; idx < cpu.vertex_count; idx++) {
        if (cpu.vertices[idx].py < min_y)
            min_y = cpu.vertices[idx].py;
    }
    if (fabsf(min_y - TEST_ROVER_BOTTOM_Y) > TEST_EPS)
        test_fail("rover bottom");
    mesh_cpu_destroy(&cpu);
    if (path_join(path, (size_t)PATH_BYTES, "textures/terrain_height.bmp") != PATH_OK)
        test_fail("height path");
    if (terrain_load_height(&terrain, path, 6.0f) != TERRAIN_OK)
        test_fail("height load");
    if (terrain_height(&terrain, &height_m, 0.0f, 16.0f) != TERRAIN_OK)
        test_fail("lane height");
    if (height_m < TEST_LANE_MIN_M || height_m > TEST_LANE_MAX_M)
        test_fail("lane range");
    if (terrain_height(&terrain, &height_m, TEST_OUTSIDE_X, 0.0f) != TERRAIN_OK)
        test_fail("outside height");
    if (fabsf(height_m) > TEST_EPS)
        test_fail("outside zero");
}

/* Deviation: the C runtime requires int main. */
int main(void)
{
    test_frame();
    test_scene_parent();
    test_drop();
    test_separate(PHYSICS_SHAPE_SPHERE, PHYSICS_SHAPE_SPHERE, "sphere pair");
    test_separate(PHYSICS_SHAPE_AABB, PHYSICS_SHAPE_AABB, "aabb pair");
    test_separate(PHYSICS_SHAPE_SPHERE, PHYSICS_SHAPE_AABB, "sphere aabb");
    test_files();
    if (test_failed != 0) {
        fprintf(stderr, "%d checks failed\n", test_failed);
        return 1;
    }
    printf("ok\n");
    return 0;
}
