/* net_loop.c: owns a bounded, virtual-time link shared by two endpoint handles. */

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "generation.h"
#include "net_internal.h"

enum { LOOP_SIDES = 2, LOOP_SHIFT_A = 13, LOOP_SHIFT_B = 17, LOOP_SHIFT_C = 5 };

typedef struct {
    uint64_t due, order;
    size_t size;
    uint8_t bytes[NET_DATAGRAM_BYTES];
} loop_packet_t;
typedef struct {
    net_t base;
    struct loop_link *link;
    net_peer_t peer;
    bool connected, ended, present;
    loop_packet_t queue[NET_LOOP_PACKETS];
} loop_side_t;
typedef struct loop_link {
    net_loop_config_t config;
    uint32_t random;
    uint64_t now, order;
    bool closed;
    loop_side_t sides[LOOP_SIDES];
} loop_link_t;

/* Draws from the shared deterministic stream. */
static uint32_t loop_draw(loop_link_t *link);
/* Returns the other side of a live link. */
static loop_side_t *loop_other(loop_side_t *side);
/* Schedules one copy if the receiver has space. */
static net_status_t loop_queue(loop_side_t *side, const uint8_t *bytes, size_t size);
/* Emits lifecycle events or the oldest due datagram. */
static net_status_t loop_poll(net_t *net, net_event_t *out);
/* Applies the simulated channel to one send. */
static net_status_t loop_send(net_t *net, net_peer_t peer, const uint8_t *bytes, size_t size);
/* Closes a valid peer's shared link. */
static net_status_t loop_disconnect(net_t *net, net_peer_t peer);
/* Releases the link once both owners have left. */
static void loop_destroy(net_t *net);

static const net_ops_t LOOP_OPS = {loop_poll, loop_send, loop_disconnect, loop_destroy};

net_status_t net_loop_create(net_t *out_pair[2], const net_loop_config_t *config)
{
    if (out_pair == NULL || config == NULL || config->loss > NET_RATE_SCALE ||
        config->duplicate > NET_RATE_SCALE || config->reorder > NET_RATE_SCALE)
        return NET_ERR_ARG;
    loop_link_t *link = calloc(1, sizeof(*link));
    if (link == NULL)
        return NET_ERR_ALLOC;
    link->config = *config;
    link->random = config->seed == 0 ? 1 : config->seed;
    for (size_t i = 0; i < LOOP_SIDES; i++) {
        link->sides[i].base.ops = &LOOP_OPS;
        link->sides[i].link = link;
        link->sides[i].present = true;
        link->sides[i].peer.id = nn_issue_generation();
        if (link->sides[i].peer.id == 0) {
            free(link);
            return NET_ERR_ALLOC;
        }
    }
    for (size_t i = 0; i < LOOP_SIDES; i++)
        out_pair[i] = &link->sides[i].base;
    return NET_OK;
}

net_status_t net_loop_advance(net_t *net, uint32_t elapsed_ms)
{
    if (net == NULL || net->ops != &LOOP_OPS)
        return NET_ERR_ARG;
    loop_link_t *link = ((loop_side_t *)net)->link;
    if (elapsed_ms > UINT64_MAX - link->now)
        return NET_ERR_ARG;
    link->now += elapsed_ms;
    return NET_OK;
}

static uint32_t loop_draw(loop_link_t *link)
{
    assert(link != NULL);
    uint32_t value = link->random;
    value ^= value << LOOP_SHIFT_A;
    value ^= value >> LOOP_SHIFT_B;
    value ^= value << LOOP_SHIFT_C;
    link->random = value;
    return value;
}

static loop_side_t *loop_other(loop_side_t *side)
{
    assert(side != NULL);
    loop_link_t *link = side->link;
    return side == &link->sides[0] ? &link->sides[1] : &link->sides[0];
}

static net_status_t loop_queue(loop_side_t *side, const uint8_t *bytes, size_t size)
{
    loop_link_t *link = side->link;
    assert(link != NULL);
    for (size_t i = 0; i < NET_LOOP_PACKETS; i++) {
        loop_packet_t *packet = &side->queue[i];
        if (packet->order != 0)
            continue;
        uint64_t delay = link->config.delay_ms;
        delay += loop_draw(link) % ((uint64_t)link->config.jitter_ms + 1);
        if (loop_draw(link) % NET_RATE_SCALE < link->config.reorder)
            delay += link->config.reorder_ms;
        packet->due = UINT64_MAX - link->now < delay ? UINT64_MAX : link->now + delay;
        packet->order = ++link->order;
        packet->size = size;
        if (size != 0)
            memcpy(packet->bytes, bytes, size);
        return NET_OK;
    }
    return NET_DROPPED;
}

static net_status_t loop_send(net_t *net, net_peer_t peer, const uint8_t *bytes, size_t size)
{
    loop_side_t *side = (loop_side_t *)net;
    loop_link_t *link = side->link;
    if (peer.id != side->peer.id || link->closed)
        return NET_ERR_PEER;
    if (loop_draw(link) % NET_RATE_SCALE < link->config.loss)
        return NET_OK;
    loop_side_t *other = loop_other(side);
    net_status_t status = loop_queue(other, bytes, size);
    if (status == NET_OK && loop_draw(link) % NET_RATE_SCALE < link->config.duplicate)
        (void)loop_queue(other, bytes, size);
    return status;
}

static net_status_t loop_poll(net_t *net, net_event_t *out)
{
    loop_side_t *side = (loop_side_t *)net;
    *out = (net_event_t){.peer = side->peer};
    if (!side->connected) {
        side->connected = true;
        out->kind = NET_CONNECTED;
        return NET_OK;
    }
    if (side->link->closed) {
        if (side->ended)
            return NET_EMPTY;
        side->ended = true;
        out->kind = NET_DISCONNECTED;
        return NET_OK;
    }
    loop_packet_t *first = NULL;
    for (size_t i = 0; i < NET_LOOP_PACKETS; i++) {
        loop_packet_t *p = &side->queue[i];
        if (p->order == 0 || p->due > side->link->now)
            continue;
        if (first == NULL || p->due < first->due ||
            (p->due == first->due && p->order < first->order))
            first = p;
    }
    if (first == NULL)
        return NET_EMPTY;
    out->kind = NET_DATAGRAM;
    out->size = first->size;
    memcpy(out->bytes, first->bytes, first->size);
    first->order = 0;
    return NET_OK;
}

static net_status_t loop_disconnect(net_t *net, net_peer_t peer)
{
    loop_side_t *side = (loop_side_t *)net;
    if (peer.id != side->peer.id || side->link->closed)
        return NET_ERR_PEER;
    side->link->closed = true;
    return NET_OK;
}

static void loop_destroy(net_t *net)
{
    loop_side_t *side = (loop_side_t *)net;
    assert(side->present);
    side->present = false;
    side->link->closed = true;
    if (!loop_other(side)->present)
        free(side->link);
}
