/* demo.c: loads the drive scene and steps the player, props, and chase camera. */

#include <assert.h>
#include <string.h>

#include "demo.h"
#include "id.h"
#include "path.h"

static const float DEMO_PLAYER_X = 0.0f;
static const float DEMO_PLAYER_Z = 16.0f;
static const float DEMO_PLAYER_RADIUS_M = 0.55f;
static const float DEMO_PUSH_X = 0.0f;
static const float DEMO_PUSH_Z = 10.0f;
static const float DEMO_CRATE_HALF_M = 0.5f;
static const float DEMO_MAX_SPEED_MPS = 8.0f;
static const float DEMO_HEIGHT_SCALE_M = 6.0f;
static const float DEMO_FRICTION = 0.45f;
static const float DEMO_PUSH_RESTITUTION = 0.05f;
static const float DEMO_UNIT_MASS = 1.0f;
static const float DEMO_MAST_Y = 0.31f;
static const float DEMO_MAST_Z = -0.45f;
static const float DEMO_MAST_SCALE = 0.12f;
static const float DEMO_ROCK0_X = -16.0f;
static const float DEMO_ROCK0_Z = -10.0f;
static const float DEMO_ROCK0_SCALE = 1.4f;
static const float DEMO_ROCK1_X = 16.0f;
static const float DEMO_ROCK1_Z = -6.0f;
static const float DEMO_ROCK1_SCALE = 1.1f;
static const float DEMO_ROCK2_X = -18.0f;
static const float DEMO_ROCK2_Z = 28.0f;
static const float DEMO_ROCK2_SCALE = 1.6f;
static const float DEMO_ROCK3_X = 20.0f;
static const float DEMO_ROCK3_Z = 18.0f;
static const float DEMO_ROCK3_SCALE = 0.9f;
static const float DEMO_SIDE0_X = -7.0f;
static const float DEMO_SIDE0_Z = 6.0f;
static const float DEMO_SIDE1_X = 7.0f;
static const float DEMO_SIDE1_Z = 6.0f;

static const char *DEMO_SKY_TAILS[TEXTURE_CUBE_FACES] = {
    "textures/sky_pos_x.bmp",
    "textures/sky_neg_x.bmp",
    "textures/sky_pos_y.bmp",
    "textures/sky_neg_y.bmp",
    "textures/sky_pos_z.bmp",
    "textures/sky_neg_z.bmp"
};

typedef struct {
    texture_t texture;
    vec3_t spawn;
    float scale;
    bool dynamic;
} demo_box_t;

/* Propagates any non-OK status. Permitted only in functions that acquire nothing. */
#define DEMO_TRY(expr)                      \
    do {                                    \
        demo_status_t demo_try_s_ = (expr); \
        if (demo_try_s_ != DEMO_OK)         \
            return demo_try_s_;             \
    } while (0)

/* Turns a file failure into DEMO_ERR_IO. */
static demo_status_t demo_io(bool failed);

/* Maps a scene status onto DEMO_ERR_SCENE. */
static demo_status_t demo_scene(scene_status_t status);

/* Maps a physics status onto DEMO_ERR_PHYSICS. */
static demo_status_t demo_physics(physics_status_t status);

/* Maps a camera status onto DEMO_ERR_CAMERA. */
static demo_status_t demo_camera(camera_status_t status);

/* Maps a control status onto a demo status. */
static demo_status_t demo_control(control_status_t status);

/* Rejects a host with a NULL pointer. */
static demo_status_t demo_host_ok(demo_host_t host);

/* Uploads one OBJ file into mesh. */
static demo_status_t demo_load_mesh(mesh_t *mesh, const char *tail);

/* Uploads one image into texture. */
static demo_status_t demo_load_texture(texture_t *texture, const char *tail);

/* Uploads the rover and crate meshes. */
static demo_status_t demo_load_meshes(demo_t *demo);

/* Uploads the rover, crate, and rock images. */
static demo_status_t demo_load_textures(demo_t *demo);

/* Loads the heightfield, its color, and its mesh. */
static demo_status_t demo_load_terrain(demo_t *demo);

/* Loads the six sky faces. */
static demo_status_t demo_load_sky(demo_t *demo);

/* Loads every demo asset. */
static demo_status_t demo_load(demo_t *demo);

/* Appends a scene node. */
static demo_status_t demo_add_node(demo_t *demo, size_t *out_node, size_t parent);

/* Sets scale and a drawable. */
static demo_status_t demo_decorate(demo_t *demo, size_t node, mesh_t mesh, texture_t texture,
                                   vec3_t scale);

/* Height under a world XZ position. */
static float demo_surface(const demo_t *demo, float x_m, float z_m);

/* World position with the bottom lifted by lift_m. */
static vec3_t demo_rest(const demo_t *demo, float x_m, float z_m, float lift_m);

/* Fills one box description. */
static demo_box_t demo_make_box(const demo_t *demo, texture_t texture, float x_m, float z_m,
                                float scale, bool dynamic);

/* Fills the prop table. */
static void demo_fill_boxes(const demo_t *demo, demo_box_t *boxes);

/* Spawns one crate-mesh body. */
static demo_status_t demo_add_box(demo_t *demo, demo_slot_t *slot, demo_box_t box);

/* Spawns the rover sphere. */
static demo_status_t demo_add_player(demo_t *demo);

/* Spawns the mast child. It has no physics body. */
static demo_status_t demo_add_mast(demo_t *demo);

/* Spawns the terrain node at the origin. */
static demo_status_t demo_add_terrain(demo_t *demo);

/* Spawns every prop. */
static demo_status_t demo_build_props(demo_t *demo);

/* Parents the camera to the player and binds driving input to the rover. */
static demo_status_t demo_to_chase(demo_t *demo);

/* Detaches the camera and binds driving input to it. */
static demo_status_t demo_to_free(demo_t *demo);

/* Switches between chase and free. */
static demo_status_t demo_toggle(demo_t *demo);

/* Writes a slot back to its spawn with zero velocity. */
static demo_status_t demo_still(demo_t *demo, const demo_slot_t *slot);

/* Stills the player and every prop. */
static demo_status_t demo_still_all(demo_t *demo);

/* Handles toggle, reset, and the collider key. */
static demo_status_t demo_edges(demo_t *demo);

/* Spawns the world after assets are loaded. */
static demo_status_t demo_build(demo_t *demo);

static demo_status_t demo_io(bool failed)
{
    if (failed)
        return DEMO_ERR_IO;
    return DEMO_OK;
}

static demo_status_t demo_scene(scene_status_t status)
{
    if (status != SCENE_OK)
        return DEMO_ERR_SCENE;
    return DEMO_OK;
}

static demo_status_t demo_physics(physics_status_t status)
{
    if (status != PHYSICS_OK)
        return DEMO_ERR_PHYSICS;
    return DEMO_OK;
}

static demo_status_t demo_camera(camera_status_t status)
{
    if (status != CAMERA_OK)
        return DEMO_ERR_CAMERA;
    return DEMO_OK;
}

static demo_status_t demo_control(control_status_t status)
{
    if (status == CONTROL_ERR_PHYSICS)
        return DEMO_ERR_PHYSICS;
    if (status != CONTROL_OK)
        return DEMO_ERR_SCENE;
    return DEMO_OK;
}

static demo_status_t demo_host_ok(demo_host_t host)
{
    if (host.scene == NULL || host.physics == NULL || host.camera == NULL)
        return DEMO_ERR_ARG;
    if (host.control == NULL || host.input == NULL)
        return DEMO_ERR_ARG;
    return DEMO_OK;
}

static demo_status_t demo_load_mesh(mesh_t *mesh, const char *tail)
{
    char path[PATH_BYTES];
    mesh_cpu_t cpu;
    mesh_status_t parsed = MESH_OK;
    mesh_status_t uploaded = MESH_OK;

    memset(&cpu, 0, sizeof(cpu));
    if (path_join(path, (size_t)PATH_BYTES, tail) != PATH_OK)
        return DEMO_ERR_LIMIT;
    parsed = mesh_cpu_parse_obj(&cpu, path);
    if (parsed != MESH_OK)
        return demo_io(true);
    uploaded = mesh_upload(mesh, &cpu);
    mesh_cpu_destroy(&cpu);
    if (uploaded != MESH_OK)
        return demo_io(true);
    assert(mesh_is_live(*mesh));
    return DEMO_OK;
}

static demo_status_t demo_load_texture(texture_t *texture, const char *tail)
{
    char path[PATH_BYTES];

    if (path_join(path, (size_t)PATH_BYTES, tail) != PATH_OK)
        return DEMO_ERR_LIMIT;
    if (texture_load_2d(texture, path) != TEXTURE_OK)
        return demo_io(true);
    assert(texture_is_live(*texture));
    return DEMO_OK;
}

static demo_status_t demo_load_meshes(demo_t *demo)
{
    demo_status_t status = demo_load_mesh(&demo->rover_mesh, "meshes/rover.obj");

    if (status != DEMO_OK)
        return status;
    return demo_load_mesh(&demo->crate_mesh, "meshes/crate.obj");
}

static demo_status_t demo_load_textures(demo_t *demo)
{
    demo_status_t status = demo_load_texture(&demo->rover_tex, "textures/rover.bmp");

    if (status != DEMO_OK)
        return status;
    status = demo_load_texture(&demo->crate_tex, "textures/crate.bmp");
    if (status != DEMO_OK)
        return status;
    return demo_load_texture(&demo->rock_tex, "textures/rock.bmp");
}

static demo_status_t demo_load_terrain(demo_t *demo)
{
    char path[PATH_BYTES];

    if (path_join(path, (size_t)PATH_BYTES, "textures/terrain_height.bmp") != PATH_OK)
        return DEMO_ERR_LIMIT;
    if (terrain_load_height(&demo->terrain, path, DEMO_HEIGHT_SCALE_M) != TERRAIN_OK)
        return demo_io(true);
    if (path_join(path, (size_t)PATH_BYTES, "textures/terrain_color.bmp") != PATH_OK)
        return DEMO_ERR_LIMIT;
    if (texture_load_2d(&demo->terrain_tex, path) != TEXTURE_OK)
        return demo_io(true);
    if (terrain_upload(&demo->terrain, &demo->terrain_mesh) != TERRAIN_OK)
        return demo_io(true);
    assert(mesh_is_live(demo->terrain_mesh));
    return DEMO_OK;
}

static demo_status_t demo_load_sky(demo_t *demo)
{
    char storage[TEXTURE_CUBE_FACES][PATH_BYTES];
    const char *paths[TEXTURE_CUBE_FACES];
    size_t face = 0;

    for (face = 0; face < (size_t)TEXTURE_CUBE_FACES; face++) {
        if (path_join(storage[face], (size_t)PATH_BYTES, DEMO_SKY_TAILS[face]) != PATH_OK)
            return DEMO_ERR_LIMIT;
        paths[face] = storage[face];
    }
    if (skybox_load(&demo->sky, paths) != SKYBOX_OK)
        return demo_io(true);
    return DEMO_OK;
}

static demo_status_t demo_load(demo_t *demo)
{
    demo_status_t status = demo_load_meshes(demo);

    if (status != DEMO_OK)
        return status;
    status = demo_load_textures(demo);
    if (status != DEMO_OK)
        return status;
    status = demo_load_terrain(demo);
    if (status != DEMO_OK)
        return status;
    return demo_load_sky(demo);
}

static demo_status_t demo_add_node(demo_t *demo, size_t *out_node, size_t parent)
{
    return demo_scene(scene_add(demo->host.scene, out_node, parent));
}

static demo_status_t demo_decorate(demo_t *demo, size_t node, mesh_t mesh, texture_t texture,
                                   vec3_t scale)
{
    demo_status_t status = demo_scene(scene_set_scale(demo->host.scene, node, scale));

    if (status != DEMO_OK)
        return status;
    return demo_scene(scene_set_drawable(demo->host.scene, node, mesh, texture));
}

static float demo_surface(const demo_t *demo, float x_m, float z_m)
{
    float height_m = 0.0f;

    if (terrain_height(&demo->terrain, &height_m, x_m, z_m) != TERRAIN_OK)
        return 0.0f;
    return height_m;
}

static vec3_t demo_rest(const demo_t *demo, float x_m, float z_m, float lift_m)
{
    return vec_make(x_m, demo_surface(demo, x_m, z_m) + lift_m, z_m);
}

static demo_box_t demo_make_box(const demo_t *demo, texture_t texture, float x_m, float z_m,
                                float scale, bool dynamic)
{
    demo_box_t box;

    box.texture = texture;
    box.spawn = demo_rest(demo, x_m, z_m, DEMO_CRATE_HALF_M * scale);
    box.scale = scale;
    box.dynamic = dynamic;
    return box;
}

static void demo_fill_boxes(const demo_t *demo, demo_box_t *boxes)
{
    boxes[0] = demo_make_box(demo, demo->rock_tex, DEMO_ROCK0_X, DEMO_ROCK0_Z, DEMO_ROCK0_SCALE,
                             false);
    boxes[1] = demo_make_box(demo, demo->rock_tex, DEMO_ROCK1_X, DEMO_ROCK1_Z, DEMO_ROCK1_SCALE,
                             false);
    boxes[2] = demo_make_box(demo, demo->rock_tex, DEMO_ROCK2_X, DEMO_ROCK2_Z, DEMO_ROCK2_SCALE,
                             false);
    boxes[3] = demo_make_box(demo, demo->rock_tex, DEMO_ROCK3_X, DEMO_ROCK3_Z, DEMO_ROCK3_SCALE,
                             false);
    boxes[DEMO_ROCK_COUNT] = demo_make_box(demo, demo->crate_tex, DEMO_SIDE0_X, DEMO_SIDE0_Z, 1.0f,
                                           false);
    boxes[DEMO_ROCK_COUNT + 1] = demo_make_box(demo, demo->crate_tex, DEMO_SIDE1_X, DEMO_SIDE1_Z,
                                               1.0f, false);
    boxes[DEMO_PUSH_SLOT] = demo_make_box(demo, demo->crate_tex, DEMO_PUSH_X, DEMO_PUSH_Z, 1.0f,
                                          true);
}

static demo_status_t demo_add_box(demo_t *demo, demo_slot_t *slot, demo_box_t box)
{
    vec3_t scale = vec_make(box.scale, box.scale, box.scale);
    float half = DEMO_CRATE_HALF_M * box.scale;
    physics_desc_t desc;
    demo_status_t status = DEMO_OK;

    assert(slot != NULL);
    assert(box.scale > 0.0f);
    status = demo_add_node(demo, &slot->node, NN_NONE);
    if (status != DEMO_OK)
        return status;
    status = demo_decorate(demo, slot->node, demo->crate_mesh, box.texture, scale);
    if (status != DEMO_OK)
        return status;
    desc.node = slot->node;
    desc.shape = PHYSICS_SHAPE_AABB;
    desc.radius_m = 0.0f;
    desc.half_m = vec_make(half, half, half);
    desc.inverse_mass = box.dynamic ? DEMO_UNIT_MASS : 0.0f;
    desc.restitution = box.dynamic ? DEMO_PUSH_RESTITUTION : 0.0f;
    desc.friction = DEMO_FRICTION;
    desc.max_horizontal_mps = 0.0f;
    status = demo_physics(physics_add(demo->host.physics, &slot->body, desc));
    if (status != DEMO_OK)
        return status;
    slot->spawn = box.spawn;
    return demo_scene(scene_set_position(demo->host.scene, slot->node, box.spawn));
}

static demo_status_t demo_add_player(demo_t *demo)
{
    vec3_t scale = vec_make(1.0f, 1.0f, 1.0f);
    physics_desc_t desc;
    demo_status_t status = DEMO_OK;

    demo->player.spawn = demo_rest(demo, DEMO_PLAYER_X, DEMO_PLAYER_Z, DEMO_PLAYER_RADIUS_M);
    status = demo_add_node(demo, &demo->player.node, NN_NONE);
    if (status != DEMO_OK)
        return status;
    status = demo_decorate(demo, demo->player.node, demo->rover_mesh, demo->rover_tex, scale);
    if (status != DEMO_OK)
        return status;
    desc.node = demo->player.node;
    desc.shape = PHYSICS_SHAPE_SPHERE;
    desc.radius_m = DEMO_PLAYER_RADIUS_M;
    desc.half_m = vec_zero();
    desc.inverse_mass = DEMO_UNIT_MASS;
    desc.restitution = 0.0f;
    desc.friction = DEMO_FRICTION;
    desc.max_horizontal_mps = DEMO_MAX_SPEED_MPS;
    status = demo_physics(physics_add(demo->host.physics, &demo->player.body, desc));
    if (status != DEMO_OK)
        return status;
    return demo_scene(scene_set_position(demo->host.scene, demo->player.node, demo->player.spawn));
}

static demo_status_t demo_add_mast(demo_t *demo)
{
    vec3_t scale = vec_make(DEMO_MAST_SCALE, DEMO_MAST_SCALE, DEMO_MAST_SCALE);
    vec3_t local = vec_make(0.0f, DEMO_MAST_Y, DEMO_MAST_Z);
    demo_status_t status = demo_add_node(demo, &demo->mast, demo->player.node);

    if (status != DEMO_OK)
        return status;
    status = demo_decorate(demo, demo->mast, demo->crate_mesh, demo->rover_tex, scale);
    if (status != DEMO_OK)
        return status;
    return demo_scene(scene_set_position(demo->host.scene, demo->mast, local));
}

static demo_status_t demo_add_terrain(demo_t *demo)
{
    vec3_t scale = vec_make(1.0f, 1.0f, 1.0f);
    demo_status_t status = demo_add_node(demo, &demo->terrain_node, NN_NONE);

    if (status != DEMO_OK)
        return status;
    return demo_decorate(demo, demo->terrain_node, demo->terrain_mesh, demo->terrain_tex, scale);
}

static demo_status_t demo_build_props(demo_t *demo)
{
    demo_box_t boxes[DEMO_PROP_COUNT];
    size_t idx = 0;

    demo_fill_boxes(demo, boxes);
    for (idx = 0; idx < (size_t)DEMO_PROP_COUNT; idx++) {
        demo_status_t status = demo_add_box(demo, &demo->props[idx], boxes[idx]);

        if (status != DEMO_OK)
            return status;
    }
    return DEMO_OK;
}

static demo_status_t demo_to_chase(demo_t *demo)
{
    demo_status_t status = DEMO_OK;

    status = demo_control(control_attach(demo->host.control, demo->player.node, demo->player.body,
                                         CONTROL_DRIVE_PHYSICS));
    if (status != DEMO_OK)
        return status;
    status = demo_camera(camera_attach(demo->host.camera, demo->host.scene, demo->camera_node,
                                       demo->player.node));
    if (status != DEMO_OK)
        return status;
    demo->chase = true;
    assert(demo->chase);
    return DEMO_OK;
}

static demo_status_t demo_to_free(demo_t *demo)
{
    demo_status_t status = DEMO_OK;

    scene_update(demo->host.scene);
    status = demo_camera(camera_detach(demo->host.camera, demo->host.scene));
    if (status != DEMO_OK)
        return status;
    status = demo_control(control_attach(demo->host.control, demo->camera_node, NN_NONE,
                                         CONTROL_DRIVE_KINEMATIC));
    if (status != DEMO_OK)
        return status;
    demo->chase = false;
    assert(!demo->chase);
    return DEMO_OK;
}

static demo_status_t demo_toggle(demo_t *demo)
{
    if (demo->chase)
        return demo_to_free(demo);
    return demo_to_chase(demo);
}

static demo_status_t demo_still(demo_t *demo, const demo_slot_t *slot)
{
    scene_t *scene = demo->host.scene;
    physics_world_t *world = demo->host.physics;
    demo_status_t status = DEMO_OK;

    assert(slot != NULL);
    assert(!nn_is_none(slot->node));
    assert(!nn_is_none(slot->body));
    status = demo_scene(scene_set_position(scene, slot->node, slot->spawn));
    if (status != DEMO_OK)
        return status;
    status = demo_scene(scene_set_euler(scene, slot->node, vec_zero()));
    if (status != DEMO_OK)
        return status;
    status = demo_physics(physics_set_velocity(world, slot->body, vec_zero()));
    if (status != DEMO_OK)
        return status;
    return demo_physics(physics_set_accel(world, slot->body, vec_zero()));
}

static demo_status_t demo_still_all(demo_t *demo)
{
    size_t idx = 0;
    demo_status_t status = demo_still(demo, &demo->player);

    if (status != DEMO_OK)
        return status;
    for (idx = 0; idx < (size_t)DEMO_PROP_COUNT; idx++) {
        status = demo_still(demo, &demo->props[idx]);
        if (status != DEMO_OK)
            return status;
    }
    return DEMO_OK;
}

static demo_status_t demo_edges(demo_t *demo)
{
    input_t *in = demo->host.input;

    if (input_pressed(in, INPUT_ACTION_TOGGLE)) {
        demo_status_t status = demo_toggle(demo);

        if (status != DEMO_OK)
            return status;
    }
    if (input_pressed(in, INPUT_ACTION_RESET))
        return demo_reset(demo);
    if (input_pressed(in, INPUT_ACTION_DEBUG))
        demo->show_colliders = !demo->show_colliders;
    return DEMO_OK;
}

static demo_status_t demo_build(demo_t *demo)
{
    demo_status_t status = demo_add_terrain(demo);

    if (status != DEMO_OK)
        return status;
    status = demo_build_props(demo);
    if (status != DEMO_OK)
        return status;
    status = demo_add_player(demo);
    if (status != DEMO_OK)
        return status;
    status = demo_add_mast(demo);
    if (status != DEMO_OK)
        return status;
    status = demo_add_node(demo, &demo->camera_node, NN_NONE);
    if (status != DEMO_OK)
        return status;
    return demo_reset(demo);
}

demo_status_t demo_init(demo_t *demo, demo_host_t host)
{
    demo_status_t status = DEMO_OK;

    if (demo == NULL)
        return DEMO_ERR_ARG;
    DEMO_TRY(demo_host_ok(host));
    memset(demo, 0, sizeof(*demo));
    demo->host = host;
    status = demo_load(demo);
    if (status != DEMO_OK) {
        demo_destroy(demo);
        return status;
    }
    status = demo_build(demo);
    if (status != DEMO_OK) {
        demo_destroy(demo);
        return status;
    }
    return DEMO_OK;
}

void demo_destroy(demo_t *demo)
{
    if (demo == NULL)
        return;
    mesh_destroy(&demo->rover_mesh);
    mesh_destroy(&demo->crate_mesh);
    mesh_destroy(&demo->terrain_mesh);
    texture_destroy(&demo->rover_tex);
    texture_destroy(&demo->crate_tex);
    texture_destroy(&demo->rock_tex);
    texture_destroy(&demo->terrain_tex);
    skybox_destroy(&demo->sky);
}

demo_status_t demo_begin_frame(demo_t *demo)
{
    demo_status_t status = DEMO_OK;

    if (demo == NULL || demo->host.input == NULL)
        return DEMO_ERR_ARG;
    status = demo_edges(demo);
    if (status != DEMO_OK)
        return status;
    if (demo->chase) {
        float look_y = input_axis(demo->host.input, INPUT_ACTION_LOOK_Y);

        status = demo_camera(camera_add_boom(demo->host.camera, look_y));
        if (status != DEMO_OK)
            return status;
    }
    status = demo_control(control_turn(demo->host.control));
    if (status != DEMO_OK)
        return status;
    scene_update(demo->host.scene);
    return DEMO_OK;
}

demo_status_t demo_substep(demo_t *demo, float dt_s)
{
    demo_status_t status = DEMO_OK;

    if (demo == NULL || dt_s <= 0.0f)
        return DEMO_ERR_ARG;
    status = demo_control(control_drive(demo->host.control, dt_s));
    if (status != DEMO_OK)
        return status;
    status = demo_physics(physics_step(demo->host.physics, &demo->terrain, dt_s));
    if (status != DEMO_OK)
        return status;
    scene_update(demo->host.scene);
    return DEMO_OK;
}

demo_status_t demo_finish_frame(demo_t *demo)
{
    demo_status_t status = DEMO_OK;

    if (demo == NULL || demo->host.camera == NULL)
        return DEMO_ERR_ARG;
    status = demo_camera(camera_update(demo->host.camera, demo->host.scene));
    if (status != DEMO_OK)
        return status;
    scene_update(demo->host.scene);
    return DEMO_OK;
}

demo_status_t demo_reset(demo_t *demo)
{
    demo_status_t status = DEMO_OK;

    if (demo == NULL)
        return DEMO_ERR_ARG;
    status = demo_to_chase(demo);
    if (status != DEMO_OK)
        return status;
    status = demo_still_all(demo);
    if (status != DEMO_OK)
        return status;
    scene_update(demo->host.scene);
    status = demo_camera(camera_update(demo->host.camera, demo->host.scene));
    if (status != DEMO_OK)
        return status;
    scene_update(demo->host.scene);
    return DEMO_OK;
}

bool demo_chase(const demo_t *demo)
{
    if (demo == NULL)
        return false;
    return demo->chase;
}

bool demo_colliders(const demo_t *demo)
{
    if (demo == NULL)
        return false;
    return demo->show_colliders;
}
