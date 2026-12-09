/* demo.c: loads the drive scene and steps the player, props, and chase camera. */

#include <assert.h>
#include <string.h>

#include "demo.h"
#include "nn3d/id.h"
#include "nn3d/mesh_gpu.h"
#include "nn3d/path.h"

enum {
    DEMO_AXIS_BINDS = 7,
    DEMO_EDGE_BINDS = 5
};

static const float DEMO_DUST_SIZE_M = 0.13f;
static const float DEMO_DUST_PERIOD_S = 0.06f;
static const float DEMO_DUST_LIFE_S = 0.65f;
static const float DEMO_DUST_GRAVITY = -2.0f;
static const float DEMO_DUST_SPEED_MIN = 0.6f;
static const float DEMO_PLAYER_X = 0.0f;
static const float DEMO_PLAYER_Z = 16.0f;
static const float DEMO_PLAYER_RADIUS_M = 0.55f;
static const float DEMO_CRATE_HALF_M = 0.5f;
static const float DEMO_MAX_SPEED_MPS = 8.0f;
static const float DEMO_TERRAIN_CELL_M = 1.0f;
static const float DEMO_HEIGHT_SCALE_M = 6.0f;
static const float DEMO_FRICTION = 0.45f;
static const float DEMO_PUSH_RESTITUTION = 0.05f;
static const float DEMO_UNIT_MASS = 1.0f;
static const float DEMO_MAST_Y = 0.31f;
static const float DEMO_MAST_Z = -0.45f;
static const float DEMO_MAST_SCALE = 0.12f;

static const camera_cfg_t DEMO_CAMERA = {
    .lens = { .fov_y_rad = 1.0f, .near_m = 0.1f, .far_m = 250.0f },
    .chase = {
        .distance_m = 6.5f,
        .height_m = 1.8f,
        .look_height_m = 0.9f,
        .boom_min_rad = 0.15f,
        .boom_max_rad = 1.15f,
        .boom_per_px = 0.004f
    }
};

static const control_actions_t DEMO_CONTROL_ACTIONS = {
    .forward = DEMO_ACTION_FORWARD,
    .strafe = DEMO_ACTION_STRAFE,
    .rise = DEMO_ACTION_RISE,
    .look_x = DEMO_ACTION_LOOK_X,
    .look_y = DEMO_ACTION_LOOK_Y,
    .jump = DEMO_ACTION_JUMP
};

static const control_tuning_t DEMO_CONTROL_TUNING = {
    .accel_mps2 = 28.0f,
    .jump_mps = 6.5f,
    .fly_mps = 8.0f,
    .yaw_per_px = 0.003f,
    .pitch_per_px = 0.003f,
    .pitch_limit_rad = 1.2f
};

static const render_env_t DEMO_ENV = {
    .clear_color = { 0.53f, 0.70f, 0.90f },
    .light_dir = { 0.35f, -1.0f, 0.20f },
    .ambient = 0.38f,
    .line_color = { 0.15f, 0.95f, 0.30f }
};

static const input_axis_bind_t DEMO_AXES[DEMO_AXIS_BINDS] = {
    { DEMO_ACTION_FORWARD, INPUT_SOURCE_KEYS, INPUT_KEY_W, INPUT_KEY_S },
    { DEMO_ACTION_FORWARD, INPUT_SOURCE_KEYS, INPUT_KEY_UP, INPUT_KEY_DOWN },
    { DEMO_ACTION_STRAFE, INPUT_SOURCE_KEYS, INPUT_KEY_D, INPUT_KEY_A },
    { DEMO_ACTION_STRAFE, INPUT_SOURCE_KEYS, INPUT_KEY_RIGHT, INPUT_KEY_LEFT },
    { DEMO_ACTION_RISE, INPUT_SOURCE_KEYS, INPUT_KEY_SPACE, INPUT_KEY_LCTRL },
    { DEMO_ACTION_LOOK_X, INPUT_SOURCE_MOUSE_X, INPUT_KEY_NONE, INPUT_KEY_NONE },
    { DEMO_ACTION_LOOK_Y, INPUT_SOURCE_MOUSE_Y, INPUT_KEY_NONE, INPUT_KEY_NONE }
};

static const input_edge_bind_t DEMO_EDGES[DEMO_EDGE_BINDS] = {
    { DEMO_ACTION_JUMP, INPUT_KEY_SPACE },
    { DEMO_ACTION_TOGGLE, INPUT_KEY_C },
    { DEMO_ACTION_RESET, INPUT_KEY_R },
    { DEMO_ACTION_DEBUG, INPUT_KEY_F1 },
    { DEMO_ACTION_QUIT, INPUT_KEY_ESCAPE }
};

static const char *const DEMO_SKY_TAILS[TEXTURE_CUBE_FACES] = {
    "textures/sky_pos_x.bmp",
    "textures/sky_neg_x.bmp",
    "textures/sky_pos_y.bmp",
    "textures/sky_neg_y.bmp",
    "textures/sky_pos_z.bmp",
    "textures/sky_neg_z.bmp"
};

typedef enum {
    DEMO_SKIN_ROCK = 0,
    DEMO_SKIN_CRATE = 1
} demo_skin_t;

/* How one spawned node is drawn. */
typedef struct {
    vec3_t scale;
    mesh_t mesh;
    texture_t texture;
} demo_look_t;

/* One crate-mesh prop: where it rests, how large, and whether it moves. */
typedef struct {
    demo_skin_t skin;
    float x_m;
    float z_m;
    float scale;
    bool dynamic;
} demo_prop_t;

/* Rocks first, then the two side crates, then the crate the rover pushes. */
static const demo_prop_t DEMO_PROPS[DEMO_PROP_COUNT] = {
    { DEMO_SKIN_ROCK, -16.0f, -10.0f, 1.4f, false },
    { DEMO_SKIN_ROCK, 16.0f, -6.0f, 1.1f, false },
    { DEMO_SKIN_ROCK, -18.0f, 28.0f, 1.6f, false },
    { DEMO_SKIN_ROCK, 20.0f, 18.0f, 0.9f, false },
    { DEMO_SKIN_CRATE, -7.0f, 6.0f, 1.0f, false },
    { DEMO_SKIN_CRATE, 7.0f, 6.0f, 1.0f, false },
    [DEMO_PUSH_SLOT] = { DEMO_SKIN_CRATE, 0.0f, 10.0f, 1.0f, true }
};

/* Propagates any non-OK status. Permitted only in functions that acquire nothing. */
#define DEMO_TRY(expr)                      \
    do {                                    \
        demo_status_t demo_try_s_ = (expr); \
        if (demo_try_s_ != DEMO_OK)         \
            return demo_try_s_;             \
    } while (0)

/* Preallocates one hidden drawable per dust slot. */
static demo_status_t demo_init_dust(demo_t *demo);

/* Emits behind a moving rover. */
static demo_status_t demo_emit_dust(demo_t *demo, float dt_s);

/* Copies active particles to their scene drawables. */
static demo_status_t demo_update_dust(demo_t *demo, float dt_s);

/* Rejects a host with a NULL pointer. Fails with DEMO_ERR_ARG. */
static demo_status_t demo_validate_host(demo_host_t host);

/* Initializes the borrowed camera and controller with the demo tuning. */
static demo_status_t demo_init_rig(demo_t *demo);

/* Loads every demo asset. Loaded assets stay in demo for demo_deinit. */
static demo_status_t demo_load(demo_t *demo);

/* Joins the asset root and a tail. Fails with DEMO_ERR_LIMIT. */
static demo_status_t demo_path(const demo_t *demo, char *buf, const char *tail);

/* Parses one OBJ file and uploads it into mesh. */
static demo_status_t demo_load_mesh(const demo_t *demo, mesh_t *mesh, const char *tail);

/* Uploads one image into texture. */
static demo_status_t demo_load_texture(const demo_t *demo, texture_t *texture, const char *tail);

/* Loads the heightfield, its colour, and its mesh. */
static demo_status_t demo_load_terrain(demo_t *demo);

/* Loads the six sky faces. */
static demo_status_t demo_load_sky(demo_t *demo);

/* Spawns the world after assets are loaded. */
static demo_status_t demo_build(demo_t *demo);

/* Spawns the terrain node at the origin. */
static demo_status_t demo_add_terrain(demo_t *demo);

/* Spawns one crate-mesh body from the prop table. */
static demo_status_t demo_add_prop(demo_t *demo, demo_slot_t *slot, demo_prop_t prop);

/* Spawns the rover sphere. */
static demo_status_t demo_add_player(demo_t *demo);

/* Spawns the mast child. It has no physics body. */
static demo_status_t demo_add_mast(demo_t *demo);

/* Appends a node under parent with a scale and a drawable. */
static demo_status_t demo_add_drawn(demo_t *demo, size_t *out_node, size_t parent,
                                    demo_look_t look);

/* Texture for a prop skin. */
static texture_t demo_skin_texture(const demo_t *demo, demo_skin_t skin);

/* World position on the ground at x, z with the bottom lifted by lift_m. */
static vec3_t demo_rest(const demo_t *demo, float x_m, float z_m, float lift_m);

/* Handles toggle, reset, and the collider key. */
static demo_status_t demo_apply_edges(demo_t *demo);

/* Parents the camera to the player and binds driving input to the rover. */
static demo_status_t demo_to_chase(demo_t *demo);

/* Detaches the camera and binds driving input to it. */
static demo_status_t demo_to_free(demo_t *demo);

/* Writes a slot back to its spawn with zero velocity. */
static demo_status_t demo_still(demo_t *demo, const demo_slot_t *slot);

/* Maps a scene status onto DEMO_ERR_SCENE. */
static demo_status_t demo_from_scene(scene_status_t status);

/* Maps a physics status onto DEMO_ERR_PHYSICS. */
static demo_status_t demo_from_physics(physics_status_t status);

/* Maps a camera status onto DEMO_ERR_CAMERA. */
static demo_status_t demo_from_camera(camera_status_t status);

/* Maps a control status onto a demo status. */
static demo_status_t demo_from_control(control_status_t status);

input_map_t demo_input_map(void)
{
    return (input_map_t){
        .axes = DEMO_AXES,
        .axis_count = (size_t)DEMO_AXIS_BINDS,
        .edges = DEMO_EDGES,
        .edge_count = (size_t)DEMO_EDGE_BINDS
    };
}

render_env_t demo_env(void)
{
    return DEMO_ENV;
}

demo_status_t demo_init(demo_t *demo, demo_host_t host)
{
    if (demo == NULL)
        return DEMO_ERR_ARG;
    DEMO_TRY(demo_validate_host(host));
    memset(demo, 0, sizeof(*demo));
    demo->host = host;

    demo_status_t status = demo_init_rig(demo);
    if (status == DEMO_OK)
        status = demo_load(demo);
    if (status == DEMO_OK)
        status = demo_build(demo);
    if (status != DEMO_OK)
        demo_deinit(demo);
    return status;
}

void demo_deinit(demo_t *demo)
{
    if (demo == NULL)
        return;
    mesh_deinit(&demo->rover_mesh);
    mesh_deinit(&demo->crate_mesh);
    mesh_deinit(&demo->terrain_mesh);
    texture_deinit(&demo->rover_tex);
    texture_deinit(&demo->crate_tex);
    texture_deinit(&demo->rock_tex);
    texture_deinit(&demo->terrain_tex);
    skybox_deinit(&demo->sky);
    terrain_deinit(&demo->terrain);
}

demo_status_t demo_begin_frame(demo_t *demo)
{
    if (demo == NULL || demo->host.input == NULL)
        return DEMO_ERR_ARG;
    DEMO_TRY(demo_apply_edges(demo));
    if (demo->chase) {
        float look_y = input_axis(demo->host.input, DEMO_ACTION_LOOK_Y);

        DEMO_TRY(demo_from_camera(camera_add_boom(demo->host.camera, look_y)));
    }
    DEMO_TRY(demo_from_control(control_look(demo->host.control)));
    DEMO_TRY(demo_from_control(control_latch(demo->host.control)));
    scene_update(demo->host.scene);
    return DEMO_OK;
}

demo_status_t demo_substep(demo_t *demo, float dt_s)
{
    if (demo == NULL || dt_s <= 0.0f)
        return DEMO_ERR_ARG;
    DEMO_TRY(demo_from_control(control_drive(demo->host.control, dt_s)));
    DEMO_TRY(demo_from_physics(physics_step(demo->host.physics, &demo->terrain, dt_s)));
    DEMO_TRY(demo_update_dust(demo, dt_s));
    scene_update(demo->host.scene);
    return DEMO_OK;
}

demo_status_t demo_finish_frame(demo_t *demo)
{
    if (demo == NULL || demo->host.camera == NULL)
        return DEMO_ERR_ARG;
    DEMO_TRY(demo_from_camera(camera_update(demo->host.camera, demo->host.scene)));
    scene_update(demo->host.scene);
    return DEMO_OK;
}

demo_status_t demo_reset(demo_t *demo)
{
    if (demo == NULL)
        return DEMO_ERR_ARG;
    DEMO_TRY(demo_to_chase(demo));
    DEMO_TRY(demo_still(demo, &demo->player));
    for (size_t idx = 0; idx < (size_t)DEMO_PROP_COUNT; idx++)
        DEMO_TRY(demo_still(demo, &demo->props[idx]));
    scene_update(demo->host.scene);
    DEMO_TRY(demo_from_camera(camera_update(demo->host.camera, demo->host.scene)));
    scene_update(demo->host.scene);
    return DEMO_OK;
}

bool demo_is_chasing(const demo_t *demo)
{
    if (demo == NULL)
        return false;
    return demo->chase;
}

bool demo_shows_colliders(const demo_t *demo)
{
    if (demo == NULL)
        return false;
    return demo->show_colliders;
}

static demo_status_t demo_validate_host(demo_host_t host)
{
    if (host.scene == NULL || host.physics == NULL || host.camera == NULL)
        return DEMO_ERR_ARG;
    if (host.control == NULL || host.input == NULL || host.asset_root == NULL)
        return DEMO_ERR_ARG;
    return DEMO_OK;
}

static demo_status_t demo_init_rig(demo_t *demo)
{
    control_cfg_t control = {
        .scene = demo->host.scene,
        .physics = demo->host.physics,
        .input = demo->host.input,
        .actions = DEMO_CONTROL_ACTIONS,
        .tuning = DEMO_CONTROL_TUNING
    };

    DEMO_TRY(demo_from_camera(camera_init(demo->host.camera, DEMO_CAMERA)));
    return demo_from_control(control_init(demo->host.control, control));
}

static demo_status_t demo_load(demo_t *demo)
{
    DEMO_TRY(demo_load_mesh(demo, &demo->rover_mesh, "meshes/rover.obj"));
    DEMO_TRY(demo_load_mesh(demo, &demo->crate_mesh, "meshes/crate.obj"));
    DEMO_TRY(demo_load_texture(demo, &demo->rover_tex, "textures/rover.bmp"));
    DEMO_TRY(demo_load_texture(demo, &demo->crate_tex, "textures/crate.bmp"));
    DEMO_TRY(demo_load_texture(demo, &demo->rock_tex, "textures/rock.bmp"));
    DEMO_TRY(demo_load_terrain(demo));
    return demo_load_sky(demo);
}

static demo_status_t demo_path(const demo_t *demo, char *buf, const char *tail)
{
    if (path_join(buf, (size_t)PATH_BYTES, demo->host.asset_root, tail) != PATH_OK)
        return DEMO_ERR_LIMIT;
    return DEMO_OK;
}

static demo_status_t demo_load_mesh(const demo_t *demo, mesh_t *mesh, const char *tail)
{
    char path[PATH_BYTES];
    mesh_cpu_t cpu;

    DEMO_TRY(demo_path(demo, path, tail));
    if (mesh_cpu_parse_obj(&cpu, path) != MESH_OK)
        return DEMO_ERR_IO;

    mesh_status_t uploaded = mesh_upload(mesh, &cpu);
    mesh_cpu_deinit(&cpu);
    if (uploaded != MESH_OK)
        return DEMO_ERR_IO;
    assert(mesh_is_live(*mesh));
    return DEMO_OK;
}

static demo_status_t demo_load_texture(const demo_t *demo, texture_t *texture, const char *tail)
{
    char path[PATH_BYTES];

    DEMO_TRY(demo_path(demo, path, tail));
    if (texture_load_2d(texture, path) != TEXTURE_OK)
        return DEMO_ERR_IO;
    assert(texture_is_live(*texture));
    return DEMO_OK;
}

static demo_status_t demo_load_terrain(demo_t *demo)
{
    char path[PATH_BYTES];
    mesh_cpu_t cpu = { .vertices = NULL, .indices = NULL };

    DEMO_TRY(demo_path(demo, path, "textures/terrain_height.bmp"));
    if (terrain_init_image(&demo->terrain, path, DEMO_TERRAIN_CELL_M, DEMO_HEIGHT_SCALE_M)
        != TERRAIN_OK)
        return DEMO_ERR_IO;
    DEMO_TRY(demo_load_texture(demo, &demo->terrain_tex, "textures/terrain_color.bmp"));
    if (terrain_build_mesh(&demo->terrain, &cpu) != TERRAIN_OK)
        return DEMO_ERR_IO;

    mesh_status_t uploaded = mesh_upload(&demo->terrain_mesh, &cpu);
    mesh_cpu_deinit(&cpu);
    if (uploaded != MESH_OK)
        return DEMO_ERR_IO;
    return DEMO_OK;
}

static demo_status_t demo_load_sky(demo_t *demo)
{
    char storage[TEXTURE_CUBE_FACES][PATH_BYTES];
    const char *paths[TEXTURE_CUBE_FACES];

    for (size_t face = 0; face < (size_t)TEXTURE_CUBE_FACES; face++) {
        DEMO_TRY(demo_path(demo, storage[face], DEMO_SKY_TAILS[face]));
        paths[face] = storage[face];
    }
    if (skybox_load(&demo->sky, paths) != SKYBOX_OK)
        return DEMO_ERR_IO;
    return DEMO_OK;
}

static demo_status_t demo_build(demo_t *demo)
{
    scene_t *scene = demo->host.scene;

    DEMO_TRY(demo_add_terrain(demo));
    for (size_t idx = 0; idx < (size_t)DEMO_PROP_COUNT; idx++)
        DEMO_TRY(demo_add_prop(demo, &demo->props[idx], DEMO_PROPS[idx]));
    DEMO_TRY(demo_add_player(demo));
    DEMO_TRY(demo_init_dust(demo));
    DEMO_TRY(demo_add_mast(demo));
    DEMO_TRY(demo_from_scene(scene_add(scene, &demo->camera_node, NN_NONE)));
    return demo_reset(demo);
}

static demo_status_t demo_add_terrain(demo_t *demo)
{
    demo_look_t look = {
        .scale = vec_make(1.0f, 1.0f, 1.0f),
        .mesh = demo->terrain_mesh,
        .texture = demo->terrain_tex
    };

    return demo_add_drawn(demo, &demo->terrain_node, NN_NONE, look);
}

static demo_status_t demo_add_prop(demo_t *demo, demo_slot_t *slot, demo_prop_t prop)
{
    float half = DEMO_CRATE_HALF_M * prop.scale;
    demo_look_t look = {
        .scale = vec_make(prop.scale, prop.scale, prop.scale),
        .mesh = demo->crate_mesh,
        .texture = demo_skin_texture(demo, prop.skin)
    };

    assert(slot != NULL);
    assert(prop.scale > 0.0f);
    DEMO_TRY(demo_add_drawn(demo, &slot->node, NN_NONE, look));

    physics_desc_t desc = {
        .node = slot->node,
        .shape = PHYSICS_SHAPE_AABB,
        .half_m = vec_make(half, half, half),
        .inverse_mass = prop.dynamic ? DEMO_UNIT_MASS : 0.0f,
        .restitution = prop.dynamic ? DEMO_PUSH_RESTITUTION : 0.0f,
        .friction = DEMO_FRICTION
    };
    DEMO_TRY(demo_from_physics(physics_add(demo->host.physics, &slot->body, desc)));
    slot->spawn = demo_rest(demo, prop.x_m, prop.z_m, half);
    return demo_from_scene(scene_set_position(demo->host.scene, slot->node, slot->spawn));
}

static demo_status_t demo_add_player(demo_t *demo)
{
    demo_slot_t *player = &demo->player;
    demo_look_t look = {
        .scale = vec_make(1.0f, 1.0f, 1.0f),
        .mesh = demo->rover_mesh,
        .texture = demo->rover_tex
    };

    DEMO_TRY(demo_add_drawn(demo, &player->node, NN_NONE, look));

    physics_desc_t desc = {
        .node = player->node,
        .shape = PHYSICS_SHAPE_SPHERE,
        .radius_m = DEMO_PLAYER_RADIUS_M,
        .inverse_mass = DEMO_UNIT_MASS,
        .friction = DEMO_FRICTION,
        .max_horizontal_mps = DEMO_MAX_SPEED_MPS
    };
    DEMO_TRY(demo_from_physics(physics_add(demo->host.physics, &player->body, desc)));
    player->spawn = demo_rest(demo, DEMO_PLAYER_X, DEMO_PLAYER_Z, DEMO_PLAYER_RADIUS_M);
    return demo_from_scene(scene_set_position(demo->host.scene, player->node, player->spawn));
}

static demo_status_t demo_add_mast(demo_t *demo)
{
    vec3_t local = vec_make(0.0f, DEMO_MAST_Y, DEMO_MAST_Z);
    demo_look_t look = {
        .scale = vec_make(DEMO_MAST_SCALE, DEMO_MAST_SCALE, DEMO_MAST_SCALE),
        .mesh = demo->crate_mesh,
        .texture = demo->rover_tex
    };

    DEMO_TRY(demo_add_drawn(demo, &demo->mast, demo->player.node, look));
    return demo_from_scene(scene_set_position(demo->host.scene, demo->mast, local));
}

static demo_status_t demo_add_drawn(demo_t *demo, size_t *out_node, size_t parent,
                                    demo_look_t look)
{
    scene_t *scene = demo->host.scene;

    assert(out_node != NULL);
    DEMO_TRY(demo_from_scene(scene_add(scene, out_node, parent)));
    DEMO_TRY(demo_from_scene(scene_set_scale(scene, *out_node, look.scale)));
    return demo_from_scene(scene_set_drawable(scene, *out_node, look.mesh, look.texture));
}

static texture_t demo_skin_texture(const demo_t *demo, demo_skin_t skin)
{
    if (skin == DEMO_SKIN_ROCK)
        return demo->rock_tex;
    return demo->crate_tex;
}

static vec3_t demo_rest(const demo_t *demo, float x_m, float z_m, float lift_m)
{
    float ground_m = 0.0f;

    if (terrain_height(&demo->terrain, &ground_m, x_m, z_m) != TERRAIN_OK)
        ground_m = 0.0f;
    return vec_make(x_m, ground_m + lift_m, z_m);
}

static demo_status_t demo_apply_edges(demo_t *demo)
{
    const input_t *in = demo->host.input;

    if (input_is_pressed(in, DEMO_ACTION_TOGGLE) && demo->chase)
        DEMO_TRY(demo_to_free(demo));
    else if (input_is_pressed(in, DEMO_ACTION_TOGGLE))
        DEMO_TRY(demo_to_chase(demo));
    if (input_is_pressed(in, DEMO_ACTION_RESET))
        return demo_reset(demo);
    if (input_is_pressed(in, DEMO_ACTION_DEBUG))
        demo->show_colliders = !demo->show_colliders;
    return DEMO_OK;
}

static demo_status_t demo_to_chase(demo_t *demo)
{
    demo_slot_t player = demo->player;

    DEMO_TRY(demo_from_control(control_attach(demo->host.control, player.node, player.body,
                                              CONTROL_DRIVE_PHYSICS)));
    DEMO_TRY(demo_from_camera(camera_attach(demo->host.camera, demo->host.scene,
                                            demo->camera_node, player.node)));
    demo->chase = true;
    return DEMO_OK;
}

static demo_status_t demo_to_free(demo_t *demo)
{
    scene_update(demo->host.scene);
    DEMO_TRY(demo_from_camera(camera_detach(demo->host.camera, demo->host.scene)));
    DEMO_TRY(demo_from_control(control_attach(demo->host.control, demo->camera_node, NN_NONE,
                                              CONTROL_DRIVE_KINEMATIC)));
    demo->chase = false;
    return DEMO_OK;
}

static demo_status_t demo_still(demo_t *demo, const demo_slot_t *slot)
{
    scene_t *scene = demo->host.scene;
    physics_world_t *world = demo->host.physics;

    assert(slot != NULL);
    assert(!nn_is_none(slot->node));
    assert(!nn_is_none(slot->body));
    DEMO_TRY(demo_from_scene(scene_set_position(scene, slot->node, slot->spawn)));
    DEMO_TRY(demo_from_scene(scene_set_euler(scene, slot->node, vec_zero())));
    DEMO_TRY(demo_from_physics(physics_set_velocity(world, slot->body, vec_zero())));
    return demo_from_physics(physics_set_accel(world, slot->body, vec_zero()));
}

static demo_status_t demo_from_scene(scene_status_t status)
{
    if (status != SCENE_OK)
        return DEMO_ERR_SCENE;
    return DEMO_OK;
}

static demo_status_t demo_from_physics(physics_status_t status)
{
    if (status != PHYSICS_OK)
        return DEMO_ERR_PHYSICS;
    return DEMO_OK;
}

static demo_status_t demo_from_camera(camera_status_t status)
{
    if (status != CAMERA_OK)
        return DEMO_ERR_CAMERA;
    return DEMO_OK;
}

static demo_status_t demo_from_control(control_status_t status)
{
    if (status == CONTROL_ERR_PHYSICS)
        return DEMO_ERR_PHYSICS;
    if (status != CONTROL_OK)
        return DEMO_ERR_SCENE;
    return DEMO_OK;
}

static demo_status_t demo_init_dust(demo_t *demo)
{
    assert(demo != NULL);
    if (particle_init(&demo->dust, vec_make(0, DEMO_DUST_GRAVITY, 0)) != PARTICLE_OK)
        return DEMO_ERR_ARG;
    scene_t *scene = demo->host.scene;
    demo_look_t look = { .scale = vec_make(DEMO_DUST_SIZE_M, DEMO_DUST_SIZE_M, DEMO_DUST_SIZE_M),
                         .mesh = demo->crate_mesh, .texture = demo->rock_tex };
    for (size_t idx = 0; idx < PARTICLE_CAPACITY; idx++) {
        DEMO_TRY(demo_add_drawn(demo, &demo->dust_nodes[idx], NN_NONE, look));
        DEMO_TRY(demo_from_scene(scene_set_visible(scene, demo->dust_nodes[idx], false)));
    }
    return DEMO_OK;
}

static demo_status_t demo_emit_dust(demo_t *demo, float dt_s)
{
    assert(demo != NULL);
    demo->dust_delay_s -= dt_s;
    if (demo->dust_delay_s > 0)
        return DEMO_OK;
    vec3_t velocity = vec_zero();
    DEMO_TRY(demo_from_physics(physics_velocity(demo->host.physics, &velocity, demo->player.body)));
    velocity.y = 0;
    if (vec_length(velocity) < DEMO_DUST_SPEED_MIN)
        return DEMO_OK;
    vec3_t position = vec_zero();
    DEMO_TRY(demo_from_scene(scene_position(demo->host.scene, &position, demo->player.node)));
    particle_t dust = { .position = vec_sub(position, vec_normalize(velocity)),
                        .velocity = vec_up(), .remaining_s = DEMO_DUST_LIFE_S };
    demo->dust_delay_s = DEMO_DUST_PERIOD_S;
    particle_status_t status = particle_emit(&demo->dust, dust);
    return status == PARTICLE_ERR_ARG ? DEMO_ERR_ARG : DEMO_OK;
}

static demo_status_t demo_update_dust(demo_t *demo, float dt_s)
{
    DEMO_TRY(demo_emit_dust(demo, dt_s));
    if (particle_step(&demo->dust, dt_s) != PARTICLE_OK)
        return DEMO_ERR_ARG;
    scene_t *scene = demo->host.scene;
    for (size_t idx = 0; idx < PARTICLE_CAPACITY; idx++) {
        particle_t particle = demo->dust.slots[idx];
        size_t node = demo->dust_nodes[idx];
        bool live = particle.remaining_s > 0;
        DEMO_TRY(demo_from_scene(scene_set_visible(scene, node, live)));
        if (live)
            DEMO_TRY(demo_from_scene(scene_set_position(scene, node, particle.position)));
    }
    return DEMO_OK;
}
