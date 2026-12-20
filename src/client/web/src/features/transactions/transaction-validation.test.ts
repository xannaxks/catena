import { describe, expect, it } from 'vitest';
import { validateRecipientInput, validateTransferAmount } from './transaction-validation';

describe('transfer input validation', () => {
  it('validates and normalizes recipient public keys', () => {
	expect(validateRecipientInput('').error).toBeDefined();
	expect(validateRecipientInput('abcd').error).toBeDefined();
	expect(validateRecipientInput('00'.repeat(32)).error).toBeDefined();
	const valid = validateRecipientInput('AB'.repeat(32));
	expect(valid.error).toBeUndefined();
	expect(valid.value).toBe('ab'.repeat(32));
  });

  it('rejects zero, negative, excessive, and malformed amounts', () => {
	expect(validateTransferAmount('0').error).toBeDefined();
	expect(validateTransferAmount('-1').error).toBeDefined();
	expect(validateTransferAmount('1.123456789').error).toBeDefined();
	expect(validateTransferAmount('abc').error).toBeDefined();
	expect(validateTransferAmount('184467440737.09551616').error).toBeDefined();
  });

  it('accepts exact decimal token amounts', () => {
	expect(validateTransferAmount('1.25').value).toBe(125000000n);
	expect(validateTransferAmount('0.00000001').value).toBe(1n);
  });
});
