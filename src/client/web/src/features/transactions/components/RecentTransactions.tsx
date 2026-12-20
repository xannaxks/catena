import { useEffect, useState } from 'react';
import { Link } from 'react-router-dom';
import { Card } from '../../../components/ui/Card';
import { TOKEN_DECIMALS } from '../../../lib/config';
import { formatTokenDisplay } from '../../../lib/format/amount';
import type { TransactionLifecycleStatus } from '../../../services/api/api.types';
import { getTransactionStatus } from '../../../services/api/endpoints';
import {
  loadRecentTransactions,
  saveRecentTransactions,
  type RecentTransactionEntry,
} from '../transaction-history';

interface RecentTransactionsProps {
  publicKey: string;
}

export function RecentTransactions({ publicKey }: RecentTransactionsProps) {
  const [entries, setEntries] = useState<RecentTransactionEntry[]>([]);

  useEffect(() => {
	let cancelled = false;
	setEntries(loadRecentTransactions(publicKey));
	const timer = window.setInterval(() => {
	  const current = loadRecentTransactions(publicKey);
	  const pending = current.filter(
		(entry) => entry.status !== 'confirmed' && entry.status !== 'failed',
	  );
	  if (pending.length === 0) {
		return;
	  }
	  void Promise.all(
		pending.map(async (entry) => {
		  try {
			const status = await getTransactionStatus(entry.transactionId);
			return { id: entry.transactionId, status: status.status };
		  } catch {
			return null;
		  }
		}),
	  ).then((updates) => {
		if (cancelled) {
		  return;
		}
		const valid = updates.filter(
		  (update): update is { id: string; status: TransactionLifecycleStatus } => update !== null,
		);
		if (valid.length === 0) {
		  return;
		}
		const merged = current.map((entry) => {
		  const update = valid.find((item) => item.id === entry.transactionId);
		  return update ? { ...entry, status: update.status } : entry;
		});
		saveRecentTransactions(publicKey, merged);
		setEntries(merged);
	  });
	}, 1500);
	return () => {
	  cancelled = true;
	  window.clearInterval(timer);
	};
  }, [publicKey]);

  return (
	<Card className="space-y-3">
	  <h2 className="text-sm font-semibold uppercase tracking-wide text-catena-muted">
		Recent transactions (this session)
	  </h2>
	  {entries.length === 0 ? (
		<p className="text-sm text-catena-muted">No transactions submitted in this session yet.</p>
	  ) : (
		<ul className="divide-y divide-catena-border">
		  {entries.map((entry) => (
			<li key={entry.transactionId} className="flex flex-wrap items-center justify-between gap-2 py-2.5 text-sm">
			  <div className="min-w-0">
				<Link
				  to={`/app/transactions/${entry.transactionId}`}
				  className="font-medium text-catena-text underline-offset-2 hover:underline"
				>
				  {entry.direction === 'faucet' ? 'Faucet transfer' : 'Sent transfer'}
				</Link>
				<p className="truncate font-mono text-xs text-catena-muted">
				  {entry.transactionId}
				</p>
			  </div>
			  <div className="flex items-center gap-3">
				{entry.amount ? (
				  <span className="text-catena-text">
					{formatTokenDisplay(BigInt(entry.amount), TOKEN_DECIMALS)} CAT
				  </span>
				) : null}
				<span className="rounded-full bg-catena-bg px-2.5 py-1 text-xs font-medium text-catena-muted">
				  {entry.status ?? 'pending'}
				</span>
			  </div>
			</li>
		  ))}
		</ul>
	  )}
	</Card>
  );
}
