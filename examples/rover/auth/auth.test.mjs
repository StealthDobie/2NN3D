import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { once } from 'node:events';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { request } from 'node:https';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { afterEach, beforeEach, test } from 'node:test';
import { privateKeyToAccount } from 'viem/accounts';
import { parseSiweMessage } from 'viem/siwe';
import { roverServer } from './server.mjs';
import { createService } from './service.mjs';

const site = new URL('https://game.example');
const wallet = privateKeyToAccount('0x' + '11'.repeat(32));
const other = privateKeyToAccount('0x' + '22'.repeat(32));
const account = { address: wallet.address, chainId: 6281971 };
const start = '/auth/desktop/start';
const redeem = '/auth/desktop/redeem';

function disposableTLS() {
  const dir = mkdtempSync(join(tmpdir(), 'rover-'));
  try {
    execFileSync('openssl', [
      'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
      '-subj', '/CN=game.example', '-addext', 'subjectAltName=DNS:game.example', '-days', '1',
      '-keyout', 'key.pem', '-out', 'cert.pem',
    ], { cwd: dir, stdio: 'ignore' });
    return { key: readFileSync(join(dir, 'key.pem')), cert: readFileSync(join(dir, 'cert.pem')) };
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
}

const tls = disposableTLS();
let server, now;
beforeEach(async () => {
  now = Date.UTC(2026, 0, 1);
  server = roverServer({ origin: site.origin, ...tls, clock: () => now });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
});

afterEach(async () => {
  server.close();
  await once(server, 'close');
});

async function post(path, { body = {}, cookie, token, headers, status = 200, raw } = {}) {
  const native = path.startsWith('/auth/desktop/');
  const req = request({
    hostname: '127.0.0.1', port: server.address().port, servername: site.hostname,
    method: 'POST', path, ca: tls.cert, agent: false,
    headers: {
      Host: site.host, 'Content-Type': 'application/json',
      ...(!native && { Origin: site.origin }), ...(cookie && { Cookie: cookie }),
      ...(token && { Authorization: 'Bearer ' + token }), ...headers,
    },
  });
  req.end(raw ?? JSON.stringify(body));
  const [res] = await once(req, 'response');
  let text = '';
  for await (const chunk of res) text += chunk;
  const data = JSON.parse(text);
  const expected = Array.isArray(status) ? status : [status];
  assert.ok(expected.includes(res.statusCode), path + ' returned ' + res.statusCode);
  assert.equal(res.headers['cache-control'], 'no-store');
  assert.equal(res.headers.location, undefined);
  assert.equal(res.headers['access-control-allow-origin'], undefined);
  const issued = res.headers['set-cookie']?.[0];
  if (issued) {
    assert.ok(!native && issued.startsWith('__Host-rover='));
    assert.ok(issued.endsWith('; Secure; HttpOnly; SameSite=Strict; Path=/'));
  }
  if (res.statusCode >= 400) {
    assert.deepEqual(Object.keys(data), ['error']);
    assert.match(data.error, /^[a-z_]+$/);
  }
  return { status: res.statusCode, data, cookie: issued?.split(';')[0], retry: Number(res.headers['retry-after']) };
}

async function challenge(code, cookie) {
  return post('/auth/challenge', { body: { ...account, code }, cookie });
}

async function proof(attempt, signer = wallet) {
  const { message } = attempt.data;
  return { ...account, message, signature: await signer.signMessage({ message }) };
}

async function login() {
  const attempt = await challenge();
  return post('/auth/verify', { cookie: attempt.cookie, body: await proof(attempt) });
}

async function review(code) {
  const attempt = await challenge(code);
  const { cookie } = attempt;
  const message = parseSiweMessage(attempt.data.message);
  assert.ok(message.statement.includes(code));
  assert.equal(message.uri, site.origin + '/pair');
  const verified = await post('/auth/verify', { cookie, body: await proof(attempt) });
  assert.equal(verified.data.code, code);
  assert.equal(verified.data.address, account.address);
  assert.equal(verified.data.token, undefined);
  assert.equal(verified.data.playerId, undefined);
  return cookie;
}

test('server issues a scoped SIWE message and rotates the browser cookie on sign-in', async () => {
  const attempt = await challenge();
  const message = parseSiweMessage(attempt.data.message);
  assert.equal(message.scheme, 'https');
  assert.equal(message.domain, site.host);
  assert.equal(message.uri, site.origin + '/rover.html');
  assert.equal(message.statement, 'Sign in to Rover in this browser.');
  assert.equal(message.chainId, account.chainId);
  assert.equal(message.address, account.address);
  assert.equal(message.version, '1');
  assert.match(message.nonce, /^[a-f0-9]{48}$/);
  assert.equal(message.issuedAt.getTime(), now);
  assert.equal(message.expirationTime.getTime(), now + 120_000);
  const body = await proof(attempt);
  await post('/auth/verify', {
    cookie: attempt.cookie, body, headers: { Origin: 'https://other.example' }, status: 403,
  });
  const otherBrowser = await challenge();
  await post('/auth/verify', { cookie: otherBrowser.cookie, body, status: 401 });
  const signed = await post('/auth/verify', { cookie: attempt.cookie, body });
  assert.ok(signed.cookie && signed.cookie !== attempt.cookie);
  assert.match(signed.data.playerId, /^[a-zA-Z0-9_-]{1,64}$/);
  assert.equal(signed.data.token, undefined);
  await post('/auth/verify', { cookie: attempt.cookie, body, status: 401 });
  const check = await post('/auth/session', { cookie: signed.cookie, body: account });
  assert.deepEqual(check.data, signed.data);
  await post('/auth/logout', { cookie: signed.cookie });
  await post('/auth/session', { cookie: signed.cookie, body: account, status: 401 });
  assert.equal((await login()).data.playerId, signed.data.playerId);
});

test('wrong signer, changed message, wrong account or chain never grants a session', async () => {
  for (const change of [
    { address: other.address }, { chainId: 1 }, { signature: '0x' + '00'.repeat(65) },
    { signature: 'bad' }, { message: 'invalid' },
  ]) {
    const attempt = await challenge();
    const body = { ...await proof(attempt), ...change };
    await post('/auth/verify', { cookie: attempt.cookie, body, status: 401 });
    await post('/auth/verify', { cookie: attempt.cookie, body: await proof(attempt), status: 401 });
  }
  const attempt = await challenge();
  await post('/auth/verify', { cookie: attempt.cookie, body: await proof(attempt, other), status: 401 });
  const altered = await challenge();
  const message = altered.data.message.replace('/rover.html', '/pair');
  const signature = await wallet.signMessage({ message });
  await post('/auth/verify', {
    cookie: altered.cookie, body: { ...account, message, signature }, status: 401,
  });
});

test('account changes, new challenges, expiry and logout invalidate old credentials', async () => {
  const a = await login();
  await post('/auth/session', {
    cookie: a.cookie, body: { ...account, address: other.address }, status: 401,
  });
  await post('/auth/session', { cookie: a.cookie, body: account, status: 401 });
  const b = await login();
  const attempt = await challenge(undefined, b.cookie);
  await post('/auth/session', { cookie: b.cookie, body: account, status: 401 });
  const body = await proof(attempt);
  now = attempt.data.expiresAt;
  await post('/auth/verify', { cookie: attempt.cookie, body, status: 401 });
  const c = await login();
  now = c.data.expiresAt;
  await post('/auth/session', { cookie: c.cookie, body: account, status: 401 });
  const cancelled = await challenge();
  await post('/auth/logout', { cookie: cancelled.cookie });
  await post('/auth/verify', { cookie: cancelled.cookie, body: await proof(cancelled), status: 401 });
});

// Start both operations in the same turn so the second runs at the crypto await point.
test('one verification wins, and cancellation or expiry during verification wins over proof', async () => {
  const dispatch = createService(site, () => now);
  for (const race of ['verify', 'cancel', 'expire']) {
    const attempt = dispatch('/auth/challenge', null, account);
    const body = await proof(attempt);
    const first = dispatch('/auth/verify', attempt.cookie, body);
    if (race === 'verify') {
      const second = dispatch('/auth/verify', attempt.cookie, body);
      const results = await Promise.allSettled([first, second]);
      assert.equal(results.filter(r => r.status === 'fulfilled').length, 1);
      assert.equal(results.find(r => r.status === 'rejected').reason.status, 401);
    } else {
      if (race === 'cancel') dispatch('/auth/logout', attempt.cookie, {});
      else now = attempt.data.expiresAt;
      await assert.rejects(first, { status: 401 });
    }
  }
});

test('a matching browser approves the desktop, and only one redemption succeeds', async () => {
  const { code, deviceCode: token, interval } = (await post(start)).data;
  assert.match(code, /^[A-Z2-9]{5}-[A-Z2-9]{5}$/);
  assert.match(token, /^[\w-]{43}$/);
  const cookie = await review(code);
  const body = { code, ...account };
  await post('/auth/session', { cookie, body: account, status: 401 });
  await post('/auth/approve', { body, status: 401 });
  await post('/auth/approve', { cookie, body: { ...body, code: 'OTHER' }, status: 410 });
  const early = await post(redeem, { token, status: 429 });
  assert.equal(early.retry, interval);
  now += interval * 1000;
  const pending = await post(redeem, { token, status: 202 });
  assert.equal(pending.data.status, 'pending');
  assert.equal(pending.retry, interval);
  await post('/auth/approve', { cookie, body });
  await post('/auth/approve', { cookie, body, status: 401 });
  await post(redeem, { token: code, status: 401 });
  await post(redeem, { token: 'A'.repeat(43), status: 410 });
  now += interval * 1000;

  // Accept either arrival order, without retrying an assertion failure.
  const attempts = await Promise.all([
    post(redeem, { token, status: [200, 410] }),
    post(redeem, { token, status: [200, 410] }),
  ]);
  assert.deepEqual(attempts.map(r => r.status).sort(), [200, 410]);
  const session = attempts.find(r => r.status === 200).data;
  assert.ok(session.token && session.token !== token);
  await post(redeem, { token, status: 410 });
  const web = await login();
  assert.equal(session.playerId, web.data.playerId);
  const live = await post('/auth/desktop/session', { token: session.token });
  assert.equal(live.data.playerId, web.data.playerId);
  assert.equal(live.data.token, undefined);
  await post('/auth/desktop/session', { token: web.cookie.split('=')[1], status: 401 });
  await post('/auth/logout', { cookie: '__Host-rover=' + session.token, status: 401 });
  await post('/auth/desktop/logout', { token: session.token });
  await post('/auth/desktop/session', { token: session.token, status: 401 });
  await post('/auth/session', { cookie: web.cookie, body: account });
});

test('a display code cannot be claimed twice, approved before proof or used after denial', async () => {
  const { code, deviceCode: token } = (await post(start)).data;
  await post('/auth/challenge', { body: { ...account, code: 'wrong' }, status: 410 });
  const attempt = await challenge(code);
  assert.ok(!attempt.data.message.includes(token));
  await post('/auth/challenge', { body: { ...account, code }, status: 410 });
  await post('/auth/approve', { cookie: attempt.cookie, body: { code, ...account }, status: 401 });
  await post('/auth/deny', { cookie: attempt.cookie, body: { code } });
  await post('/auth/verify', { cookie: attempt.cookie, body: await proof(attempt), status: 401 });
  now += 5000;
  await post(redeem, { token, status: 403 });
  await post(redeem, { token, status: 410 });
});

test('desktop cancellation, changed approval account and pairing expiry invalidate grants', async () => {
  for (const action of ['cancel', 'switch', 'expire']) {
    const { code, deviceCode: token, expiresAt } = (await post(start)).data;
    const cookie = await review(code);
    const body = { ...account, code };
    if (action === 'cancel') {
      await post('/auth/desktop/cancel', { token });
      await post('/auth/approve', { cookie, body, status: 401 });
    } else if (action === 'switch') {
      await post('/auth/approve', { cookie, body: { ...body, address: other.address }, status: 401 });
    } else {
      await post('/auth/approve', { cookie, body });
      now = expiresAt;
    }
    now += 5000;
    await post(redeem, { token, status: action === 'switch' ? 403 : 410 });
  }
});

test('only the configured HTTPS origin can use cookies and only native clients can poll', async () => {
  assert.throws(() => roverServer({ ...tls, origin: 'http://game.example' }), /HTTPS/);
  assert.throws(() => roverServer({ ...tls, origin: 'https://game.example/path' }), /HTTPS/);
  const path = '/auth/challenge';
  for (const headers of [{ Origin: 'https://other.example' }, { Host: 'other.example' }]) {
    await post(path, { body: account, headers, status: 403 });
  }
  await post(start, { headers: { Origin: site.origin }, status: 403 });
  await post(start, { cookie: 'example=1', status: 403 });
  await post(path, { body: { ...account, chainId: 1 }, status: 400 });
  await post(path, { body: { ...account, address: '0x' + '00'.repeat(20) }, status: 400 });
  await post(path, { headers: { 'Content-Type': 'text/plain' }, status: 415 });
  await post(path + '?key=example', { body: account, status: 404 });
  await post(path, { raw: '{', status: 400 });
  await post(path, { raw: 'x'.repeat(4097), status: 413 });
});

test('pairing guesses count against an address budget even when forwarded IPs vary', async () => {
  for (let n = 0; n < 10; ++n) {
    await post('/auth/challenge', {
      body: { ...account, code: 'wrong' }, headers: { 'X-Forwarded-For': '192.0.2.' + n }, status: 410,
    });
  }
  assert.equal((await post(start, { status: 429 })).retry, 60);
  now += 60_000;
  await post(start);
});

test('challenge timeout closes the pairing as expired, even during browser review', async () => {
  for (const verified of [false, true]) {
    const { code, deviceCode: token } = (await post(start)).data;
    const attempt = await challenge(code);
    const { cookie } = attempt;
    if (verified) await post('/auth/verify', { cookie, body: await proof(attempt) });
    now = attempt.data.expiresAt;
    await post(redeem, { token, status: 410 });
    await post('/auth/approve', { cookie, body: { ...account, code }, status: 401 });
  }
});

test('a desktop can cancel after approval and a redeemed session expires on the server', async () => {
  for (const cancel of [true, false]) {
    const { code, deviceCode: token } = (await post(start)).data;
    const cookie = await review(code);
    await post('/auth/approve', { cookie, body: { ...account, code } });
    if (cancel) await post('/auth/desktop/cancel', { token });
    now += 5000;
    const result = await post(redeem, { token, status: cancel ? 410 : 200 });
    if (!cancel) {
      now = result.data.expiresAt;
      await post('/auth/desktop/session', { token: result.data.token, status: 401 });
    }
  }
});
