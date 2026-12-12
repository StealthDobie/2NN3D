#include <inttypes.h>
#include <math.h>
#include <stdio.h>

#include "nn3d/server_main.h"

enum { CARRIERS = 2, NS_PER_SECOND = 1000000000 };
typedef struct {
    server_t *server;
    const server_app_t *app;
    server_time_t time;
    server_stats_t *stats;
    size_t next;
    bool failed;
    uint64_t start;
} run_t;

/* Starts the tick timer before the first poll. */
static bool before_tick(void *context);
/* Alternates carriers, charging even dropped datagrams against the tick. */
static bool drain(run_t *run);
/* Routes notifications and measures the cost of each simulation tick. */
static void dispatch(void *context, const server_event_t *event);
/* Advances the fixed clock, subtracting work time before the next sleep. */
static bool drive(run_t *run);
/* Writes one diagnostic tagged with the current simulation step. */
static void report(const run_t *run, const char *level, const char *message);

bool server_run(const server_app_t *app, server_time_t time, server_stats_t *stats)
{
    if (!app || !stats || !time.now || !time.sleep || !time.stop || !app->cfg.event ||
        !app->poll_budget || app->cfg.poll_tick || app->cfg.timestep.step_s > UINT32_MAX ||
        app->cfg.timestep.step_s < 1.0 / NS_PER_SECOND)
        return false;
    *stats = (server_stats_t){0};
    if (app->full_size > NET_DATAGRAM_BYTES || (app->full_size && !app->full_reason))
        return false;
    server_t local;
    run_t run = {.app = app, .time = time, .stats = stats,
                 .server = app->sessions ? app->sessions : &local};
    server_cfg_t cfg = app->cfg;
    cfg.context = &run;
    cfg.event = dispatch;
    cfg.poll_tick = before_tick;
    if (server_init(run.server, cfg) != SERVER_OK)
        return false;
    report(&run, "info", "started");
    bool ok = drive(&run);
    for (size_t i = 0; i < cfg.capacity; i++) {
        nn_ref_t ref = run.server->slots[i].client.ref;
        if (ref.generation)
            (void)server_leave(run.server, ref);
    }
    /* Do not leave callbacks pointing at the runner's stack. */
    run.server->cfg = app->cfg;
    stats->dropped_frames = run.server->overruns;
    report(&run, ok ? "info" : "error", ok ? "stopped" : "host failure");
    return ok;
}

static bool drive(run_t *run)
{
    server_time_t time = run->time;
    uint64_t last;
    if (!time.now(time.context, &last))
        return false;
    while (!time.stop(time.context)) {
        uint64_t now;
        if (!time.now(time.context, &now) || now < last)
            return false;
        timestep_t *clock = &run->server->clock;
        double remaining = (double)clock->cfg.step_s - clock->accumulator_s;
        double elapsed = (double)(now - last) / NS_PER_SECOND;
        if (elapsed < remaining) {
            uint64_t ns = (uint64_t)ceil((remaining - elapsed) * NS_PER_SECOND);
            if (!time.sleep(time.context, ns))
                return false;
            continue;
        }
        last = now;
        if (server_advance(run->server, (float)elapsed) != SERVER_OK || run->failed)
            return false;
    }
    return true;
}

static void dispatch(void *context, const server_event_t *event)
{
    run_t *run = context;
    const server_cfg_t *cfg = &run->app->cfg;
    if (event->kind != SERVER_TICK) {
        cfg->event(cfg->context, event);
        if (event->timed_out)
            (void)net_disconnect(event->client.endpoint, event->client.peer);
        return;
    }
    server_time_t time = run->time;
    uint64_t end;
    if (run->failed || time.stop(time.context))
        return;
    cfg->event(cfg->context, event);
    run->stats->ticks++;
    if (!time.now(time.context, &end) || end < run->start) {
        run->failed = true;
        return;
    }
    uint64_t duration = end - run->start;
    if (duration > run->stats->worst_tick_ns)
        run->stats->worst_tick_ns = duration;
    if ((double)duration > (double)cfg->timestep.step_s * NS_PER_SECOND) {
        run->stats->slow_ticks++;
        report(run, "warn", "tick exceeded interval");
    }
}

static bool before_tick(void *context)
{
    run_t *run = context;
    if (run->failed || run->time.stop(run->time.context))
        return true;
    return run->time.now(run->time.context, &run->start) && drain(run);
}

static bool drain(run_t *run)
{
    const server_app_t *app = run->app;
    net_t *ends[CARRIERS] = {app->udp, app->websocket};
    struct { uint64_t id; size_t count; } peers[CARRIERS][NET_MAX_PEERS] = {0};
    size_t idle = 0;
    for (size_t left = app->poll_budget; left && idle < CARRIERS;) {
        size_t carrier = run->next;
        net_t *net = ends[carrier];
        run->next = (run->next + 1) % CARRIERS;
        idle++;
        if (!net)
            continue;
        left--;
        run->stats->polls++;
        net_event_t event;
        net_status_t status = net_poll(net, &event);
        if (status == NET_EMPTY || status == NET_AGAIN)
            continue;
        if (status != NET_OK)
            return false;
        idle = 0;
        if (event.kind == NET_DATAGRAM && app->peer_budget) {
            size_t i = 0;
            while (i < NET_MAX_PEERS && peers[carrier][i].id &&
                   peers[carrier][i].id != event.peer.id)
                i++;
            if (i == NET_MAX_PEERS || peers[carrier][i].count >= app->peer_budget) {
                run->stats->limited++;
                continue;
            }
            peers[carrier][i].id = event.peer.id;
            peers[carrier][i].count++;
        }
        size_t room = 0;
        if (event.kind == NET_CONNECTED && app->room)
            room = app->room(app->cfg.context, net, event.peer);
        server_status_t result = server_receive(run->server, net, &event, room, NULL);
        if (result == SERVER_FULL) {
            run->stats->refused++;
            if (app->full_size)
                (void)net_send(net, event.peer, app->full_reason, app->full_size);
            (void)net_disconnect(net, event.peer);
        } else if (result == SERVER_LIMIT) {
            run->stats->limited++;
        } else if (result != SERVER_OK && result != SERVER_ERR_PEER) {
            return false;
        }
    }
    return true;
}

static void report(const run_t *run, const char *level, const char *message)
{
    fprintf(stderr, "[%s] tick=%" PRIu64 " %s\n", level, run->server->tick, message);
}
