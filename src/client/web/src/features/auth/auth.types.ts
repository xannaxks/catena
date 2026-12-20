export type AuthStatus = 'initializing' | 'authenticated' | 'unauthenticated' | 'expired';

export interface AuthState {
  status: AuthStatus;
  publicKey: string | null;
  sessionExpiresAt: number | null;
  error: string | null;
}
