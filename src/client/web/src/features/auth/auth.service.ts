import { signEd25519 } from '../../lib/crypto/ed25519';
import { bytesToHex, hexToBytes } from '../../lib/crypto/encoding';
import type { AccountResponse, SessionResponse } from '../../services/api/api.types';
import { registerAccount, requestChallenge, verifyChallenge } from '../../services/api/endpoints';
import type { UnlockedWallet } from '../wallet/wallet.types';

export async function registerWallet(wallet: UnlockedWallet): Promise<AccountResponse> {
  return registerAccount(wallet.publicKeyHex);
}

export async function authenticateWallet(wallet: UnlockedWallet): Promise<SessionResponse> {
  const challenge = await requestChallenge(wallet.publicKeyHex);
  const challengeBytes = hexToBytes(challenge.challenge);
  const signature = signEd25519(challengeBytes, wallet.secretKey);
  return verifyChallenge(wallet.publicKeyHex, challenge.challengeId, bytesToHex(signature));
}

export async function registerAndAuthenticate(wallet: UnlockedWallet): Promise<SessionResponse> {
  await registerWallet(wallet);
  return authenticateWallet(wallet);
}
