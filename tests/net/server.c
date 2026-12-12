/* server.c: simulated admission, independent tick clocks and room delivery. */

#include <math.h>

#include "server_test.h"

enum { SERVER_TEST_LINKS = 4, SERVER_TEST_HZ = 60, SERVER_TEST_BURST = 100 };

typedef struct {
    uint64_t ticks;
    size_t joins;
    size_t leaves;
    size_t timeouts;
    size_t messages;
    server_client_t last;
} server_trace_t;

typedef struct {
    server_source_t source;
    server_test_peer_t client;
    net_peer_t peer;
} server_link_t;

/* Trace event timing in the borrowed context. */
static void server_test_record(void *context, const server_event_t *event);
/* Verify independent clocks, backlog limits and invalid time. */
static void server_test_clocks(server_cfg_t cfg);
/* Check admission before exercising a full table. */
static void server_test_sessions(server_cfg_t cfg);
/* Open a simulated link. Feed a request, a damaged response and a valid one. */
static server_status_t server_test_join(server_t *server, server_link_t *link, size_t room);
/* Forward one queued event to the server. */
static server_status_t server_test_feed(server_t *server, const server_link_t *link);
/* Verify isolated broadcasts and bounded delivery under load. */
static void server_test_rooms(server_t *server, server_link_t *links);
/* Verify the expected room payload under the recipient's identity. */
static void server_test_read(const server_test_peer_t *client);
/* Check disconnect, stale references, timeout and reinitialization. */
static void server_test_reuse(server_t *server, server_link_t *links, nn_ref_t old);
/* Verify partial broadcast success with a saturated recipient. */
static void server_test_partial(server_t *server, server_link_t *links);

int main(void)
{
    static const server_hooks_t hooks = {.event = server_test_record};
    server_cfg_t cfg = {
        .timestep = {.step_s = 1.0f / (float)SERVER_TEST_HZ, .max_frame_s = 1, .max_steps = 2},
        .capacity = 2, .messages_per_client = 1, .messages_per_tick = 2,
        .idle_ticks = 2, .hooks = &hooks, .admission = server_test_admission()
    };
    server_test_clocks(cfg);
    server_test_sessions(cfg);
    return EXIT_SUCCESS;
}

static void server_test_record(void *context, const server_event_t *event)
{
    server_trace_t *trace = context;
    CHECK(trace && event);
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
        CHECK(event->kind == SERVER_MESSAGE && event->size == 1);
        CHECK(event->bytes[0] == SERVER_TEST_INPUT);
        trace->messages++;
    }
}

static void server_test_clocks(server_cfg_t cfg)
{
    server_t a = {0};
    server_t b = {0};
    server_trace_t first = {0};
    server_trace_t second = {0};
    cfg.context = &first;
    CHECK(server_init(&a, cfg) == SERVER_OK);
    float step = cfg.timestep.step_s;
    cfg.timestep.step_s = step * 2;
    cfg.context = &second;
    CHECK(server_init(&b, cfg) == SERVER_OK);
    for (size_t i = 0; i < SERVER_TEST_HZ; i++) {
        CHECK(server_advance(&a, step) == SERVER_OK);
        CHECK(server_advance(&b, step) == SERVER_OK);
    }
    CHECK(first.ticks == 60 && second.ticks == 30 && a.overruns == 0);
    CHECK(server_advance(&a, step * 3) == SERVER_OK);
    CHECK(first.ticks == 62 && a.overruns == 1 && a.worst_frame_s == step * 3);
    CHECK(server_advance(&a, 0) == SERVER_OK && first.ticks == 62);
    CHECK(server_advance(&a, 2) == SERVER_OK && first.ticks == 64 && a.overruns == 2);
    CHECK(server_advance(&a, -1) == SERVER_ERR_ARG);
    CHECK(server_advance(&a, NAN) == SERVER_ERR_ARG && first.ticks == 64);
    cfg.timestep.step_s = NAN;
    CHECK(server_init(&a, cfg) == SERVER_ERR_ARG && a.tick == 64);
}

static void server_test_sessions(server_cfg_t cfg)
{
    server_t server = {0};
    server_trace_t trace = {0};
    cfg.context = &trace;
    CHECK(server_init(&server, cfg) == SERVER_OK);
    server_link_t links[SERVER_TEST_LINKS] = {0};
    CHECK(server_test_join(&server, &links[0], 0) == SERVER_OK);
    nn_ref_t old = trace.last.ref;
    server_client_t client = {0};
    CHECK(server_resolve(&server, &client, old) == SERVER_OK && client.source.data == &trace);
    CHECK(server_test_join(&server, &links[1], 1) == SERVER_OK);
    CHECK(server_test_join(&server, &links[2], 1) == SERVER_FULL);
    CHECK(trace.joins == 2);
    net_destroy(links[2].source.endpoint);
    net_destroy(links[2].client.endpoint);
    server_test_rooms(&server, links);
    server_test_reuse(&server, links, old);
    for (size_t i = 0; i < SERVER_TEST_LINKS; i++) {
        net_destroy(links[i].source.endpoint);
        net_destroy(links[i].client.endpoint);
    }
}

static server_status_t server_test_join(server_t *server, server_link_t *link, size_t room)
{
    net_t *pair[TEST_SIDES] = {0};
    CHECK(net_loop_create(pair, &(net_loop_config_t){.seed = TEST_SEED}) == NET_OK);
    server_trace_t *trace = server->cfg.context;
    size_t before = trace->joins;
    size_t messages = trace->messages;
    link->source = (server_source_t){.endpoint = pair[TEST_SERVER], .room = room, .data = trace};
    net_event_t connected = {0};
    CHECK(net_poll(link->source.endpoint, &connected) == NET_OK && connected.kind == NET_CONNECTED);
    link->peer = connected.peer;
    CHECK(server_receive(server, link->source, &connected) == SERVER_OK);
    CHECK(server_receive(server, link->source, &connected) == SERVER_ERR_PEER);
    CHECK(trace->joins == before);
    server_test_start(&link->client, pair[TEST_CLIENT]);
    CHECK(server_test_feed(server, link) == SERVER_OK);
    server_test_answer(&link->client, true);
    CHECK(server_test_feed(server, link) == SERVER_IGNORED);
    CHECK(trace->joins == before && trace->messages == messages);
    server_status_t status = server_test_feed(server, link);
    if (status == SERVER_OK) {
        server_test_open(&link->client);
        CHECK(trace->joins == before + 1);
    }
    return status;
}

static server_status_t server_test_feed(server_t *server, const server_link_t *link)
{
    net_event_t event = {0};
    CHECK(net_poll(link->source.endpoint, &event) == NET_OK);
    return server_receive(server, link->source, &event);
}

static void server_test_rooms(server_t *server, server_link_t *links)
{
    server_trace_t *trace = server->cfg.context;
    uint8_t byte = SERVER_TEST_INPUT;
    size_t sent = 0;
    server_payload_t payload = {.bytes = &byte, .size = 1};
    CHECK(server_broadcast(server, &sent, 0, payload) == SERVER_OK && sent == 1);
    server_test_read(&links[0].client);
    net_event_t event = {0};
    CHECK(net_poll(links[1].client.endpoint, &event) == NET_EMPTY);
    server_test_send(&links[0].client, true);
    CHECK(server_test_feed(server, &links[0]) == SERVER_IGNORED);
    CHECK(trace->messages == 0);
    for (size_t i = 0; i < SERVER_TEST_BURST; i++) {
        server_test_send(&links[0].client, false);
        server_status_t status = server_test_feed(server, &links[0]);
        CHECK(status == (i == 0 ? SERVER_OK : SERVER_LIMIT));
    }
    CHECK(trace->messages == 1 && trace->last.source.room == 0);
    server_test_send(&links[1].client, false);
    CHECK(net_poll(links[1].source.endpoint, &event) == NET_OK);
    CHECK(server_receive(server, links[0].source, &event) == SERVER_ERR_PEER);
    CHECK(server_receive(server, links[1].source, &event) == SERVER_OK);
    CHECK(trace->messages == 2 && trace->last.source.room == 1);
}

static void server_test_read(const server_test_peer_t *client)
{
    net_event_t event = {0};
    CHECK(net_poll(client->endpoint, &event) == NET_OK && event.kind == NET_DATAGRAM);
    CHECK(event.size > PACKET_ROUTE_BYTES && event.bytes[0] == SERVER_DATA);
    packet_stream_t stream = packet_reader(event.bytes + PACKET_ROUTE_BYTES,
                                           event.size - PACKET_ROUTE_BYTES);
    packet_message_t message = {0};
    packet_ack_t ack = {0};
    CHECK(packet_frame(&stream, &message, &ack, client->session.identity) == PACKET_OK);
    CHECK(message.size == 1 && message.data[0] == SERVER_TEST_INPUT);
}

static void server_test_reuse(server_t *server, server_link_t *links, nn_ref_t old)
{
    server_trace_t *trace = server->cfg.context;
    server_client_t client = {0};
    CHECK(net_disconnect(links[0].client.endpoint, links[0].client.session.peer) == NET_OK);
    net_event_t event = {0};
    CHECK(net_poll(links[0].source.endpoint, &event) == NET_OK && event.kind == NET_DISCONNECTED);
    CHECK(server_receive(server, links[0].source, &event) == SERVER_OK);
    CHECK(server_receive(server, links[0].source, &event) == SERVER_ERR_PEER);
    CHECK(server_test_join(server, &links[2], 1) == SERVER_OK);
    nn_ref_t fresh = trace->last.ref;
    CHECK(trace->joins == 3 && trace->leaves == 1 && fresh.slot == old.slot);
    CHECK(server_resolve(server, &client, old) == SERVER_ERR_PEER);
    CHECK(server_leave(server, old) == SERVER_ERR_PEER);
    server_test_partial(server, links);
    CHECK(trace->leaves == 2 && trace->timeouts == 1 && trace->last.peer.id == links[1].peer.id);
    nn_ref_t expired = trace->last.ref;
    CHECK(server_test_join(server, &links[3], 1) == SERVER_OK);
    CHECK(trace->last.ref.slot == expired.slot && trace->joins == 4);
    CHECK(server_resolve(server, &client, expired) == SERVER_ERR_PEER);
    CHECK(server_resolve(server, &client, fresh) == SERVER_OK);
    CHECK(server_leave(server, fresh) == SERVER_OK && trace->leaves == 3);
    CHECK(server_leave(server, fresh) == SERVER_ERR_PEER && trace->leaves == 3);
    *trace = (server_trace_t){0};
    CHECK(server_init(server, server->cfg) == SERVER_OK);
    net_destroy(links[2].source.endpoint);
    net_destroy(links[2].client.endpoint);
    CHECK(server_test_join(server, &links[2], 1) == SERVER_OK);
    CHECK(trace->last.ref.slot == fresh.slot);
    CHECK(server_resolve(server, &client, fresh) == SERVER_ERR_PEER);
    CHECK(server_leave(server, trace->last.ref) == SERVER_OK);
}

static void server_test_partial(server_t *server, server_link_t *links)
{
    for (size_t i = 0; i < NET_LOOP_PACKETS; i++)
        CHECK(net_send(links[1].source.endpoint, links[1].peer, NULL, 0) == NET_OK);
    uint8_t byte = SERVER_TEST_INPUT;
    size_t sent = 0;
    server_payload_t payload = {.bytes = &byte, .size = 1};
    CHECK(server_broadcast(server, &sent, 1, payload) == SERVER_ERR_SEND && sent == 1);
    server_test_read(&links[2].client);
    server_test_send(&links[2].client, false);
    net_event_t event = {0};
    CHECK(net_poll(links[2].source.endpoint, &event) == NET_OK);
    CHECK(server_receive(server, links[2].source, &event) == SERVER_LIMIT);
    float step = server->cfg.timestep.step_s;
    CHECK(server_advance(server, step) == SERVER_OK);
    CHECK(server_receive(server, links[2].source, &event) == SERVER_OK);
    CHECK(server_advance(server, step) == SERVER_OK);
    CHECK(server_receive(server, links[2].source, &event) == SERVER_IGNORED);
}
