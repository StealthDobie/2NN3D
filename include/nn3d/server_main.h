#ifndef NN_SERVER_MAIN_H
#define NN_SERVER_MAIN_H

#include "nn3d/server.h"

/* Supply a static const table. Time is monotonic in nanoseconds. Sleep may wake early. */
typedef struct {
    server_status_t (*now)(void *context, uint64_t *out_ns);
    server_status_t (*sleep)(void *context, uint64_t duration_ns);
    bool (*stop)(void *context);
} server_time_hooks_t;

typedef struct {
    const server_time_hooks_t *hooks;
    void *context;
} server_time_t;

/* Optional static const routing policy. Runs on transport connection before admission. */
typedef struct {
    size_t (*room)(void *context, net_t *endpoint, net_peer_t peer);
} server_routes_t;

typedef struct {
    server_cfg_t cfg; /* Leave poll_tick NULL. The runner owns that phase. */
    server_t *sessions; /* Optional caller storage for checked session operations. */
    server_payload_t full; /* Optional raw refusal datagram before a session exists. */
    net_t *udp; /* Endpoints are borrowed until deinit. Either may be NULL. */
    net_t *websocket;
    size_t poll_budget; /* Includes empty polls, yields and rejected events. */
    /* Datagrams per peer per tick, including control traffic before admission.
     * Zero leaves only the overall poll budget. */
    size_t peer_budget;
    const server_routes_t *routes;
} server_app_t;

typedef struct {
    uint64_t ticks;
    uint64_t slow_ticks;
    uint64_t worst_tick_ns;
    uint64_t dropped_frames;
    uint64_t polls;
    uint64_t limited;
    uint64_t refused;
    uint64_t yields;
} server_stats_t;

/* Implement both app hooks when linking the POSIX entry point. Initialize the caller's
 * zeroed storage from borrowed arguments. Clean up partial acquisitions on failure. */
server_status_t server_app_init(server_app_t *app, int argc, char **argv);

/* Release app resources after shutdown. The final counters are borrowed. */
void server_app_deinit(server_app_t *app, const server_stats_t *stats);

/* Borrow app and clock until stop or failure. Write counters to out. The total poll
 * limit bounds work even when a UDP batch yields NET_AGAIN. Each UDP poll may read
 * several datagrams. A backlog beyond the budget can defer other clients on that FIFO.
 * The caller owns both endpoints. Clock, sleep and polling errors terminate the run. */
server_status_t server_run(const server_app_t *app, server_stats_t *out, server_time_t time);

#endif /* NN_SERVER_MAIN_H */
