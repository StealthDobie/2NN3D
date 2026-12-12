/* Checks virtual server time and session routing over the core's simulated links. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "nn3d/server.h"

#define CHECK(test)                                                       \
    do {                                                                  \
        if (!(test)) {                                                    \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #test);   \
            exit(EXIT_FAILURE);                                           \
        }                                                                 \
    } while (0)

typedef struct {
    uint64_t ticks;
    size_t joins, leaves, timeouts, messages;
    server_client_t last;
} trace_t;

/* Records notifications and checks their tick numbers against the callback sequence. */
static void record(void *context, const server_event_t *event);
/* Exercises two independent clocks, dropped backlog, the frame clamp and invalid input. */
static void clocks(server_cfg_t cfg);
/* Exercises admission, message limits, delivery, disconnects and handle lifetime. */
static void sessions(server_cfg_t cfg);

int main(void)
{
    server_cfg_t cfg = {.timestep = {.step_s = 1.0f / 60.0f, .max_frame_s = 1, .max_steps = 2},
                        .capacity = 2,
                        .messages_per_client = 1,
                        .messages_per_tick = 2,
                        .idle_ticks = 2,
                        .event = record};
    clocks(cfg);
    sessions(cfg);
    puts("server: fixed ticks, bounded catch-up, sessions, message limits and rooms passed");
    return EXIT_SUCCESS;
}

static void record(void *context, const server_event_t *event)
{
    trace_t *trace = context;
    if (event->kind == SERVER_TICK) {
        trace->ticks++;
        CHECK(event->tick == trace->ticks);
        return;
    }
    CHECK(event->tick == trace->ticks + (event->timed_out ? 1u : 0u));
    trace->last = event->client;
    if (event->kind == SERVER_JOIN)
        trace->joins++;
    else if (event->kind == SERVER_LEAVE) {
        trace->leaves++;
        if (event->timed_out)
            trace->timeouts++;
    } else {
        CHECK(event->kind == SERVER_MESSAGE && event->size == 1 && event->bytes[0] == 7);
        trace->messages++;
    }
}

static void clocks(server_cfg_t cfg)
{
    server_t a, b;
    trace_t first = {0}, second = {0};
    cfg.context = &first;
    CHECK(server_init(&a, cfg) == SERVER_OK);
    float dt = cfg.timestep.step_s;
    cfg.timestep.step_s = dt * 2;
    cfg.context = &second;
    CHECK(server_init(&b, cfg) == SERVER_OK);
    for (size_t i = 0; i < 60; i++) {
        CHECK(server_advance(&a, dt) == SERVER_OK);
        CHECK(server_advance(&b, dt) == SERVER_OK);
    }
    CHECK(first.ticks == 60 && second.ticks == 30 && a.overruns == 0);
    CHECK(server_advance(&a, dt * 3) == SERVER_OK);
    CHECK(first.ticks == 62 && a.overruns == 1 && a.worst_frame_s == dt * 3);
    CHECK(server_advance(&a, 0) == SERVER_OK && first.ticks == 62);
    CHECK(server_advance(&a, 2) == SERVER_OK && first.ticks == 64 && a.overruns == 2);
    CHECK(server_advance(&a, -1) == SERVER_ERR_ARG);
    CHECK(server_advance(&a, NAN) == SERVER_ERR_ARG && first.ticks == 64);
    cfg.timestep.step_s = NAN;
    CHECK(server_init(&a, cfg) == SERVER_ERR_ARG && a.tick == 64);
}

static void sessions(server_cfg_t cfg)
{
    server_t server;
    trace_t trace = {0};
    cfg.context = &trace;
    CHECK(server_init(&server, cfg) == SERVER_OK);
    net_t *links[4][2];
    net_event_t join[4], event;
    net_peer_t peers[4];
    net_loop_config_t loop = {.seed = 17};
    for (size_t i = 0; i < 4; i++) {
        CHECK(net_loop_create(links[i], &loop) == NET_OK);
        CHECK(net_poll(links[i][0], &join[i]) == NET_OK && join[i].kind == NET_CONNECTED);
        CHECK(net_poll(links[i][1], &event) == NET_OK && event.kind == NET_CONNECTED);
        peers[i] = event.peer;
    }
    CHECK(server_receive(&server, links[0][0], &join[0], 0, &trace) == SERVER_OK);
    nn_ref_t old = trace.last.ref;
    server_client_t client;
    CHECK(server_resolve(&server, &client, old) == SERVER_OK && client.data == &trace);
    CHECK(server_receive(&server, links[0][0], &join[0], 0, NULL) == SERVER_ERR_PEER);
    CHECK(server_receive(&server, links[1][0], &join[1], 1, NULL) == SERVER_OK);
    CHECK(server_receive(&server, links[2][0], &join[2], 1, NULL) == SERVER_FULL);
    CHECK(trace.joins == 2);

    size_t sent;
    uint8_t byte = 7;
    CHECK(server_broadcast(&server, &sent, 0, &byte, 1) == SERVER_OK && sent == 1);
    CHECK(net_poll(links[0][1], &event) == NET_OK && event.size == 1 && event.bytes[0] == byte);
    CHECK(net_poll(links[1][1], &event) == NET_EMPTY);
    for (size_t i = 0; i < 100; i++) {
        CHECK(net_send(links[0][1], peers[0], &byte, 1) == NET_OK);
        CHECK(net_poll(links[0][0], &event) == NET_OK);
        server_status_t status = server_receive(&server, links[0][0], &event, 1, NULL);
        CHECK(status == (i == 0 ? SERVER_OK : SERVER_LIMIT));
    }
    CHECK(trace.messages == 1 && trace.last.room == 0 && trace.last.data == &trace);
    CHECK(server_receive(&server, links[1][0], &event, 0, NULL) == SERVER_ERR_PEER);
    CHECK(net_send(links[1][1], peers[1], &byte, 1) == NET_OK);
    CHECK(net_poll(links[1][0], &event) == NET_OK);
    CHECK(server_receive(&server, links[1][0], &event, 0, NULL) == SERVER_OK);
    CHECK(trace.messages == 2 && trace.last.room == 1);

    CHECK(net_disconnect(links[0][1], peers[0]) == NET_OK);
    CHECK(net_poll(links[0][0], &event) == NET_OK && event.kind == NET_DISCONNECTED);
    CHECK(server_receive(&server, links[0][0], &event, 0, NULL) == SERVER_OK);
    CHECK(server_receive(&server, links[0][0], &event, 0, NULL) == SERVER_ERR_PEER);
    CHECK(server_receive(&server, links[2][0], &join[2], 1, NULL) == SERVER_OK);
    nn_ref_t fresh = trace.last.ref;
    CHECK(trace.joins == 3 && trace.leaves == 1 && fresh.slot == old.slot);
    CHECK(server_resolve(&server, &client, old) == SERVER_ERR_PEER);
    CHECK(server_leave(&server, old) == SERVER_ERR_PEER);

    /* A full queue on one link must not prevent delivery to the other recipient. */
    for (size_t i = 0; i < NET_LOOP_PACKETS; i++)
        CHECK(net_send(links[1][0], join[1].peer, NULL, 0) == NET_OK);
    CHECK(server_broadcast(&server, &sent, 1, &byte, 1) == SERVER_ERR_SEND && sent == 1);
    CHECK(net_poll(links[2][1], &event) == NET_OK && event.size == 1 && event.bytes[0] == byte);
    CHECK(net_send(links[2][1], peers[2], &byte, 1) == NET_OK);
    CHECK(net_poll(links[2][0], &event) == NET_OK);
    CHECK(server_receive(&server, links[2][0], &event, 0, NULL) == SERVER_LIMIT);
    CHECK(server_advance(&server, cfg.timestep.step_s) == SERVER_OK);
    CHECK(server_receive(&server, links[2][0], &event, 0, NULL) == SERVER_OK);
    CHECK(server_advance(&server, cfg.timestep.step_s) == SERVER_OK);
    CHECK(trace.leaves == 2 && trace.timeouts == 1 && trace.last.peer.id == join[1].peer.id);
    nn_ref_t expired = trace.last.ref;
    CHECK(server_receive(&server, links[3][0], &join[3], 1, NULL) == SERVER_OK);
    CHECK(trace.last.ref.slot == expired.slot && trace.joins == 4);
    CHECK(server_resolve(&server, &client, expired) == SERVER_ERR_PEER);
    CHECK(server_resolve(&server, &client, fresh) == SERVER_OK);
    CHECK(server_leave(&server, fresh) == SERVER_OK && trace.leaves == 3);
    CHECK(server_leave(&server, fresh) == SERVER_ERR_PEER && trace.leaves == 3);

    /* Reinitializing the table cannot revive a reference with the same slot index. */
    trace = (trace_t){0};
    CHECK(server_init(&server, cfg) == SERVER_OK);
    CHECK(server_receive(&server, links[2][0], &join[2], 1, NULL) == SERVER_OK);
    CHECK(trace.last.ref.slot == fresh.slot);
    CHECK(server_resolve(&server, &client, fresh) == SERVER_ERR_PEER);
    CHECK(server_leave(&server, trace.last.ref) == SERVER_OK);
    for (size_t i = 0; i < 4; i++) {
        net_destroy(links[i][0]);
        net_destroy(links[i][1]);
    }
}
