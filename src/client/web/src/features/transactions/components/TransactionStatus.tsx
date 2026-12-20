import { Button } from '../../../components/ui/Button';
import { Card } from '../../../components/ui/Card';
import { LoadingSpinner } from '../../../components/ui/LoadingSpinner';
import type { TransactionStatusResponse } from '../../../services/api/api.types';

interface TransactionStatusProps {
  status: TransactionStatusResponse | null;
  loading: boolean;
  error: string | null;
  onRefresh?: () => void;
}

const statusStyles: Record<string, string> = {
  pending: 'bg-catena-accent/50 text-catena-warning',
  confirmed: 'bg-catena-secondary/60 text-catena-success',
  failed: 'bg-catena-error/15 text-catena-error',
};

export function TransactionStatus({ status, loading, error, onRefresh }: TransactionStatusProps) {
  return (
	<Card className="space-y-4">
	  <div className="flex flex-wrap items-center justify-between gap-3">
		<h2 className="text-sm font-semibold uppercase tracking-wide text-catena-muted">
		  Transaction status
		</h2>
		{onRefresh ? (
		  <Button variant="ghost" onClick={onRefresh} disabled={loading} className="px-2.5 py-1.5 text-xs">
			{loading ? 'Refreshing…' : 'Refresh'}
		  </Button>
		) : null}
	  </div>
	  {error ? (
		<p role="alert" className="text-sm text-catena-error">
		  {error}
		</p>
	  ) : null}
	  {!status && loading ? <LoadingSpinner label="Loading transaction…" /> : null}
	  {status ? (
		<div className="space-y-3">
		  <div className="flex flex-wrap items-center gap-3">
			<span
			  className={`rounded-full px-3 py-1 text-xs font-semibold uppercase tracking-wide ${
				statusStyles[status.status] ?? statusStyles.pending
			  }`}
			>
			  {status.status}
			</span>
			{status.blockHeight !== undefined ? (
			  <span className="text-sm text-catena-muted">
				Block height <span className="font-mono text-catena-text">{status.blockHeight}</span>
			  </span>
			) : null}
		  </div>
		  <p className="break-all font-mono text-xs text-catena-muted">{status.transactionId}</p>
		  {status.reason ? (
			<p className="text-sm text-catena-error">
			  Reason: {status.reason === 'rejected_by_execution' ? 'Rejected during execution' : status.reason}
			</p>
		  ) : null}
		  <p className="text-xs text-catena-muted">
			Pending means the validator accepted the transaction for ordering. Confirmed means it
			was executed and committed in a block.
		  </p>
		</div>
	  ) : null}
	</Card>
  );
}
