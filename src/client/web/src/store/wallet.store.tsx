import type { ReactNode } from 'react';
import { createContext, useCallback, useContext, useEffect, useMemo, useRef, useState } from 'react';
import { clearWalletSecrets } from '../features/wallet/wallet.service';
import type { UnlockedWallet } from '../features/wallet/wallet.types';
import { createSignedTransaction } from '../features/transactions/transaction.service';
import type { SignedTransactionData } from '../features/transactions/transaction.types';

interface WalletContextValue {
  wallet: UnlockedWallet | null;
  isUnlocked: boolean;
  publicKeyHex: string | null;
  setWallet: (wallet: UnlockedWallet | null) => void;
  lock: () => void;
  signTransaction: (
	recipient: string,
	amountBaseUnits: bigint,
	nonce: bigint,
  ) => SignedTransactionData;
}

const WalletContext = createContext<WalletContextValue | null>(null);

export function WalletProvider({ children }: { children: ReactNode }) {
  const [wallet, setWalletState] = useState<UnlockedWallet | null>(null);
  const walletRef = useRef<UnlockedWallet | null>(null);

  useEffect(() => {
	walletRef.current = wallet;
  }, [wallet]);

  useEffect(() => {
	return () => {
	  if (walletRef.current) {
		clearWalletSecrets(walletRef.current);
	  }
	};
  }, []);

  const setWallet = useCallback((next: UnlockedWallet | null) => {
	setWalletState((previous) => {
	  if (previous && previous !== next) {
		clearWalletSecrets(previous);
	  }
	  return next;
	});
  }, []);

  const lock = useCallback(() => {
	setWalletState((previous) => {
	  if (previous) {
		clearWalletSecrets(previous);
	  }
	  return null;
	});
  }, []);

  const signTransaction = useCallback(
	(recipient: string, amountBaseUnits: bigint, nonce: bigint) => {
	  if (!wallet) {
		throw new Error('Wallet is locked');
	  }
	  return createSignedTransaction(wallet, recipient, amountBaseUnits, nonce);
	},
	[wallet],
  );

  const value = useMemo<WalletContextValue>(
	() => ({
	  wallet,
	  isUnlocked: wallet !== null,
	  publicKeyHex: wallet?.publicKeyHex ?? null,
	  setWallet,
	  lock,
	  signTransaction,
	}),
	[wallet, setWallet, lock, signTransaction],
  );

  return <WalletContext.Provider value={value}>{children}</WalletContext.Provider>;
}

export function useWallet(): WalletContextValue {
  const context = useContext(WalletContext);
  if (!context) {
	throw new Error('useWallet must be used within WalletProvider');
  }
  return context;
}
