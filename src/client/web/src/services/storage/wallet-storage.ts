// Wallet secret material is intentionally never persisted to localStorage,
// sessionStorage, IndexedDB, or cookies. The unlocked wallet lives only in
// React memory and is zeroed on lock and logout.
export function hasPersistedWalletSecrets(): boolean {
  return false;
}
