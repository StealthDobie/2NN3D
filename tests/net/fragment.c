/* Tests fragment boundaries and reliable delivery over a lossy virtual link. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/fragment.h"
#include "nn3d/net.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); \
    exit(EXIT_FAILURE); \
} } while (0)

enum {
    TIMEOUT_MS = 30000,
    RETRY_MS = 40,
    DRAIN_MS = 50,
    START_SEQUENCE = 65520,
    CANARY = 0xa5,
    LENGTH_LO = 2,
    LENGTH_HI = 3,
    INDEX_LO = 4,
    INDEX_HI = 5,
    BYTE_BITS = 8
};

static const packet_identity_t ID = {.protocol = 0x34121234, .version = 1, .salt = 0x45322354};
/* Keep the message and packet windows off the small WebAssembly stack. */
static uint8_t source[FRAGMENT_MAX_BYTES];
static uint8_t storage[FRAGMENT_MAX_BYTES + 2];
static uint8_t unordered[FRAGMENT_MAX_BYTES];
static packet_message_t parts[FRAGMENT_MAX_COUNT];
static packet_tx_t tx;
static packet_rx_t rx;

/* Splits source using the public cursor and saves complete payloads for direct tests. */
static size_t split(size_t size, uint16_t id);
/* Check an independent example, all truncations and malformed lengths and indices. */
static void wire(void);
/* Reassemble every boundary case in reverse order, including repeated fragments. */
static void boundaries(void);
/* Cover every possible wire index for the largest legal message. */
static void indices(void);
/* Exercise the final fragment at every declared size, with exact and short buffers. */
static void lengths(void);
/* Check absolute deadlines, conflicting messages, retired ids and wraparound. */
static void expiry(void);
/* Serializes a data packet or an ack-only reply for the unmodified simulated link. */
static void send_frame(net_t *endpoint, net_peer_t peer, packet_message_t message,
                       packet_ack_t ack);
/* Check that an abandoned transfer releases its slot without receiving any more bytes. */
static void abandoned(void);
/* Check the complete reliable path and independently feed raw reordered fragments. */
static void delivery(uint32_t seed, uint32_t loss);

int main(void)
{
    uint32_t random = UINT32_C(0x15392ab1);
    for (size_t i = 0; i < sizeof(source); i++) {
        random = random * UINT32_C(1664525) + UINT32_C(1013904223);
        source[i] = (uint8_t)(random >> 24);
    }
    wire();
    boundaries();
    indices();
    lengths();
    expiry();
    abandoned();
    puts("PASS all wire lengths and indices, duplicates, deadlines and slot reuse");
    delivery(1, 0);
    delivery(145, 2000);
    delivery(275, 2000);
    delivery(939, 2000);
    delivery(911, 5000);
    return EXIT_SUCCESS;
}

static size_t split(size_t size, uint16_t id)
{
    fragment_tx_t cursor;
    memset(&tx, 0, sizeof(tx));
    CHECK(fragment_tx_init(&cursor, id, source, size) == FRAGMENT_OK);
    size_t count = 1 + (size - 1) / FRAGMENT_PAYLOAD;
    CHECK(count <= FRAGMENT_MAX_COUNT);
    for (size_t i = 0; i < count; i++) {
        fragment_status_t status = fragment_enqueue(&cursor, &tx);
        CHECK(status == (i + 1 == count ? FRAGMENT_COMPLETE : FRAGMENT_OK));
        CHECK(packet_due(&tx, 0, RETRY_MS, &parts[i]));
        packet_ack_t ack = {.valid = true, .latest = parts[i].sequence};
        CHECK(packet_confirm(&tx, &ack, 1) == 1);
    }
    CHECK(cursor.offset == size && fragment_enqueue(&cursor, &tx) == FRAGMENT_INVALID);
    return count;
}

static void wire(void)
{
    fragment_tx_t cursor;
    fragment_rx_t receiver;
    CHECK(fragment_tx_init(&cursor, 0, source, 0) == FRAGMENT_INVALID);
    CHECK(fragment_tx_init(&cursor, 0, source, SIZE_MAX) == FRAGMENT_INVALID);
    CHECK(fragment_tx_init(&cursor, 0, NULL, 1) == FRAGMENT_INVALID);
    CHECK(fragment_init(&receiver, storage, 1, 0) == FRAGMENT_INVALID);
    CHECK(fragment_init(&receiver, storage, 0, 1) == FRAGMENT_INVALID);
    CHECK(fragment_init(&receiver, NULL, 1, 1) == FRAGMENT_INVALID);
    CHECK(fragment_init(&receiver, storage, sizeof(storage), 1) == FRAGMENT_INVALID);
    CHECK(split(251, 0x3412) == 2);
    const uint8_t first[] = {0x12, 0x34, 0xfa, 0, 0, 0};
    const uint8_t last[] = {0x12, 0x34, 0xfa, 0, 1, 0};
    CHECK(parts[0].size == PACKET_PAYLOAD && !memcmp(parts[0].data, first, sizeof(first)));
    CHECK(parts[1].size == sizeof(last) + 1 && !memcmp(parts[1].data, last, sizeof(last)));
    CHECK(parts[1].data[sizeof(last)] == source[250]);
    CHECK(fragment_init(&receiver, storage, 250, TIMEOUT_MS) == FRAGMENT_OK);
    CHECK(fragment_receive(&receiver, parts[0].data, parts[0].size, 0) == FRAGMENT_FULL);
    CHECK(!receiver.active && !receiver.seen);
    CHECK(fragment_init(&receiver, storage, 251, TIMEOUT_MS) == FRAGMENT_OK);
    CHECK(fragment_receive(&receiver, NULL, 1, 0) == FRAGMENT_INVALID);
    CHECK(fragment_receive(&receiver, parts[0].data, SIZE_MAX, 0) == FRAGMENT_INVALID);
    for (size_t i = 0; i < 2; i++) {
        for (size_t size = 0; size < parts[i].size; size++)
            CHECK(fragment_receive(&receiver, parts[i].data, size, 0) == FRAGMENT_INVALID);
        size_t longer = (size_t)parts[i].size + 1;
        CHECK(fragment_receive(&receiver, parts[i].data, longer, 0) == FRAGMENT_INVALID);
    }
    CHECK(!receiver.active && !receiver.seen);
    packet_message_t copy = parts[0];
    CHECK(fragment_receive(&receiver, copy.data, copy.size, 10) == FRAGMENT_OK);
    copy.data[LENGTH_LO]++;
    CHECK(fragment_receive(&receiver, copy.data, copy.size, 11) == FRAGMENT_INVALID);
    copy = parts[0];
    copy.data[FRAGMENT_HEADER_BYTES] ^= 1;
    CHECK(fragment_receive(&receiver, copy.data, copy.size, 12) == FRAGMENT_INVALID);
    CHECK(receiver.received == 250 && receiver.started_ms == 10);
    CHECK(fragment_receive(&receiver, parts[1].data, parts[1].size, 13) == FRAGMENT_COMPLETE);
    CHECK(!memcmp(receiver.data, source, receiver.size));
}

static void boundaries(void)
{
    const size_t lengths[] = {1, 249, 250, 251, 499, 500, 501, 8000, 8001, 65535, 65536};
    for (size_t n = 0; n < sizeof(lengths) / sizeof(lengths[0]); n++) {
        size_t length = lengths[n];
        size_t count = split(length, (uint16_t)n);
        memset(storage, CANARY, sizeof(storage));
        fragment_rx_t receiver;
        CHECK(fragment_init(&receiver, storage + 1, length, TIMEOUT_MS) == FRAGMENT_OK);
        for (size_t remaining = count; remaining > 0; remaining--) {
            const packet_message_t *part = &parts[remaining - 1];
            uint64_t now = count - remaining;
            fragment_status_t status = fragment_receive(&receiver, part->data, part->size, now);
            CHECK(status == (remaining == 1 ? FRAGMENT_COMPLETE : FRAGMENT_OK));
            CHECK(fragment_receive(&receiver, part->data, part->size, now) == FRAGMENT_IGNORED);
        }
        CHECK(receiver.size == length && !receiver.active && receiver.received == length);
        CHECK(storage[0] == CANARY && storage[length + 1] == CANARY);
        CHECK(!memcmp(source, receiver.data, length));
        CHECK(!fragment_expire(&receiver, UINT64_MAX));
    }
}

static void indices(void)
{
    CHECK(split(FRAGMENT_MAX_BYTES, 1) == FRAGMENT_MAX_COUNT);
    fragment_rx_t receiver;
    memset(storage, CANARY, sizeof(storage));
    CHECK(fragment_init(&receiver, storage + 1, FRAGMENT_MAX_BYTES, TIMEOUT_MS) == FRAGMENT_OK);
    packet_message_t full = parts[0];
    CHECK(full.data[LENGTH_LO] == UINT8_MAX && full.data[LENGTH_HI] == UINT8_MAX);
    for (uint32_t i = 0; i <= UINT16_MAX; i++) {
        full.data[INDEX_LO] = (uint8_t)i;
        full.data[INDEX_HI] = (uint8_t)(i >> BYTE_BITS);
        fragment_status_t status = fragment_receive(&receiver, full.data, full.size, 0);
        CHECK(status == (i < FRAGMENT_MAX_COUNT - 1 ? FRAGMENT_OK : FRAGMENT_INVALID));
    }
    const packet_message_t *tail = &parts[FRAGMENT_MAX_COUNT - 1];
    CHECK(fragment_receive(&receiver, tail->data, tail->size, 1) == FRAGMENT_COMPLETE);
    CHECK(receiver.received == FRAGMENT_MAX_BYTES && storage[0] == CANARY);
    CHECK(storage[FRAGMENT_MAX_BYTES + 1] == CANARY);
}

static void lengths(void)
{
    uint8_t bytes[PACKET_PAYLOAD] = {0};
    fragment_rx_t receiver;
    for (uint32_t code = 0; code <= UINT16_MAX; code++) {
        size_t total = (size_t)code + 1;
        uint32_t index = code / FRAGMENT_PAYLOAD;
        size_t tail = 1 + code % FRAGMENT_PAYLOAD;
        size_t size = FRAGMENT_HEADER_BYTES + tail;
        bytes[LENGTH_LO] = (uint8_t)code;
        bytes[LENGTH_HI] = (uint8_t)(code >> BYTE_BITS);
        bytes[INDEX_LO] = (uint8_t)index;
        bytes[INDEX_HI] = (uint8_t)(index >> BYTE_BITS);
        storage[0] = storage[total] = storage[total + 1] = CANARY;
        if (total > 1) {
            CHECK(fragment_init(&receiver, storage + 1, total - 1, TIMEOUT_MS) == FRAGMENT_OK);
            CHECK(fragment_receive(&receiver, bytes, size, 0) == FRAGMENT_FULL);
            CHECK(storage[total] == CANARY && !receiver.seen);
        }
        CHECK(fragment_init(&receiver, storage + 1, total, TIMEOUT_MS) == FRAGMENT_OK);
        CHECK(fragment_receive(&receiver, bytes, size - 1, 0) == FRAGMENT_INVALID);
        CHECK(fragment_receive(&receiver, bytes, size + 1, 0) == FRAGMENT_INVALID);
        fragment_status_t status = fragment_receive(&receiver, bytes, size, 0);
        CHECK(status == (index == 0 ? FRAGMENT_COMPLETE : FRAGMENT_OK));
        CHECK(receiver.size == total && receiver.received == tail);
        CHECK(storage[0] == CANARY && storage[total] == 0 && storage[total + 1] == CANARY);
    }
}

static void expiry(void)
{
    fragment_rx_t receiver;
    CHECK(fragment_init(&receiver, storage, FRAGMENT_MAX_BYTES, 10) == FRAGMENT_OK);
    CHECK(split(501, UINT16_MAX) == 3);
    CHECK(fragment_receive(&receiver, parts[0].data, parts[0].size, 20) == FRAGMENT_OK);
    CHECK(fragment_receive(&receiver, parts[1].data, parts[1].size, 19) == FRAGMENT_INVALID);
    CHECK(!fragment_expire(&receiver, 19));
    CHECK(fragment_receive(&receiver, parts[1].data, parts[1].size, 28) == FRAGMENT_OK);
    CHECK(fragment_receive(&receiver, parts[0].data, parts[0].size, 29) == FRAGMENT_IGNORED);
    packet_message_t late = parts[2];
    CHECK(split(1, 0) == 1);
    CHECK(fragment_receive(&receiver, parts[0].data, parts[0].size, 29) == FRAGMENT_FULL);
    CHECK(!fragment_expire(&receiver, 29) && fragment_expire(&receiver, 30));
    CHECK(!receiver.active && receiver.size == 0 && receiver.received == 0);
    CHECK(fragment_receive(&receiver, late.data, late.size, 31) == FRAGMENT_IGNORED);
    CHECK(fragment_receive(&receiver, parts[0].data, parts[0].size, 32) == FRAGMENT_COMPLETE);
    CHECK(receiver.id == 0 && receiver.size == 1 && receiver.data[0] == source[0]);
    CHECK(fragment_receive(&receiver, late.data, late.size, 33) == FRAGMENT_IGNORED);
    CHECK(split(1, 32768) == 1);
    CHECK(fragment_receive(&receiver, parts[0].data, parts[0].size, 34) == FRAGMENT_IGNORED);
    CHECK(split(251, 1) == 2);
    CHECK(fragment_receive(&receiver, parts[0].data, parts[0].size, 35) == FRAGMENT_OK);
    CHECK(fragment_receive(&receiver, parts[0].data, 1, 45) == FRAGMENT_INVALID);
    CHECK(!receiver.active && !receiver.size);
    CHECK(split(251, 2) == 2);
    uint64_t start = UINT64_MAX - 10;
    CHECK(fragment_receive(&receiver, parts[0].data, parts[0].size, start) == FRAGMENT_OK);
    CHECK(!fragment_expire(&receiver, UINT64_MAX - 1));
    CHECK(fragment_receive(&receiver, parts[1].data, parts[1].size, UINT64_MAX) ==
          FRAGMENT_IGNORED);
    CHECK(!receiver.active && !fragment_expire(&receiver, UINT64_MAX));
}

static void send_frame(net_t *endpoint, net_peer_t peer, packet_message_t message,
                       packet_ack_t ack)
{
    uint8_t wire_bytes[PACKET_BYTES];
    packet_stream_t writer = packet_writer(wire_bytes, sizeof(wire_bytes));
    CHECK(packet_frame(&writer, ID, &message, &ack));
    net_status_t status = net_send(endpoint, peer, wire_bytes, writer.position / BYTE_BITS);
    CHECK(status == NET_OK || status == NET_DROPPED);
}

static void abandoned(void)
{
    net_t *pair[2];
    net_loop_config_t config = {.seed = 1};
    net_event_t event;
    CHECK(net_loop_create(pair, &config) == NET_OK);
    CHECK(net_poll(pair[0], &event) == NET_OK && event.kind == NET_CONNECTED);
    CHECK(split(FRAGMENT_MAX_BYTES, 8) == FRAGMENT_MAX_COUNT);
    send_frame(pair[0], event.peer, parts[0], (packet_ack_t){0});
    CHECK(net_poll(pair[1], &event) == NET_OK && event.kind == NET_CONNECTED);
    CHECK(net_poll(pair[1], &event) == NET_OK && event.kind == NET_DATAGRAM);
    packet_stream_t stream = packet_reader(event.bytes, event.size);
    packet_message_t message = {0};
    packet_ack_t ack;
    CHECK(packet_frame(&stream, ID, &message, &ack));
    fragment_rx_t receiver;
    CHECK(fragment_init(&receiver, storage, FRAGMENT_MAX_BYTES, TIMEOUT_MS) == FRAGMENT_OK);
    CHECK(fragment_receive(&receiver, message.data, message.size, 0) == FRAGMENT_OK);
    CHECK(net_loop_advance(pair[0], TIMEOUT_MS) == NET_OK);
    CHECK(net_poll(pair[1], &event) == NET_EMPTY && fragment_expire(&receiver, TIMEOUT_MS));
    CHECK(split(1, 9) == 1);
    CHECK(fragment_receive(&receiver, parts[0].data, parts[0].size, TIMEOUT_MS) ==
          FRAGMENT_COMPLETE);
    net_destroy(pair[0]);
    net_destroy(pair[1]);
}

static void delivery(uint32_t seed, uint32_t loss)
{
    net_loop_config_t config = {.seed = seed, .loss = loss, .duplicate = 2500,
                                .reorder = 4000, .reorder_ms = 9, .delay_ms = 5, .jitter_ms = 3};
    net_t *pair[2];
    net_event_t sender, receiver, event;
    CHECK(net_loop_create(pair, &config) == NET_OK);
    CHECK(net_poll(pair[0], &sender) == NET_OK && sender.kind == NET_CONNECTED);
    CHECK(net_poll(pair[1], &receiver) == NET_OK && receiver.kind == NET_CONNECTED);
    memset(&tx, 0, sizeof(tx));
    memset(&rx, 0, sizeof(rx));
    for (size_t i = 0; i < sizeof(source); i++)
        storage[i] = unordered[i] = (uint8_t)~source[i];
    tx.first = tx.next = rx.next = START_SEQUENCE;
    fragment_tx_t cursor;
    fragment_rx_t ordered, raw;
    CHECK(fragment_tx_init(&cursor, 42, source, sizeof(source)) == FRAGMENT_OK);
    CHECK(fragment_init(&ordered, storage, sizeof(source), TIMEOUT_MS) == FRAGMENT_OK);
    CHECK(fragment_init(&raw, unordered, sizeof(source), TIMEOUT_MS) == FRAGMENT_OK);
    size_t attempts = 0, pieces = 0, full = 0, delivered = 0, direct = 0;
    size_t duplicates = 0, reordered = 0;
    uint32_t end = 0;
    for (uint32_t now = 0; now < TIMEOUT_MS; now++) {
        while (cursor.offset < cursor.size) {
            size_t before = cursor.offset;
            fragment_status_t status = fragment_enqueue(&cursor, &tx);
            if (status == FRAGMENT_FULL) {
                CHECK(cursor.offset == before);
                full++;
                break;
            }
            CHECK(status == FRAGMENT_OK || status == FRAGMENT_COMPLETE);
        }
        packet_message_t message = {0};
        while (packet_due(&tx, now, RETRY_MS, &message)) {
            send_frame(pair[0], sender.peer, message, (packet_ack_t){0});
            attempts++;
        }
        net_status_t status;
        while ((status = net_poll(pair[1], &event)) == NET_OK) {
            CHECK(event.kind == NET_DATAGRAM);
            packet_stream_t reader = packet_reader(event.bytes, event.size);
            packet_ack_t ack;
            CHECK(packet_frame(&reader, ID, &message, &ack) && message.size > 0);

            /* Also exercise the fragment bitmap before the channel strips duplicates. */
            fragment_status_t result = fragment_receive(&raw, message.data, message.size, now);
            if (result == FRAGMENT_COMPLETE)
                direct++;
            else if (result == FRAGMENT_IGNORED)
                duplicates++;
            else
                CHECK(result == FRAGMENT_OK);
            if (packet_accept(&rx, &message) && message.sequence != rx.next)
                reordered++;
            send_frame(pair[1], receiver.peer, (packet_message_t){0}, rx.ack);
            while (packet_pop(&rx, &message)) {
                CHECK(message.sequence == (uint16_t)(START_SEQUENCE + pieces));
                pieces++;
                result = fragment_receive(&ordered, message.data, message.size, now);
                if (result == FRAGMENT_COMPLETE)
                    delivered++;
                else
                    CHECK(result == FRAGMENT_OK);
            }
        }
        CHECK(status == NET_EMPTY);
        while ((status = net_poll(pair[0], &event)) == NET_OK) {
            CHECK(event.kind == NET_DATAGRAM);
            packet_stream_t reader = packet_reader(event.bytes, event.size);
            packet_ack_t ack;
            CHECK(packet_frame(&reader, ID, &message, &ack) && message.size == 0);
            (void)packet_confirm(&tx, &ack, now);
        }
        CHECK(status == NET_EMPTY);
        CHECK(!fragment_expire(&raw, now) && !fragment_expire(&ordered, now));
        if (end == 0 && cursor.offset == cursor.size && tx.first == tx.next)
            end = now + DRAIN_MS;
        if (now == end && end != 0)
            break;
        CHECK(net_loop_advance(pair[0], 1) == NET_OK);
    }
    CHECK(end != 0 && end < TIMEOUT_MS && full > 0 && pieces == FRAGMENT_MAX_COUNT);
    CHECK(delivered == 1 && direct == 1 && duplicates > 0 && reordered > 0);
    CHECK(ordered.size == sizeof(source) && raw.size == sizeof(source));
    CHECK(!memcmp(ordered.data, source, sizeof(source)));
    CHECK(!memcmp(raw.data, source, sizeof(source)));
    CHECK(loss == 0 || attempts > pieces);
    printf("PASS seed %u loss %u%% bytes %zu pieces %zu attempts %zu duplicates %zu "
           "reordered %zu delivered %zu acked by %u ms\n",
           (unsigned)seed, (unsigned)(loss / 100), ordered.size, pieces, attempts,
           duplicates, reordered, delivered, (unsigned)(end - DRAIN_MS));
    net_destroy(pair[0]);
    net_destroy(pair[1]);
}
