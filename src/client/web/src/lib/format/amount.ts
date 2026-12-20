import { MAX_UINT64, TOKEN_DECIMALS } from '../config';

export class AmountValidationError extends Error {
  constructor(message: string) {
	super(message);
	this.name = 'AmountValidationError';
  }
}

export function parseTokenAmountToBaseUnits(
  input: string,
  decimals: number = TOKEN_DECIMALS,
): bigint {
  const trimmed = input.trim();
  if (trimmed.length === 0) {
	throw new AmountValidationError('Enter an amount');
  }
  if (!/^(0|[1-9]\d*)(\.\d+)?$/.test(trimmed)) {
	throw new AmountValidationError('Enter a positive decimal amount');
  }
  const [wholePart, fractionPart = ''] = trimmed.split('.');
  if (fractionPart.length > decimals) {
	throw new AmountValidationError(`At most ${decimals} decimal places are supported`);
  }
  const paddedFraction = fractionPart.padEnd(decimals, '0');
  const scale = 10n ** BigInt(decimals);
  const whole = BigInt(wholePart);
  const fraction = paddedFraction.length > 0 ? BigInt(paddedFraction) : 0n;
  if (whole > MAX_UINT64 / scale) {
	throw new AmountValidationError('Amount is too large');
  }
  const baseUnits = whole * scale + fraction;
  if (baseUnits > MAX_UINT64) {
	throw new AmountValidationError('Amount is too large');
  }
  return baseUnits;
}

export function formatBaseUnitsToToken(
  amount: bigint,
  decimals: number = TOKEN_DECIMALS,
): string {
  if (amount < 0n) {
	throw new AmountValidationError('Amount cannot be negative');
  }
  if (decimals === 0) {
	return amount.toString();
  }
  const scale = 10n ** BigInt(decimals);
  const whole = amount / scale;
  const fraction = (amount % scale).toString().padStart(decimals, '0');
  return `${whole}.${fraction}`;
}

export function formatTokenDisplay(
  amount: bigint,
  decimals: number = TOKEN_DECIMALS,
): string {
  const formatted = formatBaseUnitsToToken(amount, decimals);
  if (decimals === 0) {
	return formatted;
  }
  const [whole, fraction] = formatted.split('.');
  const trimmedFraction = fraction.replace(/0+$/, '');
  return trimmedFraction.length > 0 ? `${whole}.${trimmedFraction}` : whole;
}
