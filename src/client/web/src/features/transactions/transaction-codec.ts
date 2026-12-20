import {
  PUBLIC_KEY_BYTES,
  SIGNATURE_BYTES,
  TRANSACTION_SIGNATURE_DOMAIN,
} from '../../lib/config';
import { signEd25519 } from '../../lib/crypto/ed25519';
import {
  bigintToBytes8BE,
  bytesToHex,
  concatBytes,
  hexToBytes,
  utf8Bytes,
} from '../../lib/crypto/encoding';
import type { SignedTransactionData, UnsignedTransactionFields } from './transaction.types';

function requireKeyBytes(hex: string, label: string): Uint8Array {
  const bytes = hexToBytes(hex);
  if (bytes.length !== PUBLIC_KEY_BYTES) {
	throw new Error(`${label} must be ${PUBLIC_KEY_BYTES} bytes`);
  }
  return bytes;
}

export function encodeTransactionBody(fields: UnsignedTransactionFields): Uint8Array {
  const sender = requireKeyBytes(fields.sender, 'sender');
  const recipient = requireKeyBytes(fields.recipient, 'recipient');
  const body = new Uint8Array(80);
  body.set(sender, 0);
  body.set(recipient, 32);
  body.set(bigintToBytes8BE(fields.amount), 64);
  body.set(bigintToBytes8BE(fields.nonce), 72);
  return body;
}

export function transactionSigningPayload(fields: UnsignedTransactionFields): Uint8Array {
  return concatBytes(utf8Bytes(TRANSACTION_SIGNATURE_DOMAIN), encodeTransactionBody(fields));
}

export function encodeSignedTransactionBytes(
  fields: UnsignedTransactionFields,
  signatureHex: string,
): Uint8Array {
  const signature = hexToBytes(signatureHex);
  if (signature.length !== SIGNATURE_BYTES) {
	throw new Error(`signature must be ${SIGNATURE_BYTES} bytes`);
  }
  return concatBytes(encodeTransactionBody(fields), signature);
}

export function signTransactionFields(
  fields: UnsignedTransactionFields,
  secretKey: Uint8Array,
): SignedTransactionData {
  const body = encodeTransactionBody(fields);
  const payload = concatBytes(utf8Bytes(TRANSACTION_SIGNATURE_DOMAIN), body);
  const signature = signEd25519(payload, secretKey);
  const signedBytes = concatBytes(body, signature);
  return {
	...fields,
	signature: bytesToHex(signature),
	signedBytes,
  };
}
