# Catena v1 Consensus Profile

This document is the normative description of the consensus profile implemented by
Catena. It follows the round-based DAG model of Narwhal/Bullshark
(arXiv:2109.06133 and arXiv:2201.05677):

- signed headers reference quorum parents from the previous round,
- validators vote on valid headers,
- a certificate is a header with a quorum of distinct validator signatures,
- Bullshark-style leader commits derive a deterministic ordered sequence of
  certified batches.

The profile is an initial, self-contained Catena implementation. It is **not
wire-compatible** with any external Narwhal/Bullshark implementation. Protocol
version constants are `kConsensusProtocolVersion = 1` for consensus objects and
`kPrimaryProtocolVersion = 1` for Primary wire framing.

## 1. Pipeline and stage boundaries

```text
Worker Main --AvailableBatch--> Primary --> Header/Vote/Certificate DAG
											 --> Bullshark orderer
											 --> OrderedBatchOutput
											 --> Execution --> Block + State
```

The stages remain distinct:

| Concept | Meaning |
|---|---|
| Available batch | A batch that met the configured Worker dissemination threshold and was forwarded to Primary. |
| Header | A validator's signed proposal for one DAG round. |
| Vote | A validator's signed approval of one header. |
| Certificate | A header with at least `quorum` distinct validator signatures. |
| Ordered output | A certified batch reference emitted in Bullshark commit order. |
| Block | A persisted execution unit containing the ordered batch references for one leader commit. |
| Finalized state | Account balances and nonces committed atomically with a block. |

Primary does not receive raw transactions and does not execute transactions.
Worker dissemination completion is an internal Worker notification, not a
consensus certificate. Execution completion is distinct from ordering.

## 2. Committee and quorum

A committee has `committee_size` validators identified by `ValidatorId`
(`uint32_t`, valid range `0 .. committee_size - 1`). `max_faults` is the
configured Byzantine fault bound `f`, and configuration requires
`committee_size >= 3f + 1`. The quorum size is:

```text
quorum = 2f + 1
```

Signing uses Ed25519 keys (`SigningKey` / `PublicKey` / `Signature`) through
OpenSSL. Hashing uses SHA-256. Committee public keys are supplied at startup as
a map from `ValidatorId` to `PublicKey`; messages from validators outside the
committee or without a configured key are rejected.

## 3. Consensus data structures

### 3.1 Header

| Field | Type | Description |
|---|---|---|
| `version` | `uint8_t` | Must equal `kConsensusProtocolVersion` (1). |
| `author` | `ValidatorId` | Header author, within committee. |
| `round` | `uint64_t` | Positive DAG round. |
| `timestamp` | `uint64_t` | Wall-clock milliseconds at construction. |
| `batches` | `vector<BatchDescriptor>` | References to available batches. |
| `parents` | `vector<Hash>` | Certificate hashes from round `round - 1`. |
| `digest` | `Hash` | SHA-256 over the canonical header fields. |
| `signature` | `Signature` | Author Ed25519 signature over `digest`. |

### 3.2 Header canonical encoding and digest

The digest covers the following canonical byte sequence. All integers are
little-endian; `Hash` is 32 bytes; `BatchDescriptor` is 56 bytes:

```text
version              uint8
author               uint32
round                uint64
timestamp            uint64
batch_count          uint32
BatchDescriptor[]    batch_count entries:
	id               uint64
	hash             Hash (32 bytes)
	author           uint32
	transaction_count uint32
	byte_size        uint64
parent_count         uint32
parent_hash[]        parent_count * 32 bytes
```

`header.digest = SHA-256(canonical_bytes)`. The header signature is an Ed25519
signature over the 32 digest bytes. The network/storage `encodeHeader` form is
the same canonical sequence followed by `digest` (32 bytes) and `signature`
(64 bytes).

### 3.3 Vote

| Field | Type | Description |
|---|---|---|
| `version` | `uint8_t` | Must equal `kConsensusProtocolVersion`. |
| `voter` | `ValidatorId` | Signing validator, within committee. |
| `header_author` | `ValidatorId` | Author of the voted header. |
| `round` | `uint64_t` | Round of the voted header (positive). |
| `header_digest` | `Hash` | Digest of the voted header (nonzero). |
| `signature` | `Signature` | Ed25519 signature over the vote digest. |

Vote digest input (little-endian):

```text
version        uint8
voter          uint32
header_author  uint32
round          uint64
header_digest  32 bytes
```

`vote_digest = SHA-256(vote_digest_input)`. The vote signature is over the
32 vote digest bytes. Network encoding is the same fields plus the 64-byte
signature.

### 3.4 Certificate

A certificate contains:

| Field | Type | Description |
|---|---|---|
| `header` | `Header` | The certified header. |
| `signatures` | `vector<SignatureEntry>` | Distinct signer validator ids and 64-byte signatures. |
| `hash` | `Hash` | Deterministic certificate identifier. |

`finalizeCertificate` sorts `signatures` by validator id and computes:

```text
certificate_hash = SHA-256(
	header.digest (32 bytes)
	|| signature_count (uint32 little-endian)
	|| for each entry in ascending validator order:
		 validator (uint32 little-endian)
		 || signature (64 bytes)
)
```

Certificate network/storage encoding:

```text
version (uint8, must be 1)
|| encodeHeader(header)
|| signature_count (uint32 little-endian)
|| signature_count * (validator uint32 little-endian || signature 64 bytes)
|| certificate_hash (32 bytes)
```

Decoding rejects trailing bytes, unsupported versions, and counts exceeding
wire limits.

### 3.5 Wire and decoding limits

| Item | Limit |
|---|---|
| Header batches in wire decode | `1 << 20` |
| Header parents in wire decode | `1 << 16` |
| Certificate signatures in wire decode | `1 << 16` |
| Header batches validated against config | `header_batch_limit` |
| Canonical header size validated at Primary | `header_size_limit` |

## 4. Validation rules

### 4.1 Header validation (`validateHeader`)

A header is structurally valid only when:

1. `version == 1`.
2. `author < committee_size`.
3. `round > 0`.
4. `batches.size() <= max_batches` (`header_batch_limit`).
5. If `round == 1`, `parents` is empty. If `round > 1`,
   `quorum <= parents.size() <= committee_size`.
6. No parent is zero and no parent hash is duplicated.
7. No batch reference has `id == kInvalidBatchId` or a zero hash, and no batch
   hash is duplicated within the header.
8. Recomputed canonical digest equals `header.digest`.

`verifyHeader` additionally verifies the author signature over the digest using
the author's committee key.

### 4.2 Vote validation (`verifyVote`)

1. `version == 1`.
2. `voter` and `header_author` are within the committee.
3. `round > 0` and `header_digest` is nonzero.
4. Signature verifies over the reconstructed vote digest using the voter key.

### 4.3 Certificate validation (`validateCertificate`)

1. The header author's key exists in the committee map.
2. `verifyHeader` passes with the committee size, quorum, and batch limit.
3. `quorum <= signatures.size() <= committee_size`.
4. Every signer id is unique, belongs to the committee, and has a known key.
5. For each signature entry, a vote is reconstructed with
   `voter = signer`, `header_author = header.author`, `round = header.round`,
   `header_digest = header.digest`, and the signature must verify over the
   corresponding vote digest.
6. Recomputed certificate hash equals `certificate.hash`.

## 5. DAG rules

`Dag` stores validated certificates indexed by hash, round, and author. It
performs structural dependency checks only; signature and quorum validation
happen before insertion.

`Dag::insert` returns:

| Result | Condition |
|---|---|
| `added` | Certificate inserted and indexed. |
| `duplicate` | Hash already present. |
| `conflicting_certificate` | A different certificate already exists for the same `(round, author)`. |
| `missing_dependency` | At least one parent hash is unknown. |
| `invalid_parent_round` | A parent is not from `round - 1`. |
| `duplicate_parent_author` | Two parents have the same author. |

Other operations:

- `certificatesInRound(round)` returns hashes sorted by author.
- `roundCount(round)` returns the number of certificates in a round.
- `supportCount(parent_hash, round)` counts certificates in `round` that list
  `parent_hash` as a parent.
- `causalClosure(root)` returns all certificates reachable from `root`
  (including `root`) sorted by `(round ascending, author ascending)`.
- `trimBeforeRound(min_round)` removes certificates strictly below
  `min_round`.

Primary buffers validated headers and certificates whose parents are not yet
known and retries insertion as dependencies arrive. Conflicting or malformed
objects are rejected without modifying the DAG.

## 6. Bullshark ordering rules (Catena v1)

`BullsharkOrderer` is deterministic over the certificate DAG:

1. Decision rounds are even rounds starting at round 2.
2. The leader of decision round `r` is `(r / 2) % committee_size`.
3. The leader certificate for round `r` is the certificate in round `r`
   authored by that leader.
4. **Commit:** if the leader certificate is referenced as a parent by at least
   `quorum` certificates in round `r + 1`, the leader commits.
5. **Skip:** if the leader does not commit and at least `quorum` certificates
   exist in round `r + 2`, decision round `r` is skipped. A missing leader
   certificate is also skipped once round `r + 2` has a quorum. This requires
   `r + 2` certificates to be present, not merely `r + 1` support.
6. If neither condition holds, ordering waits for more certificates.
7. A committed leader emits its not-yet-committed causal closure, sorted by
   `(round ascending, author ascending)`. Certificates already emitted in an
   earlier commit are not emitted again.

`advance(dag)` decides all currently decidable leader rounds in order.
`markRecovered(dag)` marks all loaded certificates committed and sets the next
decision round past the loaded DAG; Primary recovery instead replays ordering
from the recovered DAG to reproduce persisted blocks exactly.

## 7. Primary runtime behavior

The Primary runs on one dedicated thread with optional CPU affinity. It uses
non-blocking TCP sockets, length-prefixed framing, and a poll loop; it does not
spawn additional I/O threads.

### 7.1 Primary wire framing

Every Primary message is framed as:

```text
4-byte big-endian payload length
|| payload:
	1-byte PrimaryMessageType
	|| body
```

| Type value | Message | Body |
|---|---|---|
| 0 | `hello` | `version uint8` (must be 1) + `validator_id uint32 big-endian` |
| 1 | `header` | `encodeHeader(header)` |
| 2 | `vote` | `encodeVote(vote)` |
| 3 | `certificate` | `encodeCertificate(certificate)` |

Connections begin with a hello exchange. The receiver validates that the peer
id is in the committee, has a committee key, is configured as a peer, is not
self, and matches the expected peer for outgoing connections. A second hello on
the same connection is rejected. Duplicate connections from the same peer
replace the older connection.

The maximum accepted frame is sized from `header_size_limit` plus room for a
quorum signature set and overhead; buffered bytes and outbox/pending queues are
bounded. Malformed frames, unknown types, invalid hellos, and invalid
signatures are rejected without crashing the node.

### 7.2 Own header creation

Primary creates a new own header only when no own header is currently active
and there is either at least one pending local batch or at least one
outstanding certified batch not yet emitted by ordering. Empty headers are
therefore allowed and are required for liveness: a validator with no local
batches must keep advancing rounds so remote certified batches can be ordered.

Rules for a new own header:

- Round starts at 1.
- For round 1, parents are empty.
- For round > 1, Primary requires at least `quorum` certificates in the
  previous round and uses all certificates in that round as parents.
- Local batches are appended up to `header_batch_limit` and within
  `header_size_limit` (accounting for canonical fixed and descriptor bytes).
- Primary signs the header, self-votes, records the vote, and broadcasts the
  header to peers.
- The active header is retransmitted every `kHeaderRetryIntervalMs` (50 ms)
  while waiting for votes.

When a peer header arrives, Primary validates it, checks parent availability,
votes on it if not already voted, and sends the vote to the header author.
Duplicate headers trigger retransmission of the previously sent vote instead of
creating a new vote.

Primary collects votes for its own active header, including its self-vote. Once
it has at least `quorum` distinct valid votes, it forms a certificate, sorts
signatures, computes the certificate hash, validates the certificate, inserts
it into the DAG, persists it through `CertificateStore`, and broadcasts the
certificate.

### 7.3 Incoming headers and certificates

- Headers and certificates from peers are validated before use.
- A header is voted on only after its parents are available; otherwise it is
  buffered in a bounded pending queue.
- A certificate is inserted only after its parents are available; otherwise it
  is buffered in a bounded pending queue.
- Received certificates are persisted to `CertificateStore` keyed by
  certificate hash.
- Duplicate headers, votes, and certificates are ignored idempotently.

### 7.4 Ordering and block production

After processing messages each loop iteration, Primary calls the Bullshark
orderer. For each commit:

- The ordered certificates' batch references are scanned in deterministic
  order.
- A batch hash is emitted at most once globally (`emitted_batches_` dedup).
- If the commit contains no fresh batches, no block is produced.
- Otherwise a new block height (`next_block_height_++`) is assigned and every
  fresh batch is emitted as an `OrderedBatchOutput` with the block height,
  consensus round, leader timestamp, and the `last_in_block` flag on the final
  batch.
- Outputs are pushed to the `Ordered Batch Output` SPSC ring. If the ring is
  full, Primary retains outputs in a bounded pending deque and retries.

Primary drains `Execution Completion` events to track
`last_executed_height_`; execution failures are counted and do not mark blocks
executed. Primary trims the DAG to `dag_retention_rounds` behind the minimum
of the next decision round and the next own round.

## 8. Worker availability evidence and ACK semantics

The initial Worker does not produce a cryptographic Narwhal availability
certificate. Instead:

- Locally produced batches are durably persisted before being sent to peers.
- A receiving Worker persists an incoming batch according to the configured
  durable policy (`WriteOptions::sync = true`), then reports persistence
  completion to Propagate, which sends the peer ACK.
- Propagate tracks ACKs independently per batch and counts at most one
  successful ACK per distinct remote peer per batch.
- `dissemination_ack_threshold` counts **remote peer** successful persistence
  ACKs only. The local Worker is not counted. A threshold of `0` completes
  dissemination immediately after local persistence.
- Exactly one dissemination-completion event is emitted per batch when the
  threshold is reached.
- Worker Main forwards the batch descriptor to Primary only after the
  dissemination-completion event.
- Primary trusts this availability notification as the initial simplified
  internal contract; it does not independently verify the Worker ACK counter.

This mechanism is a simplification and must not be described as a complete
cryptographic availability certificate.

## 9. Certificate storage schema

Certificates are stored in the `certificates` column family under keys derived
from the certificate hash. The value is `encodeCertificate(certificate)` as
specified in section 3.4. Certificate writes use synchronous RocksDB writes.
The stored representation is sufficient for recovery validation because it
includes the signed header, all signer ids and signatures, and the certificate
hash.

## 10. Block model and execution

A block is produced per Bullshark commit that yields at least one fresh batch.
A block contains:

| Field | Description |
|---|---|
| `height` | Contiguous block height starting at 1. |
| `hash` | Deterministic block hash. |
| `previous_hash` | Hash of height `height - 1`, zero for height 1. |
| `timestamp` | Leader header timestamp for the commit. |
| `batches` | Ordered `{id, hash}` references. |
| `state_root` | State root after applying the block. |

Block hash input (little-endian):

```text
version (uint8 = 1)
height (uint64)
previous_hash (32 bytes)
timestamp (uint64)
batch_count (uint32)
batch_count * (id uint64 || hash 32 bytes)
state_root (32 bytes)
```

State root input: all accounts sorted by ascending public key bytes; each
account contributes `public_key (32 bytes) || balance (uint64 LE) || nonce
(uint64 LE)`. The state root is SHA-256 over the concatenation.

Execution rules for each ordered batch:

1. Load the batch from `BatchStore` by hash and verify its descriptor id and
   hash match the ordered output.
2. Validate the batch (size and content hash).
3. Decode each serialized transaction in order.
4. A transaction applies only when `transaction.nonce == sender.nonce`, the
   sender has sufficient balance, and arithmetic does not overflow. A self
   transfer increments the sender nonce without changing balance.
5. Invalid/undecodable transactions are counted as rejected; valid transactions
   update pending account state and are counted as applied.
6. Pending state is merged with persisted accounts to compute the state root.
7. The block record, account updates, latest block height, and latest block
   hash are committed atomically in one RocksDB `WriteBatch`. The in-memory
   account cache is updated only after the commit succeeds.

## 11. Recovery checks

Primary recovery runs before the Primary thread starts and fails closed on
inconsistency:

1. Scan persisted blocks, decode them, and verify contiguous heights starting
   at 1, previous-hash chaining, block count equal to metadata latest height,
   and latest hash equal to metadata latest hash.
2. Scan persisted certificates, decode and validate each one against the
   committee keys, quorum, and batch limit.
3. Rebuild the DAG in `(round, author)` order; any duplicate, conflicting, or
   missing dependency fails recovery.
4. Replay Bullshark ordering and verify that persisted blocks exactly match the
   reproduced ordered batch ids and hashes.
5. Queue any ordered outputs not yet represented by persisted blocks.
6. Mark certified but unemitted batches outstanding so empty headers can keep
   the DAG advancing for liveness.
7. Set the next own round to `maxRound + 1` and the next block height to
   `latest_height + 1`.

Execution recovery independently verifies the latest block hash, previous
block hash linkage, latest metadata hash, and that the persisted account state
root matches the latest block's state root. Account state without any committed
block is rejected as corruption.

## 12. Known limitations

- The profile is Catena-specific and not interoperable with external
  Narwhal/Bullshark implementations or their wire formats.
- Worker availability evidence is a trusted ACK counter, not a cryptographic
  availability certificate.
- Primary uses a single thread with `poll`-based non-blocking I/O rather than
  dedicated networking threads or `io_uring`.
- Primary does not request missing DAG dependencies from peers; it buffers
  messages and retransmits its own active header.
- Leader rotation is a simple deterministic round-robin
  (`(round / 2) % committee_size`) rather than a reputation or stake-weighted
  schedule.
- The block model groups all fresh batches from one leader commit into one
  block; empty commits produce no block.
- Timing and wall-clock values are carried in headers but are not used to make
  consensus safety decisions.
