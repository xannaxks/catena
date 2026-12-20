export const PROTOCOL_VERSION = 1;
export const TRANSACTION_SIGNATURE_DOMAIN = 'catena.transaction.v1';
export const CATENA_DERIVATION_PATH = "m/44'/501'/0'/0'";
export const PUBLIC_KEY_BYTES = 32;
export const SIGNATURE_BYTES = 64;
export const MNEMONIC_WORD_COUNT = 24;
export const MAX_UINT64 = (1n << 64n) - 1n;

export const NETWORK = import.meta.env.VITE_CATENA_NETWORK?.trim() || 'testnet';
export const ENABLE_DEV_FAUCET =
  (import.meta.env.VITE_ENABLE_DEV_FAUCET ?? 'true').toLowerCase() !== 'false';

function parseDecimals(value: string | undefined): number {
  if (!value) {
	return 8;
  }
  const parsed = Number.parseInt(value, 10);
  if (!Number.isInteger(parsed) || parsed < 0 || parsed > 18) {
	return 8;
  }
  return parsed;
}

export const TOKEN_DECIMALS = parseDecimals(import.meta.env.VITE_TOKEN_DECIMALS);
