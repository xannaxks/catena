import { useCallback, useEffect, useState } from 'react';
import { Link, useNavigate, useParams } from 'react-router-dom';
import { Button } from '../components/ui/Button';
import { TransactionStatus } from '../features/transactions/components/TransactionStatus';
import { useAccount } from '../hooks/useAccount';
import { useAuth } from '../hooks/useAuth';
import { isHexString } from '../lib/crypto/encoding';
import { ApiError } from '../services/api/api-client';
import type { TransactionStatusResponse } from '../services/api/api.types';
import { getTransactionStatus } from '../services/api/endpoints';

export function TransactionDetailsPage() {
  const { id } = useParams<{ id: string }>();
  const { markExpired } = useAuth();
  const { refresh } = useAccount();
  const navigate = useNavigate();
  const [status, setStatus] = useState<TransactionStatusResponse | null>(null);
  const [loading, setLoading] = useState(true);
  const [error, setError] = useState<string | null>(null);

  const validId = typeof id === 'string' && isHexString(id, 32);

  const loadOnce = useCallback(async () => {
	if (!validId || !id) {
	  setError('Invalid transaction identifier');
	  setLoading(false);
	  return;
	}
	setLoading(true);
	try {
	  const next = await getTransactionStatus(id);
	  setStatus(next);
	  setError(null);
	  if (next.status === 'confirmed') {
		await refresh();
	  }
	} catch (loadError) {
	  if (loadError instanceof ApiError && loadError.status === 401) {
		markExpired();
		navigate('/login', { replace: true, state: { reason: 'expired' } });
		return;
	  }
	  setError(loadError instanceof Error ? loadError.message : 'Failed to load transaction');
	} finally {
	  setLoading(false);
	}
  }, [id, validId, refresh, markExpired, navigate]);

  useEffect(() => {
	if (!validId || !id) {
	  setError('Invalid transaction identifier');
	  setLoading(false);
	  return;
	}
	let cancelled = false;
	let timer: number | undefined;
	const poll = async () => {
	  try {
		const next = await getTransactionStatus(id);
		if (cancelled) {
		  return;
		}
		setStatus(next);
		setError(null);
		setLoading(false);
		if (next.status === 'confirmed') {
		  void refresh();
		}
		if (next.status === 'pending') {
		  timer = window.setTimeout(() => void poll(), 1500);
		}
	  } catch (pollError) {
		if (cancelled) {
		  return;
		}
		if (pollError instanceof ApiError && pollError.status === 401) {
		  markExpired();
		  navigate('/login', { replace: true, state: { reason: 'expired' } });
		  return;
		}
		setError(pollError instanceof Error ? pollError.message : 'Failed to load transaction');
		setLoading(false);
		timer = window.setTimeout(() => void poll(), 3000);
	  }
	};
	void poll();
	return () => {
	  cancelled = true;
	  if (timer !== undefined) {
		window.clearTimeout(timer);
	  }
	};
  }, [id, validId, refresh, markExpired, navigate]);

  return (
	<div className="space-y-6">
	  <div className="flex flex-wrap items-center justify-between gap-3">
		<h1 className="text-2xl font-bold tracking-tight text-catena-text">Transaction details</h1>
		<Link
		  to="/app"
		  className="text-sm font-medium text-catena-text underline-offset-2 hover:underline"
		>
		  Back to cabinet
		</Link>
	  </div>

	  <TransactionStatus
		status={status}
		loading={loading}
		error={error}
		onRefresh={() => void loadOnce()}
	  />

	  <div className="flex flex-wrap gap-3">
		<Button variant="ghost" onClick={() => navigate('/app')}>
		  Return to cabinet
		</Button>
		<Button variant="secondary" onClick={() => navigate('/app/send')}>
		  Send another transfer
		</Button>
	  </div>
	</div>
  );
}
