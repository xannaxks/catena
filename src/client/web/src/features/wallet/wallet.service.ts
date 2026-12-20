import { deriveWalletFromMnemonic } from './key-derivation';
import { generateWalletMnemonic, isValidMnemonic, normalizeMnemonic } from './mnemonic';
import type { UnlockedWallet } from './wallet.types';

export interface CreatedWallet {
  mnemonic: string;
  wallet: UnlockedWallet;
}

export function createWallet(): CreatedWallet {
  const mnemonic = generateWalletMnemonic();
  return {
	mnemonic,
	wallet: deriveWalletFromMnemonic(mnemonic),
  };
}

export function importWalletFromMnemonic(mnemonic: string): UnlockedWallet {
  const normalized = normalizeMnemonic(mnemonic);
  if (!isValidMnemonic(normalized)) {
	throw new Error('Recovery phrase is invalid');
  }
  return deriveWalletFromMnemonic(normalized);
}

export function clearWalletSecrets(wallet: UnlockedWallet | null): void {
  if (wallet) {
	wallet.secretKey.fill(0);
  }
}
