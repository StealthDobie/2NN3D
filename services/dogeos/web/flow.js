// Every attempt owns one ticket. Only the page and the service see proof material.
const { game } = __GAME_CONFIG__;
const pollMs = 30_000;

// The service rotates one HttpOnly cookie. Even a discarded response can set it.
// Finish a pending request and its logout before allowing a retry or remount.
let tail = Promise.resolve();
function post(route, body, live = () => true) {
  const request = tail.then(async () => {
    if (!live()) return;
    const response = await fetch('/auth/' + route, {
      method: 'POST', mode: 'same-origin', credentials: 'same-origin', redirect: 'error',
      headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body),
      signal: AbortSignal.timeout(15_000), keepalive: true,
    });
    const result = await response.json();
    if (!response.ok) throw new Error(result.error);
    return result;
  });
  tail = request.catch(() => {});
  return request;
}

function matches(account, other) {
  return account.address.toLowerCase() === other.address?.toLowerCase() &&
    account.chainId === Number(other.chainId);
}

function signatureHex(value) {
  if (value instanceof Uint8Array && value.length === 65) {
    return '0x' + Array.from(value, byte => byte.toString(16).padStart(2, '0')).join('');
  }
  if (typeof value !== 'string' || !/^0x[\da-f]{130}$/i.test(value)) throw new Error();
  return value;
}

export function createFlow(begin, render) {
  let active;
  let wallet;

  function show(attempt, phase) {
    attempt.phase = phase;
    render({ phase, address: attempt.account?.address, code: attempt.code });
  }

  function stop(reason, notice) {
    const attempt = active;
    if (!attempt) return;
    active = undefined;
    clearTimeout(attempt.timer);
    clearInterval(attempt.poll);
    const signedOut = attempt.player && reason !== 'expired';
    attempt.ticket?.finish(signedOut ? 'logout' : reason);
    const revocation = attempt.sent && post('logout', {});
    if (reason === 'logout' && revocation) {
      render({ phase: 'closing' });
      revocation.then(
        () => render({ phase: 'idle', notice }),
        () => render({ phase: 'idle', notice: 'Signed out locally. Server logout unconfirmed.' }),
      );
    } else if (notice) {
      render({ phase: 'idle', notice });
    }
  }

  function current(attempt) {
    if (active !== attempt) return false;
    if (Date.now() >= attempt.expiresAt) {
      stop('expired', 'Sign-in expired. Please start again.');
      return false;
    }
    if (attempt.account && (wallet.chainType !== 'evm' || !matches(attempt.account, wallet))) {
      stop('cancelled', 'Wallet or network changed. Please reconnect.');
      return false;
    }
    return true;
  }

  function expireAt(attempt, expiresAt) {
    if (!Number.isSafeInteger(expiresAt)) throw new Error();
    clearTimeout(attempt.timer);
    attempt.expiresAt = expiresAt;
    attempt.timer = setTimeout(() => current(attempt), expiresAt - Date.now());
    return current(attempt);
  }

  function fail(attempt, error) {
    if (attempt !== active) return;
    const message = error?.message ?? '';
    if (error?.code === 4001 || /reject|declin|denied/i.test(message)) {
      stop('rejected', 'Wallet request declined.');
    } else if (/popup|pop-up|blocked/i.test(message)) {
      stop('failed', 'Allow pop-ups for this site, then try again.');
    } else if (message === 'unauthorized' || message === 'invalid_pair') {
      stop('expired', 'Sign-in expired. Please start again.');
    } else {
      stop('failed', 'Could not verify sign-in. Please try again.');
    }
  }

  function send(attempt, route, body) {
    return post(route, body, () => {
      if (!current(attempt)) return false;
      attempt.sent = true;
      return true;
    });
  }

  async function challenge(attempt) {
    const { account, code, ticket } = attempt;
    try {
      if (ticket && !ticket.connected(account.address, account.chainId)) throw new Error();
      show(attempt, 'linked');
      const result = await send(attempt, 'challenge', { ...account, code });
      if (!current(attempt) || !expireAt(attempt, result.expiresAt)) return;
      if (typeof result.message !== 'string' || !result.message) throw new Error();
      attempt.message = result.message;
      show(attempt, 'ready');
    } catch (error) {
      fail(attempt, error);
    }
  }

  // connect() may resolve before React commits the SDK account hook.
  function update(next) {
    wallet = next;
    const attempt = active;
    if (!attempt) return;
    if (attempt.pending && wallet.address) {
      attempt.account = attempt.pending;
      attempt.pending = undefined;
      if (current(attempt)) challenge(attempt);
    } else {
      current(attempt);
    }
  }

  async function connect(code) {
    if (active) return;
    const ticket = begin?.();
    if (begin && !ticket) {
      render({ phase: 'idle', notice: 'Game busy. Try again in a moment.' });
      return;
    }
    const attempt = { ticket, code };
    active = attempt;
    expireAt(attempt, Date.now() + 120_000);
    show(attempt, 'connecting');
    try {
      const result = await wallet.connect();
      if (!current(attempt)) return;
      if (result.chainType !== 'evm' || Number(result.chainId) !== game.chainId ||
          !/^0x[\da-f]{40}$/i.test(result.address)) {
        stop('failed', 'Connect an EVM wallet on chain ' + game.chainId + '.');
        return;
      }
      attempt.pending = { address: result.address, chainId: game.chainId };
      update(wallet);
    } catch (error) {
      fail(attempt, error);
    }
  }

  async function refresh() {
    const attempt = active;
    if (!attempt?.player || attempt.checking || !current(attempt)) return;
    attempt.checking = true;
    try {
      const result = await send(attempt, 'session', attempt.account);
      if (!current(attempt)) return;
      if (!matches(attempt.account, result) || attempt.player !== result.playerId ||
          attempt.expiresAt !== result.expiresAt) throw new Error();
      attempt.checking = false;
    } catch {
      if (attempt === active) stop('expired', 'Session ended. Please sign in again.');
    }
  }

  async function sign() {
    const attempt = active;
    if (attempt?.phase !== 'ready' || !current(attempt)) return;
    const { account, code, message } = attempt;
    show(attempt, 'signing');
    try {
      const signed = await wallet.signMessage({ message });
      if (!current(attempt)) return;
      const signature = signatureHex(signed);
      show(attempt, 'verifying');
      const result = await send(attempt, 'verify', { ...account, message, signature });
      if (!current(attempt) || !expireAt(attempt, result.expiresAt)) return;
      if (!matches(account, result) || code !== result.code) throw new Error();
      if (code) {
        show(attempt, 'review');
      } else {
        if (!attempt.ticket.signedIn(result.playerId)) throw new Error();
        attempt.player = result.playerId;
        attempt.poll = setInterval(refresh, pollMs);
        show(attempt, 'signed');
      }
    } catch (error) {
      fail(attempt, error);
    }
  }

  async function decide(approve) {
    const attempt = active;
    if (attempt?.phase !== 'review' || !current(attempt)) return;
    show(attempt, 'deciding');
    const { account, code } = attempt;
    try {
      const result = approve ? await send(attempt, 'approve', { ...account, code })
                             : await send(attempt, 'deny', { code });
      if (!current(attempt)) return;
      if (result.status !== (approve ? 'approved' : 'denied')) throw new Error();
      clearTimeout(attempt.timer);
      active = undefined;
      render({ phase: result.status });
    } catch (error) {
      fail(attempt, error);
    }
  }

  return { update, connect, sign, decide, refresh, stop };
}
