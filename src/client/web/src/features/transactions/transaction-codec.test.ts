import { describe, expect, it } from 'vitest';
import { verifyEd25519 } from '../../lib/crypto/ed25519';
import { bytesToHex, hexToBytes } from '../../lib/crypto/encoding';
import { deriveWalletFromSeed } from '../wallet/key-derivation';
import {
  encodeSignedTransactionBytes,
  encodeTransactionBody,
  signTransactionFields,
  transactionSigningPayload,
} from './transaction-codec';

const VECTOR_PUBLIC_KEY =
  '79b5562e8fe654f94078b112e8a98ba7901f853ae695bed7e0e3910bad049664';
const VECTOR_PAYLOAD =
  '636174656e612e7472616e73616374696f6e2e763179b5562e8fe654f94078b112e8a98ba7901f853ae695bed7e0e3910bad049664222222222222222222222222222222222222222222222222222222222222222200000000075bcd150000000000000007';
const VECTOR_SIGNATURE =
  'fd9bfd38400e5cc03cff9b10a23d61de2f04a189ddcd2a32d4c234efc797b94afd673bea4e6a10c6285ea9bd4b51df778afdc9ed5bcb528f222b60a1561a4a07';
const VECTOR_SIGNED_BYTES =
  '79b5562e8fe654f94078b112e8a98ba7901f853ae695bed7e0e3910bad049664222222222222222222222222222222222222222222222222222222222222222200000000075bcd150000000000000007fd9bfd38400e5cc03cff9b10a23d61de2f04a189ddcd2a32d4c234efc797b94afd673bea4e6a10c6285ea9bd4b51df778afdc9ed5bcb528f222b60a1561a4a07';

function seedBytes(): Uint8Array {
  const seed = new Uint8Array(32);
  for (let i = 0; i < seed.length; i += 1) {
	seed[i] = i + 1;
  }
  return seed;
}

describe('canonical transaction encoding and signing', () => {
  it('matches the C++ validator cross-implementation vector', () => {
	const wallet = deriveWalletFromSeed(seedBytes());
	expect(wallet.publicKeyHex).toBe(VECTOR_PUBLIC_KEY);

	const recipient = '22'.repeat(32);
	const fields = {
	  sender: wallet.publicKeyHex,
	  recipient,
	  amount: 123456789n,
	  nonce: 7n,
	};

	const body = encodeTransactionBody(fields);
	expect(body).toHaveLength(80);
	expect(bytesToHex(body)).toBe(VECTOR_SIGNED_BYTES.slice(0, 160));
	expect(bytesToHex(transactionSigningPayload(fields))).toBe(VECTOR_PAYLOAD);

	const signed = signTransactionFields(fields, wallet.secretKey);
	expect(signed.signature).toBe(VECTOR_SIGNATURE);
	expect(bytesToHex(signed.signedBytes)).toBe(VECTOR_SIGNED_BYTES);
	expect(bytesToHex(encodeSignedTransactionBytes(fields, signed.signature))).toBe(
	  VECTOR_SIGNED_BYTES,
	);
	expect(signed.signedBytes).toHaveLength(144);

	expect(
	  verifyEd25519(
		hexToBytes(VECTOR_PAYLOAD),
		hexToBytes(signed.signature),
		wallet.publicKey,
	  ),
	).toBe(true);
  });

  it('produces a different signature when any signed field changes', () => {
	const wallet = deriveWalletFromSeed(seedBytes());
	const base = {
	  sender: wallet.publicKeyHex,
	  recipient: '22'.repeat(32),
	  amount: 123456789n,
	  nonce: 7n,
	};
	const original = signTransactionFields(base, wallet.secretKey);
	const tampered = signTransactionFields(
	  { ...base, amount: 123456790n },
	  wallet.secretKey,
	);
	expect(tampered.signature).not.toBe(original.signature);
	expect(
	  verifyEd25519(
		hexToBytes(VECTOR_PAYLOAD),
		hexToBytes(tampered.signature),
		wallet.publicKey,
	  ),
	).toBe(false);
  });
});
