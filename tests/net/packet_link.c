#include <stdio.h>
#include <stdlib.h>

#include "nn3d/handshake.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); \
    exit(EXIT_FAILURE); \
} } while (0)

enum { FIRST = 65408, COUNT = 1024, STEP_MS = 10, DRAIN_MS = 100, PAYLOAD = 2 };

typedef struct {
    net_t *net;
    net_peer_t peer;
    handshake_t session;
    packet_ack_t ack;
    packet_loss_t loss;
    bool seen[COUNT];
    unsigned sent, retired, missed, latest, duplicates, reordered;
} endpoint_t;

/* Deterministic test fixture only. */
static uint64_t cookie(void *context, net_peer_t peer, uint64_t nonce, uint64_t issued);
/* Send one distinct sequence with a payload index and piggyback the reverse receipt map. */
static void send_data(endpoint_t *e);
/* Verify each retirement against the other endpoint's independent arrival log. */
static void receive_data(endpoint_t *e, const endpoint_t *other, const net_event_t *event,
                         uint64_t now);
/* Drain one endpoint and service session setup, retries and keepalives on the same link. */
static void pump(endpoint_t *e, const endpoint_t *other, const handshake_server_t *config,
                 uint64_t now);

int main(void)
{
    /* A datagram is delayed at most eight sends. Keep reordering inside the ack history. */
    net_loop_config_t link = {.seed = 711, .loss = 3000, .duplicate = 1500, .reorder = 3500,
                              .delay_ms = 10, .jitter_ms = 5, .reorder_ms = 60};
    net_t *pair[2];
    CHECK(net_loop_create(pair, &link) == NET_OK);
    endpoint_t ends[2] = {0};
    for (unsigned i = 0; i < 2; i++) {
        net_event_t event;
        CHECK(net_poll(pair[i], &event) == NET_OK && event.kind == NET_CONNECTED);
        ends[i].net = pair[i];
        ends[i].peer = event.peer;
        ends[i].loss.first = FIRST;
    }
    uint64_t key = UINT64_C(0xB2C4321148962201);
    handshake_server_t config = {{.protocol = 71, .version = 1}, cookie, &key};
    endpoint_t *client = &ends[0], *server = &ends[1];
    CHECK(handshake_init(&client->session, config.game, client->peer, 42, 0) == HANDSHAKE_OK);
    uint64_t limit = HANDSHAKE_TIMEOUT_MS + COUNT * STEP_MS + DRAIN_MS;
    for (uint64_t now = 0; now <= limit; now += STEP_MS) {
        pump(client, server, NULL, now);
        pump(server, client, &config, now);
        if (client->session.phase == HANDSHAKE_OPEN && server->session.phase == HANDSHAKE_OPEN &&
            client->sent < COUNT) {
            send_data(client);
            send_data(server);
        }
        CHECK(net_loop_advance(client->net, STEP_MS) == NET_OK);
    }
    for (unsigned i = 0; i < 2; i++) {
        endpoint_t *e = &ends[i];
        CHECK(e->session.phase == HANDSHAKE_OPEN && e->session.identity.salt != 0);
        CHECK(e->sent == COUNT && e->duplicates && e->reordered);
        CHECK(e->retired > COUNT - 2 * PACKET_ACK_BITS && e->missed && e->missed < e->retired);
        CHECK(packet_loss_fraction(&e->loss) == (double)e->missed / e->retired);
        printf("PASS link %u, %u/%u aged sends missed, %u duplicates, %u reordered\n",
               i, e->missed, e->retired, e->duplicates, e->reordered);
        net_destroy(e->net);
    }
    return EXIT_SUCCESS;
}

static uint64_t cookie(void *context, net_peer_t peer, uint64_t nonce, uint64_t issued)
{
    return *(const uint64_t *)context ^ peer.id ^ nonce ^ issued;
}

static void send_data(endpoint_t *e)
{
    unsigned index = e->sent++;
    packet_message_t msg = {.sequence = (uint16_t)(FIRST + index), .size = PAYLOAD,
                            .data = {(uint8_t)index, (uint8_t)(index >> 8)}};
    uint8_t bytes[PACKET_HEADER_BYTES + PAYLOAD];
    packet_stream_t out = packet_writer(bytes, sizeof(bytes));
    CHECK(packet_frame(&out, e->session.identity, &msg, &e->ack));
    CHECK(net_send(e->net, e->peer, bytes, sizeof(bytes)) == NET_OK);
}

static void receive_data(endpoint_t *e, const endpoint_t *other, const net_event_t *event,
                         uint64_t now)
{
    packet_message_t msg;
    packet_ack_t feedback;
    packet_identity_t wrong = e->session.identity;
    wrong.salt ^= 1;
    packet_stream_t in = packet_reader(event->bytes, event->size);
    CHECK(!packet_frame(&in, wrong, &msg, &feedback));
    in = packet_reader(event->bytes, event->size);
    CHECK(packet_frame(&in, e->session.identity, &msg, &feedback));
    CHECK(handshake_activity(&e->session, event->peer, e->session.identity, now));
    CHECK(msg.size == PAYLOAD);
    unsigned index = msg.data[0] | ((unsigned)msg.data[1] << 8);
    CHECK(index < other->sent && msg.sequence == (uint16_t)(FIRST + index));
    if (e->seen[index])
        e->duplicates++;
    else if (index < e->latest)
        e->reordered++;
    if (index > e->latest)
        e->latest = index;
    CHECK(packet_record(&e->ack, msg.sequence) == !e->seen[index]);
    e->seen[index] = true;

    if (!feedback.valid)
        return;
    unsigned newest = (uint16_t)(feedback.latest - FIRST);
    CHECK(newest < e->sent && other->seen[newest]);
    CHECK(packet_loss_update(&e->loss, &feedback, (uint16_t)(FIRST + e->sent)));
    /* Exclude the newest receipt and its still-provisional 32 predecessors. */
    while (e->retired + PACKET_ACK_BITS < newest) {
        if (!other->seen[e->retired])
            e->missed++;
        e->retired++;
    }
    CHECK(e->loss.evaluated == e->retired && e->loss.missed == e->missed);
    CHECK(e->loss.first == (uint16_t)(FIRST + e->retired));
}

static void pump(endpoint_t *e, const endpoint_t *other, const handshake_server_t *config,
                 uint64_t now)
{
    net_event_t event;
    net_status_t status;
    uint8_t control[HANDSHAKE_BYTES];
    while ((status = net_poll(e->net, &event)) == NET_OK) {
        CHECK(event.kind == NET_DATAGRAM);
        if (event.size != sizeof(control)) {
            receive_data(e, other, &event, now);
        } else if (handshake_receive(&e->session, config, event.peer, now, event.bytes,
                                     event.size, control)) {
            CHECK(net_send(e->net, event.peer, control, sizeof(control)) == NET_OK);
        }
    }
    CHECK(status == NET_EMPTY);
    if (handshake_poll(&e->session, now, control))
        CHECK(net_send(e->net, e->peer, control, sizeof(control)) == NET_OK);
}
