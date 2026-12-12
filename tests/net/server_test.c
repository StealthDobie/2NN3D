/* server_test.c: the client half of the localhost and simulated server checks. */

#include "server_test.h"

/* Deterministic test double. Deliberately provides no security. */
static uint64_t server_test_cookie(void *context, net_peer_t peer, uint64_t nonce,
                                   uint64_t issued_ms);
/* Read one routed control reply on the borrowed endpoint. */
static handshake_status_t server_test_receive(server_test_peer_t *client, uint8_t *wire);
/* Send one borrowed control frame. */
static void server_test_control(const server_test_peer_t *client, const uint8_t *wire);

handshake_server_t server_test_admission(void)
{
    return (handshake_server_t){
        .game = {.protocol = SERVER_TEST_PROTOCOL, .version = SERVER_TEST_VERSION},
        .cookie = server_test_cookie
    };
}

void server_test_start(server_test_peer_t *client, net_t *endpoint)
{
    CHECK(client && endpoint);
    net_event_t event = {0};
    CHECK(net_poll(endpoint, &event) == NET_OK && event.kind == NET_CONNECTED);
    *client = (server_test_peer_t){.endpoint = endpoint};
    handshake_connect_t connect = {.game = server_test_admission().game,
                                    .peer = event.peer, .nonce = event.peer.id};
    CHECK(handshake_init(&client->session, connect, 0) == HANDSHAKE_OK);
    uint8_t wire[SERVER_CONTROL_BYTES] = {PACKET_CONTROL};
    CHECK(handshake_poll(&client->session, wire + PACKET_ROUTE_BYTES, 0));
    server_test_control(client, wire);
}

void server_test_answer(server_test_peer_t *client, bool corrupt)
{
    uint8_t wire[SERVER_CONTROL_BYTES] = {PACKET_CONTROL};
    CHECK(server_test_receive(client, wire) == HANDSHAKE_REPLY);
    if (corrupt) {
        wire[SERVER_CONTROL_BYTES - 1] ^= 1;
        server_test_control(client, wire);
        wire[SERVER_CONTROL_BYTES - 1] ^= 1;
    }
    server_test_control(client, wire);
}

void server_test_open(server_test_peer_t *client)
{
    uint8_t wire[SERVER_CONTROL_BYTES] = {0};
    CHECK(server_test_receive(client, wire) == HANDSHAKE_OK);
    CHECK(client->session.phase == HANDSHAKE_OPEN && client->session.identity.salt);
}

void server_test_send(server_test_peer_t *client, bool wrong_salt)
{
    CHECK(client && client->endpoint);
    uint8_t wire[PACKET_ROUTED_BYTES] = {SERVER_DATA};
    packet_stream_t stream = packet_writer(wire + PACKET_ROUTE_BYTES, PACKET_BYTES);
    packet_message_t message = {.sequence = client->next, .size = 1, .data = {SERVER_TEST_INPUT}};
    packet_ack_t ack = {0};
    packet_identity_t identity = client->session.identity;
    if (wrong_salt)
        identity.salt ^= 1;
    CHECK(packet_frame(&stream, &message, &ack, identity) == PACKET_OK);
    size_t size = PACKET_ROUTE_BYTES + stream.position / PACKET_BYTE_BITS;
    CHECK(net_send(client->endpoint, client->session.peer, wire, size) == NET_OK);
    if (!wrong_salt)
        client->next++;
}

static uint64_t server_test_cookie(void *context, net_peer_t peer, uint64_t nonce,
                                   uint64_t issued_ms)
{
    (void)context;
    return peer.id + nonce + issued_ms + 1;
}

static handshake_status_t server_test_receive(server_test_peer_t *client, uint8_t *wire)
{
    net_event_t event = {0};
    CHECK(net_poll(client->endpoint, &event) == NET_OK && event.kind == NET_DATAGRAM);
    CHECK(event.size == SERVER_CONTROL_BYTES && event.bytes[0] == PACKET_CONTROL);
    handshake_datagram_t packet = {.peer = event.peer, .data = event.bytes + PACKET_ROUTE_BYTES,
                                   .size = HANDSHAKE_BYTES};
    return handshake_receive(&client->session, wire + PACKET_ROUTE_BYTES, NULL, packet);
}

static void server_test_control(const server_test_peer_t *client, const uint8_t *wire)
{
    CHECK(net_send(client->endpoint, client->session.peer, wire, SERVER_CONTROL_BYTES) == NET_OK);
}
