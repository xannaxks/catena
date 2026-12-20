import {
  expectBoolean,
  expectNumber,
  expectObject,
  expectPublicKey,
  expectString,
  expectUint64String,
  requestJson,
} from './api-client';
import type {
  AccountResponse,
  BalanceResponse,
  ChallengeResponse,
  NetworkStatusResponse,
  NonceResponse,
  SessionResponse,
  TransactionLifecycleStatus,
  TransactionStatusResponse,
  TransactionSubmitRequest,
} from './api.types';

function parseAccount(value: unknown): AccountResponse {
  const object = expectObject(value, 'account');
  return {
	publicKey: expectPublicKey(object.publicKey, 'publicKey'),
	balance: expectUint64String(object.balance, 'balance'),
	nonce: expectUint64String(object.nonce, 'nonce'),
	network: expectString(object.network, 'network'),
  };
}

function parseTransactionStatus(value: unknown): TransactionStatusResponse {
  const object = expectObject(value, 'transaction status');
  const rawStatus = expectString(object.status, 'status');
  if (rawStatus !== 'pending' && rawStatus !== 'confirmed' && rawStatus !== 'failed') {
	throw new Error(`Invalid status: ${rawStatus}`);
  }
  const result: TransactionStatusResponse = {
	transactionId: expectString(object.transactionId, 'transactionId', { hexBytes: 32 }),
	status: rawStatus as TransactionLifecycleStatus,
  };
  if (object.blockHeight !== undefined) {
	result.blockHeight = expectNumber(object.blockHeight, 'blockHeight');
  }
  if (object.reason !== undefined) {
	result.reason = expectString(object.reason, 'reason');
  }
  return result;
}

export async function registerAccount(publicKey: string): Promise<AccountResponse> {
  return requestJson(
	'/v1/accounts',
	{ method: 'POST', body: { publicKey }, retryNetwork: true },
	parseAccount,
  );
}

export async function requestChallenge(publicKey: string): Promise<ChallengeResponse> {
  return requestJson(
	'/v1/auth/challenge',
	{ method: 'POST', body: { publicKey } },
	(value) => {
	  const object = expectObject(value, 'challenge');
	  return {
		challengeId: expectString(object.challengeId, 'challengeId'),
		challenge: expectString(object.challenge, 'challenge', { hexBytes: 32 }),
		expiresAt: expectNumber(object.expiresAt, 'expiresAt'),
	  };
	},
  );
}

export async function verifyChallenge(
  publicKey: string,
  challengeId: string,
  signature: string,
): Promise<SessionResponse> {
  return requestJson(
	'/v1/auth/verify',
	{ method: 'POST', body: { publicKey, challengeId, signature } },
	(value) => {
	  const object = expectObject(value, 'session');
	  const parsedKey = expectPublicKey(object.publicKey, 'publicKey');
	  const account = parseAccount(object.account);
	  if (account.publicKey !== parsedKey) {
		throw new Error('Session account does not match public key');
	  }
	  return {
		publicKey: parsedKey,
		expiresAt: expectNumber(object.expiresAt, 'expiresAt'),
		account,
	  };
	},
  );
}

export async function getSession(): Promise<SessionResponse> {
  return requestJson('/v1/auth/session', { retryNetwork: true }, (value) => {
	const object = expectObject(value, 'session');
	const publicKey = expectPublicKey(object.publicKey, 'publicKey');
	const account = parseAccount(object.account);
	if (account.publicKey !== publicKey) {
	  throw new Error('Session account does not match public key');
	}
	return {
	  publicKey,
	  expiresAt: expectNumber(object.expiresAt, 'expiresAt'),
	  account,
	};
  });
}

export async function logout(): Promise<void> {
  await requestJson('/v1/auth/logout', { method: 'POST' }, () => undefined);
}

export async function getAccount(publicKey: string): Promise<AccountResponse> {
  return requestJson(`/v1/accounts/${publicKey}`, { retryNetwork: true }, parseAccount);
}

export async function getBalance(publicKey: string): Promise<BalanceResponse> {
  return requestJson(`/v1/accounts/${publicKey}/balance`, { retryNetwork: true }, (value) => {
	const object = expectObject(value, 'balance');
	return { balance: expectUint64String(object.balance, 'balance') };
  });
}

export async function getNonce(publicKey: string): Promise<NonceResponse> {
  return requestJson(`/v1/accounts/${publicKey}/nonce`, { retryNetwork: true }, (value) => {
	const object = expectObject(value, 'nonce');
	return { nonce: expectUint64String(object.nonce, 'nonce') };
  });
}

export async function submitTransaction(
  request: TransactionSubmitRequest,
  idempotencyKey?: string,
): Promise<TransactionStatusResponse> {
  return requestJson(
	'/v1/transactions',
	{
	  method: 'POST',
	  body: request,
	  retryNetwork: true,
	  idempotencyKey,
	},
	parseTransactionStatus,
  );
}

export async function getTransactionStatus(
  transactionId: string,
): Promise<TransactionStatusResponse> {
  return requestJson(
	`/v1/transactions/${transactionId}`,
	{ retryNetwork: true },
	parseTransactionStatus,
  );
}

export async function requestFaucet(amount?: string): Promise<TransactionStatusResponse> {
  return requestJson(
	'/v1/dev/faucet',
	{
	  method: 'POST',
	  body: amount === undefined ? {} : { amount },
	},
	parseTransactionStatus,
  );
}

export async function getNetworkStatus(): Promise<NetworkStatusResponse> {
  return requestJson('/v1/network/status', { retryNetwork: true }, (value) => {
	const object = expectObject(value, 'network status');
	let latestBlockHeight: number | null = null;
	if (object.latestBlockHeight !== null && object.latestBlockHeight !== undefined) {
	  latestBlockHeight = expectNumber(object.latestBlockHeight, 'latestBlockHeight');
	}
	let latestBlockHash: string | null = null;
	if (object.latestBlockHash !== null && object.latestBlockHash !== undefined) {
	  latestBlockHash = expectString(object.latestBlockHash, 'latestBlockHash', { hexBytes: 32 });
	}
	return {
	  network: expectString(object.network, 'network'),
	  validatorId: expectNumber(object.validatorId, 'validatorId'),
	  running: expectBoolean(object.running, 'running'),
	  latestBlockHeight,
	  latestBlockHash,
	};
  });
}
