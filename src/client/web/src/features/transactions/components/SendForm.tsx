import type { FormEvent } from 'react';
import { useEffect, useRef, useState } from 'react';
import { useNavigate } from 'react-router-dom';
import { Button } from '../../../components/ui/Button';
import { Card } from '../../../components/ui/Card';
import { Input } from '../../../components/ui/Input';
import { useToast } from '../../../components/ui/Toast';
import { useAccount } from '../../../hooks/useAccount';
import { useAuth } from '../../../hooks/useAuth';
import { useWallet } from '../../../hooks/useWallet';
import { TOKEN_DECIMALS } from '../../../lib/config';
import { formatTokenDisplay } from '../../../lib/format/amount';
import { ApiError } from '../../../services/api/api-client';
import { getNonce } from '../../../services/api/endpoints';
import { addRecentTransaction } from '../transaction-history';
import { submitSignedTransaction } from '../transaction.service';
import type { SignedTransactionData } from '../transaction.types';
import { validateRecipientInput, validateTransferAmount } from '../transaction-validation';

export function SendForm() {
  const { publicKey, markExpired } = useAuth();
  const { isUnlocked, signTransaction } = useWallet();
  const { balanceBaseUnits, refresh } = useAccount();
  const { showToast } = useToast();
  const navigate = useNavigate();

  const [recipient, setRecipient] = useState('');
  const [amount, setAmount] = useState('');
  const [recipientError, setRecipientError] = useState<string | undefined>();
  const [amountError, setAmountError] = useState<string | undefined>();
  const [formError, setFormError] = useState<string | undefined>();
  const [busy, setBusy] = useState(false);
  const [idempotencyKey, setIdempotencyKey] = useState<string | null>(null);
  const pendingSignedRef = useRef<SignedTransactionData | null>(null);

  useEffect(() => {
	pendingSignedRef.current = null;
	setIdempotencyKey(null);
  }, [recipient, amount]);

  if (!publicKey) {
	return null;
  }

  const handleSubmit = async (event: FormEvent<HTMLFormElement>) => {
	event.preventDefault();
	setFormError(undefined);
	const recipientResult = validateRecipientInput(recipient);
	const amountResult = validateTransferAmount(amount);
	setRecipientError(recipientResult.error);
	setAmountError(amountResult.error);
	if (
	  recipientResult.error ||
	  amountResult.error ||
	  recipientResult.value === undefined ||
	  amountResult.value === undefined
	) {
	  return;
	}
	if (!isUnlocked) {
	  setFormError('Unlock your wallet before signing a transfer.');
	  return;
	}

	setBusy(true);
	try {
	  let signed = pendingSignedRef.current;
	  if (!signed) {
		const nonceResponse = await getNonce(publicKey);
		signed = signTransaction(
		  recipientResult.value,
		  amountResult.value,
		  BigInt(nonceResponse.nonce),
		);
		pendingSignedRef.current = signed;
	  }
	  const key = idempotencyKey ?? crypto.randomUUID();
	  setIdempotencyKey(key);
	  const result = await submitSignedTransaction(signed, key);
	  pendingSignedRef.current = null;
	  setIdempotencyKey(null);
	  addRecentTransaction(publicKey, {
		transactionId: result.transactionId,
		direction: 'sent',
		amount: amountResult.value.toString(),
		recipient: recipientResult.value,
		createdAt: Date.now(),
		status: result.status,
	  });
	  showToast('Transaction submitted to the validator', 'success');
	  await refresh();
	  navigate(`/app/transactions/${result.transactionId}`);
	} catch (error) {
	  if (error instanceof ApiError) {
		if (error.status === 401) {
		  markExpired();
		  navigate('/login', { replace: true, state: { reason: 'expired' } });
		  return;
		}
		if (error.code === 'stale_nonce' || error.code === 'invalid_nonce') {
		  pendingSignedRef.current = null;
		  setIdempotencyKey(null);
		  await refresh();
		  setFormError(
			error.currentNonce
			  ? `Account nonce changed to ${error.currentNonce}. Review the amount and try again.`
			  : 'Account nonce changed. Review the amount and try again.',
		  );
		  return;
		}
		if (error.code === 'insufficient_funds') {
		  await refresh();
		  setFormError('Insufficient balance for this transfer.');
		  return;
		}
		setFormError(error.message);
	  } else {
		setFormError('Unable to submit the transaction. Check the validator API and try again.');
	  }
	} finally {
	  setBusy(false);
	}
  };

  return (
	<Card className="space-y-5">
	  <div>
		<h2 className="text-lg font-semibold text-catena-text">Send tokens</h2>
		<p className="mt-1 text-sm text-catena-muted">
		  Available balance:{' '}
		  <span className="font-medium text-catena-text">
			{formatTokenDisplay(balanceBaseUnits, TOKEN_DECIMALS)} CAT
		  </span>
		</p>
	  </div>
	  <form className="space-y-4" onSubmit={(event) => void handleSubmit(event)}>
		<Input
		  id="recipient"
		  label="Recipient public key"
		  value={recipient}
		  onChange={(event) => setRecipient(event.target.value)}
		  error={recipientError}
		  hint="64-character hex Ed25519 public key"
		  placeholder="Recipient public key"
		  autoComplete="off"
		  spellCheck={false}
		  disabled={busy}
		/>
		<Input
		  id="amount"
		  label="Amount"
		  value={amount}
		  onChange={(event) => setAmount(event.target.value)}
		  error={amountError}
		  hint={`Decimal token amount, up to ${TOKEN_DECIMALS} decimal places`}
		  placeholder="0.0"
		  inputMode="decimal"
		  autoComplete="off"
		  disabled={busy}
		/>
		{formError ? (
		  <p role="alert" className="rounded-xl border border-catena-error/40 bg-catena-bg px-3 py-2 text-sm text-catena-error">
			{formError}
		  </p>
		) : null}
		<div className="flex flex-wrap gap-3">
		  <Button type="submit" disabled={busy}>
			{busy ? 'Signing and submitting…' : 'Sign and send'}
		  </Button>
		  <Button variant="ghost" onClick={() => navigate('/app')} disabled={busy}>
			Cancel
		  </Button>
		</div>
	  </form>
	</Card>
  );
}
