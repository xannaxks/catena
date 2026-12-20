import type { AccountResponse } from '../../services/api/api.types';
import { getAccount } from '../../services/api/endpoints';

export async function fetchAccount(publicKey: string): Promise<AccountResponse> {
  const account = await getAccount(publicKey);
  if (account.publicKey !== publicKey) {
	throw new Error('Account response does not match the requested public key');
  }
  return account;
}

export function accountBalanceBaseUnits(account: AccountResponse | null): bigint {
  if (!account) {
	return 0n;
  }
  return BigInt(account.balance);
}

export function accountNonce(account: AccountResponse | null): bigint {
  if (!account) {
	return 0n;
  }
  return BigInt(account.nonce);
}
