#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/handshake.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); \
    exit(EXIT_FAILURE); \
} } while (0)

enum { RUNS = 64, STEP_MS = 10, CLIENT = 0, SERVER = 1, SIDES = 2 };
static const packet_identity_t GAME = {.protocol = 0x04030201, .version = 0x100F};
static const uint64_t NONCE = UINT64_C(0x0C0B0A0908070605);
static const net_peer_t SOURCE = {1}, OTHER = {2};

/* Test fixture only. Make changes to each input observable, with zero reserved for failure. */
static uint64_t fixture_cookie(void *context, net_peer_t peer, uint64_t nonce, uint64_t issued);
/* Read one canonical message, then verify the other two codec passes against these bytes. */
static handshake_message_t decode(const uint8_t *bytes, handshake_kind_t kind);
/* Check fixed wire layout, lengths, reserved values and preservation on failure. */
static void test_codec(void);
/* Establish a pair manually with distinct clocks, tampering and a lost confirmation. */
static void establish(handshake_t *client, handshake_t *server);
/* Verify the established identity works with existing data frames and the idle timer. */
static void test_lifetime(void);
/* Drop the first two disconnects and receive the last twice. */
static void test_close(void);
/* Simulate both endpoints through admission and several seconds of idle traffic. */
static void test_loop(uint32_t seed, uint32_t loss);

int main(void)
{
    test_codec();
    test_lifetime();
    test_close();
    puts("PASS handshake wire, stateless admission, identity, timeout and disconnect");
    test_loop(1, 0);
    for (uint32_t i = 1; i <= RUNS; i++)
        test_loop(i * UINT32_C(2654435761), 3000);
    printf("PASS loopback, %d seeds at 30%% loss with duplication and reordering\n", RUNS);
    return EXIT_SUCCESS;
}

static uint64_t fixture_cookie(void *context, net_peer_t peer, uint64_t nonce, uint64_t issued)
{
    uint64_t key = *(const uint64_t *)context;
    return key ? key ^ peer.id ^ nonce ^ issued : 0;
}

static handshake_message_t decode(const uint8_t *bytes, handshake_kind_t kind)
{
    handshake_message_t msg;
    packet_stream_t in = packet_reader(bytes, HANDSHAKE_BYTES);
    CHECK(handshake_message(&in, &msg) && msg.kind == kind);
    CHECK(in.position == HANDSHAKE_BYTES * 8);
    packet_stream_t measure = packet_measure();
    CHECK(handshake_message(&measure, &msg) && measure.position == in.position);
    uint8_t copy[HANDSHAKE_BYTES];
    packet_stream_t out = packet_writer(copy, sizeof(copy));
    CHECK(handshake_message(&out, &msg) && out.position == in.position);
    CHECK(memcmp(bytes, copy, sizeof(copy)) == 0);
    return msg;
}

static void test_codec(void)
{
    const uint8_t golden[HANDSHAKE_BYTES] = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0xC1, 3, 15, 16, 0, 0, 0, 0,
        21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36
    };
    handshake_message_t msg = decode(golden, HANDSHAKE_RESPONSE);
    CHECK(msg.identity.protocol == GAME.protocol && msg.identity.version == GAME.version);
    CHECK(msg.nonce == NONCE && msg.issued_ms == UINT64_C(0x1C1B1A1918171615));
    CHECK(msg.cookie == UINT64_C(0x24232221201F1E1D));
    uint8_t buf[HANDSHAKE_BYTES + 1] = {0};
    for (size_t n = 0; n < HANDSHAKE_BYTES; n++) {
        packet_stream_t out = packet_writer(buf, n);
        buf[n] = 1;
        CHECK(!handshake_message(&out, &msg) && buf[n] == 1);
        packet_stream_t in = packet_reader(golden, n);
        handshake_message_t result = {.nonce = 1, .kind = HANDSHAKE_DISCONNECT};
        CHECK(!handshake_message(&in, &result));
        CHECK(result.nonce == 1 && result.kind == HANDSHAKE_DISCONNECT);
    }
    memcpy(buf, golden, sizeof(golden));
    packet_stream_t in = packet_reader(buf, sizeof(buf));
    CHECK(!handshake_message(&in, &msg));
    buf[13] = UINT8_MAX;
    in = packet_reader(buf, HANDSHAKE_BYTES);
    CHECK(!handshake_message(&in, &msg) && msg.kind == HANDSHAKE_RESPONSE);
    msg.kind = HANDSHAKE_REQUEST;
    packet_stream_t measure = packet_measure();
    CHECK(!handshake_message(&measure, &msg));
    in = packet_reader(NULL, HANDSHAKE_BYTES);
    CHECK(!handshake_message(&in, &msg));
    CHECK(!handshake_message(NULL, &msg));
}

static void establish(handshake_t *client, handshake_t *server)
{
    const uint64_t start = UINT64_C(1) << 40;
    uint64_t key = UINT64_C(0x5588AABBCCDD0011);
    handshake_server_t config = {GAME, fixture_cookie, &key};
    uint8_t req[HANDSHAKE_BYTES], challenge[HANDSHAKE_BYTES], response[HANDSHAKE_BYTES];
    uint8_t reply[HANDSHAKE_BYTES], buf[NET_DATAGRAM_BYTES] = {0};
    CHECK(handshake_init(client, GAME, SOURCE, 0, 0) == HANDSHAKE_INVALID);
    CHECK(handshake_init(client, GAME, SOURCE, NONCE, 0) == HANDSHAKE_OK);
    CHECK(handshake_poll(client, 0, req));
    CHECK(decode(req, HANDSHAKE_REQUEST).nonce == NONCE);
    CHECK(!handshake_poll(client, HANDSHAKE_RETRY_MS - 1, buf));
    CHECK(handshake_poll(client, HANDSHAKE_RETRY_MS, buf) && !memcmp(req, buf, sizeof(req)));

    /* One shared scratch slot sees several unrelated peers and every possible length. */
    *server = (handshake_t){0};
    uint8_t before[sizeof(*server)];
    memcpy(before, server, sizeof(before));
    memcpy(buf, req, sizeof(req));
    for (size_t n = 0; n <= sizeof(buf); n++) {
        bool send = handshake_receive(server, &config, OTHER, start, buf, n, reply);
        CHECK(send == (n == sizeof(reply)));
    }
    uint32_t seed = 1;
    for (unsigned i = 0; i < 1000; i++) {
        for (size_t j = 0; j < sizeof(reply); j++) {
            seed = seed * UINT32_C(1664525) + UINT32_C(1013904223);
            buf[j] = (uint8_t)(seed >> 24);
        }
        CHECK(!handshake_receive(server, &config, OTHER, start, buf, sizeof(reply), reply));
    }
    CHECK(handshake_receive(server, &config, SOURCE, start, req, sizeof(req), challenge));
    CHECK(decode(challenge, HANDSHAKE_CHALLENGE).issued_ms == start);
    CHECK(memcmp(challenge, reply, sizeof(reply)) != 0);
    CHECK(!memcmp(before, server, sizeof(before)));
    CHECK(!handshake_receive(client, NULL, OTHER, 200, challenge, sizeof(challenge), buf));
    CHECK(handshake_receive(client, NULL, SOURCE, 200, challenge, sizeof(challenge), response));
    CHECK(!handshake_receive(client, NULL, SOURCE, 201, challenge, sizeof(challenge), buf));
    CHECK(decode(response, HANDSHAKE_RESPONSE).nonce == NONCE);

    /* Includes each protocol, build, nonce, time and challenge bit in isolation. */
    for (size_t bit = 0; bit < sizeof(response) * 8; bit++) {
        memcpy(buf, response, sizeof(response));
        buf[bit / 8] ^= (uint8_t)(1u << (bit % 8));
        CHECK(!handshake_receive(server, &config, SOURCE, start, buf, sizeof(response), reply));
    }
    CHECK(!handshake_receive(server, &config, OTHER, start, response, sizeof(response), reply));
    CHECK(!handshake_receive(server, &config, SOURCE, start - 1,
                             response, sizeof(response), reply));
    CHECK(!handshake_receive(server, &config, SOURCE, start + HANDSHAKE_TIMEOUT_MS,
                             response, sizeof(response), reply));
    uint64_t saved = key;
    key = 0;
    CHECK(!handshake_receive(server, &config, SOURCE, start, req, sizeof(req), reply));
    key = saved;
    CHECK(!memcmp(before, server, sizeof(before)));

    CHECK(handshake_receive(server, &config, SOURCE, start, response, sizeof(response), reply));
    CHECK(server->phase == HANDSHAKE_OPEN && server->identity.salt != 0);
    CHECK(decode(reply, HANDSHAKE_CONNECTED).cookie == server->cookie);
    reply[16] ^= 1;
    CHECK(!handshake_receive(client, NULL, SOURCE, 250, reply, sizeof(reply), buf));
    CHECK(client->phase == HANDSHAKE_RESPONDING);
    CHECK(handshake_poll(client, 200 + HANDSHAKE_RETRY_MS, buf));
    CHECK(!memcmp(buf, response, sizeof(response)));
    CHECK(handshake_receive(server, NULL, SOURCE, start + HANDSHAKE_RETRY_MS,
                            buf, sizeof(response), reply));
    CHECK(server->heard_ms == start);
    CHECK(!handshake_receive(client, NULL, SOURCE, 400, reply, sizeof(reply), buf));
    CHECK(client->phase == HANDSHAKE_OPEN && client->identity.salt == server->identity.salt);
}

static void test_lifetime(void)
{
    handshake_t client, server;
    establish(&client, &server);
    uint8_t out[HANDSHAKE_BYTES], buf[HANDSHAKE_BYTES];
    CHECK(!handshake_poll(&server, server.sent_ms + HANDSHAKE_KEEPALIVE_MS - 1, buf));
    CHECK(handshake_poll(&server, server.sent_ms + HANDSHAKE_KEEPALIVE_MS, buf));
    CHECK(decode(buf, HANDSHAKE_KEEPALIVE).identity.salt == client.identity.salt);
    buf[16] ^= 1;
    CHECK(!handshake_receive(&client, NULL, SOURCE, 900, buf, sizeof(buf), out));
    CHECK(client.heard_ms == 400);
    buf[16] ^= 1;
    CHECK(!handshake_receive(&client, NULL, SOURCE, 901, buf, sizeof(buf), out));
    CHECK(client.heard_ms == 901);

    packet_message_t msg = {.size = HANDSHAKE_BYTES - PACKET_HEADER_BYTES};
    packet_ack_t ack = {0};
    packet_stream_t wire = packet_writer(buf, sizeof(buf));
    CHECK(packet_frame(&wire, server.identity, &msg, &ack));
    CHECK(!handshake_receive(&client, NULL, SOURCE, 950, buf, sizeof(buf), out));
    CHECK(client.heard_ms == 901);
    packet_identity_t wrong = client.identity;
    wrong.salt ^= 1;
    wire = packet_reader(buf, sizeof(buf));
    CHECK(!packet_frame(&wire, wrong, &msg, &ack));
    CHECK(!handshake_activity(&client, SOURCE, wrong, 1000));
    CHECK(!handshake_activity(&client, OTHER, client.identity, 1000));
    wire = packet_reader(buf, sizeof(buf));
    CHECK(packet_frame(&wire, client.identity, &msg, &ack));
    CHECK(handshake_activity(&client, SOURCE, client.identity, 1000));
    CHECK(!handshake_activity(&client, SOURCE, client.identity, 1000 + HANDSHAKE_TIMEOUT_MS));
    CHECK(client.phase == HANDSHAKE_TIMED_OUT);
    CHECK(!handshake_poll(&server, server.heard_ms + HANDSHAKE_TIMEOUT_MS, out));
    CHECK(server.phase == HANDSHAKE_TIMED_OUT);

    uint64_t edge = UINT64_MAX - HANDSHAKE_TIMEOUT_MS;
    CHECK(handshake_init(&client, GAME, SOURCE, NONCE, edge) == HANDSHAKE_OK);
    CHECK(handshake_poll(&client, edge, out));
    CHECK(!handshake_poll(&client, edge - 1, out));
    CHECK(!handshake_poll(&client, UINT64_MAX, out));
    CHECK(client.phase == HANDSHAKE_TIMED_OUT);
}

static void test_close(void)
{
    handshake_t client, server;
    establish(&client, &server);
    uint8_t buf[HANDSHAKE_BYTES], reply[HANDSHAKE_BYTES];
    uint64_t now = 500;
    for (unsigned i = 0; i < HANDSHAKE_NOTICES; i++) {
        handshake_disconnect(&client);
        CHECK(handshake_poll(&client, now, buf));
        CHECK(!handshake_poll(&client, now, reply));
        CHECK(decode(buf, HANDSHAKE_DISCONNECT).identity.salt == server.identity.salt);
        now += HANDSHAKE_RETRY_MS;
    }
    CHECK(client.phase == HANDSHAKE_CLOSED && !handshake_poll(&client, now, buf));
    now = server.sent_ms + HANDSHAKE_KEEPALIVE_MS;
    buf[16] ^= 1;
    CHECK(!handshake_receive(&server, NULL, SOURCE, now, buf, sizeof(buf), reply));
    CHECK(server.phase == HANDSHAKE_OPEN);
    buf[16] ^= 1;
    CHECK(!handshake_receive(&server, NULL, SOURCE, now, buf, sizeof(buf), reply));
    CHECK(server.phase == HANDSHAKE_CLOSED);
    CHECK(!handshake_receive(&server, NULL, SOURCE, now, buf, sizeof(buf), reply));
    CHECK(!handshake_poll(&server, now, reply));
}

static void test_loop(uint32_t seed, uint32_t loss)
{
    net_loop_config_t link = {.seed = seed, .loss = loss, .delay_ms = 20, .jitter_ms = 5,
                              .duplicate = 2000, .reorder = 3000, .reorder_ms = 120};
    net_t *pair[SIDES];
    CHECK(net_loop_create(pair, &link) == NET_OK);
    handshake_t sessions[SIDES] = {0};
    net_peer_t peers[SIDES];
    net_event_t event;
    for (unsigned side = 0; side < SIDES; side++) {
        CHECK(net_poll(pair[side], &event) == NET_OK && event.kind == NET_CONNECTED);
        peers[side] = event.peer;
    }
    uint64_t key = UINT64_MAX;
    handshake_server_t config = {GAME, fixture_cookie, &key};
    CHECK(handshake_init(&sessions[CLIENT], GAME, peers[CLIENT], NONCE, 0) == HANDSHAKE_OK);
    uint8_t out[HANDSHAKE_BYTES];
    for (uint64_t now = 0; now <= 2 * HANDSHAKE_TIMEOUT_MS; now += STEP_MS) {
        for (unsigned side = 0; side < SIDES; side++) {
            handshake_t *s = &sessions[side];
            net_t *net = pair[side];
            net_status_t status;
            while ((status = net_poll(net, &event)) == NET_OK) {
                CHECK(event.kind == NET_DATAGRAM);
                const handshake_server_t *cfg = side == SERVER ? &config : NULL;
                if (handshake_receive(s, cfg, event.peer, now, event.bytes, event.size, out)) {
                    CHECK(sizeof(out) <= event.size);
                    CHECK(net_send(net, event.peer, out, sizeof(out)) == NET_OK);
                }
            }
            CHECK(status == NET_EMPTY);
            if (handshake_poll(s, now, out))
                CHECK(net_send(net, peers[side], out, sizeof(out)) == NET_OK);
            if (now >= HANDSHAKE_TIMEOUT_MS)
                CHECK(s->phase == HANDSHAKE_OPEN && s->heard_ms > now - HANDSHAKE_TIMEOUT_MS);
        }
        CHECK(net_loop_advance(pair[CLIENT], STEP_MS) == NET_OK);
    }
    CHECK(sessions[CLIENT].identity.salt == sessions[SERVER].identity.salt);
    net_destroy(pair[CLIENT]);
    net_destroy(pair[SERVER]);
}
