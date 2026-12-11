#ifndef NN_WS_H
#define NN_WS_H

#include "nn3d/net.h"

enum {
    WS_HEADER_BYTES = 4096,
    WS_HEADERS = 32,
    WS_KEY_CHARS = 24,
    WS_ACCEPT_CHARS = 28,
    WS_NONCE_BYTES = 16,
    WS_DIGEST_BYTES = 20,
    WS_CONTROL_BYTES = 125,
    WS_MASK_BYTES = 4,
    WS_FRAME_HEADER = 14,
    WS_CONTINUE = 0,
    WS_BINARY = 2,
    WS_CLOSE = 8,
    WS_PING = 9,
    WS_PONG = 10,
    WS_FRAME_BYTES = NET_DATAGRAM_BYTES + WS_FRAME_HEADER
};
typedef enum { WS_READY, WS_MORE, WS_INVALID } ws_status_t;
typedef struct {
    uint8_t bytes[NET_DATAGRAM_BYTES];
    size_t size;
    bool fragmented;
} ws_message_t;
typedef struct {
    uint8_t opcode;
    uint8_t bytes[WS_CONTROL_BYTES];
    size_t size, consumed;
    bool message;
} ws_result_t;

/* Computes the standard SHA-1 digest for the HTTP upgrade. */
void ws_sha1(uint8_t out[WS_DIGEST_BYTES], const uint8_t *bytes, size_t size);
/* Encodes bytes into caller storage of at least 4 * ceil(size/3) + 1 characters. */
void ws_base64(char *out, const uint8_t *bytes, size_t size);
/* Computes the accept header from a validated, terminated nonce. */
void ws_accept_key(char out[WS_ACCEPT_CHARS + 1], const char *key);
/* Checks a complete client upgrade, consumes only HTTP bytes, and writes the expected accept. */
ws_status_t ws_request(const uint8_t *bytes, size_t size, const net_config_t *config,
                       char accept[WS_ACCEPT_CHARS + 1], size_t *consumed);
/* Verifies a server's switching-protocol response against the expected accept. */
ws_status_t ws_response(const uint8_t *bytes, size_t size, const char *accept, size_t *consumed);
/* Decodes one frame into bounded reassembly storage. WS_MORE consumes nothing. */
ws_status_t ws_frame(ws_message_t *message, ws_result_t *out, const uint8_t *bytes, size_t size,
                     bool masked);
/* Encodes one complete frame into WS_FRAME_BYTES. A NULL mask selects a server frame. */
size_t ws_write(uint8_t *out, uint8_t opcode, const uint8_t *bytes, size_t size,
                const uint8_t *mask);
#endif
