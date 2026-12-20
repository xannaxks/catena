import { describe, expect, it } from 'vitest';
import {
  formatBaseUnitsToToken,
  formatTokenDisplay,
  parseTokenAmountToBaseUnits,
} from './amount';

describe('token amount conversion', () => {
  it('converts decimal token input exactly into base units', () => {
	expect(parseTokenAmountToBaseUnits('1.25')).toBe(125000000n);
	expect(parseTokenAmountToBaseUnits('0.00000001')).toBe(1n);
	expect(parseTokenAmountToBaseUnits('1')).toBe(100000000n);
	expect(parseTokenAmountToBaseUnits('0')).toBe(0n);
	expect(parseTokenAmountToBaseUnits('184467440737.09551615')).toBe(
	  18446744073709551615n,
	);
  });

  it('rejects invalid, negative, excessive-precision, and overflowing amounts', () => {
	expect(() => parseTokenAmountToBaseUnits('')).toThrow();
	expect(() => parseTokenAmountToBaseUnits('-1')).toThrow();
	expect(() => parseTokenAmountToBaseUnits('1.123456789')).toThrow();
	expect(() => parseTokenAmountToBaseUnits('abc')).toThrow();
	expect(() => parseTokenAmountToBaseUnits('1e5')).toThrow();
	expect(() => parseTokenAmountToBaseUnits('184467440737.09551616')).toThrow();
  });

  it('formats base units without floating point arithmetic', () => {
	expect(formatBaseUnitsToToken(125000000n)).toBe('1.25000000');
	expect(formatTokenDisplay(125000000n)).toBe('1.25');
	expect(formatTokenDisplay(100000000n)).toBe('1');
	expect(formatBaseUnitsToToken(1n, 0)).toBe('1');
  });
});
