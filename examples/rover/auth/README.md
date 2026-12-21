# Rover sign-in service

This optional Node service verifies [DogeOS wallet sign-in](https://docs.dogeos.com/en/sdk/guides/sign-in)
for a browser or a paired desktop. It accepts EVM externally owned accounts (EOAs) on
[DogeOS Chikyū](https://docs.dogeos.com/en/developers/developer-quickstart) (chain 6281971).
It uses viem to generate [SIWE](https://eips.ethereum.org/EIPS/eip-4361) messages and check
ERC-191 signatures locally. Contract accounts and other chains are unsupported.

The game service owns challenges and session authorization. The web page owns the SDK and
wallet UI. A native adapter owns its private pairing code and bearer token. Only the public
pairing code, connected account, chain and verified player ID belong in
[game events](../../../src/dogeos/README.md). A local event cannot authorize a game action.
The offline Rover fixture runs independently of this service.

## Run locally

Use Node.js 24.2 or newer, npm and OpenSSL 3. From this directory run

```sh
npm ci --ignore-scripts
npm test
```

The tests start a loopback HTTPS server, trust a disposable certificate, sign with test
accounts and exercise both flows without an SDK account, RPC endpoint or funds.

To run the API with your own development certificate, keep both files outside the checkout.

```sh
export ROVER_ORIGIN=https://localhost:8443
export ROVER_CERT=/absolute/path/to/localhost-cert.pem
export ROVER_KEY=/absolute/path/to/localhost-key.pem
npm start
```

The listener binds to 127.0.0.1 on `ROVER_PORT` (default 8443). Set `ROVER_ORIGIN` to the
canonical public HTTPS origin, including a non-default port, with no trailing slash. The API
serves only `/auth/`. For a Sandbox client, register the page origin with DogeOS, serve the game
at `/rover.html` and the approval UI at `/pair` on that origin, and route `/auth/` to this
listener over verified TLS. Preserve the external Host and Origin headers. Disable request
and response body, Cookie, Set-Cookie and Authorization logging throughout the path.
Do not use the test accounts for a real wallet.

## Wire format

All routes are HTTPS POST with an `application/json` object of at most 4096 bytes.
Use `{}` for an empty body. Keep secrets and signatures out of URLs. Responses are
non-cacheable JSON. Times named `expiresAt` are Unix milliseconds. Poll intervals
and `Retry-After` are seconds. Successful requests return 200 unless specified below.

In the tables, **account** means the two top-level fields `address` (EVM address) and
`chainId` (number 6281971). **Player** means those fields plus `playerId` and `expiresAt`.
The ID is a stable base64url SHA-256 digest of `rover:` and the lowercase address.
It is public and linkable to the account.

### Browser

Use same-origin requests with the exact configured Origin and the browser's cookie jar.
The service sets a Secure, HttpOnly, SameSite=Strict `__Host-rover` cookie. A new challenge
replaces the current attempt or session in that browser, including across tabs. Serialize
these requests. Re-read the connected account and chain after each wallet or network wait.
On disconnect or change, stop the flow, call logout and discard the old UI state.

| Route | JSON fields | Result |
| --- | --- | --- |
| `/auth/challenge` | account | `message`, `expiresAt` and a fresh challenge cookie |
| `/auth/verify` | account, `message`, `signature` | Player and a rotated session cookie |
| `/auth/session` | account | Player, or 401 with revocation if the account or chain changed |
| `/auth/logout` | none | Revokes the cookie's session or pending challenge and clears the cookie |

Pass the complete returned text to `useAccount().signMessage({ message })`. Submit that
same string and the 65-byte, hex-prefixed signature. The server binds the random nonce to
the account, chain, HTTPS authority, URI, statement, issue time and expiry. Only the browser
with the matching challenge cookie can finish. An invalid proof consumes the attempt.
Cancel or log out on wallet refusal. Keep the session cookie out of JavaScript and Wasm.

### Desktop pairing

This flow uses the [two-code device pattern](https://www.rfc-editor.org/rfc/rfc8628.html).
Native requests omit Origin, browser fetch metadata and cookies. After start, send the
credential in `Authorization: Bearer <value>` over a connection that verifies the certificate
and hostname. Disable redirects.

| Native route | Bearer credential | Result |
| --- | --- | --- |
| `/auth/desktop/start` | none | `code`, `deviceCode`, `expiresAt`, `interval` |
| `/auth/desktop/redeem` | private `deviceCode` | 202 pending with `Retry-After`, or Player and a new `token` exactly once |
| `/auth/desktop/cancel` | private `deviceCode` | Invalidates the pending or approved pairing and its browser attempt |
| `/auth/desktop/session` | session `token` | Player |
| `/auth/desktop/logout` | session `token` | Revokes this session |

All native bodies are `{}`. Show only `code` in the game. Open the fixed `/pair` page with
no query string. Have the player type the code from their own desktop. The approval page
uses the browser cookie rules above and these calls in order.

1. POST `/auth/challenge` with account and `code` to claim the pairing. Check the desktop
   code in the wallet prompt. The statement and signed URI are specific to desktop pairing.
2. POST `/auth/verify` with account, `message` and `signature`. This returns the account,
   `code` and `expiresAt` for review. Neither client has received a game session yet.
3. Show Rover, the verified account and the code together. Warn against approving a code
   sent by another person. Only after explicit confirmation, POST `/auth/approve` with the
   current account and `code`. To refuse before or after signing, POST `/auth/deny` with
   `code`. Both return a `status` of `approved` or `denied` and clear the cookie.

Wait at least `interval` (5 seconds) before the first poll and between polls. A private
code is a bearer secret. The first successful redemption consumes it. If the response is
lost, start again. Delete the secret on every terminal result.

## Errors and limits

Errors contain only an `error` string. A 400 indicates an invalid request, 401 an invalid
proof, changed account or missing session, 403 a refused request or denied pairing, and
410 an expired, unknown, claimed or consumed code. On 429 wait for `Retry-After`. A 503
means the in-memory capacity was reached. The service allows 60 calls per minute per
socket peer, including at most 10 challenge or pairing starts. Forwarded IP headers
are ignored. Clients behind one proxy share its budget.

Challenges last up to two minutes including browser review. Pairings last up to five
minutes, and sessions last one hour. The server keeps bounded state in one process,
indexes opaque credentials by digest and consumes grants synchronously. Restarting
revokes everything. Multiple replicas require a shared atomic store and rate limiter.
