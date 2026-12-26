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
   `DOGEOS_QUEUE_CAPACITY` events. Each successful poll returns an owned copy. Use
   `dogeos_current` to read the latest phase, request ID and public data independently
   of the queue. Closing a request returns the session to idle immediately. After
   `dogeos_deinit` the query returns an inactive snapshot.
4. Cancel a pending attempt with `dogeos_cancel` or end a signed-in session with
   `dogeos_logout`. The host must also cancel the operation or revoke the session on the
   service. Stop delivering updates before `dogeos_deinit`.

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
attempt. A different nonzero request ID returns `DOGEOS_STALE` before payload validation
and leaves the new attempt unchanged.

Only send public display data. Keep private redemption codes, proofs and session credentials
in the host. Treat all local events as UI state. The service must authorize protected game
actions independently.

## Browser host

For Emscripten, link `nn3d_dogeos_web` and include
[`nn3d/dogeos_web.h`](../../include/nn3d/dogeos_web.h). The
[shared page](../../services/dogeos/web/README.md) installs the host before loading
the game script. Call `dogeos_web_init` on stable caller storage during startup.
A missing host returns `DOGEOS_UNAVAILABLE` so the game can continue without a wallet.
On success, poll the session each frame, including while paused. Call
`dogeos_web_deinit` before freeing or moving it.

The page starts requests from user gestures. It keeps each 64-bit request ID inside
a closure, copies public fields synchronously through the Wasm stack and rejects stale
callbacks after detach. Only one session can be bound per module. Use the panel to
cancel or sign out so the service also receives the revocation request.

## Offline fixture

Use a `dogeos_fixture_t` to exercise the same game UI without a wallet or service.
Call `dogeos_fixture_init` with a `dogeos_fixture_config_t` containing a display code,
address, chain ID and player ID. The fixture copies the values. Pass `&fixture.session`
to `dogeos_poll` and `dogeos_current` as above.

Call `dogeos_fixture_step` with one action at a time.

| Action | Result |
| --- | --- |
| `DOGEOS_FIXTURE_ADVANCE` | Show the code, connect, simulate sign-in and log out on successive calls. |
| `DOGEOS_FIXTURE_DECLINE` | Decline sign-in while connected. |
| `DOGEOS_FIXTURE_CANCEL` | Cancel before sign-in. |
| `DOGEOS_FIXTURE_EXPIRE` | Expire the attempt or signed-in session. |

An unavailable action returns `DOGEOS_UNAVAILABLE` and leaves the session unchanged.
Drain a closing event before advancing again. Call `dogeos_fixture_deinit` when done.

Every event and live snapshot from the fixture has `fixture` set, including the idle
snapshot after logout. A regular host leaves this field clear. The flag identifies
simulation for display and testing. Only the service can authorize a player.
