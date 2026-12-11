/* Manual Chrome fixture. Run with the localhost server port as its argument. */

#include <emscripten.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/net.h"

typedef struct {
    net_t *net;
    bool echoed;
} browser_test_t;

/* Pumps the client until Chrome has echoed the bytes and completed a close. */
static void browser_tick(void *context);

int main(int argc, char **argv)
{
    static browser_test_t test;
    if (argc != 2)
        return EXIT_FAILURE;
    unsigned long port = strtoul(argv[1], NULL, 10);
    net_config_t config = {.host = "127.0.0.1", .port = (uint16_t)port, .carrier = NET_WEBSOCKET};
    if (port == 0 || port > UINT16_MAX || net_connect(&test.net, &config) != NET_OK)
        return EXIT_FAILURE;
    emscripten_set_main_loop_arg(browser_tick, &test, 0, true);
    return EXIT_SUCCESS;
}

static void browser_tick(void *context)
{
    static const uint8_t payload[] = {'n', 'n', 0, 0xff, '3', 'd'};
    browser_test_t *test = context;
    net_event_t event;
    net_status_t status = net_poll(test->net, &event);
    if (status == NET_EMPTY)
        return;
    if (status == NET_OK && event.kind == NET_CONNECTED)
        status = net_send(test->net, event.peer, payload, sizeof(payload));
    else if (status == NET_OK && event.kind == NET_DATAGRAM) {
        test->echoed =
            event.size == sizeof(payload) && memcmp(event.bytes, payload, event.size) == 0;
        status = net_disconnect(test->net, event.peer);
    } else if (status == NET_OK && event.kind == NET_DISCONNECTED) {
        puts(test->echoed ? "Chrome binary echo and close passed" : "Chrome echo failed");
        net_destroy(test->net);
        emscripten_cancel_main_loop();
        return;
    }
    if (status != NET_OK) {
        puts("Chrome carrier error");
        net_destroy(test->net);
        emscripten_cancel_main_loop();
    }
}
