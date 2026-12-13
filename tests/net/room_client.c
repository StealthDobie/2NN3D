/* room_client.c: one scripted player owns a UDP endpoint or a browser WebSocket. */

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#include <inttypes.h>
#include <time.h>

#include "server_test.h"

enum { ROOM_MS_PER_S = 1000, ROOM_NS_PER_MS = 1000000 };

/* Return monotonic milliseconds for the handshake and local timeout. */
static uint64_t room_now(void);
/* Yield to the carrier while the test is waiting for a packet. */
static void room_pause(void);
/* Consume a carrier lifecycle event before the local timeout. */
static net_peer_t room_lifecycle(net_t *endpoint, net_event_kind_t expected);
/* Open a fresh endpoint and negotiate a session for this player. */
static void room_join(server_test_peer_t *player, const net_config_t *config);
/* Await admission or one gameplay frame, servicing control packets while waiting. */
static void room_wait(server_test_peer_t *player, net_event_t *data);
/* Send any due handshake message and report whether a datagram is ready. */
static bool room_poll(server_test_peer_t *player, net_event_t *out);
/* Process a borrowed control frame and send a reply only when requested. */
static void room_control(server_test_peer_t *player, const net_event_t *event);
/* Send a command with the specified sequence and session credentials. */
static void room_send(const server_test_peer_t *player, packet_identity_t identity,
                      uint16_t sequence, uint8_t command);
/* Send one drive twice, then commit and verify the authoritative reply. */
static void room_step(server_test_peer_t *player, uint8_t drive);

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    unsigned long port = strtoul(argv[1], NULL, 10);
    CHECK(port && port <= UINT16_MAX);
    net_config_t config = {.host = "127.0.0.1", .port = (uint16_t)port, .carrier = NET_UDP};
#ifdef __EMSCRIPTEN__
    config.carrier = NET_WEBSOCKET;
#endif
    server_test_peer_t player = {0};
    room_join(&player, &config);
    if (config.carrier == NET_UDP) {
        puts("READY");
        fflush(stdout);
        room_step(&player, ROOM_FORWARD);
        room_step(&player, ROOM_FORWARD);
    } else {
        room_step(&player, ROOM_REVERSE);
        packet_identity_t stale = player.session.identity;
        uint16_t unused = player.next;
        CHECK(net_disconnect(player.endpoint, player.session.peer) == NET_OK);
        room_lifecycle(player.endpoint, NET_DISCONNECTED);
        net_destroy(player.endpoint);
        room_join(&player, &config);
        CHECK(player.session.identity.salt != stale.salt);
        room_send(&player, stale, unused, ROOM_FORWARD);
        room_step(&player, ROOM_REVERSE);
    }
    net_destroy(player.endpoint);
    puts("PASS");
    return EXIT_SUCCESS;
}

static uint64_t room_now(void)
{
    struct timespec now;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &now) == 0);
    return (uint64_t)now.tv_sec * ROOM_MS_PER_S + (uint64_t)now.tv_nsec / ROOM_NS_PER_MS;
}

static void room_pause(void)
{
#ifdef __EMSCRIPTEN__
    emscripten_sleep(1);
#else
    CHECK(nanosleep(&(struct timespec){.tv_nsec = ROOM_NS_PER_MS}, NULL) == 0);
#endif
}

static net_peer_t room_lifecycle(net_t *endpoint, net_event_kind_t expected)
{
    CHECK(endpoint);
    net_event_t event = {0};
    uint64_t deadline = room_now() + HANDSHAKE_TIMEOUT_MS;
    net_status_t status = net_poll(endpoint, &event);
    while (status == NET_EMPTY) {
        CHECK(room_now() < deadline);
        room_pause();
        status = net_poll(endpoint, &event);
    }
    CHECK(status == NET_OK && event.kind == expected);
    return event.peer;
}

static void room_join(server_test_peer_t *player, const net_config_t *config)
{
    CHECK(player && config);
    *player = (server_test_peer_t){0};
    CHECK(net_connect(&player->endpoint, config) == NET_OK);
    net_peer_t peer = room_lifecycle(player->endpoint, NET_CONNECTED);
    handshake_connect_t connect = {.game = server_test_admission().game, .peer = peer,
                                   .nonce = peer.id};
    CHECK(handshake_init(&player->session, connect, room_now()) == HANDSHAKE_OK);
    room_wait(player, NULL);
    CHECK(player->session.phase == HANDSHAKE_OPEN && player->session.identity.salt);
}

static void room_wait(server_test_peer_t *player, net_event_t *data)
{
    CHECK(player && player->endpoint);
    uint64_t deadline = room_now() + HANDSHAKE_TIMEOUT_MS;
    while (data || player->session.phase != HANDSHAKE_OPEN) {
        CHECK(room_now() < deadline);
        net_event_t event = {0};
        bool ready = room_poll(player, &event);
        if (!ready)
            continue;
        CHECK(data && event.bytes[0] == SERVER_DATA);
        *data = event;
        return;
    }
}

static bool room_poll(server_test_peer_t *player, net_event_t *out)
{
    CHECK(player && player->endpoint && out);
    handshake_t *session = &player->session;
    uint8_t wire[SERVER_CONTROL_BYTES] = {PACKET_CONTROL};
    bool send = handshake_poll(session, wire + PACKET_ROUTE_BYTES, room_now());
    if (send)
        CHECK(net_send(player->endpoint, session->peer, wire, sizeof(wire)) == NET_OK);
    net_status_t status = net_poll(player->endpoint, out);
    if (status == NET_EMPTY || status == NET_AGAIN) {
        room_pause();
        return false;
    }
    CHECK(status == NET_OK && out->kind == NET_DATAGRAM && out->size > PACKET_ROUTE_BYTES);
    if (out->bytes[0] != PACKET_CONTROL)
        return true;
    room_control(player, out);
    return false;
}

static void room_control(server_test_peer_t *player, const net_event_t *event)
{
    CHECK(player && event && event->size == SERVER_CONTROL_BYTES);
    handshake_datagram_t packet = {.peer = event->peer, .now_ms = room_now(),
                                   .data = event->bytes + PACKET_ROUTE_BYTES,
                                   .size = HANDSHAKE_BYTES};
    uint8_t wire[SERVER_CONTROL_BYTES] = {PACKET_CONTROL};
    handshake_t *session = &player->session;
    handshake_status_t status = handshake_receive(session, wire + PACKET_ROUTE_BYTES, NULL, packet);
    CHECK(status == HANDSHAKE_REPLY || status == HANDSHAKE_OK);
    if (status == HANDSHAKE_REPLY)
        CHECK(net_send(player->endpoint, session->peer, wire, sizeof(wire)) == NET_OK);
}

static void room_send(const server_test_peer_t *player, packet_identity_t identity,
                      uint16_t sequence, uint8_t command)
{
    CHECK(player && player->endpoint);
    uint8_t wire[PACKET_ROUTED_BYTES] = {SERVER_DATA};
    packet_stream_t stream = packet_writer(wire + PACKET_ROUTE_BYTES, PACKET_BYTES);
    packet_message_t message = {.sequence = sequence, .size = 1, .data = {command}};
    packet_ack_t ack = {0};
    CHECK(packet_frame(&stream, &message, &ack, identity) == PACKET_OK);
    size_t size = PACKET_ROUTE_BYTES + stream.position / PACKET_BYTE_BITS;
    CHECK(net_send(player->endpoint, player->session.peer, wire, size) == NET_OK);
}

static void room_step(server_test_peer_t *player, uint8_t drive)
{
    CHECK(player && player->session.phase == HANDSHAKE_OPEN);
    packet_identity_t id = player->session.identity;
    uint16_t first = player->next;
    room_send(player, id, first, drive);
    room_send(player, id, first, drive);
    player->next++;
    room_send(player, id, player->next, ROOM_COMMIT);
    net_event_t event = {0};
    room_wait(player, &event);
    packet_stream_t stream = packet_reader(event.bytes + PACKET_ROUTE_BYTES,
                                           event.size - PACKET_ROUTE_BYTES);
    packet_message_t message = {0};
    packet_ack_t ack = {0};
    CHECK(packet_frame(&stream, &message, &ack, id) == PACKET_OK);
    CHECK(handshake_activity(&player->session, event.peer, id, room_now()));
    CHECK(packet_is_acked(&ack, first) && packet_is_acked(&ack, player->next));
    CHECK(ack.latest == player->next);
    player->next++;
    printf("STATE %" PRIu16 " %.*s\n", ack.latest, (int)message.size, (const char *)message.data);
}
