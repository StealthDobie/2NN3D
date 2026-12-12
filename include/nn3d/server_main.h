#ifndef NN_SERVER_MAIN_H
#define NN_SERVER_MAIN_H

#include "nn3d/server.h"

/* A monotonic clock in nanoseconds. Sleep may wake early. Failure ends the run. */
typedef struct {
    void *context;
    bool (*now)(void *context, uint64_t *ns);
    bool (*sleep)(void *context, uint64_t ns);
    bool (*stop)(void *context);
} server_time_t;

typedef struct {
    server_cfg_t cfg; /* Leave poll_tick NULL. The runner owns that phase. */
    server_t *sessions; /* Optional caller storage for resolving, broadcasting and kicking. */
    const uint8_t *full_reason; /* Optional borrowed, encoded refusal datagram. */
    size_t full_size;
    net_t *udp, *websocket; /* Borrowed until destroy. Either may be NULL. */
    size_t poll_budget; /* Includes empty polls and rejected events. */
    size_t peer_budget; /* Datagrams processed per peer. Zero uses poll_budget. */
    size_t (*room)(void *context, net_t *endpoint, net_peer_t peer);
} server_app_t;

typedef struct {
    uint64_t ticks, slow_ticks, worst_tick_ns, dropped_frames;
    uint64_t polls, limited, refused;
} server_stats_t;

/* Supply both functions when linking the engine entry point. A successful create
 * pairs with one destroy after all leave events. cfg.event receives fixed ticks,
 * joins, leaves and datagrams. For fair delivery reserve capacity times the
 * per-client allowance in messages_per_tick. UDP shares one kernel FIFO, so
 * consuming an excess packet still costs one poll. Each net_poll may perform
 * several transport-level reads. A full queue can defer other UDP clients.
 * Raw transport admission is suitable for trusted peers or local fixtures only. */
bool server_create(server_app_t *app, int argc, char **argv);
void server_destroy(server_app_t *app, const server_stats_t *stats);

/* Runs until stop or error. The caller retains ownership of both endpoints. */
bool server_run(const server_app_t *app, server_time_t time, server_stats_t *stats);

#endif
