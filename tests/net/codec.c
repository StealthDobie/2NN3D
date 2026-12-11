/* RFC vectors and binary message boundaries exercise the native WebSocket wire codec. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ws.h"

#define SAMPLE_KEY "dGhlIHNhbXBsZSBub25jZQ=="
#define SAMPLE_ACCEPT "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="
#define SAMPLE_ORIGIN "http://example.com"

/* Compares a SHA-1 result with the published hexadecimal digest. */
static bool digest_is(const uint8_t *input, size_t size, const char *expected);
/* Checks the HTTP challenge, origin policy and split headers. */
static bool upgrade_cases(void);
/* Checks fragment capacity from the continuation header, before payload bytes arrive. */
static bool frame_limits(void);
/* Exercises all length encodings, controls interleaved with fragments and error boundaries. */
static bool frame_cases(void);

int main(void)
{
    static const char multi[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    static uint8_t million[1000000];
    memset(million, 'a', sizeof(million));
    uint8_t repeated[640];
    for (size_t i = 0; i < sizeof(repeated); i++)
        repeated[i] = (uint8_t)('0' + i % 8);
    if (!digest_is(repeated, sizeof(repeated), "dea356a2cddd90c7a7ecedc5ebb563934f460452") ||
        !digest_is((const uint8_t *)"abc", 3, "a9993e364706816aba3e25717850c26c9cd0d89d") ||
        !digest_is((const uint8_t *)multi, strlen(multi),
                   "84983e441c3bd26ebaae4aa1f95129e5e54670f1") ||
        !digest_is(million, sizeof(million), "34aa973cd4c4daa4f61eeb2bdbad27316534016f") ||
        !upgrade_cases() || !frame_limits() || !frame_cases())
        return EXIT_FAILURE;
    puts("SHA-1 vectors, HTTP upgrade and binary frame checks passed");
    return EXIT_SUCCESS;
}

static bool digest_is(const uint8_t *input, size_t size, const char *expected)
{
    uint8_t digest[WS_DIGEST_BYTES];
    char hex[WS_DIGEST_BYTES * 2 + 1];
    ws_sha1(digest, input, size);
    for (size_t i = 0; i < sizeof(digest); i++)
        (void)snprintf(hex + i * 2, 3, "%02x", (unsigned)digest[i]);
    return strcmp(hex, expected) == 0;
}

static bool upgrade_cases(void)
{
    static const char *const origins[] = {SAMPLE_ORIGIN};
    net_config_t config = {.origins = origins, .origin_count = 1};
    static const uint8_t request[] =
        "GET /chat HTTP/1.1\r\nHost: server.example.com\r\nUpgrade: WebSocket\r\n"
        "Connection: keep-alive, Upgrade\r\nSec-WebSocket-Key: " SAMPLE_KEY "\r\n"
        "Origin: " SAMPLE_ORIGIN "\r\nSec-WebSocket-Version: 13\r\n\r\n";
    char accept[WS_ACCEPT_CHARS + 1];
    size_t used = 0;
    for (size_t i = 0; i < sizeof(request) - 1; i++) {
        if (ws_request(request, i, &config, accept, &used) != WS_MORE)
            return false;
    }
    if (ws_request(request, sizeof(request), &config, accept, &used) != WS_READY ||
        used != sizeof(request) - 1 || strcmp(accept, SAMPLE_ACCEPT) != 0)
        return false;
    config.origin_count = 0;
    return ws_request(request, sizeof(request), &config, accept, &used) == WS_INVALID;
}

static bool frame_limits(void)
{
    ws_message_t message = {0};
    ws_result_t out = {0};
    uint8_t input[NET_DATAGRAM_BYTES] = {0};
    uint8_t frame[WS_FRAME_BYTES];
    size_t size = ws_write(frame, WS_BINARY, input, sizeof(input), NULL);
    if (ws_frame(&message, &out, frame, size, true) != WS_INVALID)
        return false;
    frame[0] = WS_BINARY;
    if (ws_frame(&message, &out, frame, size, false) != WS_READY ||
        !message.fragmented || message.size != NET_DATAGRAM_BYTES)
        return false;
    static const uint8_t continuation[] = {0x80, 1};
    return ws_frame(&message, &out, continuation, sizeof(continuation), false) == WS_INVALID;
}

static bool frame_cases(void)
{
    static const uint8_t mask[] = {12, 27, 86, 102};
    uint8_t input[NET_DATAGRAM_BYTES] = {7, 9};
    uint8_t frame[WS_FRAME_BYTES];
    ws_message_t message = {0};
    ws_result_t out = {0};
    size_t n = ws_write(frame, WS_BINARY, input, sizeof(input), mask);
    if (ws_frame(&message, &out, frame, n, false) != WS_INVALID ||
        ws_frame(&message, &out, frame, n - 1, true) != WS_MORE ||
        ws_frame(&message, &out, frame, n, true) != WS_READY || !out.message ||
        message.size != sizeof(input) || memcmp(message.bytes, input, sizeof(input)) != 0)
        return false;
    static const uint8_t long_length[] = {0x82, 127, 0, 0, 0, 0, 0, 1, 0, 0};
    if (ws_frame(&message, &out, long_length, sizeof(long_length) - 1, false) != WS_MORE ||
        ws_frame(&message, &out, long_length, sizeof(long_length), false) != WS_INVALID)
        return false;
    n = ws_write(frame, WS_BINARY, input, 1, mask);
    frame[0] = WS_BINARY;
    if (ws_frame(&message, &out, frame, n, true) != WS_READY || out.message)
        return false;
    n = ws_write(frame, WS_PING, input, 1, mask);
    if (ws_frame(&message, &out, frame, n, true) != WS_READY || out.bytes[0] != input[0])
        return false;
    n = ws_write(frame, WS_CONTINUE, input + 1, 1, mask);
    return ws_frame(&message, &out, frame, n, true) == WS_READY && out.message &&
           message.size == 2 && memcmp(message.bytes, input, 2) == 0;
}
