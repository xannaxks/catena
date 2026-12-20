import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { ApiError, requestJson } from './api-client';
import { getSession } from './endpoints';
import { resetBackendSelectionForTests } from './backend-selector';

function jsonResponse(body: unknown, status = 200): Response {
  return new Response(JSON.stringify(body), {
	status,
	headers: { 'Content-Type': 'application/json' },
  });
}

describe('validator API client', () => {
  beforeEach(() => {
	resetBackendSelectionForTests();
  });

  afterEach(() => {
	vi.restoreAllMocks();
	vi.unstubAllEnvs();
  });

  it('parses structured API errors including stale nonce details', async () => {
	vi.stubGlobal(
	  'fetch',
	  vi.fn<typeof fetch>().mockResolvedValue(
		jsonResponse(
		  {
			error: { code: 'stale_nonce', message: 'transaction nonce is stale' },
			currentNonce: '4',
		  },
		  409,
		),
	  ),
	);
	await expect(
	  requestJson('/v1/transactions', { method: 'POST', body: {} }, (value) => value),
	).rejects.toMatchObject({
	  name: 'ApiError',
	  status: 409,
	  code: 'stale_nonce',
	  currentNonce: '4',
	});
  });

  it('retries another configured endpoint after a network failure', async () => {
	vi.stubEnv('VITE_API_SERVERS', 'http://first.invalid,http://second.invalid');
	const fetchMock = vi
	  .fn<typeof fetch>()
	  .mockRejectedValueOnce(new TypeError('network down'))
	  .mockResolvedValueOnce(jsonResponse({ ok: true }));
	vi.stubGlobal('fetch', fetchMock);

	const result = await requestJson('/v1/network/status', { retryNetwork: true }, (value) => value);
	expect(result).toEqual({ ok: true });
	expect(fetchMock).toHaveBeenCalledTimes(2);
	expect(fetchMock.mock.calls[0][0]).toBe('http://first.invalid/v1/network/status');
	expect(fetchMock.mock.calls[1][0]).toBe('http://second.invalid/v1/network/status');
  });

  it('rejects malformed session responses', async () => {
	vi.stubGlobal(
	  'fetch',
	  vi.fn<typeof fetch>().mockResolvedValue(
		jsonResponse({
		  publicKey: 'not-hex',
		  expiresAt: 1,
		  account: { publicKey: 'not-hex', balance: '0', nonce: '0', network: 'testnet' },
		}),
	  ),
	);
	await expect(getSession()).rejects.toBeInstanceOf(ApiError);
  });

  it('reports session validation failures with 401', async () => {
	vi.stubGlobal(
	  'fetch',
	  vi.fn<typeof fetch>().mockResolvedValue(
		jsonResponse({ error: { code: 'session_invalid', message: 'session is missing or expired' } }, 401),
	  ),
	);
	await expect(getSession()).rejects.toMatchObject({
	  status: 401,
	  code: 'session_invalid',
	});
  });
});
