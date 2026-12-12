/* Headless replication exercises with a real engine loopback, in virtual milliseconds. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/net.h"
#include "nn3d/replica.h"
#include "nn3d/scene.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); \
    exit(EXIT_FAILURE); \
} } while (0)

enum {
    WORLD_COUNT = 200,
    SPARSE_COUNT = 100,
    PER_SEND = 50,
    /* The packet layer reserves its routing and frame headers outside this payload. */
    PACKET_BUDGET = 256,
    MINOR_STRIDE = 8,
    BUDGET = SNAPSHOT_HEADER_BYTES + PER_SEND * MINOR_STRIDE,
    MOTION_COUNT = 4,
    MOTION_TICKS = 500,
    DELAY_TICKS = 20,
    WARM_UP = 70,
    STEP_MS = 10,
    LINK_MS = 20,
    JITTER_MS = 100
};
static const replica_playback_t PLAYBACK = {100, DELAY_TICKS, 8};

typedef struct {
    scene_t scene;
    replica_binding_t bindings[MOTION_COUNT];
} test_world_t;

typedef struct {
    uint64_t local_only;
    float amount;
    uint8_t flag;
} minor_t;
static const replica_field_t MINOR_FIELDS[] = {
    {offsetof(minor_t, amount), REPLICA_FLOAT, 327.67f},
    {offsetof(minor_t, flag), REPLICA_FLAG, 1}
};
static const replica_schema_t MINOR = {9, sizeof(minor_t), MINOR_FIELDS, 2};
static uint8_t sent[SNAPSHOT_HISTORY * NET_DATAGRAM_BYTES];
static uint8_t received[SNAPSHOT_HISTORY * NET_DATAGRAM_BYTES];
static uint8_t wire[NET_DATAGRAM_BYTES], scratch[NET_DATAGRAM_BYTES];
static snapshot_t sender, receiver;

/* Initialize two histories and one deterministic duplex link. */
static void start(net_t **pair, net_peer_t *peers, snapshot_layout_t layout, uint32_t loss_seed);
/* Check independent bindings, quarantine through wrap and distinct client visibility. */
static void test_identity(void);
/* Limit one client to one chosen id. */
static bool selected(void *context, uint32_t id, bool visible);
/* Move through both distance thresholds, decoding each lifecycle event on the other end. */
static void test_interest(void);
/* Delayed feedback spans the baseline window while two ids compete for one slot. */
static void test_slow_ack(void);
/* Delayed sparse feedback must match an actual send, including after a skipped interval. */
static void test_event_period(void);
/* Only successful sends count. An ack for another item or an old transition is inert. */
static void test_event_window(void);
/* Regular sends retain a proof after the queue has evicted even the acknowledged frame. */
static void test_event_run(void);
/* A prior transition must not survive a whole tick wrap while another id uses the slot. */
static void test_event_alias(void);
/* Stable priority order across disjoint ties, an excluded high wait and saturation. */
static void test_priority(void);
/* Verify bounded refresh, quantization and retention of local-only data. */
static void test_budget(size_t budget);
/* Check typed sparse frames, lost receiver history and a stalled peer on a clean link. */
static void test_sparse_link(void);
/* Reject mutated headers and every truncated prefix without publishing a partial frame. */
static void reject_prefixes(const uint8_t *data, size_t size);
/* Verify malformed replacements cannot partially update a prior baseline. */
static void test_validation(void);
/* Test shortest-arc rotation, teleport and bounded extrapolation independently of transport. */
static void test_sample(void);
/* Start with biased RTT on either side and check monotonic convergence and tick rollover. */
static void test_clock(void);
/* Advance four remote tracks at twice the snapshot send rate. */
static void test_motion(uint32_t loss_seed);
/* Bind the same nonzero network ids to different node orders at each endpoint. */
static void init_world(test_world_t *world, bool reverse);
/* Resolve a network id against this world's generation-checked references. */
static size_t node_for(const test_world_t *world, uint32_t id);
/* Measure the rotation angle between two orientations independently of the encoded sign. */
static double rotation_error(quat_t a, quat_t b);
/* Run all datagrams due this tick, including reverse-path acknowledgements. */
static void drain(net_t **pair, net_peer_t client, uint32_t *ack, replica_clock_t *clock,
                  replica_track_t *tracks, snapshot_stats_t *stats, bool lossy);

int main(void)
{
    test_identity();
    test_interest();
    test_slow_ack();
    test_event_period();
    test_event_window();
    test_event_run();
    test_event_alias();
    test_priority();
    test_budget(BUDGET);
    test_budget(PACKET_BUDGET);
    test_sparse_link();
    test_validation();
    test_sample();
    test_clock();
    static const uint32_t seeds[] = {0, 719, 1, 5003, 65537, 0x2468ace1};
    for (size_t i = 0; i < sizeof(seeds) / sizeof(seeds[0]); i++)
        test_motion(seeds[i]);
    puts("PASS replication");
    return EXIT_SUCCESS;
}

static void start(net_t **pair, net_peer_t *peers, snapshot_layout_t layout, uint32_t loss_seed)
{
    net_loop_config_t cfg = {.seed = loss_seed, .delay_ms = LINK_MS};
    if (loss_seed != 0) {
        cfg.loss = NET_RATE_SCALE / 10;
        cfg.jitter_ms = JITTER_MS;
    }
    CHECK(net_loop_create(pair, &cfg) == NET_OK);
    for (size_t i = 0; i < 2; i++) {
        net_event_t event;
        CHECK(net_poll(pair[i], &event) == NET_OK && event.kind == NET_CONNECTED);
        peers[i] = event.peer;
    }
    CHECK(snapshot_init(&sender, layout, sent, sizeof(sent)) == SNAPSHOT_OK);
    CHECK(snapshot_init(&receiver, layout, received, sizeof(received)) == SNAPSHOT_OK);
}

static bool selected(void *context, uint32_t id, bool visible)
{
    (void)visible;
    return id == *(uint32_t *)context;
}

static void test_identity(void)
{
    replica_binding_t local[2] = {0}, remote[2] = {0};
    nn_ref_t a = {.slot = 4, .generation = 16}, b = {.slot = 19, .generation = 2};
    CHECK(replica_bind(local, 2, 0, 7, 4, a) == REPLICA_OK);
    CHECK(replica_bind(remote, 2, 0, 7, 4, b) == REPLICA_OK);
    CHECK(replica_lookup(local, 2, 7)->local.slot == a.slot);
    CHECK(replica_lookup(remote, 2, 7)->local.slot == b.slot);
    CHECK(replica_bind(local, 2, 1, 7, 4, b) == REPLICA_ERR_ID);
    CHECK(replica_bind(local, 2, 1, 8, 4, a) == REPLICA_ERR_ID);
    CHECK(replica_retire(local, 2, UINT32_MAX, 7) == REPLICA_OK);
    CHECK(replica_lookup(local, 2, 7) == NULL);
    CHECK(replica_bind(local, 2, SNAPSHOT_HISTORY - 2, 7, 4, b) == REPLICA_ERR_ID);
    CHECK(replica_bind(local, 2, SNAPSHOT_HISTORY - 1, 7, 4, b) == REPLICA_OK);
    uint32_t filter = 7;
    replica_view_t view = {.callback = selected, .context = &filter};
    bool first = false, second = false;
    CHECK(replica_interest(&view, 7, vec_zero(), &first) == REPLICA_SPAWN);
    filter = 8;
    CHECK(replica_interest(&view, 7, vec_zero(), &second) == REPLICA_SKIP && !second && first);
    CHECK(replica_interest(&view, 7, vec_zero(), &first) == REPLICA_DESPAWN);
}

static void test_interest(void)
{
    static const float distances[] = {9, 10.1f, 9.9f, 11.9f, 12.1f, 11.9f, 10.1f, 10, 11};
    net_t *pair[2];
    net_peer_t peers[2];
    snapshot_layout_t layout = replica_layout(&MINOR, BUDGET, 1);
    start(pair, peers, layout, 0);
    replica_view_t view = {.enter_m = 10, .leave_m = 12};
    bool exists = false;
    minor_t object = {.amount = 3};
    replica_item_t item = {.id = 17, .object = &object};
    replica_queue_t queue = {
        .schema = &MINOR, .items = &item, .count = 1,
        .scratch = scratch, .capacity = sizeof(scratch)
    };
    unsigned spawns = 0, despawns = 0;
    for (size_t i = 0; i < sizeof(distances) / sizeof(distances[0]); i++) {
        uint32_t ack = (uint32_t)i - 1;
        /* Drop the first leave and the first acknowledgement of the initial spawn. */
        const uint32_t *reply = i == 0 || i == 1 || i == 5 ? NULL : &ack;
        replica_receipt_t receipt = replica_receipt(&queue, reply);
        replica_watch(&item, &view, vec_make(distances[i], 0, 0), receipt);
        size_t size = 0;
        CHECK(replica_send(&sender, (uint32_t)i, NULL, &queue, wire, BUDGET, &size) == SNAPSHOT_OK);
        if (i == 4)
            continue;
        CHECK(net_send(pair[0], peers[0], wire, size) == NET_OK);
        CHECK(net_loop_advance(pair[0], LINK_MS) == NET_OK);
        net_event_t event;
        CHECK(net_poll(pair[1], &event) == NET_OK && event.kind == NET_DATAGRAM);
        CHECK(replica_receive(&receiver, &MINOR, event.bytes, event.size, scratch,
                              sizeof(scratch)) == SNAPSHOT_OK);
        const uint8_t *row = snapshot_latest(&receiver, NULL);
        replica_op_t op;
        uint32_t id;
        minor_t copy = {0};
        CHECK(replica_read(&MINOR, row, layout.stride, &id, &op, &copy) == REPLICA_OK);
        CHECK(id == (op == REPLICA_SKIP ? 0 : item.id));
        if (i == 1)
            CHECK(op == REPLICA_SPAWN);
        if (i == 5)
            CHECK(op == REPLICA_DESPAWN);
        replica_op_t event_op = replica_deliver(op, &exists);
        if (event_op == REPLICA_SPAWN)
            spawns++;
        else if (event_op == REPLICA_DESPAWN)
            despawns++;
        CHECK(exists == item.visible);
    }
    CHECK(spawns == 2 && despawns == 1 && exists);
    puts("PASS interest, one initial spawn, one leave, one return");
    net_destroy(pair[0]);
    net_destroy(pair[1]);
}

static void test_slow_ack(void)
{
    enum {
        SEND_INTERVAL = 16, FEEDBACK_LAG = 3, SENDS = 24,
        ONE_RECORD = SNAPSHOT_HEADER_BYTES + MINOR_STRIDE
    };
    snapshot_layout_t layout = replica_layout(&MINOR, ONE_RECORD, 2);
    CHECK(snapshot_init(&sender, layout, sent, sizeof(sent)) == SNAPSHOT_OK);
    CHECK(snapshot_init(&receiver, layout, received, sizeof(received)) == SNAPSHOT_OK);
    minor_t object = {.amount = 1};
    replica_item_t items[] = {
        {.id = 17, .object = &object},
        {.id = 18, .object = &object, .op = REPLICA_UPDATE}
    };
    replica_queue_t queue = {
        .schema = &MINOR, .items = items, .count = 2,
        .scratch = scratch, .capacity = sizeof(scratch)
    };
    replica_view_t view = {.enter_m = 10, .leave_m = 12};
    uint32_t decoded[SENDS];
    unsigned spawns = 0, leaves = 0;
    bool exists = false;
    for (unsigned i = 0; i < SENDS; i++) {
        /* Cross tick zero. Lose the first ack, then return exact accepted ticks 48 ticks
         * late. Every other packet usually belongs to a different network id. */
        uint32_t tick = (i - 4u) * SEND_INTERVAL;
        const uint32_t *ack = i > FEEDBACK_LAG ? &decoded[i - FEEDBACK_LAG] : NULL;
        bool outside = (i >= 7 && i < 16) || i == 17;
        replica_receipt_t receipt = replica_receipt(&queue, ack);
        replica_watch(items, &view, vec_make(outside ? 13.0f : 9.0f, 0, 0), receipt);
        if (i == 4 || i == 19)
            CHECK(items[0].op == REPLICA_SPAWN); /* Other id, then superseded spawn. */
        if (i == 5 || i == 21)
            CHECK(items[0].op == REPLICA_UPDATE);
        if (i >= 7 && i < 11)
            CHECK(items[0].op == REPLICA_DESPAWN);
        if (i >= 11 && i < 16)
            CHECK(items[0].op == REPLICA_SKIP);
        size_t bytes = 0;
        CHECK(replica_send(&sender, tick, ack, &queue, wire, ONE_RECORD, &bytes) == SNAPSHOT_OK);
        CHECK(bytes == ONE_RECORD && items[0].skipped <= 1 && items[1].skipped <= 1);
        CHECK(replica_receive(&receiver, &MINOR, wire, bytes, scratch, sizeof(scratch))
              == SNAPSHOT_OK);
        const uint8_t *row = snapshot_latest(&receiver, &decoded[i]);
        CHECK(row != NULL && decoded[i] == tick);
        uint32_t id;
        replica_op_t op;
        minor_t copy = {0};
        CHECK(replica_read(&MINOR, row, layout.stride, &id, &op, &copy) == REPLICA_OK);
        if (id == items[0].id) {
            replica_op_t delivered = replica_deliver(op, &exists);
            spawns += delivered == REPLICA_SPAWN;
            leaves += delivered == REPLICA_DESPAWN;
        } else {
            CHECK(id == items[1].id && op == REPLICA_UPDATE);
        }
    }
    CHECK(spawns == 2 && leaves == 1 && exists);
    puts("PASS 48-tick feedback, one-slot churn, dropped ack and wrap");
}

static void test_event_period(void)
{
    enum { SENDS = 3, LIMIT = SNAPSHOT_HEADER_BYTES + MINOR_STRIDE };
    static const struct {
        uint32_t ticks[SENDS], absent, accepted;
    } cases[] = {
        /* Only feedback for the middle packet arrives. No two sends share a bitmap. */
        {{UINT32_MAX - 59, UINT32_MAX - 19, 20}, 0, UINT32_MAX - 19},
        /* The old period would incorrectly accept 80 after a missed send. */
        {{0, 40, 120}, 80, 120},
        /* Interleaving two ids at intervals of 16, 17 and 17 leaves gaps of 33 and 34. */
        {{UINT32_MAX - 21, 11, 45}, 12, 11},
        /* The first send was more than half a wrap ago. */
        {{0, INT32_MAX, UINT32_MAX - 1}, 0, INT32_MAX}
    };
    replica_view_t view = {.enter_m = 1, .leave_m = 1};
    vec3_t outside = vec_make(2, 0, 0);
    snapshot_layout_t layout = replica_layout(&MINOR, LIMIT, 1);
    for (size_t n = 0; n < sizeof(cases) / sizeof(cases[0]); n++) {
        CHECK(snapshot_init(&sender, layout, sent, sizeof(sent)) == SNAPSHOT_OK);
        replica_item_t item = {.id = 1, .visible = true};
        replica_queue_t queue = {
            .schema = &MINOR, .items = &item, .count = 1,
            .scratch = scratch, .capacity = sizeof(scratch)
        };
        for (size_t i = 0; i < SENDS; i++) {
            size_t bytes = 0;
            replica_watch(&item, &view, outside, (replica_receipt_t){0});
            CHECK(item.op == REPLICA_DESPAWN);
            CHECK(replica_send(&sender, cases[n].ticks[i], NULL, &queue, wire, LIMIT, &bytes)
                  == SNAPSHOT_OK);
        }
        replica_watch(&item, &view, outside, replica_receipt(&queue, &cases[n].absent));
        CHECK(item.op == REPLICA_DESPAWN);
        replica_watch(&item, &view, outside, replica_receipt(&queue, &cases[n].accepted));
        CHECK(item.op == REPLICA_SKIP);
    }
}

static void test_event_window(void)
{
    enum { LIMIT = SNAPSHOT_HEADER_BYTES + MINOR_STRIDE };
    static const unsigned gaps[] = {16, 17, 17};
    replica_view_t view = {.enter_m = 1, .leave_m = 1};
    vec3_t outside = vec_make(2, 0, 0);
    minor_t object = {0};
    replica_item_t items[] = {
        {.id = 1, .object = &object, .visible = true},
        {.id = 2, .object = &object, .visible = true, .op = REPLICA_UPDATE}
    };
    replica_queue_t queue = {
        .schema = &MINOR, .items = items, .count = 2,
        .scratch = scratch, .capacity = sizeof(scratch)
    };
    snapshot_layout_t layout = replica_layout(&MINOR, LIMIT, queue.count);
    CHECK(snapshot_init(&sender, layout, sent, sizeof(sent)) == SNAPSHOT_OK);
    uint32_t ticks[REPLICA_SEND_HISTORY + 1];
    uint32_t tick = UINT32_MAX - 87;
    size_t bytes = 0;
    for (unsigned i = 0; i <= REPLICA_SEND_HISTORY; i++) {
        ticks[i] = tick;
        replica_watch(items, &view, outside, replica_receipt(&queue, NULL));
        CHECK(items[0].op == REPLICA_DESPAWN);
        CHECK(replica_send(&sender, tick, NULL, &queue, wire, LIMIT, &bytes) == SNAPSHOT_OK);
        CHECK(wire[SNAPSHOT_HEADER_BYTES] == (i % 2 ? REPLICA_UPDATE : REPLICA_DESPAWN));
        tick += gaps[i % (sizeof(gaps) / sizeof(gaps[0]))];
        if (i + 1 == REPLICA_SEND_HISTORY) {
            CHECK(replica_send(&sender, tick, NULL, &queue, wire, LIMIT - 1, &bytes)
                  == SNAPSHOT_ERR_SPACE);
            replica_item_t copy = items[0];
            replica_watch(&copy, &view, outside, replica_receipt(&queue, ticks));
            CHECK(copy.op == REPLICA_SKIP);
        }
    }
    /* The independent first tick survives slot reuse, including on a regular slow link. */
    replica_item_t delayed = items[0];
    replica_watch(&delayed, &view, outside, replica_receipt(&queue, ticks));
    CHECK(delayed.op == REPLICA_SKIP);
    CHECK(!replica_receipt(&queue, ticks).bit);
    replica_watch(items, &view, outside, replica_receipt(&queue, ticks + 1));
    CHECK(items[0].op == REPLICA_DESPAWN); /* Sent only id 2. */
    replica_watch(items, &view, outside, replica_receipt(&queue, ticks + 2));
    CHECK(items[0].op == REPLICA_SKIP);

    /* A new spawn supersedes all evidence of the previous despawn. */
    replica_watch(items, &view, vec_zero(), replica_receipt(&queue, ticks + 4));
    CHECK(items[0].op == REPLICA_SPAWN);
    CHECK(replica_send(&sender, tick, NULL, &queue, wire, LIMIT, &bytes) == SNAPSHOT_OK);
    replica_watch(items, &view, vec_zero(), replica_receipt(&queue, ticks + 4));
    CHECK(items[0].op == REPLICA_SPAWN);
    puts("PASS sparse lifecycle window, exact id, failed send and superseded event");
}

static void test_event_run(void)
{
    enum { LIMIT = SNAPSHOT_HEADER_BYTES + MINOR_STRIDE, PERIOD = 40, EXTRA = 3 };
    replica_view_t view = {.enter_m = 1, .leave_m = 1};
    vec3_t outside = vec_make(2, 0, 0);
    replica_item_t item = {.id = 1, .visible = true};
    replica_queue_t queue = {
        .schema = &MINOR, .items = &item, .count = 1,
        .scratch = scratch, .capacity = sizeof(scratch)
    };
    snapshot_layout_t layout = replica_layout(&MINOR, LIMIT, 1);
    CHECK(snapshot_init(&sender, layout, sent, sizeof(sent)) == SNAPSHOT_OK);
    for (unsigned i = 0; i < REPLICA_SEND_HISTORY + EXTRA; i++) {
        size_t bytes = 0;
        replica_watch(&item, &view, outside, (replica_receipt_t){0});
        CHECK(replica_send(&sender, i * PERIOD, NULL, &queue, wire, LIMIT, &bytes) == SNAPSHOT_OK);
    }
    uint32_t ack = PERIOD + 1;
    replica_watch(&item, &view, outside, replica_receipt(&queue, &ack));
    CHECK(item.op == REPLICA_DESPAWN);
    ack = PERIOD;
    CHECK(!replica_receipt(&queue, &ack).bit);
    replica_watch(&item, &view, outside, replica_receipt(&queue, &ack));
    CHECK(item.op == REPLICA_SKIP);
}

static void test_event_alias(void)
{
    enum { LIMIT = SNAPSHOT_HEADER_BYTES + MINOR_STRIDE, ITEMS = REPLICA_SEND_HISTORY + 4 };
    replica_view_t view = {.enter_m = 1, .leave_m = 1};
    vec3_t outside = vec_make(2, 0, 0);
    minor_t object = {0};
    replica_item_t items[ITEMS];
    for (unsigned i = 0; i < ITEMS; i++) {
        items[i] = (replica_item_t){
            .id = i + 1, .object = &object, .op = REPLICA_UPDATE, .visible = true
        };
    }
    replica_queue_t queue = {
        .schema = &MINOR, .items = items, .count = ITEMS,
        .scratch = scratch, .capacity = sizeof(scratch)
    };
    snapshot_layout_t layout = replica_layout(&MINOR, LIMIT, queue.count);
    CHECK(snapshot_init(&sender, layout, sent, sizeof(sent)) == SNAPSHOT_OK);
    static const uint32_t jump[] = {0, 0x60000000, 0xc0000000};
    for (unsigned i = 0; i < ITEMS; i++) {
        uint32_t tick = i < 3 ? jump[i] : i - 3;
        size_t bytes = 0;
        replica_watch(items, &view, outside, replica_receipt(&queue, NULL));
        CHECK(replica_send(&sender, tick, NULL, &queue, wire, LIMIT, &bytes) == SNAPSHOT_OK);
        CHECK(wire[SNAPSHOT_HEADER_BYTES + 1] == i + 1);
        if (i == 3 || i + 1 == ITEMS) {
            /* Tick zero carried id 1 before wrap and only id 4 afterwards. */
            replica_watch(items, &view, outside, replica_receipt(&queue, jump));
            CHECK(items[0].op == REPLICA_DESPAWN);
        }
    }
}

static void test_priority(void)
{
    static const uint32_t waits[] = {1, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0, 5, 1, 0};
    static const uint32_t order[] = {2, 4, 6, 1, 7, 5};
    enum {
        ITEMS = sizeof(waits) / sizeof(waits[0]),
        SLOTS = sizeof(order) / sizeof(order[0]),
        LIMIT = SNAPSHOT_HEADER_BYTES + SLOTS * MINOR_STRIDE
    };
    minor_t object = {0};
    replica_item_t items[ITEMS];
    for (unsigned i = 0; i < ITEMS; i++) {
        items[i] = (replica_item_t){
            .id = i + 1, .op = REPLICA_UPDATE, .object = &object, .skipped = waits[i]
        };
    }
    items[2].op = REPLICA_SKIP;
    replica_queue_t queue = {
        .schema = &MINOR, .items = items, .count = ITEMS,
        .scratch = scratch, .capacity = sizeof(scratch)
    };
    snapshot_layout_t layout = replica_layout(&MINOR, LIMIT, ITEMS);
    CHECK(snapshot_init(&sender, layout, sent, sizeof(sent)) == SNAPSHOT_OK);
    size_t bytes = 0;
    CHECK(replica_send(&sender, 1, NULL, &queue, wire, LIMIT, &bytes) == SNAPSHOT_OK);
    const uint8_t *data = snapshot_latest(&sender, NULL);
    CHECK(data != NULL && bytes == LIMIT);
    for (size_t i = 0; i < SLOTS; i++) {
        minor_t copy = {0};
        uint32_t id;
        replica_op_t op;
        CHECK(replica_read(&MINOR, data + i * layout.stride, layout.stride,
                           &id, &op, &copy) == REPLICA_OK);
        CHECK(id == order[i] && op == REPLICA_UPDATE && items[id - 1].skipped == 0);
    }
    CHECK(items[2].skipped == 0 && items[ITEMS - 1].skipped == 1);
}

static void test_budget(size_t budget)
{
    net_t *pair[2];
    net_peer_t peers[2];
    const size_t per_send = (budget - SNAPSHOT_HEADER_BYTES) / MINOR_STRIDE;
    const size_t full = SNAPSHOT_HEADER_BYTES + per_send * MINOR_STRIDE;
    const size_t bound = (WORLD_COUNT + per_send - 1) / per_send;
    snapshot_layout_t layout = replica_layout(&MINOR, budget, WORLD_COUNT);
    CHECK(layout.count == per_send && layout.stride == MINOR_STRIDE);
    start(pair, peers, layout, 0);
    replica_item_t items[WORLD_COUNT] = {0};
    minor_t objects[WORLD_COUNT] = {0};
    uint32_t latest[WORLD_COUNT] = {0};
    for (unsigned i = 0; i < WORLD_COUNT; i++) {
        objects[i].flag = (uint8_t)(i & 1u);
        items[i] = (replica_item_t){.id = i + 1, .op = REPLICA_UPDATE, .object = &objects[i]};
    }
    replica_queue_t queue = {
        .schema = &MINOR, .items = items, .count = WORLD_COUNT,
        .scratch = scratch, .capacity = sizeof(scratch)
    };
    uint32_t ack = 0;
    size_t max_bytes = 0;
    for (uint32_t tick = 1; tick <= 4 * bound; tick++) {
        for (unsigned i = 0; i < WORLD_COUNT; i++)
            objects[i].amount = (float)(i + tick) + 0.003f;
        size_t bytes = 0;
        if (tick == 1) {
            CHECK(replica_send(&sender, tick, NULL, &queue, wire, full - 1, &bytes)
                  == SNAPSHOT_ERR_SPACE);
            CHECK(items[WORLD_COUNT - 1].skipped == 0 && snapshot_latest(&sender, NULL) == NULL);
        }
        CHECK(replica_send(&sender, tick, ack == 0 ? NULL : &ack, &queue, wire, budget, &bytes)
              == SNAPSHOT_OK);
        CHECK(bytes <= budget);
        if (bytes > max_bytes)
            max_bytes = bytes;
        CHECK(net_send(pair[0], peers[0], wire, bytes) == NET_OK);
        CHECK(net_loop_advance(pair[0], LINK_MS) == NET_OK);
        net_event_t event;
        CHECK(net_poll(pair[1], &event) == NET_OK && event.kind == NET_DATAGRAM);
        CHECK(replica_receive(&receiver, &MINOR, event.bytes, event.size, scratch,
                              sizeof(scratch)) == SNAPSHOT_OK);
        const uint8_t *data = snapshot_latest(&receiver, &ack);
        CHECK(ack == tick);
        for (size_t i = 0; i < per_send; i++) {
            minor_t copy = {.local_only = 777};
            uint32_t id;
            replica_op_t op;
            CHECK(replica_read(&MINOR, data + i * layout.stride, layout.stride,
                               &id, &op, &copy) == REPLICA_OK);
            CHECK(id > 0 && id <= WORLD_COUNT && op == REPLICA_UPDATE);
            CHECK(copy.local_only == 777 && copy.flag == objects[id - 1].flag);
            CHECK(fabsf(copy.amount - objects[id - 1].amount) <= 0.0051f);
            CHECK(tick > latest[id - 1] && tick - latest[id - 1] <= bound);
            latest[id - 1] = tick;
        }
        for (size_t i = 0; i < WORLD_COUNT; i++)
            CHECK(tick - latest[i] < bound);
    }
    CHECK(max_bytes == full);
    printf("PASS %u entities, %zu per send, max %zu of %zu bytes, refreshed within %zu sends\n",
           (unsigned)WORLD_COUNT, per_send, max_bytes, budget, bound);
    net_destroy(pair[0]);
    net_destroy(pair[1]);
}

static void reject_prefixes(const uint8_t *data, size_t size)
{
    uint8_t metadata[sizeof(receiver)], prior[sizeof(received)], copy[NET_DATAGRAM_BYTES];
    memcpy(metadata, &receiver, sizeof(metadata));
    memcpy(prior, received, sizeof(prior));
    /* Type and count are little-endian 16-bit header fields. */
    static const size_t fields[] = {2, 4};
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        memcpy(copy, data, size);
        memset(copy + fields[i], 0xff, sizeof(uint16_t));
        CHECK(replica_receive(&receiver, &MINOR, copy, size, scratch, sizeof(scratch))
              == SNAPSHOT_ERR_FORMAT);
    }
    for (size_t length = 0; length < size; length++) {
        CHECK(replica_receive(&receiver, &MINOR, data, length, scratch, sizeof(scratch))
              == SNAPSHOT_ERR_FORMAT);
    }
    CHECK(memcmp(metadata, &receiver, sizeof(metadata)) == 0);
    CHECK(memcmp(prior, received, sizeof(prior)) == 0);
}

static void test_sparse_link(void)
{
    enum { FULL = SNAPSHOT_HEADER_BYTES + MINOR_STRIDE * SPARSE_COUNT,
           RESTART = 5, RESUME = RESTART + SNAPSHOT_HISTORY };
    snapshot_layout_t layout = replica_layout(&MINOR, FULL, SPARSE_COUNT);
    CHECK(layout.count == SPARSE_COUNT && layout.stride == MINOR_STRIDE);
    net_t *pair[2];
    net_peer_t peers[2];
    start(pair, peers, layout, 0);
    replica_item_t items[SPARSE_COUNT] = {0};
    minor_t objects[SPARSE_COUNT] = {0};
    for (unsigned i = 0; i < SPARSE_COUNT; i++) {
        objects[i].amount = (float)i;
        items[i] = (replica_item_t){.id = i + 1, .op = REPLICA_UPDATE, .object = &objects[i]};
    }
    replica_queue_t queue = {
        .schema = &MINOR, .items = items, .count = SPARSE_COUNT,
        .scratch = scratch, .capacity = sizeof(scratch)
    };
    uint32_t ack = 0;
    size_t idle = 0, sparse = 0;
    for (uint32_t tick = 1; tick <= RESUME + 1; tick++) {
        if (tick > 2)
            objects[SPARSE_COUNT - 1].amount += 1;
        size_t size;
        CHECK(replica_send(&sender, tick, ack ? &ack : NULL, &queue, wire, FULL, &size)
              == SNAPSHOT_OK);
        CHECK((size == FULL) == (tick == 1 || tick == RESTART || tick == RESUME));
        CHECK(net_send(pair[0], peers[0], wire, size) == NET_OK);
        CHECK(net_loop_advance(pair[0], LINK_MS) == NET_OK);
        net_event_t event;
        CHECK(net_poll(pair[1], &event) == NET_OK && event.kind == NET_DATAGRAM);
        if (tick > RESTART && tick < RESUME)
            continue; /* The client stops consuming snapshots. Its last ack ages out. */
        if (tick == 2)
            idle = event.size;
        if (tick == 3)
            sparse = event.size;
        if (tick == 1 || tick == 3)
            reject_prefixes(event.bytes, event.size);
        if (tick == 4)
            CHECK(snapshot_init(&receiver, layout, received, sizeof(received)) == SNAPSHOT_OK);
        snapshot_status_t result = replica_receive(&receiver, &MINOR, event.bytes,
                                                    event.size, scratch, sizeof(scratch));
        uint8_t feedback = 0; /* Zero requests a full refresh in this short trace. */
        if (tick == 4) {
            CHECK(result == SNAPSHOT_ERR_BASE && snapshot_latest(&receiver, NULL) == NULL);
        } else {
            CHECK(result == SNAPSHOT_OK);
            uint32_t latest;
            const uint8_t *frame = snapshot_latest(&receiver, &latest);
            CHECK(frame != NULL && latest == tick);
            for (unsigned i = 0; i < SPARSE_COUNT; i++) {
                minor_t copy = {0};
                replica_op_t op;
                uint32_t id;
                CHECK(replica_read(&MINOR, frame + i * layout.stride, layout.stride,
                                   &id, &op, &copy) == REPLICA_OK);
                CHECK(op == REPLICA_UPDATE && id == i + 1);
                CHECK(fabsf(copy.amount - objects[i].amount) < 0.0051f);
            }
            feedback = (uint8_t)latest;
        }
        CHECK(net_send(pair[1], peers[1], &feedback, sizeof(feedback)) == NET_OK);
        CHECK(net_loop_advance(pair[1], LINK_MS) == NET_OK);
        CHECK(net_poll(pair[0], &event) == NET_OK && event.kind == NET_DATAGRAM);
        CHECK(event.size == 1);
        ack = event.bytes[0];
    }
    CHECK(idle < 32 && sparse * 20 < FULL && ack == RESUME + 1);
    printf("PASS 100 typed entities, full %u, idle %zu, one changed %zu, "
           "lost history and stalled client recovered\n", (unsigned)FULL, idle, sparse);
    net_destroy(pair[0]);
    net_destroy(pair[1]);
}

static void test_validation(void)
{
    replica_field_t invalid[] = {{0, REPLICA_FLOAT, 1}, {1, REPLICA_FLAG, 1}};
    replica_schema_t bad = {7, sizeof(minor_t), invalid, 2};
    CHECK(replica_stride(&bad) == 0);
    invalid[1].offset = SIZE_MAX;
    CHECK(replica_stride(&bad) == 0);
    CHECK(replica_layout(&MINOR, SNAPSHOT_HEADER_BYTES, 2).count == 0);
    snapshot_layout_t layout = replica_layout(&MINOR, BUDGET, 2);
    CHECK(snapshot_init(&sender, layout, sent, sizeof(sent)) == SNAPSHOT_OK);
    CHECK(snapshot_init(&receiver, layout, received, sizeof(received)) == SNAPSHOT_OK);
    minor_t value = {.amount = NAN};
    replica_item_t items[2] = {
        {.id = 1, .op = REPLICA_UPDATE, .object = &value},
        {.id = 2, .op = REPLICA_UPDATE, .object = &value}
    };
    replica_queue_t queue = {
        .schema = &MINOR, .items = items, .count = 2,
        .scratch = scratch, .capacity = sizeof(scratch)
    };
    size_t size = 0;
    CHECK(replica_send(&sender, 1, NULL, &queue, wire, BUDGET, &size) == SNAPSHOT_ERR_ARG);
    value.amount = 6;
    CHECK(replica_send(&sender, 1, NULL, &queue, wire, BUDGET, &size) == SNAPSHOT_OK);
    CHECK(replica_receive(&receiver, &MINOR, wire, size, scratch, sizeof(scratch)) == SNAPSHOT_OK);
    value.amount = 11;
    CHECK(replica_send(&sender, 2, NULL, &queue, wire, BUDGET, &size) == SNAPSHOT_OK);
    uint8_t before[sizeof(received)];
    memcpy(before, received, sizeof(before));
    const size_t offsets[] = {2, 4, SNAPSHOT_HEADER_BYTES + MINOR_STRIDE, size - 1};
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
        wire[offsets[i]] ^= 0x80;
        CHECK(replica_receive(&receiver, &MINOR, wire, size, scratch, sizeof(scratch))
              == SNAPSHOT_ERR_FORMAT);
        wire[offsets[i]] ^= 0x80;
    }
    wire[SNAPSHOT_HEADER_BYTES + MINOR_STRIDE + 1] = 1;
    CHECK(replica_receive(&receiver, &MINOR, wire, size, scratch, sizeof(scratch))
          == SNAPSHOT_ERR_FORMAT);
    CHECK(receiver.latest == 1 && memcmp(before, received, sizeof(received)) == 0);
    wire[SNAPSHOT_HEADER_BYTES + MINOR_STRIDE + 1] = 2;
    CHECK(replica_receive(&receiver, &MINOR, wire, size, scratch, sizeof(scratch)) == SNAPSHOT_OK);
    uint32_t ack = 2;
    minor_t changed = {.amount = 5};
    items[1].object = &changed;
    CHECK(replica_send(&sender, 3, &ack, &queue, wire, BUDGET, &size) == SNAPSHOT_OK);
    CHECK(size == SNAPSHOT_HEADER_BYTES + 1 + MINOR_STRIDE);
    memcpy(before, received, sizeof(before));
    wire[size - 1] = 2;
    CHECK(replica_receive(&receiver, &MINOR, wire, size, scratch, sizeof(scratch))
          == SNAPSHOT_ERR_FORMAT);
    CHECK(receiver.latest == 2 && memcmp(before, received, sizeof(received)) == 0);
    wire[size - 1] = 0;
    CHECK(replica_receive(&receiver, &MINOR, wire, size, scratch, sizeof(scratch)) == SNAPSHOT_OK);
    snapshot_stats_t counters = {0};
    CHECK(snapshot_count(&counters, true, wire, size, 3));
    CHECK(snapshot_count(&counters, false, wire, size, 3));
    CHECK(counters.last_bytes == size && counters.baseline_age == 1 && counters.buffer_depth == 3);
    CHECK(!snapshot_rates(&counters, 0));
    CHECK(snapshot_rates(&counters, 0.5));
    CHECK(counters.sent_per_second == 46 && counters.received_per_second == 46);
    CHECK(counters.sent == 0 && counters.received == 0);
}

static void test_sample(void)
{
    replica_track_t track = {0};
    replica_playback_t config = {10, 0, 2};
    replica_pose_t pose = {.rotation = {.w = 1}, .velocity = {1, 0, 0}};
    replica_pose_t out;
    CHECK(!replica_sample(&track, config, 10, &out));
    CHECK(replica_push(&track, 10, &pose));
    CHECK(!replica_push(&track, 10, &pose));
    pose.position.x = 2;
    pose.rotation = (quat_t){{0, -1, 0}, -1};
    CHECK(replica_push(&track, 12, &pose));
    CHECK(replica_sample(&track, config, 11, &out));
    CHECK(out.position.x == 1 && fabsf(out.rotation.imaginary.y - 0.38268343f) < 0.0001f);
    pose.teleport = 1;
    pose.position.x = 10;
    CHECK(replica_push(&track, 14, &pose));
    CHECK(replica_sample(&track, config, 13.99, &out) && out.position.x == 2);
    CHECK(replica_sample(&track, config, 14, &out) && out.position.x == 10);
    CHECK(replica_sample(&track, config, 15, &out) && fabsf(out.position.x - 10.1f) < 0.001f);
    CHECK(replica_sample(&track, config, 99, &out) && fabsf(out.position.x - 10.2f) < 0.001f);
}

static void test_clock(void)
{
    replica_clock_t clock = {0};
    CHECK(replica_observe(&clock, UINT32_MAX - 1, 0));
    CHECK(replica_observe(&clock, 1, 0));
    CHECK(clock.observed == (double)UINT32_MAX + 2);
    CHECK(!replica_observe(&clock, UINT32_MAX, 0));
    for (unsigned bias = 0; bias < 2; bias++) {
        clock = (replica_clock_t){0};
        CHECK(replica_observe(&clock, 100, bias ? 24 : 0));
        for (uint32_t i = 1; i <= 200; i++) {
            double before = clock.estimate;
            CHECK(replica_advance_clock(&clock, 1));
            if (i % 5 == 0)
                CHECK(replica_observe(&clock, 100 + i, 12));
            CHECK(clock.estimate > before && fabs(clock.estimate - before - 1) < 0.051);
        }
        CHECK(fabs(clock.estimate - 306) < 0.001);
    }
    puts("PASS monotonic clock, +/-6 tick initial bias below 0.001 tick after 200 ticks");
}

static void drain(net_t **pair, net_peer_t client, uint32_t *ack, replica_clock_t *clock,
                  replica_track_t *tracks, snapshot_stats_t *stats, bool lossy)
{
    net_event_t event;
    net_status_t status;
    while ((status = net_poll(pair[0], &event)) == NET_OK) {
        CHECK(event.kind == NET_DATAGRAM && event.size == 2);
        uint32_t tick = event.bytes[0] | ((uint32_t)event.bytes[1] << 8);
        if (tick > *ack)
            *ack = tick;
    }
    CHECK(status == NET_EMPTY);
    while ((status = net_poll(pair[1], &event)) == NET_OK) {
        CHECK(event.kind == NET_DATAGRAM);
        snapshot_status_t result = replica_receive(&receiver, &REPLICA_POSE, event.bytes,
                                                    event.size, scratch, sizeof(scratch));
        if (result == SNAPSHOT_ERR_ORDER)
            continue;
        CHECK(result == SNAPSHOT_OK);
        uint32_t tick;
        const uint8_t *records = snapshot_latest(&receiver, &tick);
        CHECK(replica_observe(clock, tick, lossy ? 14 : 4));
        for (size_t i = 0; i < MOTION_COUNT; i++) {
            size_t stride = receiver.layout.stride;
            replica_pose_t pose;
            uint32_t id;
            replica_op_t op;
            CHECK(replica_read(&REPLICA_POSE, records + i * stride, stride, &id,
                               &op, &pose) == REPLICA_OK);
            CHECK(id > 0 && id <= MOTION_COUNT && op == REPLICA_UPDATE);
            CHECK(replica_push(&tracks[id - 1], clock->observed, &pose));
        }
        CHECK(snapshot_count(stats, false, event.bytes, event.size, tracks[0].count));
        uint8_t feedback[] = {(uint8_t)tick, (uint8_t)(tick >> 8)};
        CHECK(net_send(pair[1], client, feedback, sizeof(feedback)) == NET_OK);
    }
    CHECK(status == NET_EMPTY);
}

static void init_world(test_world_t *world, bool reverse)
{
    CHECK(scene_init(&world->scene) == SCENE_OK);
    memset(world->bindings, 0, sizeof(world->bindings));
    for (uint32_t i = 0; i < MOTION_COUNT; i++) {
        size_t node;
        nn_ref_t ref;
        uint32_t id = reverse ? MOTION_COUNT - i : i + 1;
        CHECK(scene_add(&world->scene, &node, NN_NONE) == SCENE_OK);
        CHECK(scene_capture_ref(&world->scene, &ref, node) == SCENE_OK);
        CHECK(replica_bind(world->bindings, MOTION_COUNT, 0, id, REPLICA_POSE.type,
                           ref) == REPLICA_OK);
    }
}

static size_t node_for(const test_world_t *world, uint32_t id)
{
    const replica_binding_t *binding = replica_lookup(world->bindings, MOTION_COUNT, id);
    size_t node;
    CHECK(binding != NULL && binding->type == REPLICA_POSE.type);
    CHECK(scene_resolve_ref(&world->scene, &node, binding->local) == SCENE_OK);
    return node;
}

static double rotation_error(quat_t a, quat_t b)
{
    double plus = hypot(vec_length(vec_add(a.imaginary, b.imaginary)), (double)a.w + b.w);
    double minus = hypot(vec_length(vec_sub(a.imaginary, b.imaginary)), (double)a.w - b.w);
    return 4 * atan2(fmin(plus, minus), fmax(plus, minus));
}

static void test_motion(uint32_t loss_seed)
{
    bool lossy = loss_seed != 0;
    net_t *pair[2];
    net_peer_t peers[2];
    snapshot_layout_t layout = replica_layout(&REPLICA_POSE, NET_DATAGRAM_BYTES, MOTION_COUNT);
    start(pair, peers, layout, loss_seed);
    static test_world_t server, client;
    static scene_t presentation;
    static replica_pose_t truth[DELAY_TICKS + 1][MOTION_COUNT];
    init_world(&server, false);
    init_world(&client, true);
    replica_item_t items[MOTION_COUNT] = {0};
    replica_track_t tracks[MOTION_COUNT] = {0};
    replica_clock_t clock = {0};
    snapshot_stats_t stats = {0};
    replica_queue_t queue = {
        .schema = &REPLICA_POSE, .items = items, .count = MOTION_COUNT,
        .scratch = scratch, .capacity = sizeof(scratch)
    };
    vec3_t last[MOTION_COUNT] = {0};
    quat_t last_rotation[MOTION_COUNT] = {0};
    for (unsigned i = 0; i < MOTION_COUNT; i++)
        CHECK(node_for(&server, i + 1) != node_for(&client, i + 1));
    float minimum = 1, maximum = 0;
    double max_error = 0, max_angle = 0, max_turn = 0;
    uint32_t ack = 0;
    for (uint32_t tick = 1; tick <= MOTION_TICKS; tick++) {
        if (clock.valid)
            CHECK(replica_advance_clock(&clock, 1));
        CHECK(net_loop_advance(pair[0], STEP_MS) == NET_OK);
        drain(pair, peers[1], &ack, &clock, tracks, &stats, lossy);
        /* Record the actual server state on every step, including unsent midpoints. */
        replica_pose_t *poses = truth[tick % (DELAY_TICKS + 1)];
        float seconds = (float)tick / (float)PLAYBACK.ticks_per_second;
        for (unsigned i = 0; i < MOTION_COUNT; i++) {
            size_t node = node_for(&server, i + 1);
            float speed = 1.71f + 0.35f * (float)i;
            poses[i].velocity = vec_make(speed, 0.173f, -0.433f * speed);
            vec3_t position = vec_scale(poses[i].velocity, seconds);
            vec3_t angles = vec_make(0.1f, seconds * speed, 0.3f);
            CHECK(scene_set_position(&server.scene, node, position) == SCENE_OK);
            CHECK(scene_set_euler(&server.scene, node, angles) == SCENE_OK);
        }
        scene_update(&server.scene);
        for (unsigned i = 0; i < MOTION_COUNT; i++) {
            size_t node = node_for(&server, i + 1);
            CHECK(scene_world_position(&server.scene, &poses[i].position, node) == SCENE_OK);
            poses[i].rotation = server.scene.nodes[node].rotation;
        }
        if (tick % 2 == 0) {
            /* Change packet row order so a slot cannot stand in for a network id. */
            for (unsigned i = 0; i < MOTION_COUNT; i++) {
                unsigned row = (i + tick / 2) % MOTION_COUNT;
                items[row] = (replica_item_t){.id = i + 1, .op = REPLICA_UPDATE,
                                              .object = &poses[i]};
            }
            size_t bytes = 0;
            CHECK(replica_send(&sender, tick, ack ? &ack : NULL, &queue,
                               wire, sizeof(wire), &bytes) == SNAPSHOT_OK);
            CHECK(snapshot_count(&stats, true, wire, bytes, tracks[0].count));
            CHECK(net_send(pair[0], peers[0], wire, bytes) == NET_OK);
        }
        if (tick < WARM_UP)
            continue;
        CHECK(scene_snapshot(&client.scene) == SCENE_OK);
        const replica_pose_t *expected = truth[(tick - DELAY_TICKS) % (DELAY_TICKS + 1)];
        for (unsigned i = 0; i < MOTION_COUNT; i++) {
            replica_pose_t shown;
            CHECK(replica_sample(&tracks[i], PLAYBACK, clock.estimate, &shown));
            CHECK(vec_near(shown.velocity, expected[i].velocity, 0.0051f));
            size_t node = node_for(&client, i + 1);
            CHECK(scene_set_position_immediate(&client.scene, node, shown.position) == SCENE_OK);
            CHECK(scene_set_rotation_immediate(&client.scene, node, shown.rotation) == SCENE_OK);
        }
        CHECK(scene_interpolate(&client.scene, &presentation, 0.37f) == SCENE_OK);
        for (unsigned i = 0; i < MOTION_COUNT; i++) {
            size_t node = node_for(&client, i + 1);
            vec3_t shown;
            CHECK(scene_world_position(&presentation, &shown, node) == SCENE_OK);
            vec3_t error = vec_sub(shown, expected[i].position);
            max_error = fmax(max_error, fmax(fabs(error.x), fmax(fabs(error.y), fabs(error.z))));
            quat_t rotation = presentation.nodes[node].rotation;
            max_angle = fmax(max_angle, rotation_error(rotation, expected[i].rotation));
            if (tick > WARM_UP) {
                CHECK(shown.x > last[i].x);
                float step = vec_length(vec_sub(shown, last[i]));
                double turn = rotation_error(rotation, last_rotation[i]);
                CHECK(turn > 0 && turn < 0.04);
                max_turn = fmax(max_turn, turn);
                minimum = fminf(minimum, step);
                maximum = fmaxf(maximum, step);
            }
            last[i] = shown;
            last_rotation[i] = rotation;
        }
    }
    CHECK(minimum > 0 && maximum < 0.05f);
    CHECK(lossy || (max_error < 0.0051 && max_angle < 0.00007));
    if (!lossy)
        printf("PASS delayed scenes, max per-axis %.7f m, angle %.8f rad\n", max_error, max_angle);
    CHECK(stats.buffer_depth == SNAPSHOT_HISTORY && snapshot_rates(&stats, 5));
    CHECK(stats.sent_per_second > 0 && stats.received_per_second > 0);
    printf("PASS %s seed %u, steps %.6f..%.6f m, max turn %.6f rad, "
           "max axis error %.6f m, %.0f B/s sent, %.0f accepted\n",
           lossy ? "lossy" : "clean", (unsigned)loss_seed, minimum, maximum, max_turn, max_error,
           stats.sent_per_second, stats.received_per_second);
    net_destroy(pair[0]);
    net_destroy(pair[1]);
}
