/* Replays a sequence of frames into one message accumulator without using sockets. */

#include <stdlib.h>

#include "ws.h"

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    ws_message_t message = {0};
    bool masked = size >= 2 && (bytes[1] & 0x80) != 0;
    while (size != 0) {
        ws_result_t out = {0};
        if (ws_frame(&message, &out, bytes, size, masked) != WS_READY)
            break;
        if (out.consumed == 0 || out.consumed > size || message.size > NET_DATAGRAM_BYTES)
            abort();
        bytes += out.consumed;
        size -= out.consumed;
    }
    return 0;
}
