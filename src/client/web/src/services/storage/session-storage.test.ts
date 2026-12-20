import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import {
  clearSessionMetadata,
  loadSessionMetadata,
  saveSessionMetadata,
} from './session-storage';

function createStorage(): Storage {
  const values = new Map<string, string>();
  return {
    get length() {
      return values.size;
    },
    clear: () => values.clear(),
    getItem: (key: string) => values.get(key) ?? null,
    key: (index: number) => [...values.keys()][index] ?? null,
    removeItem: (key: string) => {
      values.delete(key);
    },
    setItem: (key: string, value: string) => {
      values.set(key, value);
    },
  };
}

let storage: Storage;

describe('session metadata storage', () => {
  beforeEach(() => {
    storage = createStorage();
    vi.stubGlobal('window', { localStorage: storage });
  });

  afterEach(() => {
    vi.unstubAllGlobals();
  });

  it('round-trips only non-secret session metadata', () => {
    saveSessionMetadata({ publicKey: 'ab'.repeat(32), expiresAt: 1900000000 });
    expect(loadSessionMetadata()).toEqual({
      publicKey: 'ab'.repeat(32),
      expiresAt: 1900000000,
    });
    const raw = storage.getItem('catena.session.metadata') ?? '';
    expect(raw).not.toContain('mnemonic');
    expect(raw).not.toContain('secret');
    clearSessionMetadata();
    expect(loadSessionMetadata()).toBeNull();
  });

  it('ignores malformed stored metadata', () => {
    storage.setItem('catena.session.metadata', '{not-json');
    expect(loadSessionMetadata()).toBeNull();
    storage.setItem('catena.session.metadata', JSON.stringify({ publicKey: 1 }));
    expect(loadSessionMetadata()).toBeNull();
  });
});
