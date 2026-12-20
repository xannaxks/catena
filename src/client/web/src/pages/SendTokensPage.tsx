import { Link } from 'react-router-dom';
import { Card } from '../components/ui/Card';
import { SendForm } from '../features/transactions/components/SendForm';
import { WalletUnlock } from '../features/wallet/components/WalletUnlock';
import { useWallet } from '../hooks/useWallet';

export function SendTokensPage() {
  const { isUnlocked } = useWallet();

  return (
	<div className="space-y-6">
	  <div className="flex flex-wrap items-center justify-between gap-3">
		<div>
		  <h1 className="text-2xl font-bold tracking-tight text-catena-text">Send tokens</h1>
		  <p className="mt-1 text-sm text-catena-muted">
			Transfers are signed in your browser and verified by validators.
		  </p>
		</div>
		<Link
		  to="/app"
		  className="text-sm font-medium text-catena-text underline-offset-2 hover:underline"
		>
		  Back to cabinet
		</Link>
	  </div>

	  {isUnlocked ? (
		<SendForm />
	  ) : (
		<div className="space-y-4">
		  <Card className="text-sm text-catena-muted">
			Your session is active, but your wallet is locked. Unlock it with your recovery phrase
			to sign a transfer.
		  </Card>
		  <WalletUnlock />
		</div>
	  )}
	</div>
  );
}
