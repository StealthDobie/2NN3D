#ifndef ROVER_DEMO_H
#define ROVER_DEMO_H

#include "nn3d/audio.h"
#include "nn3d/camera.h"
#include "nn3d/control.h"
#include "nn3d/particle.h"
#include "nn3d/render.h"
#include "nn3d/skybox.h"
#include "nn3d/terrain.h"

enum { DEMO_PROP_COUNT = 24, DEMO_BIND_LIMIT = 32 };

typedef enum {
    DEMO_OK = 0,
    DEMO_ERR_ARG = -1,
    DEMO_ERR_IO = -2,
    DEMO_ERR_LIMIT = -3,
    DEMO_ERR_SCENE = -4,
    DEMO_ERR_PHYSICS = -5,
    DEMO_ERR_CAMERA = -6
} demo_status_t;

/* The demo's input actions. The engine only sees them as numbers. */
typedef enum {
    DEMO_ACTION_FORWARD = 0,
    DEMO_ACTION_STRAFE = 1,
    DEMO_ACTION_RISE = 2,
    DEMO_ACTION_LOOK_X = 3,
    DEMO_ACTION_LOOK_Y = 4,
    DEMO_ACTION_JUMP = 5,
    DEMO_ACTION_TOGGLE = 6,
    DEMO_ACTION_RESET = 7,
    DEMO_ACTION_DEBUG = 8,
    DEMO_ACTION_QUIT = 9,
    DEMO_ACTION_COUNT = 10
} demo_action_t;

typedef enum {
    DEMO_SKIN_ROCK = 0,
    DEMO_SKIN_CRATE = 1
} demo_skin_t;

/* One crate-mesh prop: where it rests, how large, and whether it moves. */
typedef struct {
    demo_skin_t skin;
    float x_m;
    float z_m;
    float scale;
    bool dynamic;
} demo_prop_t;

/* Course storage outlives the input map that borrows its bindings. */
typedef struct {
    demo_prop_t props[DEMO_PROP_COUNT];
    input_axis_bind_t axes[DEMO_BIND_LIMIT];
    input_edge_bind_t edges[DEMO_BIND_LIMIT];
    size_t prop_count;
    size_t axis_count;
    size_t edge_count;
    float player_x;
    float player_z;
} demo_course_t;

/* Loads the course file under root. Fails on unknown, excessive or malformed records. */
demo_status_t demo_load_course(demo_course_t *course, const char *root);

/* One simulated prop. spawn is the reset pose. */
typedef struct {
    size_t node;
    size_t body;
    vec3_t spawn;
} demo_slot_t;

/* Borrowed contexts. The demo does not own them. scene and physics are
 * initialized. The demo configures input from the course. camera and control are
 * storage the demo initializes with its own tuning. asset_root is the
 * directory holding meshes/ and textures/. Every pointer, asset_root
 * included, must stay valid until demo_deinit. */
typedef struct {
    scene_t *scene;
    physics_world_t *physics;
    camera_t *camera;
    control_t *control;
    input_t *input;
    const char *asset_root;
} demo_host_t;

/* Loaded assets and the spawned slots. chase selects the follow camera.
 * show_colliders is the debug wireframe flag. */
typedef struct {
    demo_host_t host;
    audio_sound_t *switch_sound;

    demo_course_t course;
    terrain_t terrain;
    skybox_t sky;
    mesh_t rover_mesh;
    mesh_t crate_mesh;
    mesh_t terrain_mesh;
    texture_t rover_tex;
    texture_t crate_tex;
    texture_t rock_tex;
    texture_t terrain_tex;
    size_t terrain_node;
    size_t mast;
    size_t camera_node;
    demo_slot_t player;
    demo_slot_t props[DEMO_PROP_COUNT];
    particle_emitter_t dust;
    size_t dust_nodes[PARTICLE_CAPACITY];
    float dust_delay_s;
    bool chase;
    bool show_colliders;
} demo_t;

/* Sky colour, sun direction, and collider line colour for the demo. */
render_env_t demo_env(void);

/* Loads assets and spawns the drive. Needs a current GL context.
 * Fails with DEMO_ERR_ARG when a host pointer is NULL.
 * Fails with DEMO_ERR_IO when a file or upload fails.
 * Fails with DEMO_ERR_LIMIT when a path does not fit.
 * Fails with DEMO_ERR_SCENE, DEMO_ERR_PHYSICS, or DEMO_ERR_CAMERA on a bad spawn.
 * A failure leaves the demo empty. */
demo_status_t demo_init(demo_t *demo, demo_host_t host);

/* Releases the assets owned by the demo. Safe on a zeroed demo. */
void demo_deinit(demo_t *demo);

/* Consumes this frame's input snapshot before the physics steps. */
demo_status_t demo_begin_frame(demo_t *demo);

/* Advances the simulation by dt_s. */
demo_status_t demo_substep(demo_t *demo, float dt_s);

/* Places the chase camera after the last substep. */
demo_status_t demo_finish_frame(demo_t *demo);

/* Restores the chase-camera spawn. */
demo_status_t demo_reset(demo_t *demo);

/* True while the camera is parented to the player. */
bool demo_is_chasing(const demo_t *demo);

/* True while collider lines should be drawn. */
bool demo_shows_colliders(const demo_t *demo);

#endif /* ROVER_DEMO_H */
