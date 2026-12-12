/* Loopback-only fixture. One binary axis per peer, echoed after validation. */
#include <inttypes.h>
#include <stdio.h>

#include "nn3d/control.h"
#include "nn3d/server_main.h"

enum { PLAYERS = 2, POLLS = 128 };
static const uint8_t FULL = 2, KICK = 3;
static const float STEP = 1.0f / 60.0f;
static const char *const ORIGINS[] = {"http://localhost"};
static struct {
    server_t sessions;
    nn_ref_t kick;
    scene_t scene;
    physics_world_t world;
    terrain_t terrain;
    input_t input[PLAYERS];
    control_t control[PLAYERS];
    size_t joins, leaves, moved;
} state;

/* Builds a pair of independent input targets on a flat plane. */
static bool setup(void);
/* Accepts one-byte inputs and drives the authoritative physics step. */
static void handle(void *context, const server_event_t *event);

bool server_create(server_app_t *app, int argc, char **argv)
{
    (void)argv;
    if (argc != 1)
        return false;
    app->cfg = (server_cfg_t){.capacity = PLAYERS, .messages_per_client = 1,
                              .messages_per_tick = PLAYERS, .event = handle,
                              .timestep = {STEP, 1, 2}};
    app->sessions = &state.sessions;
    app->full_reason = &FULL;
    app->full_size = sizeof(FULL);
    app->peer_budget = 1;
    app->poll_budget = POLLS;
    net_config_t udp = {.host = "127.0.0.1", .carrier = NET_UDP};
    net_config_t ws = {.host = udp.host, .carrier = NET_WEBSOCKET,
                       .origins = ORIGINS, .origin_count = 1};
    uint16_t a, b;
    if (!setup() || net_listen(&app->udp, &a, &udp) != NET_OK ||
        net_listen(&app->websocket, &b, &ws) != NET_OK) {
        server_destroy(app, &(server_stats_t){0});
        return false;
    }
    printf("%u %u\n", (unsigned)a, (unsigned)b);
    fflush(stdout);
    return true;
}

void server_destroy(server_app_t *app, const server_stats_t *stats)
{
    net_destroy(app->udp);
    net_destroy(app->websocket);
    terrain_deinit(&state.terrain);
    printf("%zu %zu %zu %" PRIu64 " %" PRIu64 " %" PRIu64 "\n",
           state.joins, state.leaves, state.moved, stats->ticks, stats->limited, stats->polls);
}

static bool setup(void)
{
    if (scene_init(&state.scene) != SCENE_OK ||
        physics_init(&state.world, &state.scene) != PHYSICS_OK ||
        terrain_init_flat(&state.terrain, TERRAIN_MIN_GRID, 64, 0) != TERRAIN_OK)
        return false;
    for (size_t i = 0; i < PLAYERS; i++) {
        size_t node, body;
        vec3_t start = vec_make((float)i * 2, 0.5f, 0);
        if (scene_add(&state.scene, &node, NN_NONE) != SCENE_OK ||
            scene_set_position(&state.scene, node, start) != SCENE_OK ||
            input_init(&state.input[i], (input_map_t){0}) != INPUT_OK)
            return false;
        input_script_enable(&state.input[i], true);
        physics_desc_t desc = {.node = node, .shape = PHYSICS_SHAPE_SPHERE,
                               .radius_m = 0.5f, .inverse_mass = 1};
        control_cfg_t cfg = {.scene = &state.scene, .physics = &state.world,
                             .input = &state.input[i], .actions = {0, 1, 2, 3, 4, 5},
                             .tuning = {.accel_mps2 = 1}};
        if (physics_add(&state.world, &body, desc) != PHYSICS_OK ||
            control_init(&state.control[i], cfg) != CONTROL_OK ||
            control_attach(&state.control[i], node, body, CONTROL_DRIVE_PHYSICS) != CONTROL_OK)
            return false;
    }
    return true;
}

static void handle(void *context, const server_event_t *event)
{
    (void)context;
    size_t slot = event->client.ref.slot;
    if (event->kind == SERVER_JOIN)
        state.joins++;
    if (event->kind == SERVER_LEAVE) {
        state.leaves++;
        input_script_axis(&state.input[slot], 0, 0);
    }
    if (event->kind == SERVER_MESSAGE && event->size == 1 && event->bytes[0] <= 1) {
        input_script_axis(&state.input[slot], 0, (float)event->bytes[0]);
        (void)net_send(event->client.endpoint, event->client.peer, event->bytes, event->size);
    }
    if (event->kind == SERVER_MESSAGE && event->size == 1 && event->bytes[0] == KICK)
        state.kick = event->client.ref;
    if (event->kind == SERVER_TICK) {
        if (state.kick.generation) {
            (void)server_kick(&state.sessions, state.kick, &KICK, sizeof(KICK));
            state.kick = (nn_ref_t){0};
        }
        scene_update(&state.scene);
        for (size_t i = 0; i < PLAYERS; i++)
            (void)control_drive(&state.control[i], STEP);
        (void)physics_step(&state.world, &state.terrain, STEP);
        for (size_t i = 0; i < PLAYERS; i++)
            if (state.world.bodies[i].velocity_mps.z < 0)
                state.moved |= (size_t)1 << i;
    }
}
