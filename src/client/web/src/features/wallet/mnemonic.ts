import { generateMnemonic, mnemonicToSeedSync, validateMnemonic } from '@scure/bip39';
import { wordlist } from '@scure/bip39/wordlists/english.js';
import { MNEMONIC_WORD_COUNT } from '../../lib/config';

export function generateWalletMnemonic(): string {
  return generateMnemonic(wordlist, 256);
}

export function normalizeMnemonic(input: string): string {
  return input
	.trim()
	.toLowerCase()
	.split(/\s+/)
	.filter((word) => word.length > 0)
	.join(' ');
}

export function mnemonicWords(input: string): string[] {
  const normalized = normalizeMnemonic(input);
  return normalized.length === 0 ? [] : normalized.split(' ');
}

export function isValidMnemonic(input: string): boolean {
  const normalized = normalizeMnemonic(input);
  const words = normalized.split(' ');
  if (words.length !== MNEMONIC_WORD_COUNT) {
	return false;
  }
  try {
	return validateMnemonic(normalized, wordlist);
  } catch {
	return false;
  }
}

export function mnemonicToSeedBytes(mnemonic: string): Uint8Array {
  const normalized = normalizeMnemonic(mnemonic);
  if (!isValidMnemonic(normalized)) {
	throw new Error('Recovery phrase is invalid');
  }
  return mnemonicToSeedSync(normalized);
}
