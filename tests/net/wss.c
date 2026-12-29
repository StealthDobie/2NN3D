/* wss.c: drive an outbound client through a TLS proxy to the native echo listener. */
#include <string.h>
#include <time.h>

#include "packet_test.h"

enum { POLLS = 6000, QUIT_POLLS = 100, SLEEP_NS = 1000000, ECHOES = 4 };
static const uint8_t MESSAGE[NET_DATAGRAM_BYTES] = {7, 0, 255, 1};

/* Return after disconnect or after deliberately abandoning a pending connection. */
static void exchange(net_t *client, const char *scenario);

int main(int argc, char **argv)
{
    CHECK(argc == 4);
    net_config_t cfg = {
        .carrier = NET_UDP, .host = "127.0.0.1", .port = (uint16_t)strtoul(argv[1], NULL, 10),
        .origin = "https://localhost", .secure = true, .ca_file = *argv[2] ? argv[2] : NULL
    };
    net_t *client = NULL;
    CHECK(net_connect(&client, &cfg) == NET_ERR_UNSUPPORTED && !client);
    cfg.carrier = NET_WEBSOCKET;
    uint16_t port = 0;
    CHECK(net_listen(&client, &port, &cfg) == NET_ERR_UNSUPPORTED && !client);
    CHECK(net_connect(&client, &cfg) == NET_OK && net_is_wss(client));
    exchange(client, argv[3]);
    net_destroy(client);
    return EXIT_SUCCESS;
}

static void exchange(net_t *client, const char *scenario)
{
    bool refuse = !strcmp(scenario, "refuse");
    bool drop = !strcmp(scenario, "drop");
    bool quit = !strcmp(scenario, "quit");
    bool opened = false;
    size_t replies = 0;
    for (size_t i = 0; i < POLLS; i++) {
        if (quit && i == QUIT_POLLS)
            return;
        net_event_t event = {0};
        net_status_t status = net_poll(client, &event);
        if (status == NET_EMPTY) {
            struct timespec delay = {.tv_nsec = SLEEP_NS};
            nanosleep(&delay, NULL);
            continue;
        }
        CHECK(status == NET_OK && !quit);
        if (event.kind == NET_DISCONNECTED) {
            CHECK(opened != refuse && (refuse || drop || replies == ECHOES));
            CHECK(net_send(client, event.peer, MESSAGE, sizeof(MESSAGE)) == NET_ERR_PEER);
            return;
        }
        CHECK(!refuse);
        if (event.kind == NET_CONNECTED) {
            CHECK(!opened);
            opened = true;
        } else {
            CHECK(opened && event.size == sizeof(MESSAGE));
            CHECK(!memcmp(event.bytes, MESSAGE, sizeof(MESSAGE)));
            replies++;
        }
        if (replies == ECHOES)
            CHECK(net_disconnect(client, event.peer) == NET_OK);
        else
            CHECK(net_send(client, event.peer, MESSAGE, sizeof(MESSAGE)) == NET_OK);
    }
    CHECK(false);
}
