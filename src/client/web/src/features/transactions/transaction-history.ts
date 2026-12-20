export interface RecentTransactionEntry {
  transactionId: string;
  direction: 'sent' | 'faucet';
  amount?: string;
  recipient?: string;
  createdAt: number;
  status?: string;
}

function storageKey(publicKey: string): string {
  return `catena.recent.${publicKey}`;
}

export function loadRecentTransactions(publicKey: string): RecentTransactionEntry[] {
  try {
	const raw = window.sessionStorage.getItem(storageKey(publicKey));
	if (!raw) {
	  return [];
	}
	const parsed: unknown = JSON.parse(raw);
	if (!Array.isArray(parsed)) {
	  return [];
	}
	return parsed.filter(
	  (entry): entry is RecentTransactionEntry =>
		typeof entry === 'object' &&
		entry !== null &&
		typeof (entry as RecentTransactionEntry).transactionId === 'string' &&
		typeof (entry as RecentTransactionEntry).createdAt === 'number',
	);
  } catch {
	return [];
  }
}

export function saveRecentTransactions(
  publicKey: string,
  entries: RecentTransactionEntry[],
): void {
  try {
	window.sessionStorage.setItem(storageKey(publicKey), JSON.stringify(entries.slice(0, 5)));
  } catch {
	// Session storage may be unavailable; history is a convenience only.
  }
}

export function addRecentTransaction(
  publicKey: string,
  entry: RecentTransactionEntry,
): void {
  const existing = loadRecentTransactions(publicKey);
  const previous = existing.find((item) => item.transactionId === entry.transactionId);
  const merged: RecentTransactionEntry = previous
	? { ...previous, ...entry, createdAt: previous.createdAt }
	: entry;
  const others = existing.filter((item) => item.transactionId !== entry.transactionId);
  saveRecentTransactions(publicKey, [merged, ...others]);
}
