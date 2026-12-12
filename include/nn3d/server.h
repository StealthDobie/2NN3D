#ifndef NN_SERVER_H
#define NN_SERVER_H

#include "nn3d/id.h"
#include "nn3d/net.h"
#include "nn3d/timestep.h"

typedef enum {
    SERVER_OK = 0,
    SERVER_LIMIT,
    SERVER_FULL,
    SERVER_ERR_ARG,
    SERVER_ERR_PEER,
    SERVER_ERR_GENERATION,
    SERVER_ERR_SEND,
    SERVER_ERR_POLL
} server_status_t;

/* Transport and game data are borrowed for the lifetime of this session. */
typedef struct {
    nn_ref_t ref;
    net_t *endpoint;
    net_peer_t peer;
    size_t room;
    void *data;
} server_client_t;

typedef enum { SERVER_JOIN, SERVER_MESSAGE, SERVER_LEAVE, SERVER_TICK } server_kind_t;
typedef struct {
    server_kind_t kind;
    uint64_t tick;
    server_client_t client; /* Snapshot for all events except SERVER_TICK. */
    bool timed_out;         /* SERVER_LEAVE only. */
    const uint8_t *bytes;   /* SERVER_MESSAGE only, borrowed during the callback. */
    size_t size;
} server_event_t;

/* Callbacks are synchronous. They may resolve handles and broadcast, but must not
 * advance or reinitialize the server. Only SERVER_TICK may kick a client,
 * which delivers its leave callback synchronously. */
typedef struct {
    timestep_cfg_t timestep;
    size_t capacity; /* 1 through NET_MAX_PEERS */
    size_t messages_per_client, messages_per_tick; /* Both positive. */
    uint64_t idle_ticks; /* Zero disables the timeout. */
    void (*event)(void *context, const server_event_t *event);
    void *context;
    /* Optional poll phase after budgets reset and before idle expiry. May feed
     * server_receive. Return false to abort the run on a transport error. */
    bool (*poll_tick)(void *context);
} server_cfg_t;

typedef struct {
    server_client_t client;
    uint64_t last_message;
    size_t messages;
} server_slot_t;

/* Caller-owned, single-threaded storage. Treat fields as read-only after init. */
typedef struct {
    server_cfg_t cfg;
    timestep_t clock;
    uint64_t tick, overruns;
    float worst_frame_s;
    size_t messages;
    server_slot_t slots[NET_MAX_PEERS];
} server_t;

/* Initializes an empty table and clock. Reinitialization invalidates all references
 * without emitting leave events. No endpoints or game data are destroyed. */
server_status_t server_init(server_t *server, server_cfg_t cfg);

/* Feed elapsed seconds from a monotonic or virtual clock. Emits one SERVER_TICK per
 * fixed step after expiring idle sessions and renewing message budgets. An overrun
 * is a frame clamped by max_frame_s or with more whole steps due than max_steps.
 * worst_frame_s measures the longest supplied interval, including dropped time.
 *
 * Keep an input_t per client. Apply validated messages through input_script_axis and
 * input_script_press. On SERVER_TICK run control_drive for each player, then one
 * physics_step per world using timestep.step_s. No renderer is needed. Use a separate
 * server_t for each independently paced set of rooms. */
server_status_t server_advance(server_t *server, float elapsed_s);

/* Feed events from net_poll. Only NET_CONNECTED uses room and data. Refused joins
 * return SERVER_FULL, duplicate or unknown peers return SERVER_ERR_PEER. SERVER_LIMIT
 * drops a message without refreshing idle time. To reserve each client's full allowance,
 * set messages_per_tick to at least capacity times messages_per_client. These limits
 * bound deliveries to the game. Bound polling separately at the caller.
 * Expiry and leave remove only the session. The caller owns transport disconnects. */
server_status_t server_receive(server_t *server, net_t *endpoint, const net_event_t *event,
                               size_t room, void *data);

/* Copies one live session. A stale or foreign handle returns SERVER_ERR_PEER. */
server_status_t server_resolve(const server_t *server, server_client_t *out, nn_ref_t ref);

/* Removes one live session and emits SERVER_LEAVE exactly once. */
server_status_t server_leave(server_t *server, nn_ref_t ref);

/* Sends a caller-encoded reason, removes the session and starts disconnect.
 * A failed notification still removes the session and returns SERVER_ERR_SEND.
 * As with net_send, enqueue success does not guarantee receipt. */
server_status_t server_kick(server_t *server, nn_ref_t ref, const uint8_t *reason, size_t size);

/* Attempts every recipient in room. Reports the number of successful net_send calls
 * and returns SERVER_ERR_SEND if any call dropped the packet or failed. */
server_status_t server_broadcast(const server_t *server, size_t *out_sent, size_t room,
                                 const uint8_t *bytes, size_t size);

#endif /* NN_SERVER_H */
