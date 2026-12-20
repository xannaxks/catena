import { getMasterKeyFromSeed } from 'ed25519-hd-key';
import { describe, expect, it } from 'vitest';
import { bytesToHex } from '../../lib/crypto/encoding';
import { deriveWalletFromMnemonic } from './key-derivation';
import { isValidMnemonic, normalizeMnemonic } from './mnemonic';
import { clearWalletSecrets, createWallet } from './wallet.service';

const MNEMONIC =
  'abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon art';

describe('wallet mnemonic and derivation', () => {
  it('matches the SLIP-0010 Ed25519 master key test vector', () => {
	const master = getMasterKeyFromSeed('000102030405060708090a0b0c0d0e0f');
	expect(bytesToHex(master.key)).toBe(
	  '2b4be7f19ee27bbf30c667b642d5f4aa69fd169872f8fc3059c08ebae2eb19e7',
	);
	expect(bytesToHex(master.chainCode)).toBe(
	  '90046a93de5380a72b5e45010748567d5ea02bbf6522f979e05c0d8d8ca9fffb',
	);
  });

  it('derives the same public key for the same mnemonic and path', () => {
	const first = deriveWalletFromMnemonic(MNEMONIC);
	const second = deriveWalletFromMnemonic(`  ${MNEMONIC.toUpperCase()}  `);
	expect(first.publicKeyHex).toBe(second.publicKeyHex);
	expect(first.publicKeyHex).toBe(
	  '20c821b6510834ae1c47084c6f61fd97864d5f12d731f95f4b06fe477b1efb45',
	);
  });

  it('derives different keys for different valid mnemonics', () => {
	const created = createWallet();
	expect(created.mnemonic.split(' ')).toHaveLength(24);
	expect(isValidMnemonic(created.mnemonic)).toBe(true);
	expect(created.wallet.publicKeyHex).not.toBe(deriveWalletFromMnemonic(MNEMONIC).publicKeyHex);
  });

  it('rejects invalid mnemonic checksum and wrong word count locally', () => {
	const wrongChecksum = MNEMONIC.replace(/art$/, 'abandon');
	expect(isValidMnemonic(wrongChecksum)).toBe(false);
	expect(isValidMnemonic('abandon '.repeat(11) + 'about')).toBe(false);
	expect(normalizeMnemonic('  Abandon   abandon  ')).toBe('abandon abandon');
  });

  it('zeros secret material when locking a wallet', () => {
	const created = createWallet();
	expect(created.wallet.secretKey.some((byte) => byte !== 0)).toBe(true);
	clearWalletSecrets(created.wallet);
	expect(created.wallet.secretKey.every((byte) => byte === 0)).toBe(true);
  });
});
