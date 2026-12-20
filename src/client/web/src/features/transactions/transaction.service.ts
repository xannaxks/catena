import { NETWORK, PROTOCOL_VERSION } from '../../lib/config';
import { submitTransaction, getTransactionStatus } from '../../services/api/endpoints';
import type {
  TransactionStatusResponse,
  TransactionSubmitRequest,
} from '../../services/api/api.types';
import type { UnlockedWallet } from '../wallet/wallet.types';
import { signTransactionFields } from './transaction-codec';
import type { SignedTransactionData } from './transaction.types';

export function createSignedTransaction(
  wallet: UnlockedWallet,
  recipient: string,
  amountBaseUnits: bigint,
  nonce: bigint,
): SignedTransactionData {
  return signTransactionFields(
	{
	  sender: wallet.publicKeyHex,
	  recipient,
	  amount: amountBaseUnits,
	  nonce,
	},
	wallet.secretKey,
  );
}

export function toSubmitRequest(signed: SignedTransactionData): TransactionSubmitRequest {
  return {
	version: PROTOCOL_VERSION,
	network: NETWORK,
	sender: signed.sender,
	recipient: signed.recipient,
	amount: signed.amount.toString(),
	nonce: signed.nonce.toString(),
	signature: signed.signature,
  };
}

export async function submitSignedTransaction(
  signed: SignedTransactionData,
  idempotencyKey?: string,
): Promise<TransactionStatusResponse> {
  return submitTransaction(toSubmitRequest(signed), idempotencyKey);
}

export interface WaitForFinalOptions {
  intervalMs?: number;
  timeoutMs?: number;
  signal?: AbortSignal;
  onUpdate?: (status: TransactionStatusResponse) => void;
}

function delay(ms: number, signal?: AbortSignal): Promise<void> {
  return new Promise((resolve, reject) => {
	if (signal?.aborted) {
	  reject(new Error('Cancelled'));
	  return;
	}
	const timer = setTimeout(() => {
	  signal?.removeEventListener('abort', onAbort);
	  resolve();
	}, ms);
	const onAbort = () => {
	  clearTimeout(timer);
	  reject(new Error('Cancelled'));
	};
	signal?.addEventListener('abort', onAbort, { once: true });
  });
}

export async function waitForTransactionFinal(
  transactionId: string,
  options: WaitForFinalOptions = {},
): Promise<TransactionStatusResponse> {
  const intervalMs = options.intervalMs ?? 750;
  const deadline = Date.now() + (options.timeoutMs ?? 30000);
  let last: TransactionStatusResponse = {
	transactionId,
	status: 'pending',
  };
  while (Date.now() < deadline) {
	if (options.signal?.aborted) {
	  throw new Error('Cancelled');
	}
	last = await getTransactionStatus(transactionId);
	options.onUpdate?.(last);
	if (last.status === 'confirmed' || last.status === 'failed') {
	  return last;
	}
	await delay(intervalMs, options.signal);
  }
  return last;
}
