#ifndef NN_SERVER_TEST_H
#define NN_SERVER_TEST_H

#include "nn3d/server.h"
#include "packet_test.h"

enum {
    SERVER_TEST_PROTOCOL = 72,
    SERVER_TEST_VERSION = 1,
    SERVER_TEST_INPUT = 7,
    ROOM_REVERSE = 0,
    ROOM_FORWARD = 1,
    ROOM_COMMIT = 2
};

typedef struct {
    net_t *endpoint;
    handshake_t session;
    uint16_t next;
} server_test_peer_t;

/* Supply deterministic localhost-only admission settings, never a production MAC. */
handshake_server_t server_test_admission(void);

/* Consume CONNECTED on the borrowed client endpoint and send a request. */
void server_test_start(server_test_peer_t *client, net_t *endpoint);

/* Consume a challenge, optionally sending a damaged response before the correct one. */
void server_test_answer(server_test_peer_t *client, bool corrupt);

/* Consume a confirmation. Require a negotiated salt. */
void server_test_open(server_test_peer_t *client);

/* Send one routed frame, optionally with a mismatched session identity. */
void server_test_send(server_test_peer_t *client, bool wrong_salt);

#endif
