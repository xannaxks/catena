import { useState } from 'react';
import { Link, useNavigate } from 'react-router-dom';
import { Button } from '../components/ui/Button';
import { Card } from '../components/ui/Card';
import { useToast } from '../components/ui/Toast';
import { AccountOverview } from '../features/account/components/AccountOverview';
import { RecentTransactions } from '../features/transactions/components/RecentTransactions';
import { addRecentTransaction } from '../features/transactions/transaction-history';
import { waitForTransactionFinal } from '../features/transactions/transaction.service';
import { WalletUnlock } from '../features/wallet/components/WalletUnlock';
import { useAccount } from '../hooks/useAccount';
import { useAuth } from '../hooks/useAuth';
import { useWallet } from '../hooks/useWallet';
import { ENABLE_DEV_FAUCET } from '../lib/config';
import { ApiError } from '../services/api/api-client';
import { requestFaucet } from '../services/api/endpoints';

export function CabinetPage() {
  const { publicKey, logout, markExpired } = useAuth();
  const { isUnlocked, lock } = useWallet();
  const { account, loading, error, balanceBaseUnits, nonce, refresh } = useAccount();
  const { showToast } = useToast();
  const navigate = useNavigate();
  const [faucetBusy, setFaucetBusy] = useState(false);

  const handleFaucet = async () => {
	if (!publicKey) {
	  return;
	}
	setFaucetBusy(true);
	try {
	  const submitted = await requestFaucet();
	  addRecentTransaction(publicKey, {
		transactionId: submitted.transactionId,
		direction: 'faucet',
		createdAt: Date.now(),
		status: submitted.status,
	  });
	  const final = await waitForTransactionFinal(submitted.transactionId, {
		timeoutMs: 8000,
		onUpdate: (update) => {
		  addRecentTransaction(publicKey, {
			transactionId: update.transactionId,
			direction: 'faucet',
			createdAt: Date.now(),
			status: update.status,
		  });
		},
	  });
	  await refresh();
	  if (final.status === 'confirmed') {
		showToast('Test tokens received', 'success');
	  } else if (final.status === 'failed') {
		showToast('Faucet transaction failed', 'error');
	  } else {
		showToast('Faucet transaction is still pending', 'info');
	  }
	} catch (faucetError) {
	  if (faucetError instanceof ApiError && faucetError.status === 401) {
		markExpired();
		navigate('/login', { replace: true, state: { reason: 'expired' } });
		return;
	  }
	  showToast(
		faucetError instanceof Error ? faucetError.message : 'Faucet request failed',
		'error',
	  );
	} finally {
	  setFaucetBusy(false);
	}
  };

  const handleLogout = async () => {
	await logout();
	navigate('/');
  };

  return (
	<div className="space-y-6">
	  <div className="flex flex-wrap items-center justify-between gap-3">
		<h1 className="text-2xl font-bold tracking-tight text-catena-text">Account cabinet</h1>
		<div className="flex flex-wrap gap-2">
		  <Link to="/app/send">
			<Button>Send tokens</Button>
		  </Link>
		  {ENABLE_DEV_FAUCET ? (
			<Button variant="secondary" onClick={() => void handleFaucet()} disabled={faucetBusy}>
			  {faucetBusy ? 'Requesting…' : 'Get test tokens'}
			</Button>
		  ) : null}
		  {isUnlocked ? (
			<Button variant="ghost" onClick={lock}>
			  Lock wallet
			</Button>
		  ) : null}
		  <Button variant="ghost" onClick={() => void handleLogout()}>
			Logout
		  </Button>
		</div>
	  </div>

	  {!isUnlocked ? <WalletUnlock /> : null}

	  <AccountOverview
		account={account}
		balanceBaseUnits={balanceBaseUnits}
		nonce={nonce}
		loading={loading}
		error={error}
		onRefresh={() => void refresh()}
	  />

	  {publicKey ? <RecentTransactions publicKey={publicKey} /> : null}

	  <Card className="text-xs text-catena-muted">
		Account data is fetched from the validator API and is authoritative. The balance shown
		in the browser is never used to sign a transaction; only the signed transfer and the
		validator’s execution result update account state.
	  </Card>
	</div>
  );
}
