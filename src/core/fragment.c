/* fragment.c: a bounded message cursor and one reassembly slot per reliable channel. */

#include <string.h>

#include "nn3d/fragment.h"

enum { FRAGMENT_FIELD_BITS = 16 };
_Static_assert(FRAGMENT_MAX_BYTES - 1 == UINT16_MAX, "Length code covers every message");
_Static_assert(FRAGMENT_PAYLOAD > 0, "A packet must hold fragment data");
_Static_assert(FRAGMENT_MAX_COUNT - 1 <= UINT16_MAX, "Fragment index fits on the wire");

typedef struct {
    uint32_t id, last_byte, index;
} fragment_header_t;

/* Reads or writes the same three fields with the packet layer's wire convention. */
static bool fragment_header(packet_stream_t *stream, fragment_header_t *header);

/* Computes the canonical length for an offset already proved below total. */
static size_t fragment_length(size_t total, size_t offset);

fragment_status_t fragment_tx_init(fragment_tx_t *tx, uint16_t id, const uint8_t *data,
                                   size_t size)
{
    if (tx == NULL || data == NULL || size == 0 || size > FRAGMENT_MAX_BYTES)
        return FRAGMENT_INVALID;
    *tx = (fragment_tx_t){.data = data, .size = size, .id = id};
    return FRAGMENT_OK;
}

fragment_status_t fragment_enqueue(fragment_tx_t *tx, packet_tx_t *channel)
{
    if (tx == NULL || channel == NULL || tx->size > FRAGMENT_MAX_BYTES ||
        tx->offset >= tx->size || tx->offset % FRAGMENT_PAYLOAD != 0 || tx->data == NULL)
        return FRAGMENT_INVALID;
    fragment_header_t header = {
        .id = tx->id,
        .last_byte = (uint32_t)(tx->size - 1),
        .index = (uint32_t)(tx->offset / FRAGMENT_PAYLOAD)
    };
    uint8_t payload[PACKET_PAYLOAD];
    packet_stream_t stream = packet_writer(payload, FRAGMENT_HEADER_BYTES);
    if (!fragment_header(&stream, &header))
        return FRAGMENT_INVALID;
    size_t length = fragment_length(tx->size, tx->offset);
    memcpy(payload + FRAGMENT_HEADER_BYTES, tx->data + tx->offset, length);
    packet_status_t status = packet_enqueue(channel, payload, FRAGMENT_HEADER_BYTES + length);
    if (status != PACKET_OK)
        return status == PACKET_FULL ? FRAGMENT_FULL : FRAGMENT_INVALID;
    tx->offset += length;
    return tx->offset == tx->size ? FRAGMENT_COMPLETE : FRAGMENT_OK;
}

fragment_status_t fragment_init(fragment_rx_t *rx, uint8_t *storage, size_t capacity,
                                uint32_t timeout_ms)
{
    if (rx == NULL || storage == NULL || capacity == 0 || capacity > FRAGMENT_MAX_BYTES ||
        timeout_ms == 0)
        return FRAGMENT_INVALID;
    *rx = (fragment_rx_t){.data = storage, .capacity = capacity, .timeout_ms = timeout_ms};
    return FRAGMENT_OK;
}

bool fragment_expire(fragment_rx_t *rx, uint64_t now_ms)
{
    if (rx == NULL || !rx->active || now_ms < rx->started_ms ||
        now_ms - rx->started_ms < rx->timeout_ms)
        return false;
    rx->active = false;
    rx->size = 0;
    rx->received = 0;
    return true;
}

fragment_status_t fragment_receive(fragment_rx_t *rx, const uint8_t *payload, size_t size,
                                   uint64_t now_ms)
{
    if (rx == NULL || rx->data == NULL || rx->timeout_ms == 0)
        return FRAGMENT_INVALID;
    (void)fragment_expire(rx, now_ms);
    if (payload == NULL || size <= FRAGMENT_HEADER_BYTES || size > PACKET_PAYLOAD)
        return FRAGMENT_INVALID;
    packet_stream_t stream = packet_reader(payload, FRAGMENT_HEADER_BYTES);
    fragment_header_t header = {0};
    if (!fragment_header(&stream, &header))
        return FRAGMENT_INVALID;
    size_t total = (size_t)header.last_byte + 1;
    /* Validate the index before multiplying. Even the last byte of 64 KiB fits. */
    if (total > FRAGMENT_MAX_BYTES || header.index > (total - 1) / FRAGMENT_PAYLOAD)
        return FRAGMENT_INVALID;
    size_t offset = (size_t)header.index * FRAGMENT_PAYLOAD;
    size_t length = fragment_length(total, offset);
    if (size - FRAGMENT_HEADER_BYTES != length)
        return FRAGMENT_INVALID;

    uint16_t id = (uint16_t)header.id;
    if (!rx->active || id != rx->id) {
        if (rx->seen && !packet_newer(id, rx->id))
            return FRAGMENT_IGNORED;
        if (rx->active || total > rx->capacity)
            return FRAGMENT_FULL;
        rx->seen = true;
        rx->active = true;
        rx->id = id;
        rx->size = total;
        rx->received = 0;
        rx->started_ms = now_ms;
        memset(rx->present, 0, sizeof(rx->present));
    } else if (total != rx->size || now_ms < rx->started_ms) {
        return FRAGMENT_INVALID;
    }

    uint32_t *word = &rx->present[header.index / FRAGMENT_WORD_BITS];
    uint32_t bit = UINT32_C(1) << (header.index % FRAGMENT_WORD_BITS);
    const uint8_t *source = payload + FRAGMENT_HEADER_BYTES;
    uint8_t *destination = rx->data + offset;
    if ((*word & bit) != 0) {
        bool same = memcmp(destination, source, length) == 0;
        return same ? FRAGMENT_IGNORED : FRAGMENT_INVALID;
    }
    memcpy(destination, source, length);
    *word |= bit;
    rx->received += length;
    if (rx->received < rx->size)
        return FRAGMENT_OK;
    rx->active = false;
    return FRAGMENT_COMPLETE;
}

static bool fragment_header(packet_stream_t *stream, fragment_header_t *header)
{
    return packet_bits(stream, &header->id, FRAGMENT_FIELD_BITS) &&
           packet_bits(stream, &header->last_byte, FRAGMENT_FIELD_BITS) &&
           packet_bits(stream, &header->index, FRAGMENT_FIELD_BITS);
}

static size_t fragment_length(size_t total, size_t offset)
{
    size_t remaining = total - offset;
    return remaining < FRAGMENT_PAYLOAD ? remaining : FRAGMENT_PAYLOAD;
}
