#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/packet.h"
#include "nn3d/net.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); \
    exit(EXIT_FAILURE); \
} } while (0)

static const packet_identity_t ID = {.protocol = 0x12345678, .salt = 0x76543210, .version = 7};

/* Check the serial number half-range, wrap and exact bitmap boundaries. */
static void test_history(void);
/* Compare mature ack decisions against a separate loss schedule across wraps. */
static void test_loss(void);
/* Check scalar codecs at non-byte offsets and several invalid encodings. */
static void test_codec(void);
/* Check fixed wire bytes and output boundaries against an independent example. */
static void test_wire(void);
/* Check every frame size, wrong identity and every byte truncation. */
static void test_frames(void);
/* Lose the first message and a reply, holding the ordered window full over a wrap. */
static void test_window(void);
/* One packet fits each retry interval. Let replies lag a full window across wrap. */
static void test_paced(void);
/* Send one data message or ack-only reply through the unmodified engine simulator. */
static void send_frame(net_t *net, net_peer_t peer, packet_message_t message, packet_ack_t ack);
/* Exercise both directions with either a full drain or one send per retry interval. */
static void test_loop(uint32_t loss, bool disorder, bool paced);

int main(void)
{
    test_history();
    test_loss();
    test_codec();
    test_wire();
    test_frames();
    test_window();
    test_paced();
    puts("PASS packet codec, truncation, sequence wrap, duplicate and retry checks");
    test_loop(0, false, false);
    test_loop(0, false, true);
    for (uint32_t loss = 0; loss <= 5000; loss += 500) {
        test_loop(loss, true, false);
        test_loop(loss, true, true);
    }
    puts("PASS upstream loopback");
    return EXIT_SUCCESS;
}

static void test_history(void)
{
    packet_ack_t ack = {0};
    CHECK(!packet_acked(&ack, 0));
    for (uint32_t i = 0; i <= UINT16_MAX; i++) {
        uint16_t seq = (uint16_t)i;
        CHECK(packet_newer((uint16_t)(seq + 1), seq));
        CHECK(!packet_newer(seq, (uint16_t)(seq + 1)));
        CHECK(!packet_newer(seq, (uint16_t)(seq + 32768)));
    }
    CHECK(packet_record(&ack, 65534));
    CHECK(packet_record(&ack, 1) && ack.bits == 4);
    CHECK(packet_record(&ack, 65535) && ack.bits == 6);
    CHECK(packet_record(&ack, 0) && ack.bits == 7 && ack.latest == 1);
    CHECK(!packet_record(&ack, 0) && !packet_record(&ack, 1));
    CHECK(packet_record(&ack, 33) && ack.bits == UINT32_C(0x80000000));
    CHECK(packet_acked(&ack, 1) && !packet_acked(&ack, 0));
    CHECK(!packet_record(&ack, 0));
    CHECK(packet_record(&ack, 66) && ack.bits == 0);
    CHECK(!packet_record(&ack, 32834) && ack.latest == 66);
}

static void test_loss(void)
{
    enum { START = 65530, COUNT = 150000, PERIOD = 5, DELAY = 4, JUMP = 500 };
    packet_loss_t loss = {.first = START};
    packet_ack_t ack = {0};
    CHECK(!packet_loss_update(&loss, &ack, START));
    CHECK(packet_loss_fraction(&loss) == 0);
    for (unsigned i = 0; i < COUNT; i++) {
        uint16_t seq = (uint16_t)(START + i);
        uint16_t next = (uint16_t)(seq + 1);
        if (i % PERIOD == 0)
            continue;
        /* Delay one receipt, then merge an older report with that bit set. */
        if (i % PERIOD != 1) {
            CHECK(packet_record(&ack, seq));
            CHECK(packet_loss_update(&loss, &ack, next));
        }
        if (i % PERIOD == DELAY) {
            packet_ack_t late = {.valid = true, .latest = (uint16_t)(seq - DELAY + 1)};
            CHECK(packet_loss_update(&loss, &late, next));
        }
        if (ack.valid)
            CHECK(packet_loss_update(&loss, &ack, next));
    }
    CHECK(loss.evaluated == COUNT - PACKET_ACK_BITS - 1);
    CHECK(loss.missed == (loss.evaluated + PERIOD - 1) / PERIOD);
    CHECK(fabs(packet_loss_fraction(&loss) - 0.2) < 0.00001);
    uint16_t next = (uint16_t)((START + COUNT) & UINT16_MAX);
    packet_ack_t future = {.valid = true, .latest = next};
    CHECK(!packet_loss_update(&loss, &future, next));
    future.latest = (uint16_t)(loss.first - 1);
    CHECK(!packet_loss_update(&loss, &future, next));
    printf("PASS ack loss %llu/%llu, fraction %.6f\n",
           (unsigned long long)loss.missed, (unsigned long long)loss.evaluated,
           packet_loss_fraction(&loss));

    loss = (packet_loss_t){0};
    ack = (packet_ack_t){.valid = true, .latest = JUMP, .bits = UINT32_MAX};
    CHECK(packet_loss_update(&loss, &ack, JUMP + 1));
    CHECK(loss.evaluated == JUMP - PACKET_ACK_BITS && loss.missed == loss.evaluated);
    ack.latest = JUMP + PACKET_ACK_BITS + 1;
    CHECK(packet_loss_update(&loss, &ack, (uint16_t)(ack.latest + 1)));
    CHECK(loss.evaluated == JUMP + 1 && loss.missed == JUMP - PACKET_ACK_BITS);
}

static void test_codec(void)
{
    uint32_t seed = 1;
    for (unsigned n = 0; n < 10000; n++) {
        seed = seed * UINT32_C(1664525) + UINT32_C(1013904223);
        uint32_t number = n == 0 ? UINT32_MAX : seed;
        uint32_t small = n % 13 + 4;
        unsigned width = n % 33;
        uint32_t bits = width == 32 ? seed : seed & ((UINT32_C(1) << width) - 1);
        float input = (float)(n % 201) - 100;
        uint8_t buf[16] = {0};
        packet_stream_t size = packet_measure(), out = packet_writer(buf, sizeof(buf));
        for (unsigned i = 0; i < 2; i++) {
            packet_stream_t *s = i ? &out : &size;
            CHECK(packet_bits(s, &bits, width));
            CHECK(packet_range(s, &small, 4, 16));
            CHECK(packet_varuint(s, &number));
            CHECK(packet_quantize(s, &input, -100, 100, 12));
        }
        CHECK(size.position == out.position);
        packet_stream_t in = packet_reader(buf, (out.position + 7) / 8);
        uint32_t got;
        float value;
        CHECK(packet_bits(&in, &got, width) && got == bits);
        CHECK(packet_range(&in, &got, 4, 16) && got == small);
        CHECK(packet_varuint(&in, &got) && got == number);
        CHECK(packet_quantize(&in, &value, -100, 100, 12) && fabsf(value - input) <= 0.025f);
        CHECK(in.position == size.position);
    }
    uint8_t invalid[] = {255, 255, 255, 255, 16, 128, 0};
    packet_stream_t in = packet_reader(invalid, 5);
    uint32_t got = 99;
    CHECK(!packet_varuint(&in, &got) && got == 99);
    in = packet_reader(invalid + 5, 2);
    CHECK(!packet_varuint(&in, &got));
    in = packet_reader(invalid, 1);
    CHECK(!packet_range(&in, &got, 1, 3));
    CHECK(!packet_bits(&in, &got, 7) && !packet_bits(&in, &got, 33));
    in = packet_measure();
    float bad = NAN;
    CHECK(!packet_quantize(&in, &bad, -1, 1, 16));
}

static void test_wire(void)
{
    /* A bare little-endian header, followed by two binary bytes. */
    const uint8_t expected[] = {
        0x78, 0x56, 0x34, 0x12, 7, 0, 0x10, 0x32, 0x54, 0x76, 0xfe, 0xff,
        1, 1, 0, 4, 0, 0, 0x80, 2, 0, 0, 0xff
    };
    packet_message_t message = {.sequence = 65534, .size = 2, .data = {0, 255}};
    packet_ack_t ack = {.valid = true, .latest = 1, .bits = UINT32_C(0x80000004)};
    uint8_t wire[sizeof(expected) + 1];
    for (size_t size = 0; size <= sizeof(expected); size++) {
        memset(wire, 0x5a, sizeof(wire));
        packet_stream_t s = packet_writer(wire, size);
        CHECK(packet_frame(&s, ID, &message, &ack) == (size == sizeof(expected)));
        CHECK(wire[size] == 0x5a);
    }
    CHECK(!memcmp(wire, expected, sizeof(expected)));
    packet_stream_t in = packet_reader(expected, sizeof(expected));
    packet_message_t decoded = {0};
    packet_ack_t history = {0};
    CHECK(packet_frame(&in, ID, &decoded, &history));
    CHECK(decoded.sequence == message.sequence && decoded.size == message.size);
    CHECK(history.valid && history.latest == ack.latest && history.bits == ack.bits);
    CHECK(!memcmp(decoded.data, message.data, message.size));

    /* Three low bits, a full 32-bit field crossing four byte boundaries, then one bit. */
    const uint8_t packed[] = {0x7d, 0x6f, 0x5e, 0x4d, 0x0c};
    uint32_t a = 5, b = UINT32_C(0x89abcdef), c = 1;
    packet_stream_t writer = packet_writer(wire, sizeof(packed));
    CHECK(packet_bits(&writer, &a, 3) && packet_bits(&writer, &b, 32));
    CHECK(packet_bits(&writer, &c, 1) && !memcmp(wire, packed, sizeof(packed)));
    CHECK(!packet_bits(&writer, &b, 5) && writer.position == 36);
    in = packet_reader(packed, sizeof(packed));
    uint32_t got = 0;
    CHECK(packet_bits(&in, &got, 3) && got == a);
    CHECK(packet_bits(&in, &got, 32) && got == b);
    CHECK(packet_bits(&in, &got, 1) && got == c);
    CHECK(!packet_bits(&in, &got, 5) && got == c && in.position == 36);
}

static void test_frames(void)
{
    uint8_t buf[PACKET_BYTES + 1];
    packet_ack_t sent = {true, 65535, UINT32_MAX};
    packet_message_t msg = {.sequence = 31};
    for (uint16_t i = 0; i < PACKET_PAYLOAD; i++)
        msg.data[i] = (uint8_t)i;
    for (msg.size = 0; msg.size <= PACKET_PAYLOAD; msg.size++) {
        packet_stream_t m = packet_measure(), w = packet_writer(buf, PACKET_BYTES);
        CHECK(packet_frame(&m, ID, &msg, &sent) && packet_frame(&w, ID, &msg, &sent));
        size_t bytes = PACKET_HEADER_BYTES + (size_t)msg.size;
        CHECK(m.position == w.position && w.position == bytes * 8);
        CHECK(buf[0] == 0x78 && buf[1] == 0x56 && buf[2] == 0x34 && buf[3] == 0x12);
        packet_message_t copy = {.sequence = 123};
        packet_ack_t ack = {0};
        for (size_t n = 0; n < bytes; n++) {
            packet_stream_t short_read = packet_reader(buf, n);
            CHECK(!packet_frame(&short_read, ID, &copy, &ack));
            CHECK(!ack.valid && copy.sequence == 123);
        }
        packet_stream_t r = packet_reader(buf, bytes + 1);
        CHECK(!packet_frame(&r, ID, &copy, &ack));
        r = packet_reader(buf, bytes);
        CHECK(packet_frame(&r, ID, &copy, &ack));
        CHECK(ack.valid && ack.latest == sent.latest && ack.bits == sent.bits);
        CHECK(copy.size == msg.size && copy.sequence == msg.sequence);
        CHECK(memcmp(copy.data, msg.data, msg.size) == 0);
    }
    const size_t offsets[] = {0, 4, 6, 12, 20};
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
        buf[offsets[i]] ^= 2;
        packet_stream_t r = packet_reader(buf, PACKET_BYTES);
        CHECK(!packet_frame(&r, ID, &msg, &sent));
        buf[offsets[i]] ^= 2;
    }
}

static void test_window(void)
{
    static packet_tx_t tx = {.first = 65535, .next = 65535};
    static packet_rx_t rx = {.next = 65535};
    packet_message_t msg;
    uint8_t data = 0;
    CHECK(packet_enqueue(&tx, &data, 0) == PACKET_INVALID);
    CHECK(packet_enqueue(&tx, &data, PACKET_PAYLOAD + 1) == PACKET_INVALID);
    for (data = 0; data < PACKET_WINDOW; data++)
        CHECK(packet_enqueue(&tx, &data, 1) == PACKET_OK);
    CHECK(packet_enqueue(&tx, &data, 1) == PACKET_FULL);
    CHECK(packet_due(&tx, 0, 50, &msg) && msg.sequence == 65535);
    packet_ack_t future = {.valid = true, .latest = 0, .bits = 1};
    CHECK(packet_confirm(&tx, &future, 5) == 0);
    while (packet_due(&tx, 0, 50, &msg))
        CHECK(packet_accept(&rx, &msg) && !packet_accept(&rx, &msg));
    CHECK(!packet_pop(&rx, &msg));
    CHECK(packet_confirm(&tx, &rx.ack, 20) == PACKET_WINDOW - 1);
    CHECK(tx.has_rtt && tx.rtt_ms == 20 && tx.retry_fraction == 0);
    CHECK(packet_enqueue(&tx, &data, 1) == PACKET_FULL);
    CHECK(!packet_due(&tx, 49, 50, &msg));
    CHECK(packet_due(&tx, 50, 50, &msg) && packet_accept(&rx, &msg));
    for (data = 0; data < PACKET_WINDOW; data++)
        CHECK(packet_pop(&rx, &msg) && msg.data[0] == data);
    CHECK(packet_due(&tx, 100, 50, &msg) && !packet_accept(&rx, &msg));
    CHECK(!packet_pop(&rx, &msg));
    CHECK(packet_confirm(&tx, &rx.ack, 120) == 1 && tx.first == tx.next);
    CHECK(packet_confirm(&tx, &rx.ack, 121) == 0 && tx.retry_fraction > 0);
}

static void test_paced(void)
{
    enum { RETRY_MS = 10, START = UINT16_MAX - PACKET_WINDOW / 2 };
    static packet_tx_t tx = {.first = START, .next = START};
    static packet_rx_t rx = {.next = START};
    packet_message_t msg;
    uint64_t now = 0;
    for (uint8_t i = 0; i < PACKET_WINDOW; i++)
        CHECK(packet_enqueue(&tx, &i, 1) == PACKET_OK);
    for (uint8_t i = 0; i < PACKET_WINDOW; i++, now += RETRY_MS) {
        CHECK(packet_due(&tx, now, RETRY_MS, &msg));
        CHECK(msg.sequence == (uint16_t)(START + i) && msg.data[0] == i);
        if (i != 1)
            CHECK(packet_accept(&rx, &msg));
    }

    /* The first ack retires a prefix and leaves one hole. Its retry unblocks delivery. */
    CHECK(packet_confirm(&tx, &rx.ack, now) == PACKET_WINDOW - 1);
    uint8_t more = PACKET_WINDOW;
    CHECK(packet_enqueue(&tx, &more, 1) == PACKET_OK);
    CHECK(packet_due(&tx, now, RETRY_MS, &msg) && msg.sequence == START + 1);
    CHECK(packet_accept(&rx, &msg));
    for (uint8_t i = 0; i < PACKET_WINDOW; i++)
        CHECK(packet_pop(&rx, &msg) && msg.data[0] == i);
    CHECK(packet_due(&tx, now, RETRY_MS, &msg) && msg.data[0] == more);
    CHECK(packet_accept(&rx, &msg) && packet_pop(&rx, &msg));
    CHECK(!packet_due(&tx, now, RETRY_MS, &msg));
    CHECK(packet_confirm(&tx, &rx.ack, now) == 2 && tx.first == tx.next);

    /* With room left in the batch, a selective ack prioritizes an earlier gap. */
    enum { BURST = 3 };
    for (uint8_t i = 0; i < BURST; i++)
        CHECK(packet_enqueue(&tx, &i, 1) == PACKET_OK);
    CHECK(packet_due(&tx, now, RETRY_MS, &msg) && msg.data[0] == 0);
    CHECK(packet_due(&tx, now, RETRY_MS, &msg) && packet_accept(&rx, &msg));
    now += RETRY_MS;
    CHECK(packet_confirm(&tx, &rx.ack, now) == 1);
    CHECK(packet_due(&tx, now, RETRY_MS, &msg) && msg.data[0] == 0);
    CHECK(packet_accept(&rx, &msg));
    CHECK(packet_due(&tx, now, RETRY_MS, &msg) && packet_accept(&rx, &msg));
    for (uint8_t i = 0; i < BURST; i++)
        CHECK(packet_pop(&rx, &msg) && msg.data[0] == i);
    CHECK(packet_confirm(&tx, &rx.ack, now) == BURST - 1 && tx.first == tx.next);
}

static void send_frame(net_t *net, net_peer_t peer, packet_message_t message, packet_ack_t ack)
{
    uint8_t data[PACKET_BYTES];
    packet_stream_t s = packet_writer(data, sizeof(data));
    CHECK(packet_frame(&s, ID, &message, &ack));
    net_status_t status = net_send(net, peer, data, s.position / 8);
    CHECK(status == NET_OK || status == NET_DROPPED);
}

static void test_loop(uint32_t loss, bool disorder, bool paced)
{
    enum { RETRY_MS = 40, STEP_MS = 1 };
    net_loop_config_t cfg = {.seed = 145, .loss = loss, .delay_ms = 5};
    if (disorder) {
        cfg.duplicate = 2500;
        cfg.reorder = 4000;
        cfg.reorder_ms = 9;
        cfg.jitter_ms = 3;
    }
    net_t *pair[2];
    net_event_t send, receive, event;
    CHECK(net_loop_create(pair, &cfg) == NET_OK);
    CHECK(net_poll(pair[0], &send) == NET_OK && send.kind == NET_CONNECTED);
    CHECK(net_poll(pair[1], &receive) == NET_OK && receive.kind == NET_CONNECTED);
    static packet_tx_t tx;
    static packet_rx_t rx;
    memset(&tx, 0, sizeof(tx));
    memset(&rx, 0, sizeof(rx));
    tx.first = tx.next = rx.next = 65436;
    packet_ack_t latest = {0};
    unsigned queued = 0, delivered = 0, unreliable = 0, attempts = 0;
    uint16_t previous = 0;
    uint32_t now = 0;
    for (; now < 60000 && (queued < 500 || tx.first != tx.next); now++) {
        if (queued < 500) {
            uint8_t data[] = {(uint8_t)queued, (uint8_t)(queued >> 8)};
            if (packet_enqueue(&tx, data, sizeof(data)) == PACKET_OK)
                queued++;
        }
        packet_message_t msg = {0};
        while (packet_due(&tx, now, paced ? STEP_MS : RETRY_MS, &msg)) {
            send_frame(pair[0], send.peer, msg, (packet_ack_t){0});
            attempts++;
            if (paced)
                break;
        }
        net_status_t status;
        while ((status = net_poll(pair[1], &event)) == NET_OK) {
            CHECK(event.kind == NET_DATAGRAM);
            packet_stream_t r = packet_reader(event.bytes, event.size);
            packet_ack_t ack;
            CHECK(packet_frame(&r, ID, &msg, &ack) && msg.size == 2);
            if (packet_record(&latest, msg.sequence) && latest.latest == msg.sequence) {
                CHECK(!unreliable || packet_newer(msg.sequence, previous));
                previous = msg.sequence;
                unreliable++;
            }
            packet_accept(&rx, &msg);
            send_frame(pair[1], receive.peer, (packet_message_t){0}, rx.ack);
            while (packet_pop(&rx, &msg)) {
                CHECK(msg.data[0] == (uint8_t)delivered);
                CHECK(msg.data[1] == (uint8_t)(delivered >> 8));
                delivered++;
            }
        }
        CHECK(status == NET_EMPTY);
        while ((status = net_poll(pair[0], &event)) == NET_OK) {
            packet_stream_t r = packet_reader(event.bytes, event.size);
            packet_ack_t ack;
            CHECK(packet_frame(&r, ID, &msg, &ack) && msg.size == 0);
            packet_confirm(&tx, &ack, now);
        }
        CHECK(status == NET_EMPTY && net_loop_advance(pair[0], STEP_MS) == NET_OK);
    }
    CHECK(delivered == 500 && queued == 500 && tx.first == tx.next);
    CHECK(unreliable > 0 && unreliable <= 500);
    CHECK(disorder || (tx.has_rtt && tx.rtt_ms == 10 && unreliable == 500));
    if (paced && !disorder)
        CHECK(attempts <= queued + PACKET_WINDOW);
    printf("%s loss %u%%, disorder %d, ordered %u, attempts %u, newest %u, RTT %.2f ms\n",
           paced ? "paced" : "drain",
           (unsigned)(loss / 100), (int)disorder, delivered, attempts, unreliable, tx.rtt_ms);
    net_destroy(pair[0]);
    net_destroy(pair[1]);
}
