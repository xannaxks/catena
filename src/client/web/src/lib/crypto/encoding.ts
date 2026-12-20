export function bytesToHex(bytes: Uint8Array): string {
  let result = '';
  for (const byte of bytes) {
	result += byte.toString(16).padStart(2, '0');
  }
  return result;
}

export function hexToBytes(hex: string): Uint8Array {
  const normalized = hex.trim();
  if (normalized.length % 2 !== 0 || !/^[0-9a-fA-F]*$/.test(normalized)) {
	throw new Error('Invalid hex encoding');
  }
  const result = new Uint8Array(normalized.length / 2);
  for (let i = 0; i < result.length; i += 1) {
	result[i] = Number.parseInt(normalized.slice(i * 2, i * 2 + 2), 16);
  }
  return result;
}

export function utf8Bytes(text: string): Uint8Array {
  return new TextEncoder().encode(text);
}

export function concatBytes(...parts: Uint8Array[]): Uint8Array {
  const total = parts.reduce((sum, part) => sum + part.length, 0);
  const result = new Uint8Array(total);
  let offset = 0;
  for (const part of parts) {
	result.set(part, offset);
	offset += part.length;
  }
  return result;
}

export function bigintToBytes8BE(value: bigint): Uint8Array {
  if (value < 0n || value > (1n << 64n) - 1n) {
	throw new Error('Value does not fit in uint64');
  }
  const result = new Uint8Array(8);
  const view = new DataView(result.buffer);
  view.setBigUint64(0, value, false);
  return result;
}

export function isHexString(value: string, expectedBytes?: number): boolean {
  if (expectedBytes !== undefined && value.length !== expectedBytes * 2) {
	return false;
  }
  return value.length > 0 && value.length % 2 === 0 && /^[0-9a-fA-F]+$/.test(value);
}

export function bytesToBase64(bytes: Uint8Array): string {
  let binary = '';
  for (const byte of bytes) {
	binary += String.fromCharCode(byte);
  }
  return btoa(binary);
}

export function base64ToBytes(value: string): Uint8Array {
  const binary = atob(value);
  const result = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i += 1) {
	result[i] = binary.charCodeAt(i);
  }
  return result;
}
