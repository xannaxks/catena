import type { AccountResponse } from '../../../services/api/api.types';
import { PublicKeyCard } from '../../wallet/components/PublicKeyCard';
import { AccountNonce } from './AccountNonce';
import { BalanceCard } from './BalanceCard';

interface AccountOverviewProps {
  account: AccountResponse | null;
  balanceBaseUnits: bigint;
  nonce: bigint;
  loading: boolean;
  error: string | null;
  onRefresh: () => void;
}

export function AccountOverview({
  account,
  balanceBaseUnits,
  nonce,
  loading,
  error,
  onRefresh,
}: AccountOverviewProps) {
  if (!account) {
	return (
	  <div className="rounded-2xl border border-catena-border bg-catena-surface p-5 text-sm text-catena-muted">
		{error ? (
		  <div className="space-y-3">
			<p role="alert" className="text-catena-error">
			  {error}
			</p>
			<button
			  type="button"
			  onClick={onRefresh}
			  className="rounded-lg bg-catena-primary px-3 py-1.5 text-sm font-semibold text-catena-text hover:bg-catena-primary-strong"
			>
			  Retry
			</button>
		  </div>
		) : (
		  'Loading account…'
		)}
	  </div>
	);
  }

  return (
	<div className="space-y-4">
	  {error ? (
		<p role="alert" className="rounded-xl border border-catena-error/40 bg-catena-surface px-4 py-3 text-sm text-catena-error">
		  {error}
		</p>
	  ) : null}
	  <div className="grid gap-4 md:grid-cols-2">
		<BalanceCard
		  balanceBaseUnits={balanceBaseUnits}
		  loading={loading}
		  onRefresh={onRefresh}
		/>
		<AccountNonce nonce={nonce} network={account.network} />
	  </div>
	  <PublicKeyCard publicKey={account.publicKey} />
	</div>
  );
}
