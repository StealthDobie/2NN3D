// Rover's Chikyū EOA policy. All fields except the player's chosen account are server-owned.
import { createHash, randomBytes } from 'node:crypto';
import { getAddress, isAddress, verifyMessage, zeroAddress } from 'viem';
import { createSiweMessage, parseSiweMessage, validateSiweMessage } from 'viem/siwe';

export const chainId = 6281971;

export function account({ address, chainId: chain }) {
  if (chain !== chainId || typeof address !== 'string' || !isAddress(address)) return null;
  return address === zeroAddress ? null : getAddress(address);
}

export function player(address) {
  const playerId = createHash('sha256').update('rover:' + address.toLowerCase()).digest('base64url');
  return { playerId, address, chainId };
}

export function challenge(site, address, code, now, expiresAt) {
  const fields = {
    scheme: 'https',
    domain: site.host,
    uri: site.origin + (code ? '/pair' : '/rover.html'),
    address,
    chainId,
    statement: code
      ? `Sign in to Rover on the desktop displaying ${code}. Only continue on your own device.`
      : 'Sign in to Rover in this browser.',
    version: '1',
    nonce: randomBytes(24).toString('hex'),
    issuedAt: new Date(now),
    expirationTime: new Date(expiresAt),
  };
  return { fields, message: createSiweMessage(fields) };
}

export async function provesWallet(attempt, body, now) {
  const { fields, message } = attempt;
  if (account(body) !== fields.address || body.message !== message ||
      typeof body.signature !== 'string' || !/^0x[0-9a-fA-F]{130}$/.test(body.signature)) {
    return false;
  }

  // Parse and sign-check only the exact bytes retained at issuance.
  const parsed = parseSiweMessage(message);
  if (parsed.uri !== fields.uri || parsed.statement !== fields.statement ||
      parsed.version !== fields.version || parsed.issuedAt?.getTime() !== fields.issuedAt.getTime() ||
      parsed.expirationTime?.getTime() !== attempt.expiresAt || now < fields.issuedAt.getTime() ||
      !validateSiweMessage({ ...fields, message: parsed, time: new Date(now) })) {
    return false;
  }
  try {
    return await verifyMessage({ address: fields.address, message, signature: body.signature });
  } catch {
    // Invalid signature encodings can throw. Never return the library error or its inputs.
    return false;
  }
}
