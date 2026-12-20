export interface AccountResponse {
  publicKey: string;
  balance: string;
  nonce: string;
  network: string;
}

export interface ChallengeResponse {
  challengeId: string;
  challenge: string;
  expiresAt: number;
}

export interface SessionResponse {
  publicKey: string;
  expiresAt: number;
  account: AccountResponse;
}

export interface TransactionSubmitRequest {
  version: number;
  network: string;
  sender: string;
  recipient: string;
  amount: string;
  nonce: string;
  signature: string;
}

export type TransactionLifecycleStatus = 'pending' | 'confirmed' | 'failed';

export interface TransactionStatusResponse {
  transactionId: string;
  status: TransactionLifecycleStatus;
  blockHeight?: number;
  reason?: string;
}

export interface NetworkStatusResponse {
  network: string;
  validatorId: number;
  running: boolean;
  latestBlockHeight: number | null;
  latestBlockHash: string | null;
}

export interface BalanceResponse {
  balance: string;
}

export interface NonceResponse {
  nonce: string;
}

export interface ApiErrorPayload {
  error?: {
	code?: string;
	message?: string;
  };
  currentNonce?: string;
}
