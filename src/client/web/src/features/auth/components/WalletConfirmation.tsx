import { useMemo, useState } from 'react';
import { Button } from '../../../components/ui/Button';
import { Input } from '../../../components/ui/Input';

interface WalletConfirmationProps {
  mnemonic: string;
  submitting: boolean;
  onConfirmed: () => void;
}

function pickIndices(): number[] {
  const indices = new Set<number>();
  const random = new Uint32Array(24);
  while (indices.size < 3) {
	crypto.getRandomValues(random);
	for (let i = 0; i < random.length && indices.size < 3; i += 1) {
	  indices.add(random[i] % 24);
	}
  }
  return [...indices].sort((a, b) => a - b);
}

export function WalletConfirmation({ mnemonic, submitting, onConfirmed }: WalletConfirmationProps) {
  const words = useMemo(() => mnemonic.split(' '), [mnemonic]);
  const indices = useMemo(() => pickIndices(), [mnemonic]);
  const [values, setValues] = useState<Record<number, string>>({});
  const [error, setError] = useState<string | null>(null);

  const handleSubmit = () => {
	for (const index of indices) {
	  if ((values[index] ?? '').trim().toLowerCase() !== words[index]) {
		setError('The words do not match your recovery phrase. Check the numbered positions.');
		return;
	  }
	}
	setError(null);
	onConfirmed();
  };

  return (
	<div className="space-y-4">
	  <p className="text-sm text-catena-muted">
		Confirm that you saved the recovery phrase by entering the requested words.
	  </p>
	  {indices.map((index) => (
		<Input
		  key={index}
		  id={`confirm-word-${index}`}
		  label={`Word #${index + 1}`}
		  value={values[index] ?? ''}
		  onChange={(event) =>
			setValues((current) => ({ ...current, [index]: event.target.value }))
		  }
		  autoComplete="off"
		  spellCheck={false}
		  autoCapitalize="none"
		  disabled={submitting}
		/>
	  ))}
	  {error ? (
		<p role="alert" className="text-sm text-catena-error">
		  {error}
		</p>
	  ) : null}
	  <Button onClick={handleSubmit} disabled={submitting}>
		{submitting ? 'Creating account…' : 'Confirm and create account'}
	  </Button>
	</div>
  );
}
