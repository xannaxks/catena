import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { verifyEd25519 } from '../../lib/crypto/ed25519';
import { bytesToHex, hexToBytes } from '../../lib/crypto/encoding';
import { resetBackendSelectionForTests } from '../../services/api/backend-selector';
import { importWalletFromMnemonic } from '../wallet/wallet.service';
import { authenticateWallet } from './auth.service';

const MNEMONIC =
  'abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon art';

function jsonResponse(body: unknown, status = 200): Response {
  return new Response(JSON.stringify(body), {
	status,
	headers: { 'Content-Type': 'application/json' },
  });
}

describe('challenge-response wallet authentication', () => {
  beforeEach(() => {
	resetBackendSelectionForTests();
  });

  afterEach(() => {
	vi.restoreAllMocks();
	vi.unstubAllEnvs();
  });

  it('signs the challenge locally and never sends mnemonic or private-key material', async () => {
	const wallet = importWalletFromMnemonic(MNEMONIC);
	const challenge = new Uint8Array(32).fill(0xab);
	const fetchMock = vi
	  .fn<typeof fetch>()
	  .mockResolvedValueOnce(
		jsonResponse({
		  challengeId: 'challenge-1',
		  challenge: bytesToHex(challenge),
		  expiresAt: 1900000000,
		}),
	  )
	  .mockResolvedValueOnce(
		jsonResponse({
		  publicKey: wallet.publicKeyHex,
		  expiresAt: 1900086400,
		  account: {
			publicKey: wallet.publicKeyHex,
			balance: '0',
			nonce: '0',
			network: 'testnet',
		  },
		}),
	  );
	vi.stubGlobal('fetch', fetchMock);

	const session = await authenticateWallet(wallet);
	expect(session.publicKey).toBe(wallet.publicKeyHex);
	expect(fetchMock).toHaveBeenCalledTimes(2);

	const challengeCall = fetchMock.mock.calls[0];
	expect(challengeCall[0]).toBe('/v1/auth/challenge');
	const challengeInit = challengeCall[1];
	expect(challengeInit?.credentials).toBe('include');
	expect((challengeInit?.headers as Record<string, string>)['X-Catena-Request']).toBe('1');
	expect(challengeInit?.body).toBe(JSON.stringify({ publicKey: wallet.publicKeyHex }));

	const verifyCall = fetchMock.mock.calls[1];
	expect(verifyCall[0]).toBe('/v1/auth/verify');
	const verifyBody = JSON.parse(String(verifyCall[1]?.body)) as Record<string, string>;
	expect(Object.keys(verifyBody).sort()).toEqual(['challengeId', 'publicKey', 'signature']);
	expect(verifyBody.challengeId).toBe('challenge-1');
	expect(verifyBody.publicKey).toBe(wallet.publicKeyHex);
	expect(
	  verifyEd25519(challenge, hexToBytes(verifyBody.signature), wallet.publicKey),
	).toBe(true);

	const allBodies = fetchMock.mock.calls.map((call) => String(call[1]?.body ?? '')).join(' ');
	expect(allBodies).not.toContain('abandon');
	expect(allBodies).not.toContain(bytesToHex(wallet.secretKey));
  });
});
