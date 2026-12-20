import { useState } from 'react';
import { Button } from '../../../components/ui/Button';
import { Card } from '../../../components/ui/Card';
import { useToast } from '../../../components/ui/Toast';
import { MnemonicInput } from '../../auth/components/MnemonicInput';
import { useAuth } from '../../../hooks/useAuth';
import { useWallet } from '../../../hooks/useWallet';
import { importWalletFromMnemonic } from '../wallet.service';

interface WalletUnlockProps {
  onUnlocked?: () => void;
}

export function WalletUnlock({ onUnlocked }: WalletUnlockProps) {
  const { publicKey } = useAuth();
  const { setWallet, isUnlocked } = useWallet();
  const { showToast } = useToast();
  const [mnemonic, setMnemonic] = useState('');
  const [error, setError] = useState<string | undefined>();
  const [busy, setBusy] = useState(false);

  if (isUnlocked) {
	return null;
  }

  const handleUnlock = () => {
	setBusy(true);
	setError(undefined);
	try {
	  const wallet = importWalletFromMnemonic(mnemonic);
	  if (publicKey && wallet.publicKeyHex !== publicKey) {
		wallet.secretKey.fill(0);
		setError('This recovery phrase does not match the active account.');
		return;
	  }
	  setWallet(wallet);
	  setMnemonic('');
	  showToast('Wallet unlocked for this session', 'success');
	  onUnlocked?.();
	} catch {
	  setError('Recovery phrase is invalid. Check the 24 words and try again.');
	} finally {
	  setBusy(false);
	}
  };

  return (
	<Card className="space-y-4 border-catena-accent">
	  <div>
		<h2 className="text-lg font-semibold text-catena-text">Unlock wallet</h2>
		<p className="mt-1 text-sm text-catena-muted">
		  Your session is active, but signing requires your recovery phrase. It stays in
		  memory only and is never sent to the validator.
		</p>
	  </div>
	  <MnemonicInput
		id="unlock-mnemonic"
		value={mnemonic}
		onChange={setMnemonic}
		error={error}
		disabled={busy}
	  />
	  <Button onClick={handleUnlock} disabled={busy || mnemonic.trim().length === 0}>
		{busy ? 'Unlocking…' : 'Unlock wallet'}
	  </Button>
	</Card>
  );
}
