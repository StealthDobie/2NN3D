import { readFileSync } from 'node:fs';
import { createServer } from 'node:https';
import { createService, Failure } from './service.mjs';

const COOKIE = '__Host-rover';
const MAX_BYTES = 4096;
const WINDOW = 60_000;

function limiter(clock) {
  const clients = new Map();
  return (ip, path) => {
    const now = clock();
    for (const [peer, entry] of clients) {
      if (entry.until <= now) clients.delete(peer);
    }
    let entry = clients.get(ip);
    if (!entry) {
      if (clients.size >= 4096) throw new Failure(503, 'busy');
      entry = { until: now + WINDOW, requests: 0, starts: 0 };
      clients.set(ip, entry);
    }
    const starts = path === '/auth/challenge' || path === '/auth/desktop/start';
    if (++entry.requests > 60 || (starts && ++entry.starts > 10)) {
      throw new Failure(429, 'slow_down', Math.ceil((entry.until - now) / 1000));
    }
  };
}

function credential(req, site) {
  const headers = req.headers;
  if (headers.host !== site.host) throw new Failure(403, 'wrong_host');
  if (req.url.startsWith('/auth/desktop/')) {
    if (headers.origin !== undefined || headers.cookie !== undefined ||
        headers['sec-fetch-site'] !== undefined) throw new Failure(403, 'native_only');
    if (req.url === '/auth/desktop/start') return null;
    const match = /^Bearer ([\w-]{43})$/.exec(headers.authorization ?? '');
    if (!match) throw new Failure(401, 'unauthorized');
    return match[1];
  }

  if (headers.origin !== site.origin || headers.authorization !== undefined) {
    throw new Failure(403, 'wrong_origin');
  }
  const prefix = COOKIE + '=';
  const cookies = (headers.cookie ?? '').split(';').map(s => s.trim())
    .filter(s => s.startsWith(prefix));
  if (!cookies.length) return null;
  const token = cookies[0].slice(prefix.length);
  if (cookies.length !== 1 || !/^[\w-]{43}$/.test(token)) throw new Failure(400, 'bad_cookie');
  return token;
}

async function readBody(req) {
  if (!/^application\/json(?:;\s*charset=utf-8)?$/i.test(req.headers['content-type'] ?? '') ||
      req.headers['content-encoding']) throw new Failure(415, 'json_required');
  if (Number(req.headers['content-length']) > MAX_BYTES) throw new Failure(413, 'too_large');
  const chunks = [];
  let size = 0;
  for await (const chunk of req.iterator({ destroyOnReturn: false })) {
    size += chunk.length;
    if (size > MAX_BYTES) throw new Failure(413, 'too_large');
    chunks.push(chunk);
  }
  try {
    const value = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(Buffer.concat(chunks)));
    if (value && typeof value === 'object' && !Array.isArray(value)) return value;
  } catch {
    // Discard parser diagnostics, which may contain credentials.
  }
  throw new Failure(400, 'bad_json');
}

function send(res, { status = 200, data, cookie, retryAfter }) {
  if (cookie !== undefined) {
    const value = cookie ?? '; Max-Age=0';
    res.setHeader('Set-Cookie', `${COOKIE}=${value}; Secure; HttpOnly; SameSite=Strict; Path=/`);
  }
  if (retryAfter) res.setHeader('Retry-After', String(retryAfter));
  res.writeHead(status, {
    'Content-Type': 'application/json',
    'Cache-Control': 'no-store',
    'X-Content-Type-Options': 'nosniff',
    'Referrer-Policy': 'no-referrer',
  });
  res.end(JSON.stringify(data));
}

export function roverServer({ origin, key, cert, clock = Date.now }) {
  const site = new URL(origin);
  if (site.protocol !== 'https:' || origin !== site.origin) {
    throw new Error('ROVER_ORIGIN must be a canonical HTTPS origin without a trailing slash');
  }
  const dispatch = createService(site, clock);
  const limit = limiter(clock);
  const tls = { key, cert, minVersion: 'TLSv1.2', requestTimeout: 15_000, headersTimeout: 10_000 };
  return createServer(tls, async (req, res) => {
    try {
      if (req.method !== 'POST') throw new Failure(405, 'post_required');
      if (!/^\/auth\/[a-z/]+$/.test(req.url)) throw new Failure(404, 'not_found');
      limit(req.socket.remoteAddress, req.url);
      const token = credential(req, site);
      const body = await readBody(req);
      send(res, await dispatch(req.url, token, body));
    } catch (error) {
      if (!req.complete) res.setHeader('Connection', 'close');
      const failure = error instanceof Failure ? error : new Failure(500, 'internal_error');
      send(res, { status: failure.status, data: { error: failure.message },
                  retryAfter: failure.retryAfter });
    }
  });
}

if (import.meta.main) {
  const { ROVER_ORIGIN, ROVER_KEY, ROVER_CERT, ROVER_PORT = '8443' } = process.env;
  const server = roverServer({
    origin: ROVER_ORIGIN,
    key: readFileSync(ROVER_KEY),
    cert: readFileSync(ROVER_CERT),
  });
  server.listen(Number(ROVER_PORT), '127.0.0.1');
}
