import type { ReactNode } from 'react';
import { createContext, useCallback, useContext, useEffect, useMemo, useRef, useState } from 'react';
import { accountBalanceBaseUnits, accountNonce, fetchAccount } from '../features/account/account.service';
import { ApiError } from '../services/api/api-client';
import type { AccountResponse } from '../services/api/api.types';
import { useAuth } from './auth.store';

interface AccountContextValue {
  account: AccountResponse | null;
  loading: boolean;
  error: string | null;
  lastUpdatedAt: number | null;
  balanceBaseUnits: bigint;
  nonce: bigint;
  refresh: () => Promise<AccountResponse | null>;
}

const AccountContext = createContext<AccountContextValue | null>(null);

export function AccountProvider({ children }: { children: ReactNode }) {
  const { status, publicKey, markExpired } = useAuth();
  const [account, setAccount] = useState<AccountResponse | null>(null);
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const [lastUpdatedAt, setLastUpdatedAt] = useState<number | null>(null);
  const requestCounter = useRef(0);

  const refresh = useCallback(async (): Promise<AccountResponse | null> => {
	if (status !== 'authenticated' || !publicKey) {
	  setAccount(null);
	  return null;
	}
	const requestId = ++requestCounter.current;
	setLoading(true);
	setError(null);
	try {
	  const next = await fetchAccount(publicKey);
	  if (requestId !== requestCounter.current) {
		return null;
	  }
	  setAccount(next);
	  setLastUpdatedAt(Date.now());
	  return next;
	} catch (refreshError) {
	  if (requestId !== requestCounter.current) {
		return null;
	  }
	  if (refreshError instanceof ApiError && refreshError.status === 401) {
		markExpired();
		return null;
	  }
	  setError(refreshError instanceof Error ? refreshError.message : 'Failed to load account');
	  return null;
	} finally {
	  if (requestId === requestCounter.current) {
		setLoading(false);
	  }
	}
  }, [status, publicKey, markExpired]);

  useEffect(() => {
	if (status === 'authenticated' && publicKey) {
	  void refresh();
	} else {
	  setAccount(null);
	  setError(null);
	  setLastUpdatedAt(null);
	}
  }, [status, publicKey, refresh]);

  const value = useMemo<AccountContextValue>(
	() => ({
	  account,
	  loading,
	  error,
	  lastUpdatedAt,
	  balanceBaseUnits: accountBalanceBaseUnits(account),
	  nonce: accountNonce(account),
	  refresh,
	}),
	[account, loading, error, lastUpdatedAt, refresh],
  );

  return <AccountContext.Provider value={value}>{children}</AccountContext.Provider>;
}

export function useAccount(): AccountContextValue {
  const context = useContext(AccountContext);
  if (!context) {
	throw new Error('useAccount must be used within AccountProvider');
  }
  return context;
}
