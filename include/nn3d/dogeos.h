#ifndef NN_DOGEOS_H
#define NN_DOGEOS_H

#include <stddef.h>
#include <stdint.h>

enum {
    DOGEOS_CODE_MAX = 16,
    DOGEOS_ADDRESS_CHARS = 42,
    DOGEOS_PLAYER_MAX = 64,
    DOGEOS_TEXT_BYTES = DOGEOS_PLAYER_MAX + 1,
    DOGEOS_QUEUE_CAPACITY = 3 /* At most one pairing, connection and sign-in per request. */
};

typedef enum {
    DOGEOS_OK = 0,
    DOGEOS_EMPTY,
    DOGEOS_BUSY,
    DOGEOS_STALE,
    DOGEOS_ERR_ARG,
    DOGEOS_ERR_STATE,
    DOGEOS_ERR_EXHAUSTED
} dogeos_status_t;

/* Progress runs from PENDING through SIGNED_IN in increasing order. The remaining
 * events close the request. The host can skip intermediate progress notifications. */
typedef enum {
    DOGEOS_INACTIVE = 0,
    DOGEOS_IDLE,
    DOGEOS_PENDING,
    DOGEOS_PAIRING,
    DOGEOS_CONNECTED,
    DOGEOS_SIGNED_IN,
    DOGEOS_REJECTED,
    DOGEOS_CANCELLED,
    DOGEOS_EXPIRED,
    DOGEOS_FAILED,
    DOGEOS_SIGNED_OUT
} dogeos_kind_t;

/* Public display data only. PAIRING carries a code, CONNECTED an EVM address with a
 * nonzero chain, SIGNED_IN a player identifier. Zero all unused fields and text bytes.
 * Codes and player identifiers use ASCII letters, digits, hyphens and underscores. */
typedef struct {
    uint64_t request;
    dogeos_kind_t kind;
    uint32_t chain;
    char text[DOGEOS_TEXT_BYTES];
} dogeos_event_t;

/* Caller-owned. Use on the game thread only. Leave fields to this module.
 * An active request survives sign-in until logout or expiry. */
typedef struct {
    uint64_t request;
    dogeos_kind_t phase;
    size_t count;
    dogeos_event_t events[DOGEOS_QUEUE_CAPACITY];
} dogeos_t;

/* Initialize required caller storage. NULL returns DOGEOS_ERR_ARG. */
dogeos_status_t dogeos_init(dogeos_t *session);

/* Detach host callbacks before clearing caller storage. NULL is harmless. */
void dogeos_deinit(dogeos_t *session);

/* Reserve a request for the host to start. Both pointers are required. Returns BUSY until
 * the previous request ends and its last event is read, ERR_STATE after deinit, or
 * ERR_EXHAUSTED if IDs run out. The output is unchanged on failure. */
dogeos_status_t dogeos_begin(dogeos_t *session, uint64_t *out_request);

/* Copy one required host update. The host reports SIGNED_IN only after server verification.
 * Invalid data gives ERR_ARG, a different or closed request gives STALE, an out-of-order
 * update gives ERR_STATE. Closing a request replaces unread progress with its final event. */
dogeos_status_t dogeos_report(dogeos_t *session, const dogeos_event_t *event);

/* Cancel a pending request locally. Stop the host operation separately. A NULL session or
 * zero ID gives ERR_ARG, a different ID gives STALE, a signed-in session gives ERR_STATE. */
dogeos_status_t dogeos_cancel(dogeos_t *session, uint64_t request);

/* Clear a signed-in session locally. Revoke the server session separately. A NULL session
 * or zero ID gives ERR_ARG, a different ID gives STALE, a pending request gives ERR_STATE. */
dogeos_status_t dogeos_logout(dogeos_t *session, uint64_t request);

/* Copy the oldest event to required caller storage. Returns ERR_ARG on NULL, ERR_STATE
 * after deinit or EMPTY when drained. Leaves the output unchanged unless successful. */
dogeos_status_t dogeos_poll(dogeos_t *session, dogeos_event_t *out);

#endif /* NN_DOGEOS_H */
