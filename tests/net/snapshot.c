/* Exercise the codec as a caller on both ends of a virtual-time datagram link. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/net.h"
#include "nn3d/snapshot.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); \
    exit(EXIT_FAILURE); \
} } while (0)

enum {
    ENTITIES = 100,
    STRIDE = 8,
    STATE_BYTES = ENTITIES * STRIDE,
    FULL_BYTES = SNAPSHOT_HEADER_BYTES + STATE_BYTES,
    RING_BYTES = SNAPSHOT_HISTORY * STATE_BYTES,
    DELAY_MS = 5
};

static const snapshot_layout_t LAYOUT = {.type = 0x1234, .count = ENTITIES, .stride = STRIDE};
static snapshot_t sender, receiver;
static uint8_t sent[RING_BYTES], received[RING_BYTES], state[STATE_BYTES];
static uint8_t wire[FULL_BYTES + 1];

/* Initialize independent histories for a new stream with no acknowledged state. */
static void reset(void);
/* Encode into the shared test datagram and check that the sender retained its state. */
static size_t encode(uint32_t tick, const uint32_t *ack);
/* Decode and compare every slot and the published tick with the sender's input. */
static void apply(size_t size, uint32_t tick);
/* Require a rejection without writing even an unused history slot. */
static void reject(size_t size, snapshot_status_t expected);
/* Check single-byte and small states, capacity errors and dense fallback. */
static void test_small(void);
/* Check a sparse edit at the far end of a 100-slot state and an older acknowledged tick. */
static void test_sparse(void);
/* Check the ring boundary, sparse tick gaps, half-range ordering and tick rollover. */
static void test_ticks(void);
/* Check layout, masks, lengths and invalid baselines before accepting the original frame. */
static void test_corrupt(void);
/* Lose the client history and recover by withholding acknowledgement on the next send. */
static void test_recovery(void);
/* Compare accepted frames to their source tick while both data and feedback experience loss. */
static void test_delayed(void);

int main(void)
{
    test_small();
    test_sparse();
    test_ticks();
    test_corrupt();
    test_recovery();
    test_delayed();
    puts("PASS snapshot layout, recovery, wrap and transactional decode");
    return EXIT_SUCCESS;
}

static void reset(void)
{
    CHECK(snapshot_storage_bytes(LAYOUT) == sizeof(sent));
    CHECK(snapshot_init(&sender, LAYOUT, sent, sizeof(sent)) == SNAPSHOT_OK);
    CHECK(snapshot_init(&receiver, LAYOUT, received, sizeof(received)) == SNAPSHOT_OK);
    CHECK(snapshot_latest(&receiver, NULL) == NULL);
    for (size_t i = 0; i < sizeof(state); i++)
        state[i] = (uint8_t)i;
}

static size_t encode(uint32_t tick, const uint32_t *ack)
{
    size_t size = 0;
    CHECK(snapshot_encode(&sender, tick, ack, state, sizeof(state), wire, sizeof(wire), &size)
          == SNAPSHOT_OK);
    uint32_t latest = 0;
    const uint8_t *saved = snapshot_latest(&sender, &latest);
    CHECK(saved != NULL && latest == tick && memcmp(saved, state, sizeof(state)) == 0);
    return size;
}

static void apply(size_t size, uint32_t tick)
{
    CHECK(snapshot_decode(&receiver, wire, size) == SNAPSHOT_OK);
    uint32_t latest = 0;
    const uint8_t *saved = snapshot_latest(&receiver, &latest);
    CHECK(saved != NULL && latest == tick && memcmp(saved, state, sizeof(state)) == 0);
}

static void reject(size_t size, snapshot_status_t expected)
{
    uint8_t before[RING_BYTES];
    uint8_t metadata[sizeof(receiver)];
    memcpy(before, received, sizeof(before));
    memcpy(metadata, &receiver, sizeof(metadata));
    CHECK(snapshot_decode(&receiver, wire, size) == expected);
    CHECK(memcmp(metadata, &receiver, sizeof(metadata)) == 0);
    CHECK(memcmp(before, received, sizeof(before)) == 0);
}

static void test_small(void)
{
    snapshot_layout_t layout = {.type = 1, .count = 1, .stride = 1};
    CHECK(snapshot_storage_bytes((snapshot_layout_t){0}) == 0);
    CHECK(snapshot_init(&sender, layout, sent, SNAPSHOT_HISTORY - 1) == SNAPSHOT_ERR_SPACE);
    CHECK(snapshot_init(&sender, layout, sent, SNAPSHOT_HISTORY) == SNAPSHOT_OK);
    size_t size = 19;
    wire[0] = 71;
    CHECK(snapshot_encode(&sender, 0, NULL, state, 1, wire, SNAPSHOT_HEADER_BYTES, &size)
          == SNAPSHOT_ERR_SPACE);
    CHECK(size == 19 && wire[0] == 71 && snapshot_latest(&sender, NULL) == NULL);
    CHECK(snapshot_encode(&sender, 0, NULL, state, 1, wire, sizeof(wire), &size) == SNAPSHOT_OK);
    uint32_t ack = 0;
    CHECK(snapshot_encode(&sender, 1, &ack, state, 1, wire, sizeof(wire), &size) == SNAPSHOT_OK);
    CHECK(wire[0] == 0 && size == SNAPSHOT_HEADER_BYTES + 1);

    layout.count = 2;
    layout.stride = 4;
    CHECK(snapshot_init(&sender, layout, sent, sizeof(sent)) == SNAPSHOT_OK);
    CHECK(snapshot_init(&receiver, layout, received, sizeof(received)) == SNAPSHOT_OK);
    CHECK(snapshot_encode(&sender, 0, NULL, state, 8, wire, sizeof(wire), &size) == SNAPSHOT_OK);
    CHECK(snapshot_decode(&receiver, wire, size) == SNAPSHOT_OK);
    state[7] = 1;
    CHECK(snapshot_encode(&sender, 1, &ack, state, 8, wire, sizeof(wire), &size) == SNAPSHOT_OK);
    CHECK(size == SNAPSHOT_HEADER_BYTES + 5 && wire[SNAPSHOT_HEADER_BYTES] == 2);
    CHECK(snapshot_decode(&receiver, wire, size) == SNAPSHOT_OK);
    CHECK(memcmp(snapshot_latest(&receiver, NULL), state, 8) == 0);
}

static void test_sparse(void)
{
    reset();
    uint32_t ack = 0;
    size_t full = encode(ack, NULL);
    CHECK(full == FULL_BYTES && wire[2] == 0x34 && wire[3] == 0x12);
    apply(full, ack);
    size_t idle = encode(1, &ack);
    CHECK(idle == 27 && idle < 32);
    apply(idle, 1);
    state[STATE_BYTES - 1] ^= 1;
    size_t sparse = encode(2, &ack);
    CHECK(sparse == 35 && sparse * 20 < full);
    apply(sparse, 2);
    /* Still acknowledge tick zero. The final slot reverted, so it must come from tick zero. */
    state[STATE_BYTES - 1] ^= 1;
    state[0] ^= 1;
    apply(encode(3, &ack), 3);
    memset(state, 0, sizeof(state));
    CHECK(encode(4, &ack) == full && wire[0] == 0);
    apply(full, 4);
    printf("100 slots of 8 bytes: full %zu, idle %zu, one changed %zu\n", full, idle, sparse);
}

static void test_ticks(void)
{
    reset();
    uint32_t ack = UINT32_MAX;
    apply(encode(ack, NULL), ack);
    size_t size = encode(0, &ack);
    CHECK(size < FULL_BYTES);
    apply(size, 0);
    reject(size, SNAPSHOT_ERR_ORDER);
    size_t written = 0;
    CHECK(snapshot_encode(&sender, ack, NULL, state, sizeof(state), wire, sizeof(wire), &written)
          == SNAPSHOT_ERR_ORDER);
    CHECK(snapshot_encode(&sender, UINT32_C(0x80000000), NULL, state, sizeof(state),
                          wire, sizeof(wire), &written) == SNAPSHOT_ERR_ORDER);
    size = encode(SNAPSHOT_HISTORY - 2, &ack);
    CHECK(size < FULL_BYTES);
    apply(size, SNAPSHOT_HISTORY - 2);
    CHECK(encode(SNAPSHOT_HISTORY - 1, &ack) == FULL_BYTES);
    apply(FULL_BYTES, SNAPSHOT_HISTORY - 1);
    ack = SNAPSHOT_HISTORY - 3; /* Tick skipped by the sender. */
    CHECK(encode(SNAPSHOT_HISTORY, &ack) == FULL_BYTES);
    ack = SNAPSHOT_HISTORY + 2;
    CHECK(encode(SNAPSHOT_HISTORY + 1, &ack) == FULL_BYTES);
    CHECK(encode(SNAPSHOT_HISTORY + 2, &ack) == FULL_BYTES);
}

static void test_corrupt(void)
{
    reset();
    uint32_t ack = 8;
    size_t full = encode(ack, NULL);
    for (size_t n = 0; n < full; n++)
        reject(n, SNAPSHOT_ERR_FORMAT);
    reject(full + 1, SNAPSHOT_ERR_FORMAT);
    const size_t bad[] = {0, 1, 2, 4, 10};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        wire[bad[i]] ^= 2;
        reject(full, SNAPSHOT_ERR_FORMAT);
        wire[bad[i]] ^= 2;
    }
    apply(full, ack);
    state[0]++;
    size_t delta = encode(9, &ack);
    for (size_t n = 0; n < delta; n++)
        reject(n, SNAPSHOT_ERR_FORMAT);
    reject(delta + 1, SNAPSHOT_ERR_FORMAT);
    wire[SNAPSHOT_HEADER_BYTES + 12] = 0x80;
    reject(delta, SNAPSHOT_ERR_FORMAT);
    wire[SNAPSHOT_HEADER_BYTES + 12] = 0;
    wire[SNAPSHOT_HEADER_BYTES] |= 2;
    reject(delta, SNAPSHOT_ERR_FORMAT);
    wire[SNAPSHOT_HEADER_BYTES] = 1;
    wire[10] = 10;
    reject(delta, SNAPSHOT_ERR_BASE);
    wire[10] = 9;
    reject(delta, SNAPSHOT_ERR_BASE);
    wire[10] = 8;
    wire[6] = 8 + SNAPSHOT_HISTORY;
    reject(delta, SNAPSHOT_ERR_BASE);
    wire[6] = 9;
    apply(delta, 9);
}

static void test_recovery(void)
{
    reset();
    net_t *link[2];
    net_loop_config_t cfg = {.seed = 42, .delay_ms = DELAY_MS};
    CHECK(net_loop_create(link, &cfg) == NET_OK);
    net_event_t server, client, event;
    CHECK(net_poll(link[0], &server) == NET_OK && server.kind == NET_CONNECTED);
    CHECK(net_poll(link[1], &client) == NET_OK && client.kind == NET_CONNECTED);
    uint32_t ack = 0;
    for (uint32_t tick = 1; tick <= 4; tick++) {
        state[tick]++;
        size_t size = encode(tick, ack == 0 ? NULL : &ack);
        CHECK((size == FULL_BYTES) == (tick == 1 || tick == 3));
        CHECK(net_send(link[0], server.peer, wire, size) == NET_OK);
        CHECK(net_loop_advance(link[0], DELAY_MS) == NET_OK);
        CHECK(net_poll(link[1], &event) == NET_OK && event.kind == NET_DATAGRAM);
        if (tick == 2) {
            CHECK(snapshot_init(&receiver, LAYOUT, received, sizeof(received)) == SNAPSHOT_OK);
            CHECK(snapshot_decode(&receiver, event.bytes, event.size) == SNAPSHOT_ERR_BASE);
            CHECK(snapshot_latest(&receiver, NULL) == NULL);
            ack = 0;
            continue;
        }
        CHECK(snapshot_decode(&receiver, event.bytes, event.size) == SNAPSHOT_OK);
        const uint8_t *decoded = snapshot_latest(&receiver, &ack);
        CHECK(decoded != NULL && ack == tick && memcmp(decoded, state, sizeof(state)) == 0);
    }
    /* A stall beyond the ring forces a complete refresh even with the old ack. */
    state[0]++;
    uint32_t resumed = ack + SNAPSHOT_HISTORY + 1;
    CHECK(encode(resumed, &ack) == FULL_BYTES);
    apply(FULL_BYTES, resumed);
    net_destroy(link[0]);
    net_destroy(link[1]);
}

static void test_delayed(void)
{
    /* The 200-tick trace fits in a single feedback byte. Zero means no ack yet. */
    enum { FRAMES = 200, STEP_MS = 10, JITTER_MS = 100, DRAIN = 12 };
    static uint8_t source[SNAPSHOT_HISTORY][STATE_BYTES];
    net_loop_config_t cfg = {.seed = 413, .delay_ms = DELAY_MS, .jitter_ms = JITTER_MS,
                             .loss = NET_RATE_SCALE / 10};
    reset();
    net_t *link[2];
    net_event_t server, client, event;
    CHECK(net_loop_create(link, &cfg) == NET_OK);
    CHECK(net_poll(link[0], &server) == NET_OK && server.kind == NET_CONNECTED);
    CHECK(net_poll(link[1], &client) == NET_OK && client.kind == NET_CONNECTED);
    uint32_t ack = 0, last = 0;
    unsigned applied = 0, stale = 0, deltas = 0;
    for (uint32_t tick = 1; tick <= FRAMES + DRAIN; tick++) {
        CHECK(net_loop_advance(link[0], STEP_MS) == NET_OK);
        net_status_t status;
        while ((status = net_poll(link[0], &event)) == NET_OK) {
            CHECK(event.kind == NET_DATAGRAM && event.size == 1);
            if (event.bytes[0] > ack)
                ack = event.bytes[0];
        }
        CHECK(status == NET_EMPTY);
        if (tick <= FRAMES) {
            state[(tick % ENTITIES) * STRIDE]++;
            memcpy(source[tick % SNAPSHOT_HISTORY], state, sizeof(state));
            size_t bytes = encode(tick, ack == 0 ? NULL : &ack);
            CHECK(net_send(link[0], server.peer, wire, bytes) == NET_OK);
        }
        while ((status = net_poll(link[1], &event)) == NET_OK) {
            CHECK(event.kind == NET_DATAGRAM);
            snapshot_status_t result = snapshot_decode(&receiver, event.bytes, event.size);
            if (result == SNAPSHOT_ERR_ORDER) {
                stale++;
                continue;
            }
            CHECK(result == SNAPSHOT_OK);
            uint32_t received_tick = 0;
            const uint8_t *decoded = snapshot_latest(&receiver, &received_tick);
            CHECK(decoded != NULL && received_tick > last && received_tick <= tick);
            CHECK(tick - received_tick < SNAPSHOT_HISTORY);
            CHECK(memcmp(decoded, source[received_tick % SNAPSHOT_HISTORY], sizeof(state)) == 0);
            uint8_t feedback = (uint8_t)received_tick;
            CHECK(net_send(link[1], client.peer, &feedback, sizeof(feedback)) == NET_OK);
            last = received_tick;
            applied++;
            if (event.size < FULL_BYTES)
                deltas++;
        }
        CHECK(status == NET_EMPTY);
    }
    CHECK(deltas > 0 && stale > 0 && applied + stale < FRAMES);
    printf("Lossy link: %u applied, %u deltas, %u stale, %u lost\n",
           applied, deltas, stale, FRAMES - applied - stale);
    net_destroy(link[0]);
    net_destroy(link[1]);
}
