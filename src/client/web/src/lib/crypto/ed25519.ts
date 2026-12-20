import nacl from 'tweetnacl';

export interface Ed25519KeyPair {
  publicKey: Uint8Array;
  secretKey: Uint8Array;
}

export function deriveEd25519KeyPair(seed: Uint8Array): Ed25519KeyPair {
  if (seed.length !== nacl.sign.seedLength) {
	throw new Error('Ed25519 seed must be exactly 32 bytes');
  }
  const pair = nacl.sign.keyPair.fromSeed(seed);
  return {
	publicKey: new Uint8Array(pair.publicKey),
	secretKey: new Uint8Array(pair.secretKey),
  };
}

export function signEd25519(message: Uint8Array, secretKey: Uint8Array): Uint8Array {
  return nacl.sign.detached(message, secretKey);
}

export function verifyEd25519(
  message: Uint8Array,
  signature: Uint8Array,
  publicKey: Uint8Array,
): boolean {
  if (signature.length !== nacl.sign.signatureLength || publicKey.length !== nacl.sign.publicKeyLength) {
	return false;
  }
  return nacl.sign.detached.verify(message, signature, publicKey);
}
