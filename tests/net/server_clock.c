/* Checks virtual server time and session routing over the core's simulated links. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "nn3d/server_main.h"

#define CHECK(test)                                                       \
    do {                                                                  \
        if (!(test)) {                                                    \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #test);   \
            exit(EXIT_FAILURE);                                           \
        }                                                                 \
    } while (0)

enum { INTERVAL = 125000000, TICKS = 8, BUDGET = 6 };
typedef struct {
    uint64_t ns, ticks, sleeps;
    bool fail_sleep;
    size_t messages, joins, leaves;
    bool stall;
} fixture_t;

/* Reads the virtual clock. */
static bool read_time(void *context, uint64_t *out);
/* Advances virtual time without waiting. */
static bool advance_time(void *context, uint64_t ns);
/* Stops at the target tick. */
static bool done(void *context);
/* Records fairness and injects three ticks of work once. */
static void record_event(void *context, const server_event_t *event);

int main(void)
{
    fixture_t f = {0};
    server_time_t time = {&f, read_time, advance_time, done};
    server_app_t app = {.poll_budget = BUDGET,
                        .cfg = {.capacity = 2, .messages_per_client = 1,
                                .messages_per_tick = 2, .timestep = {0.125f, 1, 2},
                                .event = record_event, .context = &f}};
    server_stats_t stats;
    CHECK(server_run(&app, time, &stats));
    CHECK(f.ns == TICKS * INTERVAL && stats.ticks == TICKS && f.sleeps == TICKS);
    f = (fixture_t){.fail_sleep = true};
    CHECK(!server_run(&app, time, &stats) && !stats.ticks);
    net_t *a[2], *b[2];
    CHECK(net_loop_create(a, &(net_loop_config_t){.seed = 1}) == NET_OK);
    CHECK(net_loop_create(b, &(net_loop_config_t){.seed = 2}) == NET_OK);
    app.udp = a[0];
    app.websocket = b[0];
    net_event_t e;
    uint8_t byte = 1;
    CHECK(net_poll(a[1], &e) == NET_OK);
    for (size_t i = 0; i < 32; i++)
        CHECK(net_send(a[1], e.peer, &byte, 1) == NET_OK);
    CHECK(net_poll(b[1], &e) == NET_OK);
    CHECK(net_send(b[1], e.peer, &byte, 1) == NET_OK);
    f = (fixture_t){.stall = true};
    CHECK(server_run(&app, time, &stats));
    CHECK(f.joins == 2 && f.leaves == 2 && stats.limited > 0);
    CHECK(stats.ticks == TICKS && stats.polls <= TICKS * BUDGET);
    CHECK(stats.slow_ticks == 1 && stats.worst_tick_ns == 3 * INTERVAL);
    CHECK(stats.dropped_frames == 1 && f.sleeps == TICKS - 2);
    for (size_t i = 0; i < 2; i++) {
        net_destroy(a[i]);
        net_destroy(b[i]);
    }
    return EXIT_SUCCESS;
}

static bool read_time(void *context, uint64_t *out)
{
    fixture_t *f = context;
    *out = f->ns;
    return true;
}

static bool advance_time(void *context, uint64_t ns)
{
    fixture_t *f = context;
    if (f->fail_sleep)
        return false;
    f->ns += ns;
    f->sleeps++;
    return true;
}

static bool done(void *context)
{
    return ((fixture_t *)context)->ticks >= TICKS;
}

static void record_event(void *context, const server_event_t *event)
{
    fixture_t *f = context;
    if (event->kind == SERVER_JOIN)
        f->joins++;
    if (event->kind == SERVER_LEAVE)
        f->leaves++;
    if (event->kind == SERVER_MESSAGE)
        f->messages++;
    if (event->kind == SERVER_TICK && ++f->ticks == 1 && f->stall) {
        CHECK(f->messages == 2);
        f->ns += 3 * INTERVAL;
    }
}
