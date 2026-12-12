/* Fixed examples, numerical properties, malformed inputs and rolling wire budgets. */
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/net.h"
#include "nn3d/packet_codec.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); \
    exit(EXIT_FAILURE); \
} } while (0)

enum {
    BITS_PER_BYTE = 8,
    SAMPLES = 65536,
    TRIALS = 10000,
    VECTOR_CODES = 1 << PACKET_UNIT_VECTOR_BITS,
    MAX_DIRECTION_BYTES = 5,
    MAX_PAIR_BYTES = 9,
    RATE_LIMIT = 7000,
    PACKET_LIMIT = 123,
    PRIORITIES = 8
};
static const double VECTOR_ERROR_RAD = 0.0043;
static const double QUAT_ERROR_RAD = 0.005;
static const uint32_t FNV_OFFSET = UINT32_C(2166136261);
static const uint32_t FNV_PRIME = UINT32_C(16777619);
static const packet_identity_t ID = {.protocol = 0x4d415448, .salt = 73, .version = 1};

/* Produce a reproducible stream of integer samples. */
static uint32_t draw(uint32_t *seed);
/* Map the low bits of one draw to a signed component. */
static float component(uint32_t *seed);
/* Use chord lengths instead of acos near a dot product of one. */
static double direction_error(vec3_t a, vec3_t b);
/* Measure the rotation error after aligning the signs of two unit quaternions. */
static double rotation_error(quat_t a, quat_t b);
/* Check little-endian examples without using a matching decoder as the oracle. */
static void test_wire(void);
/* Decode every possible direction, including all reserved and duplicate encodings. */
static void test_directions(void);
/* Compare measuring, writing and reading at every starting bit offset. */
static void test_round_trip(void);
/* Check arbitrary quaternion bins for valid unit results or transactional rejection. */
static void test_rotation_words(void);
/* Reject one malformed quaternion word without publishing the decoded value. */
static void reject_word(uint32_t word);
/* Reject non-unit inputs, invalid bins, absent buffers and invalid modes. */
static void test_malformed(void);
/* Cut both fields at every bit and byte boundary and check both sides of each buffer. */
static void test_truncation(void);
/* Check exact expiry, stable ties, bit rounding, competing plans and integer extremes. */
static void test_budget_edges(void);
/* Compare to a timestamp list and a separate priority-by-priority scan. */
static void test_ledger(void);
/* Drive the upstream frame serializer and loopback using measured field costs. */
static void test_link(void);

int main(void)
{
    test_wire();
    test_directions();
    test_round_trip();
    test_rotation_words();
    test_malformed();
    test_truncation();
    test_budget_edges();
    test_ledger();
    test_link();
    puts("PASS packet codecs and budgets");
    return EXIT_SUCCESS;
}

static uint32_t draw(uint32_t *seed)
{
    *seed ^= *seed << 13;
    *seed ^= *seed >> 17;
    *seed ^= *seed << 5;
    return *seed;
}

static float component(uint32_t *seed)
{
    return (float)(draw(seed) & UINT16_MAX) - 32767.5f;
}

static double direction_error(vec3_t a, vec3_t b)
{
    return 2 * atan2(vec_length(vec_sub(a, b)), vec_length(vec_add(a, b)));
}

static double rotation_error(quat_t a, quat_t b)
{
    double plus = hypot(vec_length(vec_add(a.imaginary, b.imaginary)), (double)a.w + b.w);
    double minus = hypot(vec_length(vec_sub(a.imaginary, b.imaginary)), (double)a.w - b.w);
    return 4 * atan2(fmin(plus, minus), fmax(plus, minus));
}

static void test_wire(void)
{
    static const struct {
        vec3_t vector;
        uint8_t bytes[3];
    } directions[] = {
        {{0, 0, 1}, {0xff, 0xfd, 0x07}},
        {{0, 0, -1}, {0xfe, 0xfb, 0x0f}},
        {{1, 0, 0}, {0xfe, 0xff, 0x07}},
        {{-1, 0, 0}, {0x00, 0xfc, 0x07}},
        {{0, 1, 0}, {0xff, 0xf9, 0x0f}}
    };
    static const struct {
        quat_t rotation;
        uint8_t bytes[4];
    } rotations[] = {
        {{{0, 0, 0}, 1}, {0xff, 0xf7, 0xdf, 0x7f}},
        {{{0.5f, 0.5f, -0.5f}, 0.5f}, {0xa0, 0x6d, 0x09, 0xda}},
        {{{0.70710678f, 0.70710678f, 0}, 0}, {0xf8, 0xff, 0xdf, 0x7f}},
        {{{0.70710678f, 0, -0.70710678f}, 0}, {0xfc, 0x07, 0xc0, 0x7f}}
    };
    for (size_t i = 0; i < sizeof(directions) / sizeof(directions[0]); i++) {
        uint8_t buf[3] = {0xff, 0xff, 0xff};
        packet_stream_t out = packet_writer(buf, sizeof(buf));
        vec3_t value = directions[i].vector;
        CHECK(packet_unit_vector(&out, &value) && out.position == PACKET_UNIT_VECTOR_BITS);
        CHECK(memcmp(buf, directions[i].bytes, sizeof(buf)) == 0);
        packet_stream_t in = packet_reader(buf, sizeof(buf));
        CHECK(packet_unit_vector(&in, &value) && vec_near(value, directions[i].vector, 0));
    }
    for (size_t i = 0; i < sizeof(rotations) / sizeof(rotations[0]); i++) {
        uint8_t buf[4];
        packet_stream_t out = packet_writer(buf, sizeof(buf));
        quat_t value = rotations[i].rotation;
        CHECK(packet_quaternion(&out, &value) && out.position == PACKET_QUATERNION_BITS);
        CHECK(memcmp(buf, rotations[i].bytes, sizeof(buf)) == 0);
        packet_stream_t in = packet_reader(buf, sizeof(buf));
        CHECK(packet_quaternion(&in, &value));
        CHECK(rotation_error(value, rotations[i].rotation) < QUAT_ERROR_RAD);
    }
}

static void test_directions(void)
{
    unsigned accepted = 0;
    for (uint32_t word = 0; word < VECTOR_CODES; word++) {
        uint8_t buf[] = {(uint8_t)word, (uint8_t)(word >> 8), (uint8_t)(word >> 16)};
        packet_stream_t in = packet_reader(buf, sizeof(buf));
        vec3_t value = {7, 8, 9};
        if (!packet_unit_vector(&in, &value)) {
            CHECK(in.position == 0 && value.x == 7 && value.y == 8 && value.z == 9);
            continue;
        }
        accepted++;
        CHECK(fabsf(vec_dot(value, value) - 1) < 0.000001f);
        uint8_t copy[3];
        packet_stream_t out = packet_writer(copy, sizeof(copy));
        CHECK(packet_unit_vector(&out, &value) && memcmp(buf, copy, sizeof(buf)) == 0);
    }
    /* 1023 usable codes per axis. Remove two folded edges and count the corner once. */
    CHECK(accepted == 1023 * 1023 - 4 * 511 + 1);
    printf("PASS all %u direction words, %u canonical\n", (unsigned)VECTOR_CODES, accepted);
}

static void test_round_trip(void)
{
    uint32_t seed = 0x71a07;
    uint32_t digest = FNV_OFFSET;
    double vector_max = 0, rotation_max = 0;
    for (unsigned i = 0; i < SAMPLES; i++) {
        /* Use the same double precision fixture on native and web builds. */
        double x = component(&seed);
        double y = component(&seed);
        double z = component(&seed);
        double w = component(&seed);
        double length = sqrt(x * x + y * y + z * z);
        double norm4 = sqrt(x * x + y * y + z * z + w * w);
        vec3_t v = {(float)(x / length), (float)(y / length), (float)(z / length)};
        quat_t q = {{(float)(x / norm4), (float)(y / norm4), (float)(z / norm4)},
                    (float)(w / norm4)};
        unsigned prefix = i % BITS_PER_BYTE, suffix = (i / BITS_PER_BYTE) % BITS_PER_BYTE;
        uint32_t first = (1u << prefix) - 1;
        uint32_t final = (1u << suffix) - 1;
        uint8_t buf[MAX_PAIR_BYTES + 1];
        memset(buf, 0xad, sizeof(buf));
        packet_stream_t measure = packet_measure();
        packet_stream_t out = packet_writer(buf, MAX_PAIR_BYTES);
        for (unsigned pass = 0; pass < 2; pass++) {
            packet_stream_t *s = pass == 0 ? &measure : &out;
            CHECK(packet_bits(s, &first, prefix));
            CHECK(packet_unit_vector(s, &v) && packet_quaternion(s, &q));
            CHECK(packet_bits(s, &final, suffix));
        }
        CHECK(out.position == measure.position);
        CHECK(out.position == prefix + PACKET_UNIT_VECTOR_BITS + PACKET_QUATERNION_BITS + suffix);
        size_t bytes = (out.position + 7) / 8;
        CHECK(buf[bytes] == 0xad);
        for (size_t j = 0; j < bytes; j++)
            digest = (digest ^ buf[j]) * FNV_PRIME;
        packet_stream_t in = packet_reader(buf, bytes);
        uint32_t marker;
        vec3_t decoded;
        quat_t rotation;
        CHECK(packet_bits(&in, &marker, prefix) && marker == first);
        CHECK(packet_unit_vector(&in, &decoded) && packet_quaternion(&in, &rotation));
        CHECK(packet_bits(&in, &marker, suffix) && marker == final && in.position == out.position);
        float norm = vec_dot(rotation.imaginary, rotation.imaginary) + rotation.w * rotation.w;
        CHECK(fabsf(norm - 1) < 0.000001f);
        double dv = direction_error(v, decoded);
        double dq = rotation_error(q, rotation);
        CHECK(dv < VECTOR_ERROR_RAD && dq < QUAT_ERROR_RAD);
        vector_max = fmax(vector_max, dv);
        rotation_max = fmax(rotation_max, dq);
        /* Both representatives of a rotation must transmit the exact same bits. */
        quat_t opposite = {vec_scale(q.imaginary, -1), -q.w};
        uint8_t other[MAX_PAIR_BYTES];
        packet_stream_t check = packet_writer(other, bytes);
        CHECK(packet_bits(&check, &first, prefix) && packet_unit_vector(&check, &v));
        CHECK(packet_quaternion(&check, &opposite) && packet_bits(&check, &final, suffix));
        CHECK(memcmp(buf, other, bytes) == 0);
    }
    printf("PASS %u pairs, maximum direction %.8f rad, rotation %.8f rad\n",
           (unsigned)SAMPLES, vector_max, rotation_max);
    printf("Paired wire bytes FNV-1a %08x\n", (unsigned)digest);
}

static void test_rotation_words(void)
{
    uint32_t seed = 0xe530a;
    unsigned accepted = 0;
    for (unsigned i = 0; i < SAMPLES; i++) {
        uint32_t word = draw(&seed);
        uint8_t buf[4];
        packet_stream_t out = packet_writer(buf, sizeof(buf));
        CHECK(packet_bits(&out, &word, PACKET_QUATERNION_BITS));
        packet_stream_t in = packet_reader(buf, sizeof(buf));
        quat_t q = {{1, 2, 3}, 4};
        if (!packet_quaternion(&in, &q)) {
            CHECK(in.position == 0 && q.w == 4);
            CHECK(q.imaginary.x == 1 && q.imaginary.y == 2 && q.imaginary.z == 3);
            continue;
        }
        accepted++;
        CHECK(in.position == PACKET_QUATERNION_BITS);
        float norm = vec_dot(q.imaginary, q.imaginary) + q.w * q.w;
        CHECK(fabsf(norm - 1) < 0.000001f);
        out = packet_writer(buf, sizeof(buf));
        CHECK(packet_quaternion(&out, &q));
        in = packet_reader(buf, sizeof(buf));
        quat_t decoded;
        CHECK(packet_quaternion(&in, &decoded) && rotation_error(q, decoded) < QUAT_ERROR_RAD);
    }
    CHECK(accepted > 0 && accepted < SAMPLES);
    printf("PASS %u arbitrary rotation words, %u accepted\n", (unsigned)SAMPLES, accepted);
}

static void reject_word(uint32_t word)
{
    uint8_t buf[4];
    packet_stream_t out = packet_writer(buf, sizeof(buf));
    CHECK(packet_bits(&out, &word, 32));
    packet_stream_t in = packet_reader(buf, sizeof(buf));
    quat_t value = {{7, 8, 9}, 10};
    CHECK(!packet_quaternion(&in, &value) && in.position == 0);
    CHECK(value.imaginary.x == 7 && value.imaginary.y == 8 && value.imaginary.z == 9);
    CHECK(value.w == 10);
}

static void test_malformed(void)
{
    /* All three retained components are too large to be the three smallest, even though
     * their squared lengths sum to less than one. Also check invalid bins independently. */
    reject_word(3u | (911u << 2) | (911u << 12) | (911u << 22));
    reject_word(0);
    for (unsigned shift = 2; shift < 32; shift += 10)
        reject_word(UINT32_C(0x7fdff7ff) | (1023u << shift));
    float invalid[] = {0, 0.5f, 2, FLT_MAX, NAN, INFINITY, -INFINITY};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        vec3_t v = {0, invalid[i], 0};
        quat_t q = {.w = invalid[i]};
        packet_stream_t measure = packet_measure();
        CHECK(!packet_unit_vector(&measure, &v) && !packet_quaternion(&measure, &q));
        CHECK(measure.position == 0);
        uint8_t data[4] = {1, 2, 3, 4};
        packet_stream_t writer = packet_writer(data, sizeof(data));
        CHECK(!packet_unit_vector(&writer, &v) && !packet_quaternion(&writer, &q));
        CHECK(writer.position == 0 && memcmp(data, "\1\2\3\4", 4) == 0);
    }
    packet_stream_t bad = packet_reader(NULL, 4);
    quat_t q = quat_identity();
    vec3_t v = vec_up();
    CHECK(!packet_unit_vector(&bad, &v) && !packet_quaternion(&bad, &q));
    bad = packet_writer(NULL, 4);
    CHECK(!packet_unit_vector(&bad, &v) && !packet_quaternion(&bad, &q));
    bad = packet_measure();
    bad.position = SIZE_MAX - 1;
    CHECK(!packet_unit_vector(&bad, &v) && !packet_quaternion(&bad, &q));
    bad = (packet_stream_t){.mode = (packet_mode_t)99, .limit = 32};
    CHECK(!packet_unit_vector(&bad, &v) && !packet_quaternion(&bad, &q));
    CHECK(!packet_unit_vector(NULL, &v) && !packet_quaternion(NULL, &q));
    CHECK(!packet_unit_vector(&bad, NULL) && !packet_quaternion(&bad, NULL));
}

static void test_truncation(void)
{
    for (unsigned prefix = 0; prefix < BITS_PER_BYTE; prefix++) {
        for (unsigned which = 0; which < 2; which++) {
            unsigned width = which ? PACKET_QUATERNION_BITS : PACKET_UNIT_VECTOR_BITS;
            uint8_t full[MAX_DIRECTION_BYTES] = {0};
            uint32_t marker = (1u << prefix) - 1;
            vec3_t v = vec_up();
            quat_t q = quat_identity();
            packet_stream_t out = packet_writer(full, sizeof(full));
            CHECK(packet_bits(&out, &marker, prefix));
            CHECK(which ? packet_quaternion(&out, &q) : packet_unit_vector(&out, &v));
            for (unsigned cut = 0; cut < width; cut++) {
                unsigned limit = prefix + cut;
                size_t bytes = (limit + 7) / 8;
                /* Keep the truncated input against the array boundary under ASan. */
                uint8_t bounded[MAX_DIRECTION_BYTES];
                uint8_t *start = bounded + sizeof(bounded) - bytes;
                if (bytes)
                    memcpy(start, full, bytes);
                packet_stream_t in = packet_reader(start, bytes);
                in.limit = limit;
                in.position = prefix;
                quat_t a = {{1, 2, 3}, 4};
                vec3_t b = {5, 6, 7};
                CHECK(!(which ? packet_quaternion(&in, &a) : packet_unit_vector(&in, &b)));
                CHECK(in.position == prefix && a.w == 4 && b.y == 6);
                uint8_t copy[MAX_DIRECTION_BYTES];
                memcpy(copy, full, sizeof(full));
                copy[limit / 8] ^= 0xff;
                uint8_t original[MAX_DIRECTION_BYTES];
                memcpy(original, copy, sizeof(copy));
                packet_stream_t short_write = packet_writer(copy, sizeof(copy));
                short_write.limit = limit;
                short_write.position = prefix;
                CHECK(!(which ? packet_quaternion(&short_write, &q) :
                                packet_unit_vector(&short_write, &v)));
                CHECK(short_write.position == prefix && memcmp(original, copy, sizeof(copy)) == 0);
            }
        }
    }
    puts("PASS 416 bit truncations on read and write");
}

static void test_budget_edges(void)
{
    packet_budget_t budget = {0};
    packet_plan_t plan = {.bits = 9};
    CHECK(packet_budget_init(&budget, 0, 1) == PACKET_INVALID);
    CHECK(packet_budget_init(&budget, 1, 0) == PACKET_INVALID);
    CHECK(packet_budget_charge(&budget, 0, 1) == PACKET_INVALID);
    CHECK(packet_budget_init(&budget, 10, 15) == PACKET_OK);
    packet_cost_t costs[] = {{48, 3}, {24, 4}, {SIZE_MAX, 5}, {32, 3}, {17, 1}};
    /* 56 bits left after fixed data. Take 24 then skip 48 and take 32. */
    CHECK(packet_budget_plan(&budget, 999, 24, costs, 5, &plan) == PACKET_OK);
    CHECK(plan.selected == 10 && plan.bits == 80 && plan.bytes == 10);
    CHECK(packet_budget_charge(&budget, 999, plan.bytes) == PACKET_OK);
    CHECK(packet_budget_charge(&budget, 999, plan.bytes) == PACKET_FULL);
    CHECK(packet_budget_plan(&budget, 1000, 24, costs, 5, &plan) == PACKET_FULL);
    CHECK(plan.selected == 10 && plan.bytes == 10);
    CHECK(packet_budget_charge(&budget, 1000, 5) == PACKET_OK);
    CHECK(packet_budget_charge(&budget, 1998, 1) == PACKET_FULL);
    CHECK(packet_budget_charge(&budget, 1999, 10) == PACKET_OK);
    CHECK(packet_budget_charge(&budget, 2000, 5) == PACKET_OK);
    CHECK(packet_budget_charge(&budget, 1999, 1) == PACKET_INVALID);
    CHECK(packet_budget_charge(&budget, 2000, 0) == PACKET_INVALID);
    CHECK(packet_budget_charge(&budget, 4000, 11) == PACKET_FULL);
    CHECK(packet_budget_charge(&budget, 2000, 1) == PACKET_FULL);
    CHECK(packet_budget_plan(&budget, 3000, 0, NULL, 0, &plan) == PACKET_INVALID);
    CHECK(packet_budget_plan(&budget, 3000, 17, NULL, 0, &plan) == PACKET_OK && plan.bytes == 3);
    CHECK(packet_budget_plan(&budget, 3000, 1, NULL, 1, &plan) == PACKET_INVALID);
    CHECK(packet_budget_plan(&budget, 3000, 1, costs, 65, &plan) == PACKET_INVALID);
    costs[0].bits = 0;
    CHECK(packet_budget_plan(&budget, 3000, 1, costs, 1, &plan) == PACKET_INVALID);
    packet_cost_t tiny[PACKET_BUDGET_ITEMS];
    for (unsigned i = 0; i < PACKET_BUDGET_ITEMS; i++)
        tiny[i] = (packet_cost_t){1, 1};
    CHECK(packet_budget_plan(&budget, 3000, 16, tiny, 64, &plan) == PACKET_OK);
    CHECK(plan.selected == UINT64_MAX && plan.bytes == 10);
    CHECK(packet_budget_plan(&budget, 3000, 79, tiny, 64, &plan) == PACKET_OK);
    CHECK(plan.selected == 1 && plan.bytes == 10);
    CHECK(packet_budget_init(&budget, UINT32_MAX, UINT32_MAX) == PACKET_OK);
    CHECK(packet_budget_charge(&budget, UINT64_MAX - 1000, UINT32_MAX) == PACKET_OK);
    CHECK(packet_budget_charge(&budget, UINT64_MAX - 1, 1) == PACKET_FULL);
    CHECK(packet_budget_charge(&budget, UINT64_MAX, UINT32_MAX) == PACKET_OK);
    CHECK(packet_budget_charge(&budget, UINT64_MAX, 1) == PACKET_FULL);
}

static void test_ledger(void)
{
    static uint64_t timestamps[TRIALS];
    static size_t sizes[TRIALS];
    uint32_t seed = 4231;
    uint64_t now = UINT32_MAX - 1000;
    packet_budget_t budget;
    CHECK(packet_budget_init(&budget, PACKET_LIMIT, RATE_LIMIT) == PACKET_OK);
    unsigned accepted = 0;
    for (size_t trial = 0; trial < TRIALS; trial++) {
        now += draw(&seed) % 5;
        size_t used = 0;
        for (size_t j = trial; j && now - timestamps[j - 1] < 1000; j--)
            used += sizes[j - 1];
        CHECK(used <= RATE_LIMIT);
        size_t available = RATE_LIMIT - used;
        if (available > PACKET_LIMIT)
            available = PACKET_LIMIT;
        packet_cost_t items[PACKET_BUDGET_ITEMS];
        for (size_t i = 0; i < PACKET_BUDGET_ITEMS; i++) {
            items[i].bits = 1 + draw(&seed) % 250;
            items[i].priority = (uint8_t)(draw(&seed) % PRIORITIES);
        }
        size_t fixed = draw(&seed) % 100;
        size_t bits = fixed;
        uint64_t mask = 0;
        for (unsigned p = PRIORITIES; p > 0; p--) {
            for (size_t i = 0; i < PACKET_BUDGET_ITEMS; i++) {
                if (items[i].priority == p - 1 && bits + items[i].bits <= available * 8) {
                    mask |= UINT64_C(1) << i;
                    bits += items[i].bits;
                }
            }
        }
        packet_plan_t plan;
        packet_status_t status = packet_budget_plan(&budget, now, fixed, items,
                                                     PACKET_BUDGET_ITEMS, &plan);
        CHECK(status == (mask ? PACKET_OK : PACKET_FULL));
        if (mask)
            CHECK(plan.selected == mask && plan.bits == bits && plan.bytes == (bits + 7) / 8);
        size_t request = 1 + draw(&seed) % 160;
        packet_status_t charged = packet_budget_charge(&budget, now, request);
        CHECK(charged == (request <= available ? PACKET_OK : PACKET_FULL));
        timestamps[trial] = now;
        if (charged == PACKET_OK) {
            sizes[trial] = request;
            accepted++;
        }
    }
    CHECK(accepted > 0 && accepted < TRIALS);
    printf("PASS %u plans and charges against independent ledger, %u sent\n",
           (unsigned)TRIALS, accepted);
}

static void test_link(void)
{
    net_loop_config_t cfg = {.seed = 71};
    net_t *pair[2];
    net_event_t sender, event;
    CHECK(net_loop_create(pair, &cfg) == NET_OK);
    CHECK(net_poll(pair[0], &sender) == NET_OK && sender.kind == NET_CONNECTED);
    CHECK(net_poll(pair[1], &event) == NET_OK && event.kind == NET_CONNECTED);
    packet_budget_t budget;
    CHECK(packet_budget_init(&budget, 28, 54) == PACKET_OK);
    vec3_t vector = vec_up();
    quat_t rotation = quat_identity();
    packet_stream_t direction = packet_measure(), orientation = packet_measure();
    CHECK(packet_unit_vector(&direction, &vector) && packet_quaternion(&orientation, &rotation));
    packet_cost_t items[] = {{direction.position, 1}, {orientation.position, 2}};
    const size_t fixed = PACKET_HEADER_BYTES * BITS_PER_BYTE + 2;
    packet_plan_t plan;
    for (uint16_t sequence = 0; sequence < 2; sequence++) {
        CHECK(packet_budget_plan(&budget, 0, fixed, items, 2, &plan) == PACKET_OK);
        CHECK(plan.selected == (sequence == 0 ? 3u : 2u));
        packet_message_t msg = {.sequence = sequence};
        packet_stream_t payload = packet_writer(msg.data, sizeof(msg.data));
        uint32_t mask = (uint32_t)plan.selected;
        CHECK(packet_bits(&payload, &mask, 2));
        if (mask & 1u)
            CHECK(packet_unit_vector(&payload, &vector));
        CHECK(packet_quaternion(&payload, &rotation));
        msg.size = (uint16_t)((payload.position + 7) / 8);
        uint8_t wire[PACKET_BYTES];
        packet_stream_t out = packet_writer(wire, sizeof(wire));
        packet_ack_t ack = {0};
        CHECK(packet_frame(&out, ID, &msg, &ack) && out.position == plan.bytes * 8);
        CHECK(packet_budget_charge(&budget, 0, plan.bytes) == PACKET_OK);
        CHECK(net_send(pair[0], sender.peer, wire, plan.bytes) == NET_OK);
        CHECK(net_poll(pair[1], &event) == NET_OK && event.kind == NET_DATAGRAM);
        CHECK(event.size == (sequence == 0 ? 28u : 26u));
        packet_stream_t in = packet_reader(event.bytes, event.size);
        packet_message_t received;
        CHECK(packet_frame(&in, ID, &received, &ack) && received.sequence == sequence);
        packet_stream_t data = packet_reader(received.data, received.size);
        uint32_t fields = 0;
        CHECK(packet_bits(&data, &fields, 2) && fields == mask);
        vec3_t decoded;
        if (fields & 1u)
            CHECK(packet_unit_vector(&data, &decoded) && vec_near(vector, decoded, 0));
        quat_t q;
        CHECK(packet_quaternion(&data, &q) && rotation_error(q, rotation) < QUAT_ERROR_RAD);
        CHECK(data.position == payload.position);
    }
    CHECK(packet_budget_plan(&budget, 999, fixed, items, 2, &plan) == PACKET_FULL);
    CHECK(packet_budget_plan(&budget, 1000, fixed, items, 2, &plan) == PACKET_OK);
    net_destroy(pair[0]);
    net_destroy(pair[1]);
    puts("PASS loopback, 28 + 26 bytes, exact 54-byte rolling limit");
}
