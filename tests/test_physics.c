/* test_physics.c: terrain contact, pair separation, and physics error paths. */

#include "test.h"

enum {
    PHYSICS_TEST_DROP_STEPS = 180,
    PHYSICS_TEST_SLOPE_GRID = 4,
    PHYSICS_TEST_PAIRS = 3
};

static const float PHYSICS_TEST_STEP_S = 1.0f / 60.0f;
static const float PHYSICS_TEST_RADIUS_M = 0.5f;
static const float PHYSICS_TEST_RISER_X_M = 1.48f;
static const float PHYSICS_TEST_STAIR_X_M = 1.51f;
static const float PHYSICS_TEST_STEP_LIMIT_M = 0.25f;
static const float PHYSICS_TEST_LOW_STEP_M = 0.2f;
static const float PHYSICS_TEST_HIGH_STEP_M = 0.3f;
static const float PHYSICS_TEST_HALF = 0.5f;
static const float PHYSICS_TEST_DROP_Y = 3.0f;
static const float PHYSICS_TEST_PAIR_X = 0.6f;
static const float PHYSICS_TEST_SEPARATION_M = 0.99f;
static const float PHYSICS_TEST_FRICTION = 0.2f;
static const float PHYSICS_TEST_SLOPE_CELL_M = 2.0f;
static const float PHYSICS_TEST_WALKABLE_Y = 0.7f;
static const float PHYSICS_TEST_GROUND_CELL_M = 8.0f;

/* Two overlapping shapes that one step must push apart. */
typedef struct {
    physics_shape_t shape_a;
    physics_shape_t shape_b;
    const char *name;
} physics_pair_t;

static const physics_pair_t PHYSICS_TEST_PAIR_CASES[PHYSICS_TEST_PAIRS] = {
    { PHYSICS_SHAPE_SPHERE, PHYSICS_SHAPE_SPHERE, "sphere pair separates" },
    { PHYSICS_SHAPE_AABB, PHYSICS_SHAPE_AABB, "aabb pair separates" },
    { PHYSICS_SHAPE_SPHERE, PHYSICS_SHAPE_AABB, "sphere and aabb separate" }
};

/* A step attempt starts just short of the face, with no support below the sphere. */
typedef struct {
    float height;
    vec3_t velocity;
    float expected_vx;
    float expected_y;
    const char *name;
} physics_riser_case_t;

/* Adds a unit-mass body of one shape with the test radius or half extent. */
static bool test_physics_add(physics_world_t *world, size_t *out_body, size_t node,
                             physics_shape_t shape);

/* A sphere dropped on flat ground comes to rest on it. */
static void test_physics_drop(void);

/* The mesh diagonal supports dynamic bodies while an embedded static box stays put. */
static void test_physics_diagonal(void);

/* An embedded sphere must rise vertically even when the smoothed normal points uphill. */
static void test_physics_slope(void);

/* A steep face blocks uphill ground motion without converting it into a jump. */
static void test_physics_steep_approach(void);

/* A falling box cannot drive the lower box into the floor, even on the impact tick. */
static void test_physics_stack(void);

/* A sideways separation onto higher ground must use the new horizontal position. */
static void test_physics_uphill(void);

/* One overlapping pair ends a step apart. */
static void test_physics_separate(physics_pair_t pair);

/* A manually placed box blocks a sphere at the same face a segment hits. */
static void test_physics_manual_box(void);

/* A moving root keeps its manual basis across steps until it switches back to TRS. */
static void test_physics_manual_motion(void);

/* Bad pointers, bad indices, a full world, and a parented body. */
static void test_physics_errors(void);

/* A retained body cannot resolve to a later occupant of the same slot. */
static void test_physics_reference(void);

/* A body cannot move or intersect a replacement for its original scene node. */
static void test_physics_stale_node(void);

/* Per-step gravity affects only the requesting body and resets on the next step. */
static void test_physics_gravity(void);
/* A driven body may step up onto a low box only with space for the raised shape. */
static void test_physics_stair(physics_shape_t shape, float height, bool ceiling);
/* A sphere can project over a step while its lower surface still clears the edge. */
static void test_physics_riser(void);

/* Try one approach and check all three components of velocity and position. */
static void test_physics_approach(physics_riser_case_t attempt);

void test_physics_run(void)
{
    test_physics_stale_node();
    test_physics_reference();
    test_physics_manual_box();
    test_physics_manual_motion();
    test_physics_drop();
    test_physics_diagonal();
    test_physics_slope();
    test_physics_steep_approach();
    test_physics_stack();
    test_physics_uphill();
    for (size_t idx = 0; idx < (size_t)PHYSICS_TEST_PAIRS; idx++)
        test_physics_separate(PHYSICS_TEST_PAIR_CASES[idx]);
    test_physics_errors();
    test_physics_gravity();
    test_physics_stair(PHYSICS_SHAPE_SPHERE, PHYSICS_TEST_LOW_STEP_M, false);
    test_physics_stair(PHYSICS_SHAPE_SPHERE, PHYSICS_TEST_HIGH_STEP_M, false);
    test_physics_stair(PHYSICS_SHAPE_AABB, PHYSICS_TEST_LOW_STEP_M, false);
    test_physics_stair(PHYSICS_SHAPE_AABB, PHYSICS_TEST_HIGH_STEP_M, false);
    test_physics_stair(PHYSICS_SHAPE_AABB, PHYSICS_TEST_LOW_STEP_M, true);
    test_physics_riser();
}

static void test_physics_riser(void)
{
    static const physics_riser_case_t cases[] = {
        {0.2f, {0, 0, 0}, 0, 0.5f, "standing still beside a low step"},
        {0.2f, {0, 0, 2}, 0, 0.5f, "passing along a low step"},
        {0.2f, {-1, 0, 0}, -1, 0.5f, "backing away from a low step"},
        {0.2f, {3, 0, 2}, 3, 0.7f, "approaching a low step"},
        {0.3f, {3, 0, 2}, 0, 0.5f, "sliding along a high step"},
        {0.3f, {4, 0, 0}, 0, 0.5f, "a high step cannot launch the sphere"},
        {0.3f, {4, -1, 0}, 0, 0.5f, "blocked approach preserves descent"},
        {0.3f, {3, 1, 2}, 0, 0.5f, "sliding preserves ascent"}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        test_physics_approach(cases[i]);
}

static void test_physics_approach(physics_riser_case_t attempt)
{
    scene_t scene = {0};
    physics_world_t world = {0};
    float half = attempt.height * PHYSICS_TEST_HALF;
    size_t node = NN_NONE;
    size_t id = NN_NONE;
    size_t obstacle = NN_NONE;
    physics_desc_t box = {.shape = PHYSICS_SHAPE_AABB, .half_m = {1, half, 1}};
    vec3_t start = vec_make(0, PHYSICS_TEST_RADIUS_M, 0);
    vec3_t centre = vec_make(PHYSICS_TEST_RISER_X_M, half, 0);
    bool ready = scene_init(&scene) == SCENE_OK && physics_init(&world, &scene) == PHYSICS_OK
              && test_add_root(&scene, &node, start)
              && test_physics_add(&world, &id, node, PHYSICS_SHAPE_SPHERE)
              && test_add_root(&scene, &box.node, centre)
              && physics_add(&world, &obstacle, box) == PHYSICS_OK;
    if (!test_check(ready, "riser setup"))
        return;
    physics_body_t *body = &world.bodies[id];
    body->on_ground = true;
    body->velocity_mps = attempt.velocity;
    body->motion = (physics_motion_t){
        .step_height_m = PHYSICS_TEST_STEP_LIMIT_M, .follow_ground = true, .own_friction = true
    };
    if (!test_check(physics_step(&world, NULL, PHYSICS_TEST_STEP_S) == PHYSICS_OK, "move"))
        return;
    vec3_t expected = attempt.velocity;
    expected.x = attempt.expected_vx;
    vec3_t delta = vec_scale(expected, PHYSICS_TEST_STEP_S);
    vec3_t p = scene.nodes[node].position;
    vec3_t v = body->velocity_mps;
    test_check(test_near(p.x, delta.x) && test_near(p.z, delta.z) &&
               test_near(p.y, attempt.expected_y + delta.y) && test_near(v.x, expected.x) &&
               test_near(v.y, expected.y) && test_near(v.z, expected.z), attempt.name);
}

static void test_physics_gravity(void)
{
    scene_t scene = {0};
    physics_world_t world = {0};
    size_t node = 0;
    size_t a = 0;
    size_t b = 0;
    bool ready = scene_init(&scene) == SCENE_OK && physics_init(&world, &scene) == PHYSICS_OK
              && test_add_root(&scene, &node, vec_zero())
              && test_physics_add(&world, &a, node, PHYSICS_SHAPE_SPHERE)
              && test_add_root(&scene, &node, vec_make(4, 0, 0))
              && test_physics_add(&world, &b, node, PHYSICS_SHAPE_SPHERE);
    if (!test_check(ready, "two gravity bodies"))
        return;
    world.bodies[a].motion.gravity_scale = 2;
    test_check(physics_step(&world, NULL, PHYSICS_TEST_STEP_S) == PHYSICS_OK &&
               test_near(world.bodies[a].velocity_mps.y, 2 * world.bodies[b].velocity_mps.y),
               "gravity belongs to one body");
    float delta = world.bodies[b].velocity_mps.y;
    test_check(physics_step(&world, NULL, PHYSICS_TEST_STEP_S) == PHYSICS_OK &&
               test_near(world.bodies[a].velocity_mps.y, 3 * delta),
               "one-step gravity request is consumed");
}

static void test_physics_stair(physics_shape_t shape, float height, bool ceiling)
{
    scene_t scene = {0};
    physics_world_t world = {0};
    size_t node = 0;
    size_t id = 0;
    size_t obstacle = 0;
    float half = height * PHYSICS_TEST_HALF;
    physics_desc_t box = {.shape = PHYSICS_SHAPE_AABB, .half_m = {1, half, 1}};
    vec3_t centre = vec_make(PHYSICS_TEST_STAIR_X_M, half, 0);
    bool ready = scene_init(&scene) == SCENE_OK && physics_init(&world, &scene) == PHYSICS_OK
              && test_add_root(&scene, &node, vec_make(0, PHYSICS_TEST_RADIUS_M, 0))
              && test_physics_add(&world, &id, node, shape)
              && test_add_root(&scene, &box.node, centre)
              && physics_add(&world, &obstacle, box) == PHYSICS_OK;
    if (ready && ceiling) {
        box.half_m = vec_make(1, 0.1f, 1);
        ready = test_add_root(&scene, &box.node, vec_make(0, 1.2f, 0))
             && physics_add(&world, &obstacle, box) == PHYSICS_OK;
    }
    if (!test_check(ready, "stair setup"))
        return;
    physics_body_t *body = &world.bodies[id];
    body->velocity_mps = vec_make(3, 0, 2);
    body->on_ground = true;
    body->motion = (physics_motion_t){
        .step_height_m = PHYSICS_TEST_STEP_LIMIT_M, .follow_ground = true, .own_friction = true
    };
    test_check(physics_step(&world, NULL, PHYSICS_TEST_STEP_S) == PHYSICS_OK, "stair motion");
    vec3_t p = scene.nodes[node].position;
    test_check(test_near(p.z, 2 * PHYSICS_TEST_STEP_S) && test_near(body->velocity_mps.z, 2),
               "step rejection preserves movement along the side");
    if (height > PHYSICS_TEST_STEP_LIMIT_M || ceiling)
        test_check(test_near(p.y, 0.5f) && p.x < 0.01f && !body->on_ground,
                   "a high step or low ceiling blocks without granting support");
    else
        test_check(test_near(p.y, 0.7f) && p.x > 0.01f && body->on_ground, "climb low step");
}

static bool test_physics_add(physics_world_t *world, size_t *out_body, size_t node,
                             physics_shape_t shape)
{
    float half = PHYSICS_TEST_RADIUS_M;
    physics_desc_t desc = {
        .node = node,
        .shape = shape,
        .radius_m = shape == PHYSICS_SHAPE_SPHERE ? PHYSICS_TEST_RADIUS_M : 0.0f,
        .half_m = vec_make(half, half, half),
        .inverse_mass = 1.0f,
        .friction = PHYSICS_TEST_FRICTION
    };

    return physics_add(world, out_body, desc) == PHYSICS_OK;
}

static void test_physics_drop(void)
{
    scene_t scene;
    physics_world_t world;
    terrain_t terrain = { .height_m = NULL };
    size_t node = 0;
    size_t body = 0;
    vec3_t position = vec_zero();
    bool grounded = false;
    bool stepped = true;

    bool built = scene_init(&scene) == SCENE_OK
              && physics_init(&world, &scene) == PHYSICS_OK
              && terrain_init_flat(&terrain, TERRAIN_MIN_GRID, PHYSICS_TEST_GROUND_CELL_M, 0.0f)
                 == TERRAIN_OK
              && test_add_root(&scene, &node, vec_make(0.0f, PHYSICS_TEST_DROP_Y, 0.0f))
              && test_physics_add(&world, &body, node, PHYSICS_SHAPE_SPHERE);
    if (!test_check(built, "drop setup")) {
        terrain_deinit(&terrain);
        return;
    }
    for (size_t step = 0; step < (size_t)PHYSICS_TEST_DROP_STEPS; step++)
        stepped = stepped && physics_step(&world, &terrain, PHYSICS_TEST_STEP_S) == PHYSICS_OK;
    test_check(stepped, "drop steps");
    test_check(scene_position(&scene, &position, node) == SCENE_OK, "drop position");
    test_check(physics_grounded(&world, &grounded, body) == PHYSICS_OK && grounded,
               "dropped sphere is grounded");
    test_check(test_near(position.y, PHYSICS_TEST_RADIUS_M), "sphere rests on the surface");
    terrain_deinit(&terrain);
}

static void test_physics_diagonal(void)
{
    float heights[] = {1, 0, 0, 1};
    terrain_t terrain = { .height_m = heights, .grid = 2, .cell_m = 8 };
    scene_t scene = {0};
    physics_world_t world = {0};
    size_t node = NN_NONE;
    size_t fixed = NN_NONE;
    size_t body = NN_NONE;
    vec3_t placed = vec_make(2, 0, 0);
    if (!test_check(physics_init(&world, &scene) == PHYSICS_OK &&
                    test_add_root(&scene, &node, vec_make(0, 0.5f, 0)) &&
                    test_physics_add(&world, &body, node, PHYSICS_SHAPE_SPHERE) &&
                    test_add_root(&scene, &fixed, placed), "terrain diagonal setup"))
        return;
    physics_desc_t box = { .node = fixed, .shape = PHYSICS_SHAPE_AABB,
                           .half_m = {0.5f, 0.5f, 0.5f}, .inverse_mass = 0 };
    if (!test_check(physics_add(&world, &body, box) == PHYSICS_OK &&
                    physics_step(&world, &terrain, PHYSICS_TEST_STEP_S) == PHYSICS_OK,
                    "step on mesh diagonal"))
        return;
    test_check(test_near_vec(scene.nodes[node].position, vec_make(0, 1.5f, 0)),
               "sphere rests on mesh diagonal above the bilinear sample");
    test_check(test_near_vec(scene.nodes[fixed].position, placed), "embedded static box stays put");
}

static void test_physics_steep_approach(void)
{
    float heights[] = {
        -4.5f, -1.5f, 1.5f, 4.5f,
        -4.5f, -1.5f, 1.5f, 4.5f,
        -4.5f, -1.5f, 1.5f, 4.5f,
        -4.5f, -1.5f, 1.5f, 4.5f
    };
    terrain_t terrain = {
        .height_m = heights, .grid = PHYSICS_TEST_SLOPE_GRID, .cell_m = PHYSICS_TEST_SLOPE_CELL_M
    };
    scene_t scene = {0};
    physics_world_t world = {0};
    size_t node = NN_NONE;
    size_t id = NN_NONE;
    vec3_t start = vec_make(0, PHYSICS_TEST_RADIUS_M, 0);
    if (!test_check(physics_init(&world, &scene) == PHYSICS_OK &&
                    test_add_root(&scene, &node, start) &&
                    test_physics_add(&world, &id, node, PHYSICS_SHAPE_SPHERE), "steep approach"))
        return;
    physics_body_t *body = &world.bodies[id];
    body->velocity_mps = vec_make(3, 0, 2);
    body->on_ground = true;
    body->motion = (physics_motion_t){
        .walkable_y = PHYSICS_TEST_WALKABLE_Y, .follow_ground = true, .own_friction = true
    };
    test_check(physics_step(&world, &terrain, PHYSICS_TEST_STEP_S) == PHYSICS_OK &&
               !body->on_ground && test_near_vec(body->velocity_mps, vec_make(0, 0, 2)),
               "steep contact preserves lateral speed without launching the walker");
}

static void test_physics_slope(void)
{
    /* The middle cell rises toward +X. The high left edge tips the smoothed normal
     * toward +X too, so following it would push the sphere into higher ground. */
    float heights[] = {
        6, 0, 2, 2,
        6, 0, 2, 2,
        6, 0, 2, 2,
        6, 0, 2, 2
    };
    terrain_t terrain = {
        .height_m = heights, .grid = PHYSICS_TEST_SLOPE_GRID, .cell_m = PHYSICS_TEST_SLOPE_CELL_M
    };
    scene_t scene = {0};
    physics_world_t world = {0};
    size_t node = NN_NONE;
    size_t body = NN_NONE;
    vec3_t position = vec_zero();
    bool grounded = false;
    float ground_m = 0;

    if (!test_check(physics_init(&world, &scene) == PHYSICS_OK &&
                    test_add_root(&scene, &node, vec_make(0, 1, 0)), "slope setup"))
        return;
    world.gravity_mps2 = vec_zero();
    physics_desc_t sphere = { .node = node, .shape = PHYSICS_SHAPE_SPHERE,
                              .radius_m = 1, .inverse_mass = 1 };
    if (!test_check(physics_add(&world, &body, sphere) == PHYSICS_OK &&
                    physics_step(&world, &terrain, PHYSICS_TEST_STEP_S) == PHYSICS_OK &&
                    scene_position(&scene, &position, node) == SCENE_OK, "slope step"))
        return;
    test_check(physics_grounded(&world, &grounded, body) == PHYSICS_OK && grounded,
               "sphere is grounded on slope");
    test_check(test_near(position.x, 0) && test_near(position.z, 0),
               "terrain correction keeps the sphere over its original point");
    test_check(terrain_surface_height(&terrain, &ground_m, position.x, position.z) == TERRAIN_OK &&
               test_near(position.y - sphere.radius_m, ground_m),
               "sphere bottom meets the mesh at its final position");
}

static void test_physics_stack(void)
{
    float heights[] = {0, 0, 0, 0};
    terrain_t terrain = { .height_m = heights, .grid = 2, .cell_m = 8 };
    scene_t scene = {0};
    physics_world_t world = {0};
    size_t lower = NN_NONE;
    size_t upper = NN_NONE;
    size_t body = NN_NONE;
    if (!test_check(physics_init(&world, &scene) == PHYSICS_OK &&
                    test_add_root(&scene, &lower, vec_make(0, 0.5f, 0)) &&
                    test_add_root(&scene, &upper, vec_make(0, 5, 0)) &&
                    test_physics_add(&world, &body, lower, PHYSICS_SHAPE_AABB) &&
                    test_physics_add(&world, &body, upper, PHYSICS_SHAPE_AABB), "stack setup"))
        return;
    for (size_t tick = 0; tick < PHYSICS_TEST_DROP_STEPS; tick++) {
        if (!test_check(physics_step(&world, &terrain, PHYSICS_TEST_STEP_S) == PHYSICS_OK &&
                        test_near(scene.nodes[lower].position.y, 0.5f),
                        "lower box stays above ground throughout impact"))
            return;
    }
    test_check(test_near(scene.nodes[upper].position.y, 0.5f + PHYSICS_TEST_SEPARATION_M) &&
               world.bodies[body].on_ground, "upper box settles on the lower box");
}

static void test_physics_uphill(void)
{
    float heights[] = {0, 8, 0, 8};
    terrain_t terrain = { .height_m = heights, .grid = 2, .cell_m = 8 };
    scene_t scene = {0};
    physics_world_t world = {0};
    size_t node = NN_NONE;
    size_t fixed = NN_NONE;
    size_t body = NN_NONE;
    if (!test_check(physics_init(&world, &scene) == PHYSICS_OK &&
                    test_add_root(&scene, &node, vec_make(0, 4.5f, 0)) &&
                    test_physics_add(&world, &body, node, PHYSICS_SHAPE_AABB) &&
                    test_add_root(&scene, &fixed, vec_make(-0.5f, 4.5f, 0)), "uphill setup"))
        return;
    physics_desc_t box = { .node = fixed, .shape = PHYSICS_SHAPE_AABB,
                           .half_m = {0.5f, 0.5f, 0.5f}, .inverse_mass = 0 };
    if (!test_check(physics_add(&world, &body, box) == PHYSICS_OK &&
                    physics_step(&world, &terrain, PHYSICS_TEST_STEP_S) == PHYSICS_OK,
                    "separate boxes uphill"))
        return;
    vec3_t position = scene.nodes[node].position;
    test_check(position.x > 0 && test_near(position.y, 4.5f + position.x),
               "sideways separation respects the new floor height");
}

static void test_physics_separate(physics_pair_t pair)
{
    scene_t scene;
    physics_world_t world;
    size_t node_a = 0;
    size_t node_b = 0;
    size_t body = 0;
    vec3_t pos_a = vec_zero();
    vec3_t pos_b = vec_zero();

    bool built = scene_init(&scene) == SCENE_OK
              && physics_init(&world, &scene) == PHYSICS_OK
              && test_add_root(&scene, &node_a, vec_zero())
              && test_add_root(&scene, &node_b, vec_make(PHYSICS_TEST_PAIR_X, 0.0f, 0.0f))
              && test_physics_add(&world, &body, node_a, pair.shape_a)
              && test_physics_add(&world, &body, node_b, pair.shape_b);
    if (!test_check(built, pair.name))
        return;
    world.gravity_mps2 = vec_zero();
    test_check(physics_step(&world, NULL, PHYSICS_TEST_STEP_S) == PHYSICS_OK, pair.name);
    scene_position(&scene, &pos_a, node_a);
    scene_position(&scene, &pos_b, node_b);
    test_check(pos_b.x - pos_a.x >= PHYSICS_TEST_SEPARATION_M, pair.name);
}

static void test_physics_manual_box(void)
{
    scene_t scene = {0};
    physics_world_t world = {0};
    size_t box = NN_NONE;
    size_t sphere = NN_NONE;
    mat4_t local = mat_translate(vec_make(10, 0, 0));
    bool built = physics_init(&world, &scene) == PHYSICS_OK
              && test_add_root(&scene, &box, vec_zero())
              && scene_set_local(&scene, box, local) == SCENE_OK
              && test_add_root(&scene, &sphere, vec_make(0.9f, 0, 0));
    if (!test_check(built, "manual box scene"))
        return;
    physics_desc_t obstacle = {
        .node = box, .shape = PHYSICS_SHAPE_AABB, .half_m = vec_make(1, 1, 1)
    };
    size_t body = NN_NONE;
    bool added = physics_add(&world, &body, obstacle) == PHYSICS_OK
              && test_physics_add(&world, &body, sphere, PHYSICS_SHAPE_SPHERE);
    if (!test_check(added, "box bodies"))
        return;
    world.gravity_mps2 = vec_zero();
    scene_update(&scene);
    physics_ray_t ray = { .delta = vec_make(12, 0, 0), .ignore_node = sphere };
    float fraction = 0;
    physics_status_t status = physics_cast_segment(&fraction, &world, ray);
    float face = fraction * ray.delta.x;
    if (!test_check(status == PHYSICS_OK && test_near(face, 9), "cast hits manual box at x=9"))
        return;
    vec3_t position = vec_zero();
    test_check(physics_step(&world, NULL, PHYSICS_TEST_STEP_S) == PHYSICS_OK &&
               scene_position(&scene, &position, sphere) == SCENE_OK && test_near(position.x, 0.9f),
               "no contact at the inactive TRS origin");
    test_check(scene_set_position(&scene, sphere, vec_make(face, 0, 0)) == SCENE_OK &&
               physics_step(&world, NULL, PHYSICS_TEST_STEP_S) == PHYSICS_OK &&
               scene_position(&scene, &position, sphere) == SCENE_OK &&
               test_near(face - position.x, 0.49f), "sphere separates at the hit face within slop");
}

static void test_physics_manual_motion(void)
{
    scene_t scene = {0};
    physics_world_t world = {0};
    size_t node = NN_NONE;
    size_t body = NN_NONE;
    vec3_t start = vec_make(4, 5, 6);
    mat4_t local = mat_from_trs(start, vec_make(0, 1, 0), vec_make(2, 3, 4));
    bool built = physics_init(&world, &scene) == PHYSICS_OK
              && test_add_root(&scene, &node, vec_up())
              && test_physics_add(&world, &body, node, PHYSICS_SHAPE_SPHERE)
              && physics_set_velocity(&world, body, vec_make(1, 1, -1)) == PHYSICS_OK
              && scene_set_local(&scene, node, local) == SCENE_OK;
    if (!test_check(built, "switch body to manual"))
        return;
    world.gravity_mps2 = vec_zero();
    bool stepped = physics_step(&world, NULL, 1) == PHYSICS_OK
                && physics_step(&world, NULL, 1) == PHYSICS_OK;
    if (!test_check(stepped, "step twice before scene update"))
        return;
    scene_update(&scene);
    mat4_t moved = scene.nodes[node].world;
    test_check(scene.nodes[node].pose == SCENE_POSE_MANUAL &&
               test_near_vec(mat_translation(moved), vec_make(6, 7, 4)),
               "manual motion accumulates");
    test_check(test_near_vec(mat_right(moved), mat_right(local)) &&
               test_near_vec(mat_up_axis(moved), mat_up_axis(local)) &&
               test_near_vec(mat_forward(moved), mat_forward(local)), "preserve manual basis");
    vec3_t position = vec_zero();
    test_check(scene_set_pose(&scene, node, SCENE_POSE_TRS) == SCENE_OK &&
               physics_step(&world, NULL, 1) == PHYSICS_OK &&
               scene_position(&scene, &position, node) == SCENE_OK &&
               test_near_vec(position, vec_make(1, 2, -1)), "resume from the stored TRS position");
}

static void test_physics_errors(void)
{
    scene_t scene;
    physics_world_t world;
    size_t root = 0;
    size_t child = 0;
    size_t body = 0;
    size_t added = 0;
    bool grounded = false;

    bool built = scene_init(&scene) == SCENE_OK
              && physics_init(&world, &scene) == PHYSICS_OK
              && test_add_root(&scene, &root, vec_zero())
              && scene_add(&scene, &child, root) == SCENE_OK;
    if (!test_check(built, "physics error setup"))
        return;
    physics_desc_t vacant = { .node = scene.count };
    test_check(physics_add(&world, &body, vacant) == PHYSICS_ERR_SCENE, "reject vacant node");
    test_check(physics_init(NULL, &scene) == PHYSICS_ERR_ARG, "init null");
    test_check(physics_step(NULL, NULL, PHYSICS_TEST_STEP_S) == PHYSICS_ERR_ARG, "step null");
    test_check(physics_grounded(&world, &grounded, 0) == PHYSICS_ERR_BOUNDS, "unknown body");
    test_check(physics_set_velocity(&world, 0, vec_zero()) == PHYSICS_ERR_BOUNDS,
               "velocity of unknown body");
    if (test_check(test_physics_add(&world, &body, child, PHYSICS_SHAPE_SPHERE), "child body"))
        test_check(physics_step(&world, NULL, PHYSICS_TEST_STEP_S) == PHYSICS_ERR_SCENE,
                   "a parented body cannot step");
    if (!test_check(physics_init(&world, &scene) == PHYSICS_OK, "physics reinit"))
        return;
    for (size_t idx = 0; idx < (size_t)PHYSICS_MAX_BODIES; idx++) {
        if (test_physics_add(&world, &body, root, PHYSICS_SHAPE_SPHERE))
            added += 1;
    }
    test_check(added == (size_t)PHYSICS_MAX_BODIES, "world fills to capacity");
    test_check(!test_physics_add(&world, &body, root, PHYSICS_SHAPE_SPHERE), "world full");
    test_check(physics_remove(&world, 0) == PHYSICS_OK, "release first body");
    test_check(physics_remove(&world, 0) == PHYSICS_ERR_BOUNDS, "vacant body rejected");
    test_check(physics_step(&world, NULL, PHYSICS_TEST_STEP_S) == PHYSICS_OK, "skip vacant body");
    test_check(test_physics_add(&world, &body, root, PHYSICS_SHAPE_SPHERE) && body == 0,
               "reuse first body without moving other bodies");
}

static void test_physics_reference(void)
{
    physics_world_t world = {0};
    scene_t scene = {0};
    size_t node = NN_NONE;
    if (!test_check(scene_add(&scene, &node, NN_NONE) == SCENE_OK &&
                    physics_init(&world, &scene) == PHYSICS_OK, "body reference setup"))
        return;
    physics_desc_t desc = { .node = node };
    size_t slot = NN_NONE;
    nn_ref_t ref = {0};
    size_t resolved = NN_NONE;
    test_check(physics_resolve_ref(&world, &resolved, ref) == PHYSICS_ERR_BOUNDS,
               "unissued reference is invalid");
    if (!test_check(physics_add(&world, &slot, desc) == PHYSICS_OK &&
                    physics_capture_ref(&world, &ref, slot) == PHYSICS_OK, "capture body"))
        return;
    test_check(physics_resolve_ref(&world, &resolved, ref) == PHYSICS_OK && resolved == slot,
               "resolve live body");
    nn_ref_t other = {0};
    test_check(scene_capture_ref(&scene, &other, node) == SCENE_OK, "capture matching node slot");
    test_check(physics_resolve_ref(&world, &resolved, other) == PHYSICS_ERR_STALE,
               "a node reference cannot resolve a body at the same index");
    resolved = NN_NONE;
    test_check(physics_remove(&world, slot) == PHYSICS_OK, "remove captured body");
    test_check(physics_resolve_ref(&world, &resolved, ref) == PHYSICS_ERR_STALE,
               "removed body is stale");
    test_check(physics_add(&world, &slot, desc) == PHYSICS_OK && slot == ref.slot,
               "reuse body slot");
    test_check(physics_resolve_ref(&world, &resolved, ref) == PHYSICS_ERR_STALE,
               "replacement rejects previous body");
    test_check(physics_capture_ref(&world, &ref, slot) == PHYSICS_OK, "capture replacement");
    test_check(physics_init(&world, &scene) == PHYSICS_OK, "reset graph");
    test_check(physics_add(&world, &slot, desc) == PHYSICS_OK, "add after reset");
    test_check(physics_resolve_ref(&world, &resolved, ref) == PHYSICS_ERR_STALE &&
               resolved == NN_NONE, "reset invalidates body without changing output");
}

static void test_physics_stale_node(void)
{
    scene_t scene = {0};
    physics_world_t world = {0};
    size_t node = NN_NONE;
    size_t body = NN_NONE;
    if (!test_check(scene_add(&scene, &node, NN_NONE) == SCENE_OK &&
                    physics_init(&world, &scene) == PHYSICS_OK &&
                    test_physics_add(&world, &body, node, PHYSICS_SHAPE_SPHERE),
                    "body retains a node reference"))
        return;
    if (!test_check(scene_remove(&scene, node) == SCENE_OK &&
                    scene_add(&scene, &node, NN_NONE) == SCENE_OK, "replace collider node"))
        return;
    test_check(physics_step(&world, NULL, PHYSICS_TEST_STEP_S) == PHYSICS_ERR_SCENE,
               "stale body cannot move the new node");
    float fraction = 1;
    physics_ray_t ray = { .ignore_node = NN_NONE };
    test_check(physics_cast_segment(&fraction, &world, ray) == PHYSICS_ERR_SCENE,
               "stale body cannot intersect the new node");
}
