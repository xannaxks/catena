import { useState } from 'react';
import { Link, useLocation, useNavigate } from 'react-router-dom';
import { Button } from '../components/ui/Button';
import { Card } from '../components/ui/Card';
import { useToast } from '../components/ui/Toast';
import { MnemonicInput } from '../features/auth/components/MnemonicInput';
import { authenticateWallet, registerWallet } from '../features/auth/auth.service';
import { isValidMnemonic } from '../features/wallet/mnemonic';
import { importWalletFromMnemonic } from '../features/wallet/wallet.service';
import type { UnlockedWallet } from '../features/wallet/wallet.types';
import { useAuth } from '../hooks/useAuth';
import { useWallet } from '../hooks/useWallet';
import { ApiError } from '../services/api/api-client';

interface LoginLocationState {
  reason?: string;
  from?: string;
}

export function LoginPage() {
  const { markAuthenticated } = useAuth();
  const { setWallet } = useWallet();
  const { showToast } = useToast();
  const navigate = useNavigate();
  const location = useLocation();
  const locationState = (location.state as LoginLocationState | null) ?? null;

  const [mnemonic, setMnemonic] = useState('');
  const [error, setError] = useState<string | undefined>();
  const [busy, setBusy] = useState(false);
  const [pendingWallet, setPendingWallet] = useState<UnlockedWallet | null>(null);

  const finishLogin = (wallet: UnlockedWallet) => {
	setWallet(wallet);
	setMnemonic('');
	setPendingWallet(null);
	setError(undefined);
	showToast('Wallet unlocked and signed in', 'success');
	navigate(locationState?.from && locationState.from.startsWith('/app') ? locationState.from : '/app', {
	  replace: true,
	});
  };

  const handleLogin = async () => {
	setError(undefined);
	if (!isValidMnemonic(mnemonic)) {
	  setError('Recovery phrase is invalid. Enter all 24 words from the BIP-39 English wordlist.');
	  return;
	}
	setBusy(true);
	let wallet: UnlockedWallet | null = null;
	try {
	  wallet = importWalletFromMnemonic(mnemonic);
	  const session = await authenticateWallet(wallet);
	  markAuthenticated(session);
	  finishLogin(wallet);
	} catch (loginError) {
	  if (loginError instanceof ApiError && (loginError.code === 'account_not_found' || loginError.status === 404)) {
		setPendingWallet(wallet);
		setError('No account is registered for this wallet. You can register it now.');
	  } else if (loginError instanceof ApiError) {
		if (wallet) {
		  wallet.secretKey.fill(0);
		}
		setError(loginError.message);
	  } else {
		if (wallet) {
		  wallet.secretKey.fill(0);
		}
		setError('Unable to sign in. Check the validator API and try again.');
	  }
	} finally {
	  setBusy(false);
	}
  };

  const handleRegisterAndLogin = async () => {
	if (!pendingWallet) {
	  return;
	}
	setBusy(true);
	setError(undefined);
	try {
	  await registerWallet(pendingWallet);
	  const session = await authenticateWallet(pendingWallet);
	  markAuthenticated(session);
	  finishLogin(pendingWallet);
	} catch (registrationError) {
	  setError(
		registrationError instanceof ApiError
		  ? registrationError.message
		  : 'Unable to register this wallet. Check the validator API and try again.',
	  );
	} finally {
	  setBusy(false);
	}
  };

  return (
	<Card className="space-y-6">
	  <div>
		<h1 className="text-2xl font-bold tracking-tight text-catena-text">Import / Login</h1>
		<p className="mt-2 text-sm text-catena-muted">
		  Enter your 24-word recovery phrase locally. Your browser derives the key and signs a
		  validator challenge; the phrase is never transmitted.
		</p>
	  </div>

	  {locationState?.reason === 'expired' ? (
		<p className="rounded-xl border border-catena-warning/40 bg-catena-accent/20 px-3 py-2 text-sm text-catena-text">
		  Your session expired or was revoked. Sign in again to continue.
		</p>
	  ) : null}

	  <MnemonicInput
		id="login-mnemonic"
		value={mnemonic}
		onChange={setMnemonic}
		error={error}
		disabled={busy}
	  />

	  <div className="flex flex-wrap gap-3">
		<Button onClick={() => void handleLogin()} disabled={busy || mnemonic.trim().length === 0}>
		  {busy ? 'Signing in…' : 'Login'}
		</Button>
		{pendingWallet ? (
		  <Button
			variant="secondary"
			onClick={() => void handleRegisterAndLogin()}
			disabled={busy}
		  >
			Register this wallet and continue
		  </Button>
		) : null}
	  </div>

	  <p className="text-xs text-catena-muted">
		Need a new wallet?{' '}
		<Link to="/signup" className="font-medium text-catena-text underline underline-offset-2">
		  Create one
		</Link>
		.
	  </p>
	</Card>
  );
}
