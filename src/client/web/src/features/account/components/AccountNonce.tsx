import { Card } from '../../../components/ui/Card';

interface AccountNonceProps {
  nonce: bigint;
  network: string;
}

export function AccountNonce({ nonce, network }: AccountNonceProps) {
  return (
	<Card className="space-y-3">
	  <h2 className="text-sm font-semibold uppercase tracking-wide text-catena-muted">
		Account details
	  </h2>
	  <dl className="grid grid-cols-2 gap-3 text-sm">
		<div>
		  <dt className="text-catena-muted">Account nonce</dt>
		  <dd className="font-mono text-catena-text">{nonce.toString()}</dd>
		</div>
		<div>
		  <dt className="text-catena-muted">Network</dt>
		  <dd className="font-medium text-catena-text">{network}</dd>
		</div>
	  </dl>
	  <p className="text-xs text-catena-muted">
		The nonce is a protocol sequence number. It is refreshed from the validator before
		signing a transfer.
	  </p>
	</Card>
  );
}
