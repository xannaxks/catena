import { useEffect, useState } from 'react';
import { Link } from 'react-router-dom';
import { Button } from '../components/ui/Button';
import { Card } from '../components/ui/Card';
import { LoadingSpinner } from '../components/ui/LoadingSpinner';
import { NETWORK } from '../lib/config';
import type { NetworkStatusResponse } from '../services/api/api.types';
import { getNetworkStatus } from '../services/api/endpoints';

export function LandingPage() {
  const [status, setStatus] = useState<NetworkStatusResponse | null>(null);
  const [loading, setLoading] = useState(true);
  const [error, setError] = useState<string | null>(null);

  const loadStatus = async () => {
	setLoading(true);
	setError(null);
	try {
	  setStatus(await getNetworkStatus());
	} catch (loadError) {
	  setError(loadError instanceof Error ? loadError.message : 'Unable to reach the validator API');
	} finally {
	  setLoading(false);
	}
  };

  useEffect(() => {
	void loadStatus();
  }, []);

  return (
	<div className="min-h-screen bg-catena-bg">
	  <header className="border-b border-catena-border bg-catena-surface">
		<div className="mx-auto flex max-w-5xl items-center justify-between px-4 py-3">
		  <span className="text-lg font-bold tracking-tight text-catena-text">Catena</span>
		  <nav className="flex items-center gap-2 text-sm">
			<Link
			  to="/login"
			  className="rounded-lg px-3 py-1.5 font-medium text-catena-text hover:bg-catena-border/60"
			>
			  Import / Login
			</Link>
			<Link
			  to="/signup"
			  className="rounded-lg bg-catena-primary px-3 py-1.5 font-semibold text-catena-text hover:bg-catena-primary-strong"
			>
			  Create wallet
			</Link>
		  </nav>
		</div>
	  </header>

	  <main className="mx-auto max-w-5xl px-4 py-16">
		<div className="grid items-start gap-10 md:grid-cols-2">
		  <section className="space-y-6">
			<span className="inline-block rounded-full bg-catena-secondary/60 px-3 py-1 text-xs font-medium text-catena-text">
			  {NETWORK}
			</span>
			<h1 className="text-4xl font-bold leading-tight tracking-tight text-catena-text sm:text-5xl">
			  A calm, non-custodial wallet for Catena.
			</h1>
			<p className="text-base leading-relaxed text-catena-muted">
			  Your recovery phrase and private keys are generated and kept in your browser.
			  Validators verify signed transactions and remain authoritative for balances,
			  nonces, and confirmation.
			</p>
			<div className="flex flex-wrap gap-3">
			  <Link to="/signup">
				<Button>Create wallet</Button>
			  </Link>
			  <Link to="/login">
				<Button variant="secondary">Import / Login</Button>
			  </Link>
			</div>
		  </section>

		  <Card className="space-y-4">
			<h2 className="text-sm font-semibold uppercase tracking-wide text-catena-muted">
			  Network status
			</h2>
			{loading ? <LoadingSpinner label="Contacting validator API…" /> : null}
			{error ? (
			  <div className="space-y-3">
				<p role="alert" className="text-sm text-catena-error">
				  {error}
				</p>
				<Button variant="ghost" onClick={() => void loadStatus()}>
				  Retry
				</Button>
			  </div>
			) : null}
			{status ? (
			  <dl className="grid grid-cols-2 gap-3 text-sm">
				<div>
				  <dt className="text-catena-muted">Network</dt>
				  <dd className="font-medium text-catena-text">{status.network}</dd>
				</div>
				<div>
				  <dt className="text-catena-muted">Validator</dt>
				  <dd className="font-medium text-catena-text">#{status.validatorId}</dd>
				</div>
				<div>
				  <dt className="text-catena-muted">Running</dt>
				  <dd className="font-medium text-catena-text">{status.running ? 'Yes' : 'No'}</dd>
				</div>
				<div>
				  <dt className="text-catena-muted">Latest block</dt>
				  <dd className="font-mono text-catena-text">
					{status.latestBlockHeight ?? '—'}
				  </dd>
				</div>
			  </dl>
			) : null}
		  </Card>
		</div>
	  </main>

	  <footer className="border-t border-catena-border bg-catena-surface">
		<div className="mx-auto flex max-w-5xl flex-wrap items-center justify-between gap-2 px-4 py-4 text-xs text-catena-muted">
		  <span>Catena experimental prototype. Not for real assets.</span>
		  <span>Non-custodial browser wallet</span>
		</div>
	  </footer>
	</div>
  );
}
