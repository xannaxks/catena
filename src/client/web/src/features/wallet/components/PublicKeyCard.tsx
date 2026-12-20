import { useState } from 'react';
import { Button } from '../../../components/ui/Button';
import { Card } from '../../../components/ui/Card';

interface PublicKeyCardProps {
  publicKey: string;
}

export function PublicKeyCard({ publicKey }: PublicKeyCardProps) {
  const [copied, setCopied] = useState(false);

  const handleCopy = async () => {
	try {
	  await navigator.clipboard.writeText(publicKey);
	  setCopied(true);
	  window.setTimeout(() => setCopied(false), 2000);
	} catch {
	  setCopied(false);
	}
  };

  return (
	<Card className="space-y-3">
	  <div className="flex items-center justify-between gap-3">
		<h2 className="text-sm font-semibold uppercase tracking-wide text-catena-muted">
		  Public key / Receive
		</h2>
		<Button variant="ghost" onClick={() => void handleCopy()} className="px-2.5 py-1.5 text-xs">
		  {copied ? 'Copied' : 'Copy'}
		</Button>
	  </div>
	  <p className="break-all rounded-xl border border-catena-border bg-catena-bg px-3 py-2 font-mono text-xs text-catena-text">
		{publicKey}
	  </p>
	  <p className="text-xs text-catena-muted">
		Share this public key to receive tokens. It is safe to display publicly.
	  </p>
	</Card>
  );
}
