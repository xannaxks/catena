import { PUBLIC_KEY_BYTES } from '../config';
import { hexToBytes, isHexString } from '../crypto/encoding';

export function isValidPublicKeyHex(value: string): boolean {
  const trimmed = value.trim();
  if (!isHexString(trimmed, PUBLIC_KEY_BYTES)) {
	return false;
  }
  const bytes = hexToBytes(trimmed);
  return bytes.some((byte) => byte !== 0);
}

export function normalizePublicKeyHex(value: string): string {
  return value.trim().toLowerCase();
}

export function shortPublicKey(publicKeyHex: string): string {
  if (publicKeyHex.length <= 16) {
	return publicKeyHex;
  }
  return `${publicKeyHex.slice(0, 8)}…${publicKeyHex.slice(-8)}`;
}
