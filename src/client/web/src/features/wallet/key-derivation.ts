import { derivePath } from 'ed25519-hd-key';
import { CATENA_DERIVATION_PATH } from '../../lib/config';
import { deriveEd25519KeyPair } from '../../lib/crypto/ed25519';
import { bytesToHex } from '../../lib/crypto/encoding';
import { mnemonicToSeedBytes } from './mnemonic';
import type { UnlockedWallet } from './wallet.types';

export function deriveWalletFromSeed(seed: Uint8Array): UnlockedWallet {
  const pair = deriveEd25519KeyPair(seed);
  return {
	publicKey: pair.publicKey,
	publicKeyHex: bytesToHex(pair.publicKey),
	secretKey: pair.secretKey,
  };
}

export function deriveWalletFromMnemonic(mnemonic: string): UnlockedWallet {
  const mnemonicSeed = mnemonicToSeedBytes(mnemonic);
  const seedHex = bytesToHex(mnemonicSeed);
  mnemonicSeed.fill(0);
  const derived = derivePath(CATENA_DERIVATION_PATH, seedHex);
  const derivedSeed = new Uint8Array(derived.key);
  derived.chainCode.fill(0);
  derived.key.fill(0);
  try {
	return deriveWalletFromSeed(derivedSeed);
  } finally {
	derivedSeed.fill(0);
  }
}
