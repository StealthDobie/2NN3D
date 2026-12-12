/* test_camera.c: chase attach, free detach, boom limits, and lens checks. */

#include <assert.h>

#include "nn3d/camera.h"
#include "nn3d/replay.h"
#include "test.h"

static const float CAMERA_TEST_DISTANCE_M = 5.0f;
static const float CAMERA_TEST_HEIGHT_M = 2.0f;
static const float CAMERA_TEST_BOOM_MAX_RAD = 1.0f;
static const float CAMERA_TEST_BOOM_PER_PX = 0.01f;
static const float CAMERA_TEST_BIG_PX = 10000.0f;
static const float CAMERA_TEST_TARGET_MPS = 8.0f;
static const float CAMERA_TEST_STEP_S = 1.0f / 60.0f;
static const float CAMERA_TEST_EARLY_ALPHA = 0.05f;
static const float CAMERA_TEST_MIDPOINT = 0.5f;
static const vec3_t CAMERA_TEST_DIAGONAL_TARGET = {0.5f, 1.5f, 0};

static const camera_cfg_t CAMERA_TEST_CFG = {
    .lens = { .fov_y_rad = 1.0f, .near_m = 0.1f, .far_m = 100.0f },
    .chase = {
        .distance_m = 5.0f,
        .height_m = 2.0f,
        .look_height_m = 0.0f,
        .boom_min_rad = 0.0f,
        .boom_max_rad = 1.0f,
        .clearance_m = 0.12f,
        .min_length_m = 0.65f,
        .terrain_samples = 128,
        .extension_s = 1,
        .boom_per_px = 0.01f
    }
};

/* Owns a scene with one removable box between a target and its nominal eye. */
typedef struct {
    scene_t scene;
    physics_world_t world;
    camera_t camera;
    size_t prop;
    size_t eye;
    size_t body;
    physics_desc_t box;
} camera_test_rig_t;

/* Places the target, eye and box. Returns false if any setup call fails. */
static bool test_camera_build_rig(camera_test_rig_t *rig);

/* Checks that a newly encountered wall can shorten the boom below its overlap fallback. */
static void test_camera_near_wall(void);

/* The displayed eye must stop at the displayed wall when the target moves away. */
static void test_camera_interpolated_wall(float wall_motion_m);

/* A raised mesh diagonal obstructs the boom above the bilinear surface. */
static void test_camera_diagonal(void);

/* A shortened eye can be under the mesh between two full-boom samples. */
static void test_camera_partial_boom(void);

/* A chase camera sits on the boom behind its target and survives detach. */
static void test_camera_chase(void);

/* The boom stays inside the configured limits. */
static void test_camera_boom_limits(void);

/* Bad lenses, limits, and pointers are rejected. */
static void test_camera_errors(void);

/* A rise between the target and the nominal eye shortens the boom. */
static void test_camera_ridge(void);

/* A prop blocks the boom until removed. The target never blocks its own camera. */
static void test_camera_obstacles(void);

/* A sensor can report an overlap but must never shorten the camera boom. */
static void test_camera_trigger(void);

/* Terrain inside the body fallback distance still stops the eye, including a buried target. */
static void test_camera_near_ground(void);

/* Replacing either member of a camera binding leaves the new node untouched. */
static void test_camera_stale_binding(void);

/* Measures the actual local pose during recovery after removing a blocking body. */
static void test_camera_extension(size_t frames);

/* Samples the same simulation with its chase camera at two points in frame-time recovery. */
static void test_camera_replay_hash(void);

void test_camera_run(void)
{
    test_camera_replay_hash();
    test_camera_extension(30);
    test_camera_extension(120);
    test_camera_near_wall();
    test_camera_interpolated_wall(0);
    test_camera_interpolated_wall(1);
    test_camera_diagonal();
    test_camera_partial_boom();
    test_camera_near_ground();
    test_camera_stale_binding();
    test_camera_chase();
    test_camera_boom_limits();
    test_camera_errors();
    test_camera_ridge();
    test_camera_obstacles();
    test_camera_trigger();
}

static void test_camera_chase(void)
{
    scene_t scene;
    camera_t camera;
    size_t target = 0;
    size_t node = 0;
    vec3_t at = vec_make(1.0f, 0.0f, 1.0f);
    vec3_t behind = vec_make(1.0f, CAMERA_TEST_HEIGHT_M, 1.0f + CAMERA_TEST_DISTANCE_M);
    vec3_t world = vec_zero();

    if (!test_check(scene_init(&scene) == SCENE_OK, "camera scene"))
        return;
    if (!test_check(camera_init(&camera, CAMERA_TEST_CFG) == CAMERA_OK, "camera init"))
        return;
    if (!test_check(test_add_root(&scene, &target, at), "camera target"))
        return;
    if (!test_check(scene_add(&scene, &node, NN_NONE) == SCENE_OK, "camera node"))
        return;
    test_check(camera_attach(&camera, &scene, node, target) == CAMERA_OK, "camera attach");
    scene_update(&scene);
    test_check(scene_world_position(&scene, &world, node) == SCENE_OK, "chase world");
    test_check(test_near_vec(world, behind), "chase camera sits on the boom");
    test_check(camera_detach(&camera, &scene) == CAMERA_OK, "camera detach");
    scene_update(&scene);
    test_check(scene_world_position(&scene, &world, node) == SCENE_OK, "free world");
    test_check(test_near_vec(world, behind), "detach keeps the world position");
    test_check(nn_ref_is_none(camera.follow), "detached camera follows nothing");
}

static void test_camera_boom_limits(void)
{
    camera_t camera;

    if (!test_check(camera_init(&camera, CAMERA_TEST_CFG) == CAMERA_OK, "camera init"))
        return;
    test_check(camera_add_boom(&camera, 1.0f) == CAMERA_OK, "add boom");
    test_check(test_near(camera.boom_rad, CAMERA_TEST_BOOM_PER_PX), "boom follows pixels");
    camera_add_boom(&camera, CAMERA_TEST_BIG_PX);
    test_check(test_near(camera.boom_rad, CAMERA_TEST_BOOM_MAX_RAD), "boom stops at max");
    camera_add_boom(&camera, -CAMERA_TEST_BIG_PX);
    test_check(test_near(camera.boom_rad, 0.0f), "boom stops at min");
}

static void test_camera_errors(void)
{
    scene_t scene;
    camera_t camera;
    camera_cfg_t bad = CAMERA_TEST_CFG;
    mat4_t out = mat_identity();

    bad.lens.far_m = bad.lens.near_m;
    test_check(camera_init(&camera, bad) == CAMERA_ERR_ARG, "far must exceed near");
    bad = CAMERA_TEST_CFG;
    bad.chase.boom_min_rad = bad.chase.boom_max_rad + 1.0f;
    test_check(camera_init(&camera, bad) == CAMERA_ERR_ARG, "boom limits must be ordered");
    test_check(camera_init(NULL, CAMERA_TEST_CFG) == CAMERA_ERR_ARG, "init null");
    if (!test_check(camera_init(&camera, CAMERA_TEST_CFG) == CAMERA_OK, "camera init"))
        return;
    if (!test_check(scene_init(&scene) == SCENE_OK, "camera scene"))
        return;
    test_check(camera_update(&camera, &scene) == CAMERA_ERR_ARG, "update before attach");
    test_check(camera_detach(&camera, &scene) == CAMERA_ERR_ARG, "detach before attach");
    test_check(camera_projection(&camera, &out, 0.0f) != CAMERA_OK, "zero aspect rejected");
}

static void test_camera_ridge(void)
{
    enum { GRID = 9, RIDGE = 6 };
    scene_t scene = {0};
    camera_t camera = {0};
    size_t root = 0;
    size_t eye = 0;
    if (!test_check(test_add_root(&scene, &root, vec_up()) &&
                    scene_add(&scene, &eye, root) == SCENE_OK &&
                    camera_init(&camera, CAMERA_TEST_CFG) == CAMERA_OK &&
                    camera_attach(&camera, &scene, eye, root) == CAMERA_OK, "ridge camera"))
        return;
    scene_update(&scene);
    float heights[GRID * GRID] = {0};
    for (size_t x = 0; x < GRID; x++)
        heights[RIDGE * GRID + x] = 4;
    terrain_t terrain = { .height_m = heights, .grid = GRID, .cell_m = 1 };
    test_check(camera_update_obstructed(&camera, &scene, &terrain, NULL) == CAMERA_OK,
               "probe ridge");
    scene_update(&scene);
    vec3_t position = mat_translation(scene.nodes[eye].world);
    float ground = 0;
    test_check(terrain_height(&terrain, &ground, position.x, position.z) == TERRAIN_OK,
               "sample at shortened eye");
    test_check(position.z > 0 && position.z < 2 && position.y > ground, "above near side of rise");
}

static void test_camera_obstacles(void)
{
    scene_t scene = {0};
    physics_world_t world = {0};
    camera_t camera = {0};
    size_t root = 0;
    size_t eye = 0;
    size_t prop = 0;
    if (!test_check(test_add_root(&scene, &root, vec_zero()) &&
                    scene_add(&scene, &eye, root) == SCENE_OK &&
                    test_add_root(&scene, &prop, vec_make(0, 1, 2)) &&
                    camera_init(&camera, CAMERA_TEST_CFG) == CAMERA_OK &&
                    camera_attach(&camera, &scene, eye, root) == CAMERA_OK &&
                    physics_init(&world, &scene) == PHYSICS_OK, "prop camera"))
        return;
    scene_update(&scene);
    size_t body = NN_NONE;
    physics_desc_t target = { .node = root, .shape = PHYSICS_SHAPE_SPHERE, .radius_m = 2 };
    test_check(physics_add(&world, &body, target) == PHYSICS_OK, "attach target collider");
    physics_desc_t obstacle = { .node = prop, .shape = PHYSICS_SHAPE_AABB, .half_m = {1, 1, 1} };
    test_check(physics_add(&world, &body, obstacle) == PHYSICS_OK, "add boom obstacle");
    test_check(camera_update_obstructed(&camera, &scene, NULL, &world) == CAMERA_OK, "blocked");
    scene_update(&scene);
    float shortened = mat_translation(scene.nodes[eye].world).z;
    test_check(shortened > 0 && shortened < 1, "eye stays in front of prop");
    test_check(physics_remove(&world, body) == PHYSICS_OK, "remove boom obstacle");
    test_check(camera_update_obstructed(&camera, &scene, NULL, &world) == CAMERA_OK, "clear");
    scene_update(&scene);
    test_check(test_near(mat_translation(scene.nodes[eye].world).z, CAMERA_TEST_DISTANCE_M),
               "full extension ignores target collider");
    obstacle.shape = PHYSICS_SHAPE_SPHERE;
    obstacle.radius_m = 0.5f;
    test_check(physics_add(&world, &body, obstacle) == PHYSICS_OK, "add sphere obstacle");
    test_check(camera_update_obstructed(&camera, &scene, NULL, &world) == CAMERA_OK, "sphere hit");
    scene_update(&scene);
    float sphere_z = mat_translation(scene.nodes[eye].world).z;
    test_check(sphere_z > shortened && sphere_z < 2, "sphere contact shortens boom");
    scene_set_position(&scene, prop, vec_zero());
    scene_update(&scene);
    camera_status_t inside = camera_update_obstructed(&camera, &scene, NULL, &world);
    test_check(inside == CAMERA_OK, "inside sphere");
    scene_update(&scene);
    vec3_t offset = mat_translation(scene.nodes[eye].world);
    test_check(test_near(vec_length(offset), CAMERA_TEST_CFG.chase.min_length_m),
               "overlapping obstacle preserves minimum eye distance");
}

static bool test_camera_build_rig(camera_test_rig_t *rig)
{
    assert(rig != NULL);
    size_t root = NN_NONE;
    if (scene_init(&rig->scene) != SCENE_OK ||
        !test_add_root(&rig->scene, &root, vec_zero()) ||
        scene_add(&rig->scene, &rig->eye, root) != SCENE_OK ||
        !test_add_root(&rig->scene, &rig->prop, vec_make(0, 1, 2)) ||
        camera_init(&rig->camera, CAMERA_TEST_CFG) != CAMERA_OK ||
        camera_attach(&rig->camera, &rig->scene, rig->eye, root) != CAMERA_OK ||
        physics_init(&rig->world, &rig->scene) != PHYSICS_OK)
        return false;
    rig->box = (physics_desc_t){
        .node = rig->prop, .shape = PHYSICS_SHAPE_AABB, .half_m = {1, 1, 1}
    };
    scene_update(&rig->scene);
    return physics_add(&rig->world, &rig->body, rig->box) == PHYSICS_OK;
}

static void test_camera_extension(size_t frames)
{
    /* Rebuild the same rig for both frame rates. A nested rig can exceed the Wasm stack. */
    static camera_test_rig_t rig;
    if (!test_check(test_camera_build_rig(&rig), "extension setup"))
        return;
    camera_obstacles_t obstacles = { .world = &rig.world };
    camera_status_t status = camera_step_chase(&rig.camera, &rig.scene, obstacles, 0);
    if (!test_check(status == CAMERA_OK, "new obstruction pulls the camera in at zero time"))
        return;
    float start = mat_translation(rig.scene.nodes[rig.eye].local).z;
    test_check(start > 0 && start < 1, "boom is in front of the obstacle");
    test_check(physics_remove(&rig.world, rig.body) == PHYSICS_OK, "clear camera path");
    float step_s = 0.5f / (float)frames;
    for (size_t i = 0; i < frames; i++) {
        status = camera_step_chase(&rig.camera, &rig.scene, obstacles, step_s);
        test_check(status == CAMERA_OK, "extend at frame rate");
    }
    float halfway = start + CAMERA_TEST_DISTANCE_M * 0.5f;
    test_check(test_near(mat_translation(rig.scene.nodes[rig.eye].local).z, halfway),
               "timed midpoint");
    status = camera_step_chase(&rig.camera, &rig.scene, obstacles, 1);
    test_check(status == CAMERA_OK, "finish extension");
    test_check(test_near(mat_translation(rig.scene.nodes[rig.eye].local).z, CAMERA_TEST_DISTANCE_M),
               "reaches the exact clear endpoint without overshoot");

}

static void test_camera_near_wall(void)
{
    camera_test_rig_t rig = {0};
    if (!test_check(test_camera_build_rig(&rig), "near wall setup"))
        return;
    if (!test_check(scene_set_position(&rig.scene, rig.prop, vec_make(0, 1, 1.35f)) == SCENE_OK,
                    "move wall near the target"))
        return;
    scene_update(&rig.scene);
    camera_obstacles_t obstacles = { .world = &rig.world };
    camera_status_t status = camera_step_chase(&rig.camera, &rig.scene, obstacles, 0);
    test_check(status == CAMERA_OK, "new wall retracts instantly");
    vec3_t eye = mat_translation(rig.scene.nodes[rig.eye].local);
    test_check(eye.z > 0 && eye.z <= 0.35f && vec_length(eye) < CAMERA_TEST_CFG.chase.min_length_m,
               "near obstacle takes precedence over the overlap fallback");
}

static void test_camera_interpolated_wall(float wall_motion_m)
{
    /* Keep both graphs off the WebAssembly stack. Setup resets the rig for each case. */
    static camera_test_rig_t rig;
    static scene_t presentation;
    if (!test_check(test_camera_build_rig(&rig), "interpolated wall setup"))
        return;
    vec3_t wall = vec_make(0, 1, rig.camera.cfg.chase.distance_m * CAMERA_TEST_MIDPOINT);
    vec3_t target = vec_make(0, 0, -CAMERA_TEST_TARGET_MPS * CAMERA_TEST_STEP_S);
    if (!test_check(scene_set_position(&rig.scene, rig.prop, wall) == SCENE_OK &&
                    scene_snapshot(&rig.scene) == SCENE_OK &&
                    scene_set_position(&rig.scene, rig.camera.follow.slot, target) == SCENE_OK,
                    "move target one tick away from wall"))
        return;
    wall.z += wall_motion_m;
    if (!test_check(scene_set_position(&rig.scene, rig.prop, wall) == SCENE_OK, "wall motion"))
        return;
    scene_update(&rig.scene);
    camera_obstacles_t obstacles = { .world = &rig.world };
    if (!test_check(camera_step_chase(&rig.camera, &rig.scene, obstacles, 0) == CAMERA_OK,
                    "fit boom to simulation"))
        return;
    scene_update(&rig.scene);
    float extension = rig.camera.extension;
    vec3_t simulated = mat_translation(rig.scene.nodes[rig.eye].world);
    if (!test_check(scene_interpolate(&rig.scene, &presentation, CAMERA_TEST_EARLY_ALPHA)
                    == SCENE_OK, "interpolate near start of tick"))
        return;
    float front = mat_translation(presentation.nodes[rig.prop].world).z - rig.box.half_m.z;
    test_check(mat_translation(presentation.nodes[rig.eye].world).z > front,
               "unadjusted eye intersects the wall");
    test_check(camera_clamp_chase(&rig.camera, &presentation, obstacles) == CAMERA_OK,
               "fit boom to displayed poses");
    vec3_t eye = mat_translation(presentation.nodes[rig.eye].world);
    test_check(test_near(eye.z, front - rig.camera.cfg.chase.clearance_m),
               "displayed eye keeps its clearance from the displayed wall");
    test_check(rig.camera.extension == extension &&
               test_near_vec(mat_translation(rig.scene.nodes[rig.eye].world), simulated),
               "display adjustment leaves simulation and extension unchanged");
}

static void test_camera_diagonal(void)
{
    camera_test_rig_t rig = {0};
    if (!test_check(test_camera_build_rig(&rig), "mesh diagonal setup"))
        return;
    float heights[] = {0, 0, 0, 0, 0, 0, 0, 0, 4};
    terrain_t terrain = { .height_m = heights, .grid = 3, .cell_m = 1 };
    camera_obstacles_t obstacles = { .terrain = &terrain };
    size_t target = rig.camera.follow.slot;
    vec3_t start = CAMERA_TEST_DIAGONAL_TARGET;
    if (!test_check(scene_set_position(&rig.scene, target, start) == SCENE_OK,
                    "aim across raised diagonal"))
        return;
    scene_update(&rig.scene);
    test_check(camera_step_chase(&rig.camera, &rig.scene, obstacles, 0) == CAMERA_OK,
               "probe raised diagonal");
    scene_update(&rig.scene);
    vec3_t eye = mat_translation(rig.scene.nodes[rig.eye].world);
    test_check(eye.z > 0 && eye.z < 0.5f && eye.y > 4 * eye.z + rig.camera.cfg.chase.clearance_m,
               "eye remains above the near triangle");
    /* At this midpoint, the mesh is at 2 m and the bilinear surface is at 1 m. */
    start.z = start.x;
    test_check(scene_set_position(&rig.scene, target, start) == SCENE_OK,
               "place target under the diagonal");
    scene_update(&rig.scene);
    test_check(camera_step_chase(&rig.camera, &rig.scene, obstacles, 0) == CAMERA_OK &&
               rig.camera.extension == 0, "diagonal above target leaves no clear segment");
}

static void test_camera_partial_boom(void)
{
    /* The two scene graphs together exceed the WebAssembly test stack. */
    static camera_test_rig_t rig;
    static scene_t view;
    if (!test_check(test_camera_build_rig(&rig), "partial boom setup"))
        return;
    /* Full-boom samples are 1.25 m apart. A wall places the eye on the 0.5 m diagonal,
     * where the ground is at 2 m and the uncorrected eye would be at 1.7 m. */
    rig.camera.cfg.chase.terrain_samples = 4;
    float heights[] = {0, 0, 0, 0, 0, 0, 0, 0, 4};
    terrain_t terrain = { .height_m = heights, .grid = 3, .cell_m = 1 };
    size_t target = rig.camera.follow.slot;
    camera_obstacles_t obstacles = { .world = &rig.world };
    vec3_t start = CAMERA_TEST_DIAGONAL_TARGET;
    float wall_z_m = start.x + rig.box.half_m.z + rig.camera.cfg.chase.clearance_m;
    vec3_t wall = vec_make(0, 1, wall_z_m);
    if (!test_check(scene_set_position(&rig.scene, target, start) == SCENE_OK &&
                    scene_set_position(&rig.scene, rig.prop, wall) == SCENE_OK,
                    "set partial boom endpoints"))
        return;
    scene_update(&rig.scene);
    if (!test_check(camera_step_chase(&rig.camera, &rig.scene, obstacles, 0) == CAMERA_OK &&
                    test_near(rig.camera.extension, 0.1f), "wall alone shortens the boom"))
        return;
    obstacles = (camera_obstacles_t){ .terrain = &terrain };
    test_check(scene_interpolate(&rig.scene, &view, 1) == SCENE_OK &&
               camera_clamp_chase(&rig.camera, &view, obstacles) == CAMERA_OK &&
               test_near(mat_translation(view.nodes[rig.eye].world).z, 0) &&
               test_near(rig.camera.extension, 0.1f), "displayed eye checks its actual endpoint");
    test_check(camera_step_chase(&rig.camera, &rig.scene, obstacles, 0) == CAMERA_OK &&
               rig.camera.extension == 0, "recovering eye checks its actual endpoint");
    obstacles.world = &rig.world;
    test_check(camera_step_chase(&rig.camera, &rig.scene, obstacles, 1) == CAMERA_OK &&
               rig.camera.extension == 0, "wall-limited eye also respects terrain");
}

static void test_camera_stale_binding(void)
{
    scene_t scene = {0};
    camera_t camera = {0};
    size_t eye = NN_NONE;
    size_t target = NN_NONE;
    if (!test_check(scene_add(&scene, &target, NN_NONE) == SCENE_OK &&
                    scene_add(&scene, &eye, target) == SCENE_OK &&
                    camera_init(&camera, CAMERA_TEST_CFG) == CAMERA_OK &&
                    camera_attach(&camera, &scene, eye, target) == CAMERA_OK, "bind camera"))
        return;
    if (!test_check(scene_set_parent(&scene, eye, NN_NONE) == SCENE_OK &&
                    scene_remove(&scene, target) == SCENE_OK &&
                    scene_add(&scene, &target, NN_NONE) == SCENE_OK, "replace target"))
        return;
    test_check(camera_update(&camera, &scene) == CAMERA_ERR_SCENE, "reject replacement target");
    if (!test_check(camera_attach(&camera, &scene, eye, target) == CAMERA_OK &&
                    scene_remove(&scene, eye) == SCENE_OK &&
                    scene_add(&scene, &eye, NN_NONE) == SCENE_OK, "replace eye"))
        return;
    mat4_t view = mat_identity();
    test_check(camera_view(&camera, &scene, &view) == CAMERA_ERR_SCENE, "reject replacement eye");
    test_check(camera_detach(&camera, &scene) == CAMERA_ERR_SCENE, "never move a replacement eye");
}

static void test_camera_near_ground(void)
{
    enum { GRID = 9, CENTER = GRID / 2 };
    camera_test_rig_t rig = {0};
    if (!test_check(test_camera_build_rig(&rig), "close terrain setup"))
        return;
    float heights[GRID * GRID] = {0};
    heights[CENTER * GRID + CENTER] = -1;
    heights[(CENTER + 1) * GRID + CENTER] = 4;
    terrain_t terrain = { .height_m = heights, .grid = GRID, .cell_m = 1 };
    camera_obstacles_t obstacles = { .terrain = &terrain };
    camera_status_t status = camera_step_chase(&rig.camera, &rig.scene, obstacles, 0);
    test_check(status == CAMERA_OK, "close slope");
    vec3_t eye = mat_translation(rig.scene.nodes[rig.eye].local);
    float ground = 0;
    test_check(terrain_height(&terrain, &ground, eye.x, eye.z) == TERRAIN_OK, "ground at eye");
    test_check(eye.z > 0 && vec_length(eye) < CAMERA_TEST_CFG.chase.min_length_m &&
               eye.y >= ground + CAMERA_TEST_CFG.chase.clearance_m, "eye stays above near ground");
    heights[CENTER * GRID + CENTER] = 1;
    status = camera_step_chase(&rig.camera, &rig.scene, obstacles, 0);
    test_check(status == CAMERA_OK && test_near_vec(mat_translation(rig.scene.nodes[rig.eye].local),
                                                    vec_zero()), "buried target holds zero boom");
}

static void test_camera_replay_hash(void)
{
    camera_test_rig_t rig = {0};
    if (!test_check(test_camera_build_rig(&rig), "replay chase setup"))
        return;
    camera_obstacles_t obstacles = { .world = &rig.world };
    nn_ref_t simulation[] = {rig.camera.follow, rig.world.bodies[rig.body].node};
    if (!test_check(camera_step_chase(&rig.camera, &rig.scene, obstacles, 0) == CAMERA_OK &&
                    scene_set_position(&rig.scene, rig.prop, vec_make(9, 1, 2)) == SCENE_OK,
                    "retract camera and move obstruction aside"))
        return;
    scene_update(&rig.scene);
    uint64_t full = 0;
    uint64_t selected = 0;
    uint64_t hash = 0;
    test_check(replay_hash(&rig.world, &full) == REPLAY_OK &&
               replay_hash_nodes(&rig.world, &selected, simulation, 2) == REPLAY_OK,
               "hash before camera extension");
    float before = rig.camera.extension;
    test_check(camera_step_chase(&rig.camera, &rig.scene, obstacles, 0.125f) == CAMERA_OK &&
               rig.camera.extension > before, "frame time advances the camera without a tick");
    test_check(replay_hash(&rig.world, &hash) == REPLAY_OK && hash != full,
               "full-scene hash includes the frame-driven camera");
    test_check(replay_hash_nodes(&rig.world, &hash, simulation, 2) == REPLAY_OK && hash == selected,
               "simulation hash survives camera extension");
}

static void test_camera_trigger(void)
{
    scene_t scene = {0};
    physics_world_t world = {0};
    camera_t camera = {0};
    size_t root = NN_NONE;
    size_t eye = NN_NONE;
    size_t prop = NN_NONE;
    size_t body = NN_NONE;
    if (!test_check(test_add_root(&scene, &root, vec_zero()) &&
                    scene_add(&scene, &eye, root) == SCENE_OK &&
                    test_add_root(&scene, &prop, vec_make(0, 1, 2)) &&
                    camera_init(&camera, CAMERA_TEST_CFG) == CAMERA_OK &&
                    camera_attach(&camera, &scene, eye, root) == CAMERA_OK &&
                    physics_init(&world, &scene) == PHYSICS_OK, "trigger camera"))
        return;
    physics_desc_t trigger = {
        .node = prop, .shape = PHYSICS_SHAPE_AABB, .half_m = {1, 1, 1}, .trigger = true
    };
    scene_update(&scene);
    if (!test_check(physics_add(&world, &body, trigger) == PHYSICS_OK &&
                    camera_update_obstructed(&camera, &scene, NULL, &world) == CAMERA_OK,
                    "camera trigger setup"))
        return;
    scene_update(&scene);
    test_check(test_near(mat_translation(scene.nodes[eye].world).z, CAMERA_TEST_DISTANCE_M),
               "trigger volumes never obstruct the boom");
}
