import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { verifyEd25519 } from '../../lib/crypto/ed25519';
import { bytesToHex, hexToBytes } from '../../lib/crypto/encoding';
import { resetBackendSelectionForTests } from '../../services/api/backend-selector';
import { deriveWalletFromSeed } from '../wallet/key-derivation';
import { transactionSigningPayload } from './transaction-codec';
import {
  createSignedTransaction,
  submitSignedTransaction,
  toSubmitRequest,
} from './transaction.service';

function seedBytes(): Uint8Array {
  const seed = new Uint8Array(32);
  for (let i = 0; i < seed.length; i += 1) {
	seed[i] = i + 1;
  }
  return seed;
}

function jsonResponse(body: unknown, status = 200): Response {
  return new Response(JSON.stringify(body), {
	status,
	headers: { 'Content-Type': 'application/json' },
  });
}

describe('transaction service', () => {
  beforeEach(() => {
	resetBackendSelectionForTests();
  });

  afterEach(() => {
	vi.restoreAllMocks();
	vi.unstubAllEnvs();
  });

  it('creates a canonical signed request without leaking secret material', () => {
	const wallet = deriveWalletFromSeed(seedBytes());
	const recipient = '22'.repeat(32);
	const signed = createSignedTransaction(wallet, recipient, 125000000n, 3n);
	const request = toSubmitRequest(signed);

	expect(request).toMatchObject({
	  version: 1,
	  network: 'testnet',
	  sender: wallet.publicKeyHex,
	  recipient,
	  amount: '125000000',
	  nonce: '3',
	});
	expect(request.signature).toHaveLength(128);

	const payload = transactionSigningPayload({
	  sender: wallet.publicKeyHex,
	  recipient,
	  amount: 125000000n,
	  nonce: 3n,
	});
	expect(
	  verifyEd25519(payload, hexToBytes(request.signature), wallet.publicKey),
	).toBe(true);

	const serialized = JSON.stringify(request);
	expect(serialized).not.toContain(bytesToHex(wallet.secretKey));
  });

  it('submits signed transactions with CSRF and credentials headers', async () => {
	const wallet = deriveWalletFromSeed(seedBytes());
	const signed = createSignedTransaction(wallet, '22'.repeat(32), 10n, 0n);
	const fetchMock = vi.fn<typeof fetch>().mockResolvedValue(
	  jsonResponse(
		{ transactionId: 'ab'.repeat(32), status: 'pending' },
		202,
	  ),
	);
	vi.stubGlobal('fetch', fetchMock);

	const result = await submitSignedTransaction(signed, 'request-1');
	expect(result.status).toBe('pending');
	const [url, init] = fetchMock.mock.calls[0];
	expect(url).toBe('/v1/transactions');
	expect(init?.method).toBe('POST');
	expect(init?.credentials).toBe('include');
	const headers = init?.headers as Record<string, string>;
	expect(headers['X-Catena-Request']).toBe('1');
	expect(headers['Idempotency-Key']).toBe('request-1');
  });

  it('surfaces stale nonce conflicts with the current nonce', async () => {
	const wallet = deriveWalletFromSeed(seedBytes());
	const signed = createSignedTransaction(wallet, '22'.repeat(32), 10n, 0n);
	vi.stubGlobal(
	  'fetch',
	  vi.fn<typeof fetch>().mockResolvedValue(
		jsonResponse(
		  {
			error: { code: 'stale_nonce', message: 'transaction nonce is stale' },
			currentNonce: '2',
		  },
		  409,
		),
	  ),
	);
	await expect(submitSignedTransaction(signed)).rejects.toMatchObject({
	  status: 409,
	  code: 'stale_nonce',
	  currentNonce: '2',
	});
  });
});
