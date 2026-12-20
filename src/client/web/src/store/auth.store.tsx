import type { ReactNode } from 'react';
import { createContext, useCallback, useContext, useEffect, useMemo, useState } from 'react';
import { ApiError } from '../services/api/api-client';
import type { SessionResponse } from '../services/api/api.types';
import { getSession, logout as apiLogout } from '../services/api/endpoints';
import {
  clearSessionMetadata,
  loadSessionMetadata,
  saveSessionMetadata,
} from '../services/storage/session-storage';
import { useWallet } from './wallet.store';

type AuthStatus = 'initializing' | 'authenticated' | 'unauthenticated' | 'expired';

interface AuthContextValue {
  status: AuthStatus;
  publicKey: string | null;
  sessionExpiresAt: number | null;
  error: string | null;
  isAuthenticated: boolean;
  markAuthenticated: (session: SessionResponse) => void;
  logout: () => Promise<void>;
  markExpired: () => void;
}

const AuthContext = createContext<AuthContextValue | null>(null);

export function AuthProvider({ children }: { children: ReactNode }) {
  const { lock } = useWallet();
  const [status, setStatus] = useState<AuthStatus>('initializing');
  const [publicKey, setPublicKey] = useState<string | null>(null);
  const [sessionExpiresAt, setSessionExpiresAt] = useState<number | null>(null);
  const [error, setError] = useState<string | null>(null);

  useEffect(() => {
	let cancelled = false;
	const metadata = loadSessionMetadata();
	const restore = async () => {
	  try {
		const session = await getSession();
		if (cancelled) {
		  return;
		}
		setStatus('authenticated');
		setPublicKey(session.publicKey);
		setSessionExpiresAt(session.expiresAt);
		setError(null);
		saveSessionMetadata({
		  publicKey: session.publicKey,
		  expiresAt: session.expiresAt,
		});
	  } catch (restoreError) {
		if (cancelled) {
		  return;
		}
		clearSessionMetadata();
		const unauthorized = restoreError instanceof ApiError && restoreError.status === 401;
		if (unauthorized && metadata !== null) {
		  setStatus('expired');
		} else {
		  setStatus('unauthenticated');
		}
		setPublicKey(null);
		setSessionExpiresAt(null);
		setError(
		  restoreError instanceof ApiError && restoreError.status !== 401
			? restoreError.message
			: null,
		);
	  }
	};
	void restore();
	return () => {
	  cancelled = true;
	};
  }, []);

  const markAuthenticated = useCallback((session: SessionResponse) => {
	setStatus('authenticated');
	setPublicKey(session.publicKey);
	setSessionExpiresAt(session.expiresAt);
	setError(null);
	saveSessionMetadata({
	  publicKey: session.publicKey,
	  expiresAt: session.expiresAt,
	});
  }, []);

  const markExpired = useCallback(() => {
	clearSessionMetadata();
	lock();
	setStatus('expired');
	setPublicKey(null);
	setSessionExpiresAt(null);
  }, [lock]);

  const logout = useCallback(async () => {
	try {
	  await apiLogout();
	} catch {
	  // Local state is cleared even if the server is unreachable.
	}
	clearSessionMetadata();
	lock();
	setStatus('unauthenticated');
	setPublicKey(null);
	setSessionExpiresAt(null);
	setError(null);
  }, [lock]);

  const value = useMemo<AuthContextValue>(
	() => ({
	  status,
	  publicKey,
	  sessionExpiresAt,
	  error,
	  isAuthenticated: status === 'authenticated',
	  markAuthenticated,
	  logout,
	  markExpired,
	}),
	[status, publicKey, sessionExpiresAt, error, markAuthenticated, logout, markExpired],
  );

  return <AuthContext.Provider value={value}>{children}</AuthContext.Provider>;
}

export function useAuth(): AuthContextValue {
  const context = useContext(AuthContext);
  if (!context) {
	throw new Error('useAuth must be used within AuthProvider');
  }
  return context;
}
