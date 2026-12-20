import { useState } from 'react';
import { Button } from '../../../components/ui/Button';

interface MnemonicDisplayProps {
  mnemonic: string;
}

export function MnemonicDisplay({ mnemonic }: MnemonicDisplayProps) {
  const [copied, setCopied] = useState(false);
  const words = mnemonic.split(' ');

  const handleCopy = async () => {
	try {
	  await navigator.clipboard.writeText(mnemonic);
	  setCopied(true);
	  window.setTimeout(() => setCopied(false), 2000);
	} catch {
	  setCopied(false);
	}
  };

  return (
	<div className="space-y-4">
	  <div className="rounded-xl border border-catena-warning/40 bg-catena-accent/20 p-3 text-sm text-catena-text">
		Anyone with these 24 words can control this wallet. Write them down offline
		and never share them. They are shown only for this session.
	  </div>
	  <ol className="grid grid-cols-2 gap-2 sm:grid-cols-3">
		{words.map((word, index) => (
		  <li
			key={`${index}-${word}`}
			className="flex items-center gap-2 rounded-lg border border-catena-border bg-catena-bg px-3 py-2 text-sm"
		  >
			<span className="w-5 text-right text-xs text-catena-muted">{index + 1}.</span>
			<span className="font-mono text-catena-text">{word}</span>
		  </li>
		))}
	  </ol>
	  <Button variant="ghost" onClick={() => void handleCopy()}>
		{copied ? 'Copied' : 'Copy recovery phrase'}
	  </Button>
	</div>
  );
}
