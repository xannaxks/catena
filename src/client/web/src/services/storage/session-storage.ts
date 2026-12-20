// Only non-secret session metadata is stored here. Authentication decisions are
// always validated by the backend via GET /v1/auth/session.

export interface SessionMetadata {
  publicKey: string;
  expiresAt: number;
}

const STORAGE_KEY = 'catena.session.metadata';

export function loadSessionMetadata(): SessionMetadata | null {
  try {
	const raw = window.localStorage.getItem(STORAGE_KEY);
	if (!raw) {
	  return null;
	}
	const parsed: unknown = JSON.parse(raw);
	if (
	  typeof parsed !== 'object' ||
	  parsed === null ||
	  typeof (parsed as SessionMetadata).publicKey !== 'string' ||
	  typeof (parsed as SessionMetadata).expiresAt !== 'number'
	) {
	  return null;
	}
	return {
	  publicKey: (parsed as SessionMetadata).publicKey,
	  expiresAt: (parsed as SessionMetadata).expiresAt,
	};
  } catch {
	return null;
  }
}

export function saveSessionMetadata(metadata: SessionMetadata): void {
  try {
	window.localStorage.setItem(STORAGE_KEY, JSON.stringify(metadata));
  } catch {
	// Storage may be unavailable (private mode); session still works in memory.
  }
}

export function clearSessionMetadata(): void {
  try {
	window.localStorage.removeItem(STORAGE_KEY);
  } catch {
	// Ignore storage errors.
  }
}
