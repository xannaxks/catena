import { isHexString } from '../../lib/crypto/encoding';
import { PUBLIC_KEY_BYTES } from '../../lib/config';
import {
  candidateBaseUrls,
  selectBaseUrl,
} from './backend-selector';
import type { ApiErrorPayload } from './api.types';

const REQUEST_TIMEOUT_MS = 10000;

export class ApiError extends Error {
  readonly status: number;
  readonly code: string;
  readonly currentNonce?: string;

  constructor(status: number, code: string, message: string, currentNonce?: string) {
	super(message);
	this.name = 'ApiError';
	this.status = status;
	this.code = code;
	this.currentNonce = currentNonce;
  }
}

export interface RequestOptions {
  method?: 'GET' | 'POST';
  body?: unknown;
  retryNetwork?: boolean;
  idempotencyKey?: string;
  timeoutMs?: number;
}

async function parseErrorPayload(response: Response): Promise<ApiErrorPayload | null> {
  try {
	const text = await response.text();
	if (!text) {
	  return null;
	}
	const parsed: unknown = JSON.parse(text);
	return typeof parsed === 'object' && parsed !== null ? (parsed as ApiErrorPayload) : null;
  } catch {
	return null;
  }
}

async function fetchWithTimeout(
  url: string,
  init: RequestInit,
  timeoutMs: number,
): Promise<Response> {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), timeoutMs);
  try {
	return await fetch(url, { ...init, signal: controller.signal });
  } finally {
	clearTimeout(timer);
  }
}

export async function requestJson<T>(
  path: string,
  options: RequestOptions = {},
  validate: (value: unknown) => T,
): Promise<T> {
  const method = options.method ?? 'GET';
  const headers: Record<string, string> = {
	Accept: 'application/json',
  };
  if (method === 'POST') {
	headers['X-Catena-Request'] = '1';
  }
  if (options.body !== undefined) {
	headers['Content-Type'] = 'application/json';
  }
  if (options.idempotencyKey) {
	headers['Idempotency-Key'] = options.idempotencyKey;
  }
  const init: RequestInit = {
	method,
	headers,
	credentials: 'include',
	body: options.body === undefined ? undefined : JSON.stringify(options.body),
  };

  const candidates = options.retryNetwork ? candidateBaseUrls() : [candidateBaseUrls()[0]];
  let lastNetworkError: unknown = null;
  let response: Response | null = null;

  for (const baseUrl of candidates) {
	try {
	  response = await fetchWithTimeout(
		`${baseUrl}${path}`,
		init,
		options.timeoutMs ?? REQUEST_TIMEOUT_MS,
	  );
	  selectBaseUrl(baseUrl);
	  break;
	} catch (error) {
	  lastNetworkError = error;
	  response = null;
	}
  }

  if (response === null) {
	const message =
	  lastNetworkError instanceof Error && lastNetworkError.name === 'AbortError'
		? 'The request timed out. Check that the validator API is reachable.'
		: 'Unable to reach the validator API. Check that the server is running.';
	throw new ApiError(0, 'network_error', message);
  }

  if (!response.ok) {
	const payload = await parseErrorPayload(response);
	const code = payload?.error?.code ?? `http_${response.status}`;
	const message = payload?.error?.message ?? `Request failed (${response.status})`;
	throw new ApiError(response.status, code, message, payload?.currentNonce);
  }

  if (response.status === 204) {
	return validate(undefined);
  }

  let parsed: unknown;
  try {
	parsed = await response.json();
  } catch {
	throw new ApiError(502, 'invalid_response', 'The validator API returned invalid JSON.');
  }
  try {
	return validate(parsed);
  } catch (error) {
	const message =
	  error instanceof Error ? error.message : 'The validator API returned an invalid response.';
	throw new ApiError(502, 'invalid_response', message);
  }
}

export function expectObject(value: unknown, label = 'response'): Record<string, unknown> {
  if (typeof value !== 'object' || value === null || Array.isArray(value)) {
	throw new Error(`Invalid ${label}: expected an object`);
  }
  return value as Record<string, unknown>;
}

export function expectString(
  value: unknown,
  field: string,
  options: { hexBytes?: number; nonEmpty?: boolean } = {},
): string {
  if (typeof value !== 'string') {
	throw new Error(`Invalid ${field}: expected a string`);
  }
  if (options.nonEmpty !== false && value.length === 0) {
	throw new Error(`Invalid ${field}: must not be empty`);
  }
  if (options.hexBytes !== undefined && !isHexString(value, options.hexBytes)) {
	throw new Error(`Invalid ${field}: expected ${options.hexBytes} bytes of hex`);
  }
  return value;
}

export function expectUint64String(value: unknown, field: string): string {
  const text = expectString(value, field);
  if (!/^(0|[1-9]\d*)$/.test(text)) {
	throw new Error(`Invalid ${field}: expected a decimal integer string`);
  }
  try {
	const parsed = BigInt(text);
	if (parsed < 0n || parsed > (1n << 64n) - 1n) {
	  throw new Error('out of range');
	}
  } catch {
	throw new Error(`Invalid ${field}: value is out of range`);
  }
  return text;
}

export function expectNumber(value: unknown, field: string): number {
  if (typeof value !== 'number' || !Number.isFinite(value)) {
	throw new Error(`Invalid ${field}: expected a number`);
  }
  return value;
}

export function expectBoolean(value: unknown, field: string): boolean {
  if (typeof value !== 'boolean') {
	throw new Error(`Invalid ${field}: expected a boolean`);
  }
  return value;
}

export function expectPublicKey(value: unknown, field: string): string {
  return expectString(value, field, { hexBytes: PUBLIC_KEY_BYTES });
}
