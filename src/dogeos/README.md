# DogeOS sign-in events

Link `nn3d_dogeos` and include [`nn3d/dogeos.h`](../../include/nn3d/dogeos.h).
The library tracks one attempt per `dogeos_t` on the game thread. The game supplies a host
that runs the wallet UI and communicates with its service. The C library makes no network
calls, signs no messages and stores no credentials.

1. Call `dogeos_init` on caller-owned storage. On a player's request, call `dogeos_begin`
   and pass the returned ID to the host. This ID correlates callbacks within the process.
   It has no authority on the server.
2. On the game thread, pass each host update to `dogeos_report` with its original request
   ID. Zero unused fields and text bytes. Marshal worker results onto this thread before
   reporting them. Keep the full 64-bit ID across a JavaScript boundary.
3. Call `dogeos_poll` in the frame callback until `DOGEOS_EMPTY`. The queue holds at most
   `DOGEOS_QUEUE_CAPACITY` events. Each successful poll returns an owned copy.
4. Cancel a pending attempt with `dogeos_cancel` or end a signed-in session with
   `dogeos_logout`. The host must also cancel the operation or revoke the session on the
   service. Detach callbacks before `dogeos_deinit`.

## Host updates

| Event | Public data | Meaning |
| --- | --- | --- |
| `DOGEOS_PAIRING` | Display code, up to 16 characters | Ask the player to match this code on the approval page. |
| `DOGEOS_CONNECTED` | EVM address and nonzero chain ID | A wallet is connected. The player still needs to sign in. |
| `DOGEOS_SIGNED_IN` | Player ID, up to 64 characters | Report only after the game service verifies the [wallet challenge](https://docs.dogeos.com/en/sdk/guides/sign-in). |
| `DOGEOS_REJECTED`, `DOGEOS_CANCELLED`, `DOGEOS_FAILED` | None | The pending attempt ended. |
| `DOGEOS_EXPIRED` | None | The attempt or session expired. |
| `DOGEOS_SIGNED_OUT` | None | The session ended. |

Pairing and connection are optional. Report progress once in table order. For example, a
desktop host may go directly from pairing to signed in. Closing a request discards unread
progress, including a queued sign-in. Drain the closing event before starting another
attempt. Late results return `DOGEOS_STALE` without changing the new attempt.

Only send public display data. Keep private redemption codes, proofs and session credentials
in the host. Treat all local events as UI state. The service must authorize protected game
actions independently.
