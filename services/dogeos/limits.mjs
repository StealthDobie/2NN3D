import { isIP, SocketAddress } from 'node:net';
import { Failure } from './service.mjs';

const WINDOW = 60_000;

function canonicalIP(value) {
  if (typeof value !== 'string' || value.includes('%')) return null;
  const family = isIP(value);
  if (family === 4) return value;
  if (family === 6) return new SocketAddress({ address: value, family: 'ipv6' }).address;
  return null;
}

// A trusted proxy must overwrite this header with one IP. Never interpret a forwarding chain.
function addressReader(proxy) {
  if (!proxy) return req => req.socket.remoteAddress;
  const address = canonicalIP(proxy.address);
  if (!address || typeof proxy.header !== 'string' || !/^[a-z][a-z0-9-]*$/i.test(proxy.header)) {
    throw new Error('Set AUTH_TRUSTED_PROXY to one IP and AUTH_CLIENT_IP_HEADER to its header name');
  }
  const header = proxy.header.toLowerCase();
  return req => {
    const peer = req.socket.remoteAddress;
    if (canonicalIP(peer) !== address) return peer;
    const values = req.headersDistinct[header];
    const client = values?.length === 1 && canonicalIP(values[0]);
    if (!client) throw new Failure(400, 'invalid_client_ip');
    return client;
  };
}

export function createLimiter(clock, trustedProxy) {
  const address = addressReader(trustedProxy);
  const clients = new Map();
  return req => {
    const ip = address(req);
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
    const starts = req.url === '/auth/challenge' || req.url === '/auth/desktop/start';
    if (++entry.requests > 60 || (starts && ++entry.starts > 10)) {
      throw new Failure(429, 'slow_down', Math.ceil((entry.until - now) / 1000));
    }
  };
}
