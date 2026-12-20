import { Button } from '../../../components/ui/Button';
import { Card } from '../../../components/ui/Card';
import { TOKEN_DECIMALS } from '../../../lib/config';
import { formatTokenDisplay } from '../../../lib/format/amount';

interface BalanceCardProps {
  balanceBaseUnits: bigint;
  loading?: boolean;
  onRefresh?: () => void;
}

export function BalanceCard({ balanceBaseUnits, loading, onRefresh }: BalanceCardProps) {
  return (
	<Card className="space-y-2">
	  <div className="flex items-center justify-between gap-3">
		<h2 className="text-sm font-semibold uppercase tracking-wide text-catena-muted">
		  Balance
		</h2>
		{onRefresh ? (
		  <Button variant="ghost" onClick={onRefresh} disabled={loading} className="px-2.5 py-1.5 text-xs">
			{loading ? 'Refreshing…' : 'Refresh'}
		  </Button>
		) : null}
	  </div>
	  <p className="text-3xl font-bold tracking-tight text-catena-text">
		{formatTokenDisplay(balanceBaseUnits, TOKEN_DECIMALS)}{' '}
		<span className="text-base font-medium text-catena-muted">CAT</span>
	  </p>
	  <p className="text-xs text-catena-muted">
		Base units: {balanceBaseUnits.toString()} ({TOKEN_DECIMALS} decimal display convention)
	  </p>
	</Card>
  );
}
