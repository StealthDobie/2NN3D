// Only the test bundle can load this provider. Signing stays in the test process.
import { Fragment, useState, useLayoutEffect } from 'react';

export function Provider({ children }) {
  const [key, setKey] = useState(0);
  useLayoutEffect(() => {
    window.remount = () => setKey(value => value + 1);
    return () => { delete window.remount; };
  }, []);
  return <Fragment key={key}>{children}</Fragment>;
}

export function useWallet() {
  const [account, setAccount] = useState({});
  useLayoutEffect(() => {
    window.changeAccount = setAccount;
    return () => { delete window.changeAccount; };
  }, []);
  return {
    ...account,
    isNativeHost: window.nativeHost,
    async disconnect() {
      if (window.failDisconnect) throw new Error('Disconnected service');
      setAccount({});
    },
    async connect() {
      if (!navigator.userActivation.isActive) throw new Error('Missing gesture');
      if (window.blocked) throw new Error('Popup blocked');
      setAccount(window.testAccount);
      return window.testAccount;
    },
    async signMessage({ message }) {
      if (window.rejectSign) throw Object.assign(new Error(), { code: 4001 });
      const hex = await window.signTestMessage(message);
      if (window.delaySign) await new Promise(resolve => { window.finishSign = resolve; });
      if (!window.nativeHost) return hex;
      return Uint8Array.from(hex.slice(2).match(/../g), byte => parseInt(byte, 16));
    },
  };
}
