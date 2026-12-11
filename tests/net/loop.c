/* Exercises the public, virtual-time link with no sockets, wall clock or game loop. */

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/net.h"

enum { SAMPLE_COUNT = 10000, LOSS_MIN = 1800, LOSS_MAX = 2200 };
typedef struct {
    uint32_t highest;
    unsigned inversions, copies, received;
    bool seen[SAMPLE_COUNT];
    uint64_t hash;
} sample_t;

/* Runs a fixed schedule and verifies every arrival against its send time. */
static bool loop_sample(sample_t *sample, const net_loop_config_t *config);
/* Drains arrivals and records their exact order and virtual timestamps. */
static bool loop_drain(sample_t *sample, net_t *receiver, uint32_t now,
                       const net_loop_config_t *config);
/* Checks queue saturation, peer lifetime and empty datagrams. */
static bool loop_edges(void);

int main(void)
{
    net_loop_config_t config = {.seed = 321, .loss = 2000, .delay_ms = 3, .jitter_ms = 5};
    sample_t first = {0}, repeat = {0};
    if (!loop_sample(&first, &config) || !loop_sample(&repeat, &config) ||
        first.hash != repeat.hash || first.received != repeat.received ||
        first.received < SAMPLE_COUNT - LOSS_MAX || first.received > SAMPLE_COUNT - LOSS_MIN)
        return EXIT_FAILURE;
    printf("%u of %u delivered (expected 80%% +/- 2%%), delay 3..8 ms, repeat hash %016" PRIx64
           "\n",
           first.received, SAMPLE_COUNT, first.hash);
    config.loss = 0;
    config.jitter_ms = 0;
    config.duplicate = NET_RATE_SCALE;
    config.reorder = NET_RATE_SCALE / 2;
    config.reorder_ms = 4;
    sample_t disorder = {0};
    if (!loop_sample(&disorder, &config) || disorder.received != SAMPLE_COUNT * 2 ||
        disorder.copies != SAMPLE_COUNT || disorder.inversions == 0 || !loop_edges())
        return EXIT_FAILURE;
    printf("%u duplicate arrivals, %u arrivals behind a later datagram\n", disorder.copies,
           disorder.inversions);
    return EXIT_SUCCESS;
}

static bool loop_sample(sample_t *sample, const net_loop_config_t *config)
{
    net_t *pair[2] = {0};
    if (net_loop_create(pair, config) != NET_OK)
        return false;
    net_event_t sender = {0}, receiver = {0};
    bool ok = net_poll(pair[0], &sender) == NET_OK && sender.kind == NET_CONNECTED &&
              net_poll(pair[1], &receiver) == NET_OK && receiver.kind == NET_CONNECTED;
    uint32_t end = SAMPLE_COUNT + config->delay_ms + config->jitter_ms + config->reorder_ms;
    for (uint32_t t = 0; t <= end && ok; t++) {
        if (t < SAMPLE_COUNT)
            ok = net_send(pair[0], sender.peer, (const uint8_t *)&t, sizeof(t)) == NET_OK;
        ok = ok && loop_drain(sample, pair[1], t, config) && net_loop_advance(pair[1], 1) == NET_OK;
    }
    net_destroy(pair[0]);
    net_destroy(pair[1]);
    return ok;
}

static bool loop_drain(sample_t *s, net_t *receiver, uint32_t now, const net_loop_config_t *config)
{
    net_event_t event = {0};
    for (size_t n = 0; n <= NET_LOOP_PACKETS; n++) {
        net_status_t status = net_poll(receiver, &event);
        if (status == NET_EMPTY)
            return true;
        uint32_t sent = 0;
        if (status != NET_OK || event.kind != NET_DATAGRAM || event.size != sizeof(sent))
            return false;
        memcpy(&sent, event.bytes, sizeof(sent));
        if (sent >= SAMPLE_COUNT || now < sent + config->delay_ms ||
            now > sent + config->delay_ms + config->jitter_ms + config->reorder_ms)
            return false;
        s->inversions += sent < s->highest;
        s->copies += s->seen[sent];
        s->seen[sent] = true;
        if (sent > s->highest)
            s->highest = sent;
        s->hash = (s->hash ^ (((uint64_t)sent << 32) | now)) * UINT64_C(1099511628211);
        s->received++;
    }
    return false;
}

static bool loop_edges(void)
{
    net_loop_config_t config = {0};
    net_t *pair[2] = {0};
    net_event_t a = {0}, b = {0};
    if (net_loop_create(pair, &config) != NET_OK)
        return false;
    bool ok = net_poll(pair[0], &a) == NET_OK && net_poll(pair[1], &b) == NET_OK &&
              net_send(pair[0], b.peer, NULL, 0) == NET_ERR_PEER;
    for (size_t i = 0; i < NET_LOOP_PACKETS && ok; i++)
        ok = net_send(pair[0], a.peer, NULL, 0) == NET_OK;
    ok = ok && net_send(pair[0], a.peer, NULL, 0) == NET_DROPPED &&
         net_poll(pair[1], &b) == NET_OK && b.kind == NET_DATAGRAM && b.size == 0 &&
         net_disconnect(pair[0], a.peer) == NET_OK &&
         net_send(pair[0], a.peer, NULL, 0) == NET_ERR_PEER;
    net_destroy(pair[0]);
    ok = ok && net_poll(pair[1], &b) == NET_OK && b.kind == NET_DISCONNECTED &&
         net_poll(pair[1], &b) == NET_EMPTY;
    net_destroy(pair[1]);
    return ok;
}
