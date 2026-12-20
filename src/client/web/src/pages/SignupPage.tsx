import { useEffect, useRef, useState } from 'react';
import { useNavigate } from 'react-router-dom';
import { Button } from '../components/ui/Button';
import { Card } from '../components/ui/Card';
import { useToast } from '../components/ui/Toast';
import { WalletConfirmation } from '../features/auth/components/WalletConfirmation';
import { authenticateWallet, registerWallet } from '../features/auth/auth.service';
import { MnemonicDisplay } from '../features/wallet/components/MnemonicDisplay';
import { clearWalletSecrets, createWallet } from '../features/wallet/wallet.service';
import type { UnlockedWallet } from '../features/wallet/wallet.types';
import { useAuth } from '../hooks/useAuth';
import { useWallet } from '../hooks/useWallet';
import { ENABLE_DEV_FAUCET } from '../lib/config';
import { ApiError } from '../services/api/api-client';
import { requestFaucet } from '../services/api/endpoints';

interface PendingWallet {
  mnemonic: string;
  wallet: UnlockedWallet;
}

type Step = 'intro' | 'display' | 'confirm';

export function SignupPage() {
  const { markAuthenticated } = useAuth();
  const { setWallet } = useWallet();
  const { showToast } = useToast();
  const navigate = useNavigate();
  const [step, setStep] = useState<Step>('intro');
  const [pending, setPending] = useState<PendingWallet | null>(null);
  const [submitting, setSubmitting] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const pendingRef = useRef<PendingWallet | null>(null);

  useEffect(() => {
	pendingRef.current = pending;
  }, [pending]);

  useEffect(() => {
	return () => {
	  if (pendingRef.current) {
		clearWalletSecrets(pendingRef.current.wallet);
	  }
	};
  }, []);

  const startOver = () => {
	if (pending) {
	  clearWalletSecrets(pending.wallet);
	}
	pendingRef.current = null;
	setPending(null);
	setStep('intro');
	setError(null);
  };

  const handleGenerate = () => {
	setError(null);
	const created = createWallet();
	pendingRef.current = created;
	setPending(created);
	setStep('display');
  };

  const handleConfirmed = async () => {
	if (!pending) {
	  return;
	}
	setSubmitting(true);
	setError(null);
	try {
	  await registerWallet(pending.wallet);
	  const session = await authenticateWallet(pending.wallet);
	  markAuthenticated(session);
	  // Ownership of the wallet moves to WalletProvider; do not let the
	  // SignupPage unmount cleanup zero the secret key now in active use.
	  pendingRef.current = null;
	  setWallet(pending.wallet);
	  setPending(null);
	  setStep('intro');
	  showToast('Wallet created and registered', 'success');
	  if (ENABLE_DEV_FAUCET) {
		try {
		  await requestFaucet();
		  showToast('Test tokens requested from the development faucet', 'success');
		} catch {
		  showToast('Account created, but the development faucet is unavailable', 'info');
		}
	  }
	  navigate('/app', { replace: true });
	} catch (registrationError) {
	  const message =
		registrationError instanceof ApiError
		  ? registrationError.message
		  : 'Unable to reach the validator API.';
	  setError(
		`${message} Your recovery phrase is still shown here; save it before leaving and retry when the validator is available.`,
	  );
	  setStep('display');
	} finally {
	  setSubmitting(false);
	}
  };

  return (
	<Card className="space-y-6">
	  <div>
		<h1 className="text-2xl font-bold tracking-tight text-catena-text">Create wallet</h1>
		<p className="mt-2 text-sm text-catena-muted">
		  Your 24-word recovery phrase and Ed25519 key are generated locally in your browser.
		  The validator only receives your public key.
		</p>
	  </div>

	  {error ? (
		<p role="alert" className="rounded-xl border border-catena-error/40 bg-catena-bg px-3 py-2 text-sm text-catena-error">
		  {error}
		</p>
	  ) : null}

	  {step === 'intro' ? (
		<div className="space-y-4">
		  <Button onClick={handleGenerate}>Generate recovery phrase</Button>
		  <p className="text-xs text-catena-muted">
			No email, username, or password is required. The wallet is non-custodial: losing the
			recovery phrase means losing access to the account.
		  </p>
		</div>
	  ) : null}

	  {step === 'display' && pending ? (
		<div className="space-y-4">
		  <MnemonicDisplay mnemonic={pending.mnemonic} />
		  <div className="flex flex-wrap gap-3">
			<Button onClick={() => setStep('confirm')}>I saved it — continue</Button>
			<Button variant="ghost" onClick={startOver}>
			  Start over
			</Button>
		  </div>
		</div>
	  ) : null}

	  {step === 'confirm' && pending ? (
		<div className="space-y-4">
		  <WalletConfirmation
			mnemonic={pending.mnemonic}
			submitting={submitting}
			onConfirmed={() => void handleConfirmed()}
		  />
		  <Button variant="ghost" onClick={() => setStep('display')} disabled={submitting}>
			Back to recovery phrase
		  </Button>
		</div>
	  ) : null}
	</Card>
  );
}
