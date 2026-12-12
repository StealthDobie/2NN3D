/* server_clock.c: deterministic scheduler checks with a shared localhost UDP FIFO. */

#include <errno.h>
#include <time.h>

#include "net_internal.h"
#include "nn3d/server_main.h"
#include "server_test.h"

enum {
    CLOCK_INTERVAL_NS = 125000000,
    CLOCK_TICKS = 8,
    CLOCK_BUDGET = 48,
    CLOCK_PLAYERS = 2,
    CLOCK_EXCESS = 8,
    CLOCK_REJECTED = 32,
    CLOCK_STALL = 3,
    CLOCK_RETRIES = 250,
    CLOCK_RETRY_NS = 1000000
};
static const float CLOCK_NS_PER_S = 1.0e9f;

/* Only expected datagrams can delay a poll. Virtual time never advances while waiting. */
typedef struct {
    net_t base;
    net_t *socket;
    size_t expected;
} server_clock_udp_t;

typedef struct {
    uint64_t now;
    uint64_t ticks;
    uint64_t sleeps;
    bool fail_sleep;
    bool stall;
    size_t messages;
    size_t joins;
    size_t leaves;
    server_clock_udp_t listener;
    server_clock_udp_t clients[CLOCK_PLAYERS];
    server_test_peer_t players[CLOCK_PLAYERS];
    net_t *extra;
    net_peer_t rejected;
} server_clock_t;

/* Read the virtual clock into borrowed storage. */
static server_status_t server_clock_read(void *context, uint64_t *out);
/* Advance virtual time or simulate a failed sleep. */
static server_status_t server_clock_sleep(void *context, uint64_t duration);
/* Stop at the target tick. */
static bool server_clock_is_done(void *context);
/* Trace game callbacks, injecting a one-time stall when configured. */
static void server_clock_record(void *context, const server_event_t *event);
/* Run one UDP fixture with the other carrier absent or idle. */
static void server_clock_fairness(server_app_t app, server_time_t time, bool idle);
/* Advance both clients together, requiring delivery in the first eligible tick. */
static void server_clock_clients(server_clock_t *clock);
/* Queue a burst, a UDP yield and a second player's input in FIFO order. */
static void server_clock_burst(server_clock_t *clock);
/* Bind a real socket to the test clock. The adapter owns the socket until destruction. */
static net_t *server_clock_bind(server_clock_udp_t *udp, net_t *socket);
/* Retry only an empty read with known traffic in flight. Forward real budget yields. */
static net_status_t server_clock_poll(net_t *base, net_event_t *out);
/* Yield to loopback delivery without advancing the virtual clock. */
static void server_clock_pause(void);
/* Forward borrowed bytes to the real socket. */
static net_status_t server_clock_send(net_t *base, net_peer_t peer, const uint8_t *bytes,
                                      size_t size);
/* Forward a disconnect on a live test endpoint. */
static net_status_t server_clock_disconnect(net_t *base, net_peer_t peer);
/* Release the socket. The enclosing fixture owns the adapter itself. */
static void server_clock_destroy(net_t *base);

int main(void)
{
    static const server_time_hooks_t hooks = {
        .now = server_clock_read, .sleep = server_clock_sleep, .stop = server_clock_is_done
    };
    static const server_hooks_t events = {.event = server_clock_record};
    server_clock_t clock = {0};
    server_time_t time = {.hooks = &hooks, .context = &clock};
    server_app_t app = {
        .poll_budget = CLOCK_BUDGET, .peer_budget = 1,
        /* Only the runner's peer budget may suppress the first player's excess frames. */
        .cfg = {.capacity = CLOCK_PLAYERS, .messages_per_client = CLOCK_EXCESS + 1,
                .messages_per_tick = CLOCK_EXCESS + CLOCK_PLAYERS,
                .admission = server_test_admission(),
                .timestep = {.step_s = (float)CLOCK_INTERVAL_NS / CLOCK_NS_PER_S,
                             .max_frame_s = 1, .max_steps = 2},
                .hooks = &events, .context = &clock}
    };
    server_stats_t stats = {0};
    CHECK(server_run(&app, &stats, time) == SERVER_OK);
    CHECK(clock.now == CLOCK_TICKS * CLOCK_INTERVAL_NS && stats.ticks == CLOCK_TICKS);
    CHECK(clock.sleeps == CLOCK_TICKS);
    clock = (server_clock_t){.fail_sleep = true};
    CHECK(server_run(&app, &stats, time) == SERVER_ERR_SLEEP && !stats.ticks);
    clock = (server_clock_t){.stall = true};
    CHECK(server_run(&app, &stats, time) == SERVER_OK);
    CHECK(stats.slow_ticks == 1 && stats.worst_tick_ns == CLOCK_STALL * CLOCK_INTERVAL_NS);
    CHECK(stats.dropped_frames == 1 && clock.sleeps == CLOCK_TICKS - 2);
    server_clock_fairness(app, time, false);
    server_clock_fairness(app, time, true);
    app.cfg.timestep.step_s = (float)UINT32_MAX;
    CHECK(server_run(&app, &stats, time) == SERVER_ERR_ARG);
    return EXIT_SUCCESS;
}

static server_status_t server_clock_read(void *context, uint64_t *out)
{
    const server_clock_t *clock = context;
    CHECK(clock && out);
    *out = clock->now;
    return SERVER_OK;
}

static server_status_t server_clock_sleep(void *context, uint64_t duration)
{
    server_clock_t *clock = context;
    CHECK(clock);
    if (clock->fail_sleep)
        return SERVER_ERR_SLEEP;
    clock->now += duration;
    clock->sleeps++;
    return SERVER_OK;
}

static bool server_clock_is_done(void *context)
{
    const server_clock_t *clock = context;
    return clock->ticks >= CLOCK_TICKS;
}

static void server_clock_record(void *context, const server_event_t *event)
{
    server_clock_t *clock = context;
    CHECK(clock && event);
    if (event->kind == SERVER_JOIN)
        clock->joins++;
    if (event->kind == SERVER_LEAVE)
        clock->leaves++;
    if (event->kind == SERVER_MESSAGE) {
        CHECK(event->size == 1 && event->bytes[0] == SERVER_TEST_INPUT);
        clock->messages++;
    }
    if (event->kind != SERVER_TICK)
        return;
    clock->ticks++;
    if (clock->ticks == 1 && clock->stall)
        clock->now += CLOCK_STALL * CLOCK_INTERVAL_NS;
    if (clock->extra)
        server_clock_clients(clock);
}

static void server_clock_fairness(server_app_t app, server_time_t time, bool idle)
{
    static const char *const origins[] = {"http://localhost"};
    server_clock_t *clock = time.context;
    *clock = (server_clock_t){0};
    net_config_t udp = {.carrier = NET_UDP, .host = "127.0.0.1",
                        .max_peers_per_address = CLOCK_PLAYERS};
    uint16_t port = 0;
    net_t *listener = NULL;
    CHECK(net_listen(&listener, &port, &udp) == NET_OK);
    app.udp = server_clock_bind(&clock->listener, listener);
    clock->listener.expected = CLOCK_PLAYERS;
    udp.port = port;
    if (idle) {
        net_config_t websocket = {.carrier = NET_WEBSOCKET, .host = udp.host,
                                  .origins = origins, .origin_count = 1};
        CHECK(net_listen(&app.websocket, &port, &websocket) == NET_OK);
    }
    for (size_t i = 0; i < CLOCK_PLAYERS; i++) {
        net_t *endpoint = NULL;
        CHECK(net_connect(&endpoint, &udp) == NET_OK);
        net_t *client = server_clock_bind(&clock->clients[i], endpoint);
        server_test_start(&clock->players[i], client);
    }
    CHECK(net_connect(&clock->extra, &udp) == NET_OK);
    net_event_t event = {0};
    CHECK(net_poll(clock->extra, &event) == NET_OK && event.kind == NET_CONNECTED);
    clock->rejected = event.peer;
    server_stats_t stats = {0};
    CHECK(server_run(&app, &stats, time) == SERVER_OK);
    CHECK(clock->joins == CLOCK_PLAYERS && clock->leaves == CLOCK_PLAYERS);
    CHECK(stats.yields > 0 && stats.limited == CLOCK_EXCESS);
    CHECK(stats.ticks == CLOCK_TICKS && stats.polls <= CLOCK_TICKS * CLOCK_BUDGET);
    for (size_t i = 0; i < CLOCK_PLAYERS; i++)
        net_destroy(clock->players[i].endpoint);
    net_destroy(clock->extra);
    net_destroy(app.udp);
    net_destroy(app.websocket);
}

static void server_clock_clients(server_clock_t *clock)
{
    CHECK(clock && clock->listener.expected == 0);
    if (clock->ticks == 1) {
        CHECK(clock->joins == 0);
        for (size_t i = 0; i < CLOCK_PLAYERS; i++) {
            clock->clients[i].expected = 1;
            server_test_answer(&clock->players[i], false);
        }
        clock->listener.expected = CLOCK_PLAYERS;
    }
    if (clock->ticks == 2) {
        CHECK(clock->joins == CLOCK_PLAYERS);
        for (size_t i = 0; i < CLOCK_PLAYERS; i++) {
            clock->clients[i].expected = 1;
            server_test_open(&clock->players[i]);
        }
        server_clock_burst(clock);
    }
    if (clock->ticks >= 3)
        CHECK(clock->messages == CLOCK_PLAYERS);
}

static void server_clock_burst(server_clock_t *clock)
{
    CHECK(clock && clock->extra);
    for (size_t i = 0; i <= CLOCK_EXCESS; i++)
        server_test_send(&clock->players[0], false);
    /* The listener has no more per-address slots. These consume UDP read batches. */
    for (size_t i = 0; i < CLOCK_REJECTED; i++)
        CHECK(net_send(clock->extra, clock->rejected, NULL, 0) == NET_OK);
    server_test_send(&clock->players[1], false);
    clock->listener.expected = CLOCK_EXCESS + CLOCK_PLAYERS;
    /* Let the rejected burst form one backlog before testing the native read budget. */
    server_clock_pause();
}

static net_t *server_clock_bind(server_clock_udp_t *udp, net_t *socket)
{
    static const net_ops_t ops = {
        .poll = server_clock_poll, .send = server_clock_send,
        .disconnect = server_clock_disconnect, .destroy = server_clock_destroy
    };
    CHECK(udp && socket);
    *udp = (server_clock_udp_t){.base = {.ops = &ops}, .socket = socket};
    return &udp->base;
}

static net_status_t server_clock_poll(net_t *base, net_event_t *out)
{
    server_clock_udp_t *udp = (server_clock_udp_t *)base;
    CHECK(udp && udp->socket && out);
    net_status_t status = net_poll(udp->socket, out);
    for (size_t i = 0; i < CLOCK_RETRIES && udp->expected && status == NET_EMPTY; i++) {
        server_clock_pause();
        status = net_poll(udp->socket, out);
    }
    if (status == NET_OK && out->kind == NET_DATAGRAM) {
        CHECK(udp->expected > 0);
        udp->expected--;
    }
    return status;
}

static void server_clock_pause(void)
{
    const struct timespec delay = {.tv_nsec = CLOCK_RETRY_NS};
    int result = nanosleep(&delay, NULL);
    CHECK(result == 0 || errno == EINTR);
}

static net_status_t server_clock_send(net_t *base, net_peer_t peer, const uint8_t *bytes,
                                      size_t size)
{
    const server_clock_udp_t *udp = (server_clock_udp_t *)base;
    CHECK(udp && udp->socket);
    return net_send(udp->socket, peer, bytes, size);
}

static net_status_t server_clock_disconnect(net_t *base, net_peer_t peer)
{
    const server_clock_udp_t *udp = (server_clock_udp_t *)base;
    CHECK(udp && udp->socket);
    return net_disconnect(udp->socket, peer);
}

static void server_clock_destroy(net_t *base)
{
    server_clock_udp_t *udp = (server_clock_udp_t *)base;
    CHECK(udp && udp->socket);
    net_destroy(udp->socket);
    udp->socket = NULL;
}
