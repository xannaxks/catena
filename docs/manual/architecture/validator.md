# Validator Architecture

> **Scope:** Catena validator node, consensus, execution, storage, networking, and
> the validator HTTP API.  
> **Primary sources:** `validator.md`, `include/validator/`, `src/validator/`,
> `include/api/`, and `src/api/`.

Catena is a permissioned, low-latency blockchain organized around the separation
of **transaction dissemination/availability** from **transaction ordering** and
**deterministic execution**. The architecture follows the Narwhal / Bullshark
family, with a self-contained Catena v1 consensus profile documented in
`docs/consensus.md`.

## 1. Design priorities

In order:

1. Low transaction confirmation latency.
2. Deterministic behavior and execution.
3. Predictable latency under concurrent workloads.
4. Efficient CPU and memory utilization.
5. Throughput and scalability.

The validator is implemented in C++23 with RAII/value semantics, preallocated
bounded buffers, SPSC queues, and explicit thread ownership. Recoverable
operational failures use `std::expected`/`Status`; exceptions are reserved for
unrecoverable startup or invariant failures.

## 2. Node composition

`ValidatorNode` (`include/validator/validator_node.hpp`) owns the shared
RocksDB database and composes the three runtime subsystems:

```text
                       +------------------------------+
                       |        ValidatorNode         |
                       |                              |
  Client TCP :7000 --->| WorkerNode                   |
                       |  Accept -> Main -> Propagate |
                       |            |                 |
                       |            v                 |
                       | PrimaryNode                  |
                       |  DAG + consensus + ordering  |
                       |            |                 |
                       |            v                 |
                       | ExecutionNode                |
                       |  deterministic state commit  |
                       |            |                 |
                       |            v                 |
                       |       RocksDB                |
                       +------------------------------+
                                  ^
                                  |
                         ValidatorApiServer (optional)
                         HTTP / sessions / faucet
```

`ValidatorNode::create()` opens the database and constructs Worker, Primary, and
Execution. `recover()` restores consensus and execution state from storage;
`start()` starts Execution, Primary, then Worker. `stop()` stops Worker, Primary,
Execution, and closes the database.

The validator API (`ValidatorApiServer`) is a separate layer attached to a
running `ValidatorNode`; it reads authoritative account state from the node's
database and submits signed transactions through the Worker client ingress.

## 3. Transaction and batch flow

### 3.1 Canonical signed transaction

A transaction is exactly **144 bytes**:

```text
sender[32] || recipient[32] || amount[u64 BE] || nonce[u64 BE] || signature[64]
```

- `sender` and `recipient` are Ed25519 public keys (32 bytes each).
- `amount` and `nonce` are unsigned 64-bit big-endian integers.
- The signature is an Ed25519 signature over:

```text
ASCII("catena.transaction.v1") || sender || recipient || amount || nonce
```

The transaction identifier used by the API/status index is
`SHA-256(serialized 144-byte signed transaction)`.

Relevant implementation:

- `include/validator/core/types.hpp`
- `include/validator/core/transaction.hpp`
- `src/validator/core/transaction.cpp`

### 3.2 Client ingestion and framing

The Worker client listener binds `NetworkConfig::client_port`. Clients send
length-prefixed frames:

```text
u32 big-endian length (144) || serialized signed transaction (144)
```

The validator replies with a 5-byte ingestion ACK frame (`u32 length = 1` plus a
status byte: accepted/rejected/malformed). The client ACK means **local
ingestion**, not consensus ordering, execution, or finality.

Framing and ACK codec live in `include/validator/worker/framing.hpp` and
`src/validator/worker/framing.cpp`.

### 3.3 Worker Main batching and persistence

The Worker Main thread consumes transaction descriptors from the Accept thread,
builds batches using thresholds:

- `max_batch_transactions`
- `max_batch_size` (bytes)
- `max_batch_delay_ms` (monotonic timer)

Batches are persisted locally through `BatchStore` before they are advertised
to peer Workers. Batch identity and integrity are content-addressed: the batch
hash covers batch id, author, timestamp, transaction count, byte size, and
serialized transaction bytes.

### 3.4 Peer dissemination

`PropagateThread` maintains persistent TCP connections to peer Workers on
`NetworkConfig::worker_peer_port`.

- Locally persisted batches are sent as peer `batch` frames.
- Receiving Workers persist the batch through their own Main thread before
  replying with an `ack` frame.
- ACKs are correlated by batch id and hash.
- Per-batch ACK deduplication ensures each peer contributes at most once.
- When distinct successful ACKs reach `dissemination_ack_threshold`, Propagate
  emits one `DisseminationCompletionEvent` to Main.
- Main forwards the batch descriptor to Primary through the `Available Batch
  Ingress` SPSC queue.

The Worker ACK counter is an initial availability mechanism, not a cryptographic
Narwhal availability certificate. Duplicate batches are idempotently persisted
and acknowledged without a second logical write.

### 3.5 Deterministic execution

Execution consumes `OrderedBatchOutput` events from Primary in consensus order.
For each transaction in each referenced batch:

1. Load and validate the batch from `BatchStore`.
2. Deserialize the signed transaction.
3. Verify the Ed25519 signature against the sender public key.
4. Check account nonce equality, sender balance, and overflow bounds.
5. Apply balance/nonce updates to pending block state.

Transactions with invalid signatures, wrong nonces, insufficient balance, or
overflow are rejected and counted; a block with only rejected transactions is
still committed deterministically. The finalized block, account updates,
latest-block metadata, and per-transaction outcomes are committed atomically
through `StateStore::commitBlock()`.

## 4. Worker architecture

The Worker has three dedicated threads with optional CPU affinity and bounded
SPSC queues between them.

### 4.1 Accept thread

Responsibilities:

- Bind the client listener.
- Accept and maintain client TCP connections.
- Decode length-prefixed transaction frames (partial and coalesced reads).
- Acquire transaction buffer slots from the preallocated buffer pool.
- Publish `TransactionDescriptor` ownership to Main.
- Queue client ingestion ACK frames.
- Enforce connection limits, idle timeouts, and backpressure.

The primary implementation uses `io_uring` (`IoRing` in
`include/validator/networking/io.hpp`):

- Multishot accept.
- Multishot receive with provided buffer rings when supported.
- Asynchronous send for ACK frames.
- Generation counters to reject stale completions on reused connection slots.

**Kernel fallback:** some Linux kernels (observed on Ubuntu 6.8.0-151-generic)
return `EINVAL` for `IORING_REGISTER_PBUF_RING` while basic io_uring works.
`AcceptThread` attempts provided-buffer-ring setup when
`WorkerConfig::use_provided_buffer_ring` is true (default). If setup fails, it
keeps io_uring for accept/send and automatically falls back to
`pollFallbackConnections()`, which performs non-blocking `recv()` into a small
reusable buffer and feeds the same frame decoder/ingress path. Setting
`use_provided_buffer_ring = false` forces this path for testing.

### 4.2 Main thread

Responsibilities:

- Consume transactions from Accept and build batches.
- Persist local batches before outbound dissemination.
- Consume incoming peer batches, validate them, and persist them durably.
- Emit persistence completion events so Propagate can send peer ACKs.
- Consume dissemination completion events and forward batch descriptors to
  Primary.
- Coordinate buffer-pool acquisition/release and retry backpressure.

### 4.3 Propagate thread

Responsibilities:

- Manage peer Worker connections and hello handshakes.
- Send outbound batch frames to all peers.
- Receive peer batch frames and hand them to Main via `Batch Inbound`.
- Send peer ACKs only after Main reports successful persistence.
- Track per-batch ACK sets and retry unacknowledged batches according to
  `propagation_retry_limit` and `propagation_retry_interval_ms`.
- Emit one dissemination completion event per batch when the threshold is met.

### 4.4 Worker SPSC queues

| Queue | Producer | Consumer | Purpose |
|---|---|---|---|
| Transaction Ingress | Accept | Main | Complete transaction descriptors |
| Batch Outbound | Main | Propagate | Locally persisted batches |
| Batch Inbound | Propagate | Main | Peer batches awaiting persistence |
| Persistence Completion | Main | Propagate | Incoming batch persistence results |
| Dissemination Completion | Propagate | Main | ACK threshold reached |

Ownership rules:

- A producer owns a buffer slot until successful queue publication.
- After publication the consumer owns the slot and must return it to its pool.
- Queue-full conditions apply backpressure; transactions/batches are not silently
  dropped.

## 5. Primary and consensus architecture

`PrimaryNode` (`include/validator/primary/primary_node.hpp`) runs one dedicated
thread with non-blocking TCP sockets driven by a `poll` loop (no dedicated
network threads or io_uring in v1).

### 5.1 Responsibilities

- Consume available batch descriptors from Worker Main.
- Create signed DAG headers referencing available batches and previous-round
  parents.
- Disseminate headers, votes, and certificates to committee peers on
  `NetworkConfig::primary_port`.
- Validate and persist headers/votes/certificates.
- Maintain the DAG by round and author.
- Run Bullshark ordering to produce deterministic ordered batch references.
- Hand ordered outputs to Execution and receive execution completion events.

### 5.2 Consensus messages and validation

Consensus framing and codecs are in `include/validator/primary/framing.hpp` and
`src/validator/primary/framing.cpp`; validation rules are in
`include/validator/primary/consensus.hpp` and
`src/validator/primary/consensus.cpp`.

Key properties:

- Protocol version 1 (self-contained Catena v1 profile).
- Headers are signed by their author and carry round, parents, batch references,
  timestamp, and digest.
- Votes are signed by validators and reference a header digest.
- Certificates combine a validated header with a quorum of distinct validator
  signatures.
- Quorum size is `2 * max_faults + 1`.
- Committee configuration requires `committee_size >= 3 * max_faults + 1`.
- Peers must be configured and present in the committee key map.

### 5.3 Bullshark ordering

`BullsharkOrderer` (`include/validator/primary/bullshark.hpp`,
`src/validator/primary/bullshark.cpp`) implements:

- Deterministic leader rotation: `leader = (round / 2) % committee_size`.
- Leader commitment when a leader certificate in decision round `r` has at
  least quorum support from round `r + 1`.
- Causal closure ordering of newly committed certificates.
- Skipping a decision round when the leader is absent but quorum certificates
  exist in `round + 2`.
- Deduplication of committed certificates.

Each commit that yields fresh batches emits one block height with ordered batch
references to Execution. Empty commits do not create blocks.

**Committee sizing note:** deterministic agreement requires `3f + 1` validators
(quorum `2f + 1`). A 2-validator `f=0` setup has quorum 1, allowing validators
to certify/skip rounds independently and diverge; production/test clusters
should use at least 4 validators with `f=1`.

### 5.4 DAG and recovery

- DAG indexes track certificates by round and author and enforce parent/round
  rules.
- Old rounds are trimmed according to `dag_retention_rounds`.
- Headers/certificates with missing parents are buffered in pending queues;
  v1 does not implement an explicit missing-dependency fetch protocol.
- Primary recovery scans persisted blocks and certificates, validates
  certificates, rebuilds the DAG in `(round, author)` order, replays ordering,
  and verifies that reproduced ordered outputs match persisted blocks.
- A persisted height-1 genesis allocation block with no batches is treated as a
  non-consensus genesis block and skipped during certificate reproduction.

## 6. Execution and finalized state

`ExecutionNode` (`include/validator/execution/execution_node.hpp`,
`src/validator/execution/execution_node.cpp`) runs one dedicated thread.

### 6.1 Block execution

- Receives `OrderedBatchOutput` descriptors through `OrderedBatchOutput` SPSC.
- Loads batch payloads from `BatchStore`.
- Applies transactions sequentially in consensus order.
- Maintains a committed account cache and a separate pending update map for the
  block in progress.
- Rejects invalid signatures, stale/wrong nonces, insufficient balances, and
  overflow.
- Computes the deterministic state root over sorted account records:
  `public_key(32) || balance(u64 LE) || nonce(u64 LE)`.
- Computes the block hash over version, height, previous hash, timestamp,
  ordered batch refs, and state root.
- Commits block + account updates + latest metadata + transaction outcomes
  atomically via RocksDB `WriteBatch`.
- Updates the in-memory account cache only after a successful commit.

### 6.2 Recovery

Execution recovery:

1. Reads the latest committed block height and hash.
2. Verifies block hash, chain linkage, and latest metadata.
3. Loads all persisted accounts and verifies their state root against the latest
   block.
4. Initializes the committed account cache and last committed height/hash.
5. Rejects inconsistent storage as corruption.

## 7. Storage architecture

Embedded RocksDB is owned by `ValidatorNode`; stores share the database and use
column families.

| Column family | Purpose |
|---|---|
| `batches` | Persisted batches keyed by `batch:<hash>` |
| `blocks` | Finalized blocks keyed by `block:<height>` |
| `accounts` | Finalized account state keyed by `account:<public key>` |
| `metadata` | Latest block metadata, registrations, transaction outcomes |
| `certificates` | Consensus certificates keyed by `certificate:<hash>` |

Relevant files:

- `include/validator/storage/database.hpp` / `src/validator/storage/database.cpp`
- `batch_store.*`, `block_store.*`, `state_store.*`, `metadata_store.*`,
  `certificate_store.*`
- `storage/serialization/codec.*`

Durability policy: batch, certificate, and block/state writes use RocksDB
synchronous writes (`WriteOptions::sync = true`) as the durability boundary.
Actual durability still depends on the filesystem/device/OS cache behavior.

Additional metadata written by the current implementation:

- `accountreg:<public key>` — API registration marker (idempotent registration
  without mutating consensus account state outside block execution).
- `txoutcome:<transaction hash>` — execution outcome (`applied` flag + block
  height), written once with the block commit so duplicate submissions cannot
  rewrite history.

## 8. Networking

| Interface | Default port | Protocol | Notes |
|---|---:|---|---|
| Worker client ingress | `7000` | Length-prefixed TCP frames | 144-byte signed transactions + 5-byte ACK |
| Worker peer dissemination | `7001` | Peer framing v1 | Hello, batch, ACK frames |
| Primary consensus | `7002` | Primary framing v1 | Hello, header, vote, certificate frames |
| HTTP API | `8080` | HTTP/1.1 | Optional per validator; sessions/API |

Multi-validator deployments assign each validator unique ports; peer endpoints
are configured explicitly with `--peer id@host:worker_port:primary_port`.

Network safety rules:

- Treat all network input as untrusted.
- Validate frame lengths, message types, signatures, quorum, and committee
  membership.
- Never assume ordered/reliable delivery; retries and duplicate handling are
  explicit.
- TCP send completion is not remote persistence or consensus acceptance.

## 9. Validator API layer

`ValidatorApiServer` (`include/api/validator_api.hpp`,
`src/api/validator_api.cpp`) and `catena-validator-api` (`src/api/main.cpp`)
expose the wallet/session API against a `ValidatorNode`.

### 9.1 Endpoints

- `POST /v1/accounts` — idempotent public-key registration.
- `POST /v1/auth/challenge` — issue single-use short-lived Ed25519 challenge.
- `POST /v1/auth/verify` — verify challenge signature and create a 24-hour
  `HttpOnly`, `SameSite=Strict` session cookie.
- `GET /v1/auth/session` — validate session and return account state.
- `POST /v1/auth/logout` — revoke session and clear cookie.
- `GET /v1/accounts/{publicKey}[/balance|/nonce]` — authenticated account state.
- `POST /v1/transactions` — validate signed transaction, pre-check nonce/balance,
  submit to Worker client ingress.
- `GET /v1/transactions/{id}` — `pending` / `confirmed` / `failed` status from
  persisted execution outcome.
- `GET /v1/network/status` — public validator/network/block status.
- `POST /v1/dev/faucet` — optional development faucet (disabled with
  `--no-faucet`).

### 9.2 Authentication and request safety

- Challenge IDs and session tokens are generated with OpenSSL CSPRNG.
- Challenges are single-use, short-lived (bounded TTL), and bound to the public
  key.
- Sessions have a maximum 24-hour lifetime enforced by the API.
- State-changing requests require `X-Catena-Request: 1` (CSRF-style header) and
  are subject to allowed-origin CORS checks.
- Allowed CORS origins are configurable with repeatable `--cors-origin` flags.
- `--secure-cookies` adds `Secure` for HTTPS deployments.

### 9.3 Deployment and CLI

`catena-validator-api` supports single-validator development and multi-validator
deployments:

- `--validator-id`, `--committee-size`, `--max-faults`
- `--validator-host`, `--client-port`, `--worker-port`, `--primary-port`
- repeatable `--peer id@host:worker_port:primary_port`
- repeatable `--committee-key id:64-hex-public-key`
- `--genesis-file <json>` for a shared deterministic genesis allocation block
- `--no-api`, `--no-faucet`, `--secure-cookies`, `--cors-origin`
- `--db`, `--key-file`, `--faucet-key-file`, `--network`

Genesis parsing/commit helpers live in `include/api/deployment.hpp` and
`src/api/deployment.cpp`. See `deploy/README.md` and
`docs/manual/remote-deployment.md` for deployment examples and the live
4-validator cluster configuration.

## 10. Configuration

Configuration is centralized in `include/validator/core/config.hpp`:

- `WorkerConfig`: thread affinity, connection limits, buffer sizes, batching
  thresholds, queue capacities, io_uring settings, fallback toggle,
  dissemination threshold, retries, durability policy.
- `PrimaryConfig`: committee size, max faults, header limits, DAG retention and
  queue capacities, retry limit, busy polling.
- `ExecutionConfig`: CPU affinity and busy polling.
- `NetworkConfig`: validator id, listen host, client/worker/primary ports, peer
  endpoint list.
- `ValidatorConfig`: aggregate with validation (`isValid()`).

Configuration is validated at startup; invalid combinations fail explicitly.

## 11. Cross-component invariants

- Every SPSC queue has exactly one producer and one consumer.
- Every socket has a clearly defined owning thread.
- Buffer ownership transfers explicitly; no reuse while another thread owns data.
- Queue exhaustion applies backpressure; bounded queues and pools are preserved.
- Client ingestion ACK ≠ durable persistence ≠ consensus ordering ≠ execution ≠
  finality.
- Peer batch ACK is sent only after durability boundary.
- Worker dissemination completion is not a consensus certificate.
- Primary never receives raw client transactions and never executes transactions.
- Execution applies transactions in exact consensus order; a batch is executed
  at most once.
- Finalized block, account updates, and latest metadata commit atomically.
- Pending state is separate from finalized state.
- Consensus decisions never depend on wall-clock timing, unspecified iteration
  order, or thread scheduling.
- Signature verification is never skipped for performance.

## 12. Testing and tooling

- Unit tests: `tests/unit/validator/...`
- Integration tests: `tests/integration/validator/...` and
  `tests/integration/api/...`
- Benchmarks: `benchmarks/networking`, `benchmarks/consensus`,
  `benchmarks/end_to_end`
- CTest runs unit + integration tests.
- CI (`.github/workflows/ci.yml`) runs Debug, Release (tests + benchmarks + LTO),
  Release + ASan/UBSan, Release + TSan, and frontend build/tests.
- TSan tests use `cmake/tsan.supp` for uninstrumented system RocksDB false
  positives.
- Tests cover SPSC behavior, framing, storage codecs, block continuity, atomic
  commits, consensus headers/votes/certificates/DAG/Bullshark ordering,
  worker dissemination/retries/backpressure, signed transaction vectors,
  validator recovery, API auth/session/transaction flows, genesis parsing, and
  the io_uring fallback receive path.

## 13. Known limitations and security notes

- TEE attestation, validator admission, periodic reattestation, and runtime
  malfunction detection are not implemented yet.
- Worker availability evidence is counter-based, not a cryptographic
  availability certificate.
- Leader rotation is deterministic round-robin `(round / 2) % committee_size`.
- Primary has no explicit missing-dependency fetch protocol.
- Synchronous RocksDB writes dominate persistence tail latency; group commit and
  storage-thread offload are not implemented.
- The API session/challenge/pending-transaction state is in-memory per API
  process; use one stable API endpoint or add shared storage/sticky routing for
  multiple API instances.
- The development faucet is not a production feature; disable it with
  `--no-faucet`.
- Production APIs should be behind HTTPS reverse proxy with restricted CORS,
  `--secure-cookies`, and protected key files.
