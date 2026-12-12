/* server_reference.c: localhost-only authoritative physics fixture for two clients. */

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "nn3d/control.h"
#include "nn3d/server_main.h"
#include "server_test.h"

enum {
    PLAYERS = 2,
    POLLS = 128,
    /* A local peer can send REQUEST, RESPONSE and its first input in one drain. */
    SERVER_REFERENCE_PEER_BUDGET = 3,
    SERVER_REFERENCE_HZ = 60,
    SERVER_REFERENCE_GRID = 64
};
static const uint8_t FULL = 2;
static const uint8_t KICK = 3;
static const float STEP = 1.0f / (float)SERVER_REFERENCE_HZ;
static const float RADIUS = 0.5f;
static const float SPACING = 2;
static const char *const ORIGINS[] = {"http://localhost"};

typedef struct {
    server_t sessions;
    nn_ref_t kick;
    scene_t scene;
    physics_world_t world;
    terrain_t terrain;
    input_t input[PLAYERS];
    control_t control[PLAYERS];
    size_t joins;
    size_t leaves;
    size_t moved;
} server_reference_t;

/* Set up the fixture's flat world. Any initialization error aborts the test. */
static server_status_t server_reference_setup(server_reference_t *state);
/* Attach one scripted player to the borrowed world. */
static void server_reference_player(server_reference_t *state, size_t i);
/* Listen on ephemeral ports. The app owns both endpoints even on partial failure. */
static server_status_t server_reference_listen(server_app_t *app);
/* Apply validated messages to borrowed per-client state. */
static void server_reference_event(void *context, const server_event_t *event);
/* Handle a one-byte input or kick request from a live player. */
static void server_reference_message(server_reference_t *state, const server_event_t *event);
/* Advance both physics bodies, remembering which ones moved. */
static void server_reference_tick(server_reference_t *state);

server_status_t server_app_init(server_app_t *app, int argc, char **argv)
{
    static const server_hooks_t hooks = {.event = server_reference_event};
    if (!app || !argv || argc != 1)
        return SERVER_ERR_ARG;
    server_reference_t *state = calloc(1, sizeof(*state));
    if (!state)
        return SERVER_ERR_SETUP;
    *app = (server_app_t){
        .sessions = &state->sessions, .full = {.bytes = &FULL, .size = sizeof(FULL)},
        .peer_budget = SERVER_REFERENCE_PEER_BUDGET, .poll_budget = POLLS,
        .cfg = {.capacity = PLAYERS, .messages_per_client = 1, .messages_per_tick = PLAYERS,
                .hooks = &hooks, .context = state, .admission = server_test_admission(),
                .timestep = {.step_s = STEP, .max_frame_s = 1, .max_steps = 2}}
    };
    server_status_t status = server_reference_setup(state);
    if (status == SERVER_OK)
        status = server_reference_listen(app);
    if (status != SERVER_OK)
        server_app_deinit(app, &(server_stats_t){0});
    return status;
}

void server_app_deinit(server_app_t *app, const server_stats_t *stats)
{
    assert(app && stats && app->cfg.context);
    server_reference_t *state = app->cfg.context;
    net_destroy(app->udp);
    net_destroy(app->websocket);
    terrain_deinit(&state->terrain);
    printf("%zu %zu %zu %" PRIu64 " %" PRIu64 " %" PRIu64 "\n",
           state->joins, state->leaves, state->moved, stats->ticks, stats->limited, stats->polls);
    free(state);
    *app = (server_app_t){0};
}

static server_status_t server_reference_listen(server_app_t *app)
{
    assert(app);
    net_config_t udp = {.host = "127.0.0.1", .carrier = NET_UDP};
    net_config_t websocket = {.host = udp.host, .carrier = NET_WEBSOCKET,
                              .origins = ORIGINS, .origin_count = 1};
    uint16_t first = 0;
    uint16_t second = 0;
    net_status_t opened = net_listen(&app->udp, &first, &udp);
    if (opened != NET_OK)
        return SERVER_ERR_SETUP;
    opened = net_listen(&app->websocket, &second, &websocket);
    if (opened != NET_OK)
        return SERVER_ERR_SETUP;
    printf("%" PRIu16 " %" PRIu16 "\n", first, second);
    fflush(stdout);
    return SERVER_OK;
}

static server_status_t server_reference_setup(server_reference_t *state)
{
    assert(state);
    CHECK(scene_init(&state->scene) == SCENE_OK);
    CHECK(physics_init(&state->world, &state->scene) == PHYSICS_OK);
    CHECK(terrain_init_flat(&state->terrain, TERRAIN_MIN_GRID, SERVER_REFERENCE_GRID, 0)
          == TERRAIN_OK);
    for (size_t i = 0; i < PLAYERS; i++)
        server_reference_player(state, i);
    return SERVER_OK;
}

static void server_reference_player(server_reference_t *state, size_t i)
{
    assert(state && i < PLAYERS);
    size_t node = 0;
    size_t body = 0;
    vec3_t start = vec_make((float)i * SPACING, RADIUS, 0);
    CHECK(scene_add(&state->scene, &node, NN_NONE) == SCENE_OK);
    CHECK(scene_set_position(&state->scene, node, start) == SCENE_OK);
    CHECK(input_init(&state->input[i], (input_map_t){0}) == INPUT_OK);
    input_script_enable(&state->input[i], true);
    physics_desc_t desc = {.node = node, .shape = PHYSICS_SHAPE_SPHERE,
                           .radius_m = RADIUS, .inverse_mass = 1};
    control_cfg_t cfg = {.scene = &state->scene, .physics = &state->world,
                         .input = &state->input[i], .tuning = {.accel_mps2 = 1},
                         .actions = {.forward = 0, .strafe = 1, .rise = 2,
                                     .look_x = 3, .look_y = 4, .jump = 5}};
    CHECK(physics_add(&state->world, &body, desc) == PHYSICS_OK);
    CHECK(control_init(&state->control[i], cfg) == CONTROL_OK);
    CHECK(control_attach(&state->control[i], node, body, CONTROL_DRIVE_PHYSICS) == CONTROL_OK);
}

static void server_reference_event(void *context, const server_event_t *event)
{
    server_reference_t *state = context;
    assert(state && event);
    switch (event->kind) {
    case SERVER_JOIN:
        state->joins++;
        break;
    case SERVER_LEAVE:
        state->leaves++;
        input_script_axis(&state->input[event->client.ref.slot], 0, 0);
        break;
    case SERVER_MESSAGE:
        server_reference_message(state, event);
        break;
    case SERVER_TICK:
        server_reference_tick(state);
        break;
    default:
        CHECK(false);
        break;
    }
}

static void server_reference_message(server_reference_t *state, const server_event_t *event)
{
    assert(state && event);
    if (event->size != 1)
        return;
    nn_ref_t ref = event->client.ref;
    if (event->bytes[0] == KICK)
        state->kick = ref;
    if (event->bytes[0] <= 1) {
        input_script_axis(&state->input[ref.slot], 0, (float)event->bytes[0]);
        server_payload_t payload = {.bytes = event->bytes, .size = event->size};
        CHECK(server_send(&state->sessions, ref, payload) == SERVER_OK);
    }
}

static void server_reference_tick(server_reference_t *state)
{
    assert(state);
    if (state->kick.generation) {
        server_payload_t reason = {.bytes = &KICK, .size = sizeof(KICK)};
        CHECK(server_kick(&state->sessions, state->kick, reason) == SERVER_OK);
        state->kick = NN_REF_NONE;
    }
    scene_update(&state->scene);
    for (size_t i = 0; i < PLAYERS; i++)
        CHECK(control_drive(&state->control[i], STEP) == CONTROL_OK);
    CHECK(physics_step(&state->world, &state->terrain, STEP) == PHYSICS_OK);
    for (size_t i = 0; i < PLAYERS; i++) {
        if (state->world.bodies[i].velocity_mps.z < 0)
            state->moved |= (size_t)1 << i;
    }
}
