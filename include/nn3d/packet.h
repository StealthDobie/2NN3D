#ifndef NN_PACKET_H
#define NN_PACKET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    PACKET_ACK_BITS = 32,
    PACKET_WINDOW = 32,
    PACKET_PAYLOAD = 256,
    PACKET_HEADER_BYTES = 21,
    PACKET_BYTES = PACKET_HEADER_BYTES + PACKET_PAYLOAD,
    PACKET_CONTROL = 0,
    PACKET_ROUTE_BYTES = 1,
    PACKET_ROUTED_BYTES = PACKET_ROUTE_BYTES + PACKET_BYTES
};

typedef enum {
    PACKET_OK = 0,
    PACKET_FULL,
    PACKET_INVALID
} packet_status_t;

typedef struct {
    bool valid;
    uint16_t latest;
    uint32_t bits; /* Bit i acknowledges latest - 1 - i, modulo 65536. */
} packet_ack_t;

/* Sequence comparisons assume a live span below half the sequence space. Ties are stale. */
bool packet_newer(uint16_t a, uint16_t b);
bool packet_acked(const packet_ack_t *ack, uint16_t sequence);

/* Zero-initialize per peer and channel. Returns true for a new or unseen reordered packet.
 * For newest-only delivery also require ack->latest == sequence after recording. */
bool packet_record(packet_ack_t *ack, uint16_t sequence);

/* For a datagram stream with a distinct sequence per send, keep one window of
 * provisional acknowledgements. first is the oldest unclassified sequence.
 * Zero-initialize, setting first to the starting sequence if it is not zero. */
typedef struct {
    uint64_t evaluated, missed, receipts;
    uint16_t first, span;
} packet_loss_t;

/* Merge a peer's receipt map. next is the next unused send sequence. A datagram
 * counts as missed only once it ages past the peer's ack history. This estimates
 * delivery from feedback, so sustained ack loss or extreme reordering can overstate
 * misses. Do not mix channels or reuse sequence numbers for retransmissions here.
 * Update at least once per half sequence space. Ignore invalid or stale feedback. */
bool packet_loss_update(packet_loss_t *loss, const packet_ack_t *ack, uint16_t next);

/* Cumulative fraction, or zero before any datagrams have been classified. */
double packet_loss_fraction(const packet_loss_t *loss);

typedef enum { PACKET_MEASURE, PACKET_WRITE, PACKET_READ } packet_mode_t;
typedef struct {
    packet_mode_t mode;
    const uint8_t *input;
    uint8_t *output;
    size_t limit, position; /* Bits. */
} packet_stream_t;

/* Least significant bits first. Zero unused high bits on write. Limit is in bytes.
 * Start a fresh stream for each pass. On failure discard the stream and partial output.
 * Measurement validates field values and advances position without writing bytes. */
packet_stream_t packet_measure(void);
packet_stream_t packet_writer(uint8_t *output, size_t limit);
packet_stream_t packet_reader(const uint8_t *input, size_t limit);
bool packet_bits(packet_stream_t *stream, uint32_t *value, unsigned width);
bool packet_range(packet_stream_t *stream, uint32_t *value, uint32_t minimum, uint32_t maximum);
bool packet_varuint(packet_stream_t *stream, uint32_t *value);
/* Nearest of 2^width levels including both endpoints. Width must be in [1, 24]. */
bool packet_quantize(packet_stream_t *stream, float *value, float low, float high, unsigned width);

typedef struct {
    uint32_t protocol, salt;
    uint16_t version;
} packet_identity_t;

typedef struct {
    uint16_t sequence, size;
    uint8_t data[PACKET_PAYLOAD];
} packet_message_t;

/* On a shared carrier, prefix every datagram with one route byte outside the stream.
 * Zero selects handshake_message. Each other agreed value selects one independent
 * channel of this session. Require the prefix and reject unknown routes before indexing.
 * Pass the remaining bytes to the selected reader. Only after a successful decode,
 * apply receipts to that channel's tx, even on ack-only frames. Do not acknowledge
 * an ack-only frame. Use the same route for replies and retries. Charge the prefix
 * and the complete inner frame against both packet and rate limits. Single-channel
 * peers may omit routing only when control and data are distinguished externally.
 *
 * Use a separate identity per session. The game owns setup and session authentication.
 * Pass the exact received length to packet_reader. Keep wire and message storage disjoint.
 * Both sides supply the expected identity. A zero payload is reserved for an ack-only frame.
 * Read failures preserve message and ack. Discard the stream after any failure. */
bool packet_frame(packet_stream_t *stream, packet_identity_t identity,
                  packet_message_t *message, packet_ack_t *ack);

typedef struct {
    packet_message_t message;
    uint64_t sent_ms;
    bool pending, sent, retried;
} packet_slot_t;

typedef struct {
    packet_slot_t slots[PACKET_WINDOW];
    uint16_t first, next;
    /* Smoothed samples from acknowledged messages. Only first attempts contribute RTT. */
    double rtt_ms, retry_fraction;
    bool has_rtt, has_sample;
    uint16_t cursor; /* Offset from first for rotating through ready slots. */
} packet_tx_t;

typedef struct {
    packet_message_t slots[PACKET_WINDOW];
    uint16_t next;
    packet_ack_t ack;
} packet_rx_t;

/* Zero-initialize both ends for a fresh reliable channel starting at zero. To start elsewhere,
 * initialize tx.first, tx.next and rx.next to the same sequence. No allocation or teardown. */
packet_status_t packet_enqueue(packet_tx_t *tx, const uint8_t *data, size_t size);

/* Marks one unsent or overdue message sent. Rotate through ready slots so a paced
 * sender makes progress when the next send falls after retry_ms. Start again at the
 * oldest after draining a batch or confirming a gap. Calls at the same monotonic
 * time drain ready messages. A local send failure triggers normal retry. */
bool packet_due(packet_tx_t *tx, uint64_t now_ms, uint32_t retry_ms, packet_message_t *out);
size_t packet_confirm(packet_tx_t *tx, const packet_ack_t *ack, uint64_t now_ms);

/* Acknowledge only buffered messages. Return the current ack even on duplicates to recover
 * a lost reply. Drain packet_pop until empty before polling the next batch. */
bool packet_accept(packet_rx_t *rx, const packet_message_t *message);
bool packet_pop(packet_rx_t *rx, packet_message_t *out);

#endif
