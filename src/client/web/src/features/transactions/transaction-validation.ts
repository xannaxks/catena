import { AmountValidationError, parseTokenAmountToBaseUnits } from '../../lib/format/amount';
import { isValidPublicKeyHex, normalizePublicKeyHex } from '../../lib/validation/public-key';

export interface RecipientValidation {
  value?: string;
  error?: string;
}

export interface AmountValidation {
  value?: bigint;
  error?: string;
}

export function validateRecipientInput(input: string): RecipientValidation {
  const trimmed = input.trim();
  if (trimmed.length === 0) {
	return { error: 'Enter a recipient public key' };
  }
  if (!isValidPublicKeyHex(trimmed)) {
	return { error: 'Recipient must be a 64-character hex public key' };
  }
  return { value: normalizePublicKeyHex(trimmed) };
}

export function validateTransferAmount(input: string): AmountValidation {
  try {
	const value = parseTokenAmountToBaseUnits(input);
	if (value === 0n) {
	  return { error: 'Amount must be greater than zero' };
	}
	return { value };
  } catch (error) {
	if (error instanceof AmountValidationError) {
	  return { error: error.message };
	}
	return { error: 'Enter a valid amount' };
  }
}
