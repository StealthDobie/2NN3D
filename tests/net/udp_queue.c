/* A full localhost lobby must keep delivering updates from its admitted players. */

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "nn3d/net.h"

enum { TEST_CLIENTS = NET_PER_ADDRESS + 1, TEST_BATCH = 32, TEST_WAIT_POLLS = 100,
       TEST_DELIVERY_NS = 10000000 };

typedef struct {
    net_t *server;
    net_t *clients[TEST_CLIENTS];
    net_peer_t remote[TEST_CLIENTS];
    net_peer_t first_player;
} lobby_t;

/* Fills the lobby with its default allowance of localhost players. */
static bool open_lobby(lobby_t *lobby);
/* Waits for localhost delivery before asserting on the contents of a single drain. */
static void allow_delivery(void);
/* Waits for a newly admitted player to appear during fixture setup. */
static bool await_player(net_t *server, net_peer_t *peer);
/* Checks two FIFO updates from a player after packets from an unadmitted client. */
static bool check_updates(lobby_t *lobby, size_t skipped);
/* Checks the next delivered update, counting bounded receive batches along the way. */
static bool read_update(lobby_t *lobby, uint8_t expected, size_t *retries);

int main(void)
{
    lobby_t lobby = {0};
    bool ok = open_lobby(&lobby);
    if (!ok)
        fputs("Could not fill the UDP lobby on an exclusive port\n", stderr);
    ok = ok && check_updates(&lobby, 1) && check_updates(&lobby, TEST_BATCH);
    for (size_t i = 0; i < TEST_CLIENTS; i++)
        net_destroy(lobby.clients[i]);
    net_destroy(lobby.server);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

static bool open_lobby(lobby_t *lobby)
{
    net_config_t config = {.carrier = NET_UDP, .host = "127.0.0.1"};
    uint16_t port = 0;
    if (net_listen(&lobby->server, &port, &config) != NET_OK)
        return false;
    config.port = port;
    net_t *second = NULL;
    net_status_t status = net_listen(&second, &port, &config);
    net_destroy(second);
    if (status != NET_ERR_IO)
        return false;
    for (size_t i = 0; i < TEST_CLIENTS; i++) {
        net_event_t event = {0};
        if (net_connect(&lobby->clients[i], &config) != NET_OK ||
            net_poll(lobby->clients[i], &event) != NET_OK || event.kind != NET_CONNECTED)
            return false;
        lobby->remote[i] = event.peer;
        if (i == NET_PER_ADDRESS)
            break;
        net_peer_t admitted = {0};
        if (net_send(lobby->clients[i], event.peer, NULL, 0) != NET_OK ||
            !await_player(lobby->server, &admitted))
            return false;
        if (i == 0)
            lobby->first_player = admitted;
        if (net_poll(lobby->server, &event) != NET_OK || event.kind != NET_DATAGRAM)
            return false;
    }
    return true;
}

static void allow_delivery(void)
{
    struct timespec delay = {.tv_nsec = TEST_DELIVERY_NS};
    (void)nanosleep(&delay, NULL);
}

static bool await_player(net_t *server, net_peer_t *peer)
{
    for (size_t i = 0; i < TEST_WAIT_POLLS; i++) {
        net_event_t event = {0};
        net_status_t status = net_poll(server, &event);
        if (status == NET_OK) {
            *peer = event.peer;
            return event.kind == NET_CONNECTED;
        }
        if (status != NET_EMPTY)
            return false;
        allow_delivery();
    }
    return false;
}

static bool check_updates(lobby_t *lobby, size_t skipped)
{
    for (size_t i = 0; i < skipped; i++) {
        if (net_send(lobby->clients[NET_PER_ADDRESS], lobby->remote[NET_PER_ADDRESS],
                     NULL, 0) != NET_OK)
            return false;
    }
    static const uint8_t updates[] = {41, 42};
    for (size_t i = 0; i < sizeof(updates); i++) {
        if (net_send(lobby->clients[0], lobby->remote[0], &updates[i], 1) != NET_OK)
            return false;
    }
    allow_delivery();
    size_t retries = 0;
    for (size_t i = 0; i < sizeof(updates); i++) {
        if (!read_update(lobby, updates[i], &retries)) {
            fprintf(stderr, "Missing UDP update %u after %zu skipped packets\n",
                    (unsigned)updates[i], skipped);
            return false;
        }
    }
    net_event_t event = {0};
    if (net_poll(lobby->server, &event) != NET_EMPTY || (skipped == TEST_BATCH) != (retries > 0))
        return false;
    printf("Delivered both player updates in order after skipping %zu, with %zu retries\n",
           skipped, retries);
    return true;
}

static bool read_update(lobby_t *lobby, uint8_t expected, size_t *retries)
{
    net_event_t event = {0};
    for (size_t i = 0; i <= TEST_BATCH; i++) {
        net_status_t status = net_poll(lobby->server, &event);
        if (status != NET_AGAIN)
            return status == NET_OK && event.kind == NET_DATAGRAM &&
                   event.peer.id == lobby->first_player.id && event.size == 1 &&
                   event.bytes[0] == expected;
        (*retries)++;
    }
    return false;
}
