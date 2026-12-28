// Drive the real C adapter over loopback TLS. No wallet, npm packages or global trust changes.
import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
import { randomBytes } from 'node:crypto';
import { once } from 'node:events';
import { mkdtemp, readFile, rm } from 'node:fs/promises';
import { createServer } from 'node:https';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

const [, , program, openssl] = process.argv;
const tmp = await mkdtemp(join(tmpdir(), 'nn3d-https-'));
const secret = () => randomBytes(32).toString('base64url');

async function certificate(name, san) {
  const file = join(tmp, name + '.pem');
  const key = file + '.key';
  execFileSync(openssl, ['req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1',
    '-subj', '/CN=localhost', '-addext', 'subjectAltName=' + san,
    '-keyout', key, '-out', file], { stdio: 'ignore' });
  return { file, key: await readFile(key), cert: await readFile(file) };
}

async function run(tls, name, scenario, expected) {
  const device = secret();
  const token = secret();
  const replacement = secret();
  const session = {
    address: '0x' + '1'.repeat(40), chainId: 1, token,
    playerId: 'abcdefghijklmnopqrstuvwxyz0123456789ABCDEFG',
    expiresInMs: name === 'session-expiry' ? 400 : 3600000,
  };
  const routes = [];
  let client, start, poll, output = '', connections = 0;
  const server = createServer(tls, async (req, res) => {
    // Boolean checks keep Node assertion diagnostics free of raw headers and bodies.
    assert.ok(req.method === 'POST' && req.headers['content-type'] === 'application/json');
    assert.ok(!req.headers.origin && !req.headers.cookie && !req.headers['sec-fetch-site']);
    assert.ok(req.url.startsWith('/auth/desktop/'));
    const route = req.url.slice('/auth/desktop/'.length);
    assert.ok(['start', 'redeem', 'cancel', 'logout'].includes(route));
    const second = name === 'replace' && routes.length >= 2;
    const credential = route === 'logout' ? token : second ? replacement : device;
    const auth = route === 'start' ? undefined : 'Bearer ' + credential;
    assert.ok(req.headers.authorization === auth);
    let body = '';
    for await (const chunk of req) body += chunk;
    assert.ok(body === '{}');
    routes.push(route);
    function send(status, data, headers = {}) {
      res.writeHead(status, { 'Content-Type': 'application/json', ...headers });
      res.end(JSON.stringify(data));
    }
    if ((name === 'replace' && !second && route === 'start') ||
        (name === 'late' && route === 'redeem')) {
      client.stdin.write('S');
      await once(client.stdout, 'data');
    }
    if (route === 'start') {
      if (name === 'redirect') return send(307, {}, { Location: '/auth/desktop/start' });
      if (name === 'oversize') return send(200, { data: 'x'.repeat(5000) });
      start = performance.now();
      return send(200, {
        code: name === 'bad-code' ? 'BAD' : 'ABCDE-FG234', deviceCode: credential,
        expiresInMs: name === 'timeout' ? 400 : 15000, interval: 1,
        page: 'https://unrelated.invalid/',
      });
    }
    if (route !== 'redeem') return send(200, {});
    const now = performance.now();
    assert.ok(now - (poll ?? start) >= (poll ? 2000 : 1000) - 20, 'early redemption');
    poll = now;
    if (name === 'deny') return send(403, { error: 'denied' });
    if (name === 'replay') return send(410, { error: 'invalid_pair' });
    if (name === 'lost') return res.destroy(); // Never replay a possibly consumed grant.
    if (name === 'success') {
      if (routes.length === 2) return send(202, { status: 'pending' }, { 'Retry-After': '2' });
      if (routes.length === 3) return send(429, { error: 'slow_down' }, { 'Retry-After': '2' });
    }
    if (name === 'wrong-chain') session.chainId++;
    if (name === 'missing-address') delete session.address;
    if (name === 'echo') session.playerId = device;
    send(200, session);
  });
  server.on('connection', () => ++connections);
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  try {
    const origin = 'https://127.0.0.1:' + server.address().port;
    client = spawn(program, [origin, tls.file, scenario], {
      timeout: 15000, env: { ...process.env, NO_PROXY: '*', no_proxy: '*' },
    });
    for (const stream of [client.stdout, client.stderr]) {
      stream.on('data', chunk => { output += chunk; });
    }
    const [code] = await once(client, 'close');
    for (const value of [device, token, replacement]) assert.ok(!output.includes(value));
    assert.equal(code, 0, name + ' ' + output);
    assert.deepEqual(routes, expected.split(' ').filter(Boolean), name);
    if (!expected) assert.ok(connections > 0, 'expected TLS refusal before any HTTP request');
    console.log('passed', name);
  } finally {
    server.close();
    server.closeAllConnections();
  }
}

try {
  const valid = await certificate('site', 'IP:127.0.0.1');
  const wrongHost = await certificate('other', 'DNS:localhost');
  await run(valid, 'untrusted', 'untrusted', '');
  await run(wrongHost, 'hostname', 'failure', '');
  await run(valid, 'redirect', 'failure', 'start');
  await run(valid, 'oversize', 'failure', 'start');
  await run(valid, 'bad-code', 'failure', 'start cancel');
  await run(valid, 'replace', 'replace', 'start cancel start cancel');
  await run(valid, 'shutdown', 'shutdown', 'start cancel');
  await run(valid, 'timeout', 'timeout', 'start cancel');
  await run(valid, 'deny', 'deny', 'start redeem');
  await run(valid, 'replay', 'expired', 'start redeem');
  await run(valid, 'late', 'late', 'start redeem logout');
  await run(valid, 'lost', 'invalid', 'start redeem cancel');
  await run(valid, 'echo', 'invalid', 'start redeem logout');
  await run(valid, 'wrong-chain', 'invalid', 'start redeem logout');
  await run(valid, 'missing-address', 'invalid', 'start redeem logout');
  await run(valid, 'session-expiry', 'session-expiry', 'start redeem logout');
  await run(valid, 'success', 'success', 'start redeem redeem redeem logout');
} finally {
  await rm(tmp, { recursive: true, force: true });
}
