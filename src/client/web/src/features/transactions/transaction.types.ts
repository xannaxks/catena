export interface UnsignedTransactionFields {
  sender: string;
  recipient: string;
  amount: bigint;
  nonce: bigint;
}

export interface SignedTransactionData extends UnsignedTransactionFields {
  signature: string;
  signedBytes: Uint8Array;
}

export interface TransferDraft {
  recipient: string;
  amountBaseUnits: bigint;
  nonce: bigint;
}
