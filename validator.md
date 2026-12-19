# Catena — Agent Engineering Guide

> **Purpose:** This document is the implementation-facing source of truth for coding agents working on Catena. It describes the current architecture, component boundaries, invariants, engineering rules, and an incremental implementation roadmap.
>
> **Project direction:** Catena is a permissioned, performance-oriented blockchain. The initial implementation prioritizes low latency, deterministic execution, bounded resource usage, and measurable correctness over broad feature coverage.

---

## 1. Instructions for Coding Agents

### 1.1 Required engineering practices

1. Follow all low-latency requirements in the repository's `AGENTS.md`. If this document and the repository-level `AGENTS.md` differ, follow the repository-level instructions and report the conflict.
2. Document newly written public classes, functions, and important interfaces using Doxygen-style comments.
3. Add focused unit tests for components and integration tests for cross-component behavior.
4. Use the WSL MCP environment for Linux builds and tests. Windows testing and Windows-specific build support are not required for this project unless explicitly requested.
5. Keep implementation incremental. Do not implement future roadmap phases merely because they are described here.
6. Preserve existing project conventions, naming, CMake structure, and interfaces unless a change is necessary. Explain any breaking change.
7. Avoid dynamic allocation, unnecessary copying, blocking operations, and unbounded queues on latency-sensitive paths.
8. Do not claim a performance improvement without a repeatable benchmark. Report the workload, environment, and relevant latency percentiles.
9. Do not silently invent protocol behavior where this document marks a detail as protocol-dependent or unresolved. Implement only the agreed initial behavior and call out the unresolved decision.
10. Keep configuration simple: use a C++ `.hpp` configuration file with straightforward key-value settings. Do not introduce a configuration framework unless requested.
11. Include files in the 'include/' directory, source files in the 'src/' directory, and tests in the 'tests/' directory. Do not create new top-level directories unless needed.

### 1.2 Expected change workflow

For each task:

1. Inspect the relevant source files and existing interfaces before editing.
2. Identify the component boundary and the owning thread.
3. State the intended change and any assumptions that affect protocol correctness.
4. Implement the smallest coherent change.
5. Add or update Doxygen comments.
6. Add unit tests and, where appropriate, integration tests.
7. Build and run the relevant tests in WSL.
8. Report changed files, tests executed, results, and remaining limitations.

### 1.3 Do not

- Do not put transaction parsing, expensive validation, or cryptographic verification on the Accept Thread's hot path unless explicitly required.
- Do not treat a TCP acknowledgment or successful send completion as proof of remote batch persistence.
- Do not send a successful batch-persistence ACK before the configured persistence guarantee has been reached.
- Do not forward a batch from Worker to Primary before the dissemination threshold is reached.
- Do not treat the Worker's dissemination-completion event as a consensus certificate.
- Do not execute transactions in the Primary.
- Do not mix pending account state with finalized account state.
- Do not use an SPSC queue with more than one producer or more than one consumer.
- Do not reuse a buffer while another thread may still access it.
- Do not introduce unbounded buffering as a substitute for backpressure.

---

## 2. System Overview

Each Catena validator initially contains three logical subsystems:

1. **Worker** — accepts client transactions, batches them, persists batches, and disseminates them to peer workers.
2. **Primary** — receives locally available batch references, participates in the DAG-based consensus layer, and produces a deterministic ordered sequence.
3. **Storage and execution** — persists batches, consensus data, finalized blocks, and account state; executes transactions in consensus order and commits state.

The Worker and Primary are separate logical components. The Worker handles transaction ingestion and batch availability. The Primary handles consensus ordering. Execution happens after consensus ordering.

### 2.1 High-level flow

```text
Client
  |
  | serialized transaction over TCP
  v
Worker: Accept Thread
  |
  | Transaction Ingress SPSC
  v
Worker: Main Thread
  |
  | batch construction + local persistence
  v
Worker: Propagate Thread
  |
  | batch dissemination to peer Workers
  | collect successful batch-persistence ACKs
  v
Worker: Main Thread
  |
  | dissemination threshold reached
  | Available Batch Ingress SPSC
  v
Primary Thread
  |
  | DAG header construction and dissemination
  | DAG maintenance / Bullshark ordering
  v
Execution Layer
  |
  | deterministic transaction execution
  | atomic finalized-state commit
  v
RocksDB
```

This is the initial architecture. The implemented consensus message formats, validation rules, quorum conditions, and ordering rules are specified in [`docs/consensus.md`](docs/consensus.md).

### 2.2 Core distinctions

| Concept | Meaning |
|---|---|
| Transaction ingestion ACK | The complete transaction was admitted to the local Worker ingestion queue. |
| Batch persistence ACK | A receiving Worker persisted the batch according to its configured durability policy. |
| Dissemination completion | The sender collected the configured number of successful batch-persistence ACKs for one batch. |
| Batch availability | The batch is available locally and has met the initial dissemination threshold. |
| Consensus certificate / DAG evidence | Protocol-defined evidence used by the consensus layer. It is not equivalent to the Worker's internal counter notification. |
| Ordering | Consensus determines the deterministic order of DAG data and referenced batches. |
| Execution | Transactions are processed in the consensus-defined order. |
| Finalized state | Account balances and nonces after committed execution. |

---

## 3. Worker Architecture

The Worker initially consists of three dedicated threads:

- Accept Thread
- Main Thread
- Propagate Thread

Each thread has configurable CPU affinity. All inter-thread queues described below are preallocated SPSC ring buffers with exactly one producer and one consumer.

### 3.1 Accept Thread

**Responsibilities**

- Accept and maintain client TCP connections.
- Receive raw serialized transaction bytes.
- Handle TCP framing, including partial and coalesced messages.
- Publish complete transaction descriptors and buffer ownership to Main.
- Send a client ingestion ACK after successful admission into the local transaction-ingress queue.
- Manage connection lifecycle, timeouts, errors, and disconnections.

**Low-latency implementation requirements**

- Use `io_uring` for asynchronous network operations.
- Use persistent completion-queue polling (`io_uring_peek_cqe`) in low-latency mode.
- Maintain multiple outstanding receive operations across connections.
- Use preallocated receive buffers and buffer selection where appropriate.
- Use multishot accept and multishot receive where supported and beneficial.
- Bound completion processing so one event category cannot starve another.
- Avoid dynamic allocation and unnecessary payload copies on the hot path.
- Use generation counters or equivalent identifiers to prevent stale completions from being associated with reused connection slots.
- Apply backpressure when the ingress queue or buffer pool is exhausted.

**Transaction handling**

The Accept Thread receives raw transaction bytes. It does not perform expensive transaction validation or cryptographic verification. TCP is a byte stream, so application-level framing must identify complete transactions.

After a complete transaction is admitted to the SPSC queue, the client receives an ACK. This ACK means **local ingestion**, not durable persistence, consensus confirmation, or finality.

### 3.2 Main Thread

**Responsibilities**

- Initialize and coordinate Worker threads and SPSC queues.
- Consume transaction descriptors from Accept.
- Construct batches using configured thresholds.
- Persist locally generated batches.
- Publish persisted batches to Propagate.
- Consume batches received from Propagate.
- Persist incoming batches.
- Publish persistence-completion events to Propagate.
- Consume dissemination-completion events.
- Forward eligible batch descriptors to Primary.

**Batching**

A batch is finalized when any configured threshold is reached:

- Maximum transaction count.
- Maximum batch size in bytes.
- Maximum batching time.

The batching timer must use a monotonic clock. Transactions should remain in their serialized representation until decoding is needed.

**Local batch persistence**

For each finalized batch:

1. Assign a unique batch identifier.
2. Compute its batch hash.
3. Persist the batch.
4. Wait for the configured persistence guarantee.
5. Publish the persisted batch descriptor to the Batch Outbound SPSC queue.

Propagate must not advertise the batch as successfully propagated before local persistence has completed.

**Incoming batch persistence**

1. Consume the incoming batch descriptor from Batch Inbound.
2. Validate the batch metadata and identifier as required by the initial implementation.
3. Persist the batch, handling duplicates idempotently.
4. After persistence succeeds, publish a Persistence Completion event.
5. Propagate sends the network ACK because Propagate owns the peer connection.

If persistence fails, no successful persistence ACK may be sent.

**Dissemination completion**

Main consumes a Dissemination Completion event from Propagate. When the configured threshold has been reached, Main forwards the corresponding batch descriptor and metadata to Primary through the `Available Batch Ingress` SPSC queue.

Main does not calculate the ACK counter; Propagate owns that responsibility.

**Storage caution**

Distinguish between:

- Write submitted.
- Write completed.
- Write durably committed.

A completed asynchronous write is not necessarily crash-durable. The persistence policy must define the durability boundary. Avoid uncontrolled blocking on the batching hot path; consider asynchronous persistence or group commit after the initial implementation is correct.

### 3.3 Propagate Thread

**Responsibilities**

- Maintain peer-worker connections.
- Disseminate locally persisted batches.
- Receive batches from peer workers.
- Forward received batches to Main for persistence.
- Send successful persistence ACKs after Main confirms persistence.
- Track ACKs for locally disseminated batches.
- Notify Main when the configured dissemination threshold is reached.
- Handle retries, failures, and duplicate deliveries.

**Outgoing dissemination**

1. Consume a locally persisted batch from Batch Outbound.
2. Send it to peer workers over persistent TCP connections.
3. Track each outstanding request by batch identifier and destination.
4. Process application-level persistence ACKs.
5. Increment the ACK counter for the corresponding batch when a successful persistence ACK arrives.
6. Compare the counter against `dissemination_ack_threshold`.
7. When the threshold is reached, publish one Dissemination Completion event to Main.
8. Retry failed or unacknowledged propagation according to the configured policy.

A successful network send is not a successful persistence ACK.

**Initial ACK-counting simplification**

For the initial implementation, Propagate trusts its per-batch ACK counter. It does not perform additional cryptographic verification of ACK evidence.

The counter must be isolated per batch. Duplicate ACKs from the same peer must not increment the counter repeatedly; maintain a per-batch peer-ACK record or equivalent deduplication state. A batch must generate at most one dissemination-completion event.

This counter-based mechanism is an initial simplification. It must not be described as a complete cryptographic Narwhal availability certificate.

**Incoming propagation**

- Receive complete framed batch messages.
- Pass batch descriptors and buffer ownership to Main through Batch Inbound.
- Do not send a success ACK merely because the bytes arrived in memory.
- After Main reports successful persistence, send the corresponding application-level ACK.

The persistence ACK should include:

- Batch identifier.
- Batch hash.
- Acknowledgment status.
- Protocol version.

A duplicate batch may be acknowledged without a second logical write if the existing copy satisfies the required persistence policy.

### 3.4 Worker SPSC queues

| Queue | Producer | Consumer | Purpose |
|---|---|---|---|
| Transaction Ingress | Accept | Main | Complete client transaction descriptors |
| Batch Outbound | Main | Propagate | Locally persisted batches for dissemination |
| Batch Inbound | Propagate | Main | Received peer batches awaiting persistence |
| Persistence Completion | Main | Propagate | Result of incoming batch persistence |
| Dissemination Completion | Propagate | Main | Per-batch ACK threshold reached |

All queues transfer descriptors or references where practical, not repeated copies of large payloads.

**Ownership rules**

- A producer owns a buffer until successful publication.
- After publication, the consumer owns the buffer until it finishes processing.
- A buffer returns to its pool only after the consumer has released it.
- Queue-full conditions trigger backpressure; they must not silently drop transactions or batches.

### 3.5 Worker acknowledgment semantics

#### Client transaction ACK

Sent after the complete transaction is successfully admitted to the local ingestion queue. It does not mean durable persistence or consensus finality.

#### Peer batch persistence ACK

Sent only after the complete batch is persisted according to the configured durability policy. TCP-level acknowledgment is not sufficient.

#### Internal dissemination-completion event

Published by Propagate after the per-batch persistence-ACK counter reaches the configured threshold. It is an internal Worker event, not a network certificate or consensus decision.

---

## 4. Primary Architecture

The initial implementation uses one dedicated Primary thread.

### 4.1 Responsibilities

- Receive locally available batch descriptors from Worker.
- Maintain references to available batches.
- Construct DAG headers containing references to available batch data or protocol-defined batch certificates.
- Distribute DAG headers to other Primaries.
- Receive and validate DAG headers.
- Track dependencies, rounds, and protocol-defined quorum conditions.
- Maintain the local DAG.
- Participate in Bullshark ordering.
- Produce an ordered sequence of batch references.
- Hand ordered data to execution.

The Primary does not accept raw client transactions and does not perform transaction execution.

### 4.2 Batch ingestion from Worker

Worker Main publishes a batch descriptor through the `Available Batch Ingress` SPSC queue.

| Property | Definition |
|---|---|
| Producer | Worker Main Thread |
| Consumer | Primary Thread |
| Queue type | Preallocated SPSC ring buffer |
| Payload | Batch descriptor/reference and relevant metadata |
| Payload ownership | Worker/storage retains batch payload; Primary consumes metadata/reference |
| Meaning | Batch is locally available and has reached the initial Worker dissemination threshold |

The Primary should:

- Associate the batch with its identifier and hash.
- Record it as eligible for DAG inclusion.
- Reject duplicate notifications.
- Ensure referenced batch data remains retrievable.
- Avoid copying the full transaction payload into Primary-owned structures.

The Primary trusts the Worker availability notification in the initial implementation. This is a simplified internal contract, not independently verified consensus evidence.

### 4.3 DAG header construction

The Primary constructs headers representing a validator's contribution to a DAG round.

A header may contain, depending on the selected protocol:

- Author validator identifier.
- Consensus round.
- References to batch certificates or available batch identifiers.
- References to previous-round DAG headers.
- Required timestamp or metadata.
- Header digest.
- Author signature.

Construction flow:

1. Collect eligible batch references.
2. Select references within configured header limits.
3. Include required previous-round dependencies.
4. Construct the header.
5. Compute the digest.
6. Sign with the validator identity key.
7. Store the header locally.
8. Disseminate it to other Primaries.

The exact header and certificate structures are defined by the Catena v1 consensus profile in [`docs/consensus.md`](docs/consensus.md). Catena v1 is self-contained and must not be represented as wire-compatible with external Narwhal/Bullshark implementations.

### 4.4 Header dissemination and DAG management

The Primary:

- Sends headers to other Primaries using persistent connections where possible.
- Tracks outstanding dissemination requests.
- Processes incoming headers and protocol messages.
- Validates structure and author identity.
- Checks rounds and dependencies.
- Handles duplicates idempotently.
- Stores valid headers in the local DAG.
- Requests missing dependencies when supported by the protocol.
- Maintains DAG indexes by round and author.
- Trims or archives old DAG data according to a retention policy.

A successful network send does not imply that a header was accepted or that a quorum condition was satisfied.

### 4.5 Quorum tracking

The Primary tracks protocol-defined quorum conditions. For a committee of \(n = 3f + 1\), \(2f + 1\) is a common BFT quorum size, but the exact rules must follow the selected consensus protocol.

Keep these states distinct:

- Message transmitted.
- Message received.
- Message validated and accepted.
- Protocol-defined quorum condition satisfied.

Do not implement a generic ACK counter and assume it is automatically equivalent to the quorum rules of Narwhal/Bullshark.

### 4.6 Bullshark ordering

The Primary maintains the DAG information required by Bullshark and follows the selected protocol's rules to:

- Track consensus rounds.
- Identify eligible leaders.
- Check required dependencies and quorum conditions.
- Determine when a leader can be committed.
- Derive a deterministic ordered sequence of DAG headers and their batch references.
- Prevent already ordered data from being emitted again.

The ordering output should include:

- Consensus sequence number or block height.
- Ordered batch identifiers.
- Corresponding batch hashes.
- Relevant consensus metadata.

Do not implement an approximate leader-commit rule and label it Bullshark. Use the protocol specification or a verified implementation as the source for exact ordering rules.

### 4.7 Execution handoff

After consensus ordering, Primary publishes ordered batch descriptors to Execution.

| Queue | Producer | Consumer | Purpose |
|---|---|---|---|
| Available Batch Ingress | Worker Main | Primary | Locally available batch descriptors |
| Ordered Batch Output | Primary | Execution | Consensus-ordered batch descriptors |
| Execution Completion | Execution | Primary | Execution and commit completion information |

Primary must preserve the exact consensus-defined order and must not mark a batch executed merely because it has been ordered.

Execution is responsible for loading batch data, decoding and validating transactions, deterministic execution, account balance and nonce updates, state-root calculation, and durable state commit.

---

## 5. Storage Architecture

Catena uses embedded RocksDB. Each validator owns a separate local RocksDB instance.

Example:

```text
data/
├── validator-0/
│   └── rocksdb/
├── validator-1/
│   └── rocksdb/
└── validator-2/
    └── rocksdb/
```

Storage provides persistence and retrieval. It does not determine transaction validity, consensus ordering, or finality.

### 5.1 Initial technology choices

| Component | Choice |
|---|---|
| Storage engine | RocksDB |
| API | RocksDB C++ API |
| Atomic multi-key update | RocksDB `WriteBatch` |
| Logical separation | Column Families |
| Serialization | Binary serialization |
| Account cache | In-memory data structures |

### 5.2 Initial directory layout

```text
validator/
└── storage/
    ├── database.hpp
    ├── database.cpp
    ├── batch_store.hpp
    ├── batch_store.cpp
    ├── block_store.hpp
    ├── block_store.cpp
    ├── state_store.hpp
    ├── state_store.cpp
    ├── metadata_store.hpp
    ├── metadata_store.cpp
    └── serialization/
        ├── codec.hpp
        └── codec.cpp
```

| Component | Responsibility |
|---|---|
| `Database` | Opens, configures, and manages RocksDB |
| `BatchStore` | Stores and retrieves transaction batches |
| `BlockStore` | Stores and retrieves finalized blocks |
| `StateStore` | Stores and retrieves account state |
| `MetadataStore` | Stores blockchain and recovery metadata |
| `Codec` | Serializes and deserializes stored objects |

All stores share one RocksDB instance and use separate column families.

### 5.3 Column families

| Column family | Contents |
|---|---|
| `default` | RocksDB default metadata |
| `batches` | Persisted transaction batches |
| `blocks` | Finalized blocks |
| `accounts` | Finalized account balances and nonces |
| `metadata` | Blockchain and recovery metadata |
| `certificates` | Consensus certificates and related metadata |

### 5.4 Batch storage

Column family: `batches`

Key:

```text
batch:<batch_hash>
```

Stored value should include:

- Batch identifier.
- Batch hash.
- Author validator.
- Transaction count.
- Serialized transactions.
- Timestamp.

The batch hash is the content identifier. Duplicate deliveries must be idempotent. A duplicate can receive a successful persistence ACK if the existing stored copy satisfies the configured durability policy.

Suggested initial interface:

```cpp
class BatchStore {
public:
    Status put(const Batch& batch);
    Status get(const Hash& hash, Batch& batch);
    Status exists(const Hash& hash, bool& result);
    Status erase(const Hash& hash);
};
```

Adapt names and types to the repository's existing common interfaces.

### 5.5 Block storage

Column family: `blocks`

Key:

```text
block:<block_height>
```

Stored value should include:

- Height.
- Block hash.
- Previous block hash.
- Timestamp.
- Ordered batch identifiers.
- State root.

A block may reference batch hashes instead of duplicating batch payloads. Batch objects and consensus-ordered blocks are distinct.

Store latest-block metadata in `metadata`:

```text
meta:latest_block_height
meta:latest_block_hash
```

Suggested initial interface:

```cpp
class BlockStore {
public:
    Status put(const Block& block);
    Status get(uint64_t height, Block& block);
    Status getLatest(Block& block);
    Status getLatestHeight(uint64_t& height);
};
```

Validate block continuity and prevent accidental overwriting of an already committed height.

### 5.6 Account state

Column family: `accounts`

Key:

```text
account:<public_key>
```

Initial account state:

```cpp
struct AccountState {
    uint64_t balance;
    uint64_t nonce;
};
```

Balances use integer units, not floating-point values.

Suggested interface:

```cpp
class StateStore {
public:
    Status getAccount(
        const PublicKey& public_key,
        AccountState& state
    );

    Status putAccount(
        const PublicKey& public_key,
        const AccountState& state
    );

    Status applyUpdates(
        const std::vector<AccountUpdate>& updates
    );
};
```

An in-memory account cache may be used to reduce reads. It must represent a well-defined committed state version and must be updated only after the corresponding database write succeeds.

**Finalized state** is persisted state produced by committed execution.

**Pending state** is temporary projected state used for admission and pending-transaction checks. It may initially be in memory. Pending transactions must not permanently alter finalized balances or nonces before commit.

### 5.7 Certificate storage

Column family: `certificates`

A content-addressed key can use:

```text
certificate:<certificate_hash>
```

Persist the data needed for recovery and validation, according to the actual selected protocol format. Avoid duplicating transaction payloads already stored in `batches`.

### 5.8 Atomic finalized block commit

When a finalized block is executed, the following must be committed atomically:

- All account updates.
- The finalized block record.
- Latest block height.
- Latest block hash.

Use RocksDB `WriteBatch` for the multi-key atomic update. Use the configured durability option for finalized commits. Update the in-memory finalized-state cache only after the database write succeeds.

A successful atomic write applies the included changes together. Production code must validate block continuity, account updates, serialization, and errors before committing.

### 5.9 Durability policy

Initial policy:

| Operation | Required policy |
|---|---|
| Persist incoming batch before peer ACK | Durable write |
| Persist finalized block and account updates | Durable atomic write |
| Pending transaction state | In-memory only |
| Temporary mempool entries | In-memory only |

RocksDB `WriteOptions::sync = true` requests synchronization before returning. The actual durability guarantee also depends on the filesystem, device, and synchronization behavior. Document the assumptions for the target environment.

Group commit may be introduced later to amortize synchronization cost, but it must preserve the ACK and commit durability boundaries.

### 5.10 Recovery

Initial restart procedure:

1. Open the validator's RocksDB instance.
2. Verify required column families.
3. Read latest block height and hash.
4. Retrieve and validate the latest committed block.
5. Load or reconstruct finalized account state.
6. Initialize in-memory caches.
7. Restore required batch and consensus metadata.
8. Verify recovered blockchain metadata before participating in consensus.

RocksDB WAL recovery handles database-level recovery. Catena must separately verify blockchain-level consistency. Unfinalized batches must not be treated as finalized blocks. Pending mempool state may initially be discarded and rebuilt.

---

## 6. Configuration

Use a simple C++ `.hpp` configuration file with key-value settings. Keep configuration centralized.

Initial settings to support as their owning components are implemented:

### Worker

| Key | Meaning |
|---|---|
| `accept_cpu` | CPU assigned to Accept |
| `main_cpu` | CPU assigned to Main |
| `propagate_cpu` | CPU assigned to Propagate |
| `max_connections` | Maximum client connections |
| `max_peer_connections` | Maximum peer connections |
| `connection_idle_timeout` | Maximum idle connection duration |
| `transaction_buffer_size` | Individual transaction receive-buffer size |
| `batch_buffer_size` | Maximum batch buffer capacity |
| `max_batch_transactions` | Maximum transactions per batch |
| `max_batch_size` | Maximum batch size in bytes |
| `max_batch_delay` | Maximum batching duration |
| `ingress_queue_capacity` | Transaction ingress SPSC capacity |
| `outbound_queue_capacity` | Batch outbound SPSC capacity |
| `inbound_queue_capacity` | Batch inbound SPSC capacity |
| `persistence_completion_queue_capacity` | Persistence completion SPSC capacity |
| `dissemination_completion_queue_capacity` | Dissemination completion SPSC capacity |
| `dissemination_ack_threshold` | Successful batch-persistence ACK count required |
| `busy_polling` | Enables or disables busy polling |
| `io_uring_entries` | I/O ring capacity |
| `persistence_policy` | Required local durability guarantee |
| `propagation_retry_limit` | Maximum propagation retry count |

### Primary

| Key | Meaning |
|---|---|
| `primary_cpu` | CPU assigned to Primary |
| `committee_size` | Number of consensus validators |
| `max_faults` | Configured Byzantine fault bound |
| `header_batch_limit` | Maximum batch references in a header |
| `header_size_limit` | Maximum serialized header size |
| `dag_retention_rounds` | Number of DAG rounds retained |
| `dag_queue_capacity` | Capacity of DAG-related queues |
| `available_batch_queue_capacity` | Available batch ingress SPSC capacity |
| `ordered_batch_queue_capacity` | Ordered batch output SPSC capacity |
| `execution_completion_queue_capacity` | Execution completion SPSC capacity |
| `header_retry_limit` | Maximum header dissemination retry count |
| `busy_polling` | Enables or disables busy polling |

Avoid adding settings that are not yet used. Validate configuration values at startup and fail clearly on invalid combinations.

---

## 7. Cross-Component Invariants

These invariants must be preserved by all implementations.

### 7.1 Threading and ownership

- Every SPSC queue has exactly one producer and one consumer.
- Every socket has a clearly defined owning I/O thread.
- Asynchronous operation lifetimes are tracked explicitly.
- Receive buffers are not reused while another thread owns their contents.
- Queue-full conditions trigger backpressure.
- Buffer pools and queues are bounded.

### 7.2 Network and acknowledgments

- TCP framing defines application message boundaries.
- Successful TCP transmission does not imply remote persistence.
- Client ingestion ACK and peer batch persistence ACK have different semantics.
- Peer persistence ACK is sent only after the durability boundary.
- ACKs are correlated with batch identifier and hash.
- Per-batch ACK tracking prevents duplicate peer ACKs from inflating the counter.
- One batch produces at most one dissemination-completion event.

### 7.3 Consensus and execution

- Worker batch availability and consensus ordering are separate stages.
- Worker dissemination completion is not a consensus certificate.
- Primary must not receive raw client transactions.
- DAG dependencies and protocol-defined quorum conditions must be checked.
- Bullshark ordering must be deterministic and protocol-correct.
- Execution follows exactly the consensus-defined order.
- A batch must not be executed more than once.
- Ordered does not mean executed; executed does not mean durably committed until the storage commit succeeds.

### 7.4 Storage

- Each validator has its own local RocksDB instance.
- Batch persistence does not imply transaction finality.
- Finalized balances and nonces are updated through committed execution.
- Pending state remains separate from finalized state.
- Finalized block records, account updates, and latest-block metadata are committed atomically.
- Storage optimizations must preserve correctness and durability semantics.

---

## 8. Testing Requirements

Add tests alongside implementation. Do not defer all testing until the end.

### 8.1 Unit tests

At minimum, cover:

- SPSC queue correctness, full/empty behavior, and wraparound.
- Transaction framing, including partial and coalesced TCP messages.
- Batch construction by transaction-count, byte-size, and time thresholds.
- Batch identifier and hash consistency.
- Duplicate batch detection.
- ACK correlation by batch identifier and hash.
- Duplicate ACK suppression per peer.
- Dissemination threshold behavior and exactly-once completion notification.
- Serialization and deserialization round trips.
- RocksDB batch put/get/exists behavior.
- RocksDB duplicate handling.
- Block continuity validation.
- Account balance and nonce update logic.
- Atomic block/state commit behavior.
- Recovery metadata consistency.

### 8.2 Integration tests

At minimum, cover:

1. Client transaction admission and ingestion ACK.
2. Worker batch construction and local persistence.
3. Batch propagation to peer Workers.
4. Peer persistence before successful persistence ACK.
5. Dissemination threshold reached and batch forwarded to Primary.
6. Primary available-batch SPSC handoff.
7. Primary ordered-output handoff to Execution, once ordering is implemented.
8. Finalized block and account-state commit.
9. Restart and recovery after committed writes.
10. Failure paths: queue exhaustion, persistence failure, disconnect, retry, and duplicate delivery.

### 8.3 Linux test environment

Use WSL MCP for Linux builds and tests. Windows testing is not required.

For each change, report the exact build and test commands used and whether they passed. Do not report tests as passing if they were not executed.

---

## 9. Benchmarking Requirements

Measure end-to-end latency and component latency separately.

At minimum, measure:

- Client transaction admission latency.
- Batch formation delay.
- Local batch persistence latency.
- Peer batch persistence ACK latency.
- Dissemination-threshold completion latency.
- Worker-to-Primary SPSC handoff latency.
- Header construction and dissemination latency.
- Consensus ordering latency.
- Execution latency.
- Finalized block commit latency.
- Account lookup latency.
- Recovery time.
- Throughput under a documented workload.

Report p50, p95, and p99, not only averages. Keep hardware, network, batch thresholds, committee size, and durability settings consistent when comparing results.

Busy polling, CPU pinning, buffer sizes, queue capacities, and group commit should be evaluated empirically. Do not assume an optimization improves the complete pipeline simply because it improves one microbenchmark.

---

## 10. Implementation Roadmap

Implement in dependency order. Each phase should leave the repository buildable and testable.

### Phase 0 — Repository and build foundation

- [x] Inspect existing repository structure and root `AGENTS.md`.
- [x] Confirm CMake targets and compiler/toolchain conventions.
- [x] Establish the WSL Linux build and test workflow.
- [x] Identify existing common types for transactions, hashes, batches, statuses, and identifiers.
- [x] Define or reuse the simple `.hpp` configuration structure.
- [x] Add baseline unit-test and integration-test targets if missing.

**Exit criteria:** A clean Linux build and test baseline exists; agents know the existing types and conventions and do not create duplicate abstractions.

### Phase 1 — Core data types and SPSC communication

- [x] Define or reuse transaction, batch, batch descriptor, hash, and completion-event types.
- [x] Implement or verify the preallocated SPSC ring buffer.
- [x] Define explicit buffer ownership and lifetime rules.
- [x] Add queue tests for wraparound, full/empty behavior, and producer-consumer correctness.
- [x] Define queue capacities in configuration.

**Exit criteria:** Queue and descriptor behavior is tested; ownership transitions are documented.

### Phase 2 — Storage foundation

- [ ] Integrate RocksDB into CMake.
- [ ] Implement database initialization and shutdown.
- [ ] Create and retain handles for required column families.
- [ ] Implement common serialization utilities.
- [ ] Implement storage status and error handling.
- [ ] Add database open/close and recovery tests.

**Exit criteria:** Each validator can open and close its local database and pass storage foundation tests.

### Phase 3 — Batch storage and persistence acknowledgments

- [ ] Implement `BatchStore`.
- [ ] Store batches by hash.
- [ ] Implement get/exists and idempotent duplicate handling.
- [ ] Define the actual durability boundary for peer ACKs.
- [ ] Test that a success ACK cannot be produced before persistence completion.
- [ ] Test failed writes and duplicate deliveries.

**Exit criteria:** Batch storage is correct, idempotent, and tested against the selected durability policy.

### Phase 4 — Worker ingestion and batching

- [ ] Implement or complete Accept connection management.
- [ ] Implement TCP framing for transaction messages.
- [ ] Support partial and coalesced TCP messages.
- [ ] Implement preallocated receive buffers and explicit ownership.
- [ ] Publish complete transaction descriptors through Transaction Ingress.
- [ ] Send client ACK only after successful queue admission.
- [ ] Implement Main batching thresholds.
- [ ] Persist local batches before publishing Batch Outbound.
- [ ] Add unit and integration tests.

**Exit criteria:** A client can submit transactions; Worker forms and persists batches while preserving ACK semantics and backpressure.

### Phase 5 — Worker peer dissemination

- [ ] Implement peer connection management in Propagate.
- [ ] Implement outgoing batch dissemination.
- [ ] Implement incoming batch reception and framing.
- [ ] Forward incoming batches through Batch Inbound.
- [ ] Implement Persistence Completion events from Main.
- [ ] Send peer persistence ACK only after successful persistence.
- [ ] Track ACKs independently per batch.
- [ ] Suppress duplicate ACKs from the same peer.
- [ ] Publish one Dissemination Completion event when the configured threshold is reached.
- [ ] Add retry, disconnect, duplicate, and queue-exhaustion tests.

**Exit criteria:** Worker can disseminate batches, receive durable persistence ACKs, and reliably notify Main when the configured threshold is reached.

### Phase 6 — Worker-to-Primary integration

- [ ] Define the available-batch descriptor shared by Worker and Primary.
- [ ] Add the `Available Batch Ingress` SPSC queue.
- [ ] Forward a batch only after receiving its dissemination-completion event.
- [ ] Define lifetime and retrieval guarantees for batch references.
- [ ] Test that no batch is forwarded early or more than once.

**Exit criteria:** Primary receives a batch descriptor through SPSC only after the Worker dissemination threshold has been reached.

### Phase 7 — Primary foundations and DAG data structures

- [ ] Implement Primary thread lifecycle and CPU-affinity configuration.
- [ ] Consume available batch descriptors from Worker.
- [ ] Track locally available batch metadata and deduplicate notifications.
- [ ] Define protocol-compatible header and dependency data structures.
- [ ] Implement DAG indexing by round and author.
- [ ] Add tests for duplicate headers, missing dependencies, and DAG lookup.

**Exit criteria:** Primary can ingest available batch references and maintain tested DAG metadata structures. Do not claim full Narwhal/Bullshark compatibility yet.

### Phase 8 — Protocol-correct header dissemination and consensus

- [ ] Select and document the exact Narwhal/Bullshark protocol version or reference implementation.
- [ ] Specify batch availability certificates and their relationship to Worker ACK collection.
- [ ] Specify Primary header format, authentication, dependencies, and validation.
- [ ] Implement protocol-defined header dissemination and message handling.
- [ ] Implement protocol-defined quorum tracking.
- [ ] Implement DAG round advancement and trimming.
- [ ] Add protocol-focused tests, including Byzantine/failure cases that are in scope.

**Exit criteria:** Header and certificate handling follows the selected protocol rather than an approximate locally invented ACK scheme.

### Phase 9 — Bullshark ordering and execution handoff

- [ ] Implement the selected Bullshark leader and commit rules.
- [ ] Derive deterministic ordered batch sequences.
- [ ] Prevent duplicate ordering output.
- [ ] Add the Ordered Batch Output SPSC queue.
- [ ] Add the Execution Completion SPSC queue.
- [ ] Test deterministic ordering across validator instances using the same DAG input.

**Exit criteria:** The same valid DAG input produces the same ordered output, and Primary never executes transactions itself.

### Phase 10 — Execution and finalized state

- [ ] Implement transaction decoding and execution rules.
- [ ] Implement deterministic balance and nonce updates.
- [ ] Keep pending state separate from finalized state.
- [ ] Implement `StateStore` and the initial account cache.
- [ ] Implement atomic block/account/metadata commits using RocksDB `WriteBatch`.
- [ ] Update the cache only after successful commit.
- [ ] Add execution, atomicity, and failure-recovery tests.

**Exit criteria:** Consensus-ordered transactions execute deterministically and finalized state commits atomically.

### Phase 11 — Recovery, hardening, and performance evaluation

- [ ] Implement startup recovery and consistency checks.
- [ ] Test restart after batch persistence and finalized block commits.
- [ ] Test interrupted and failed operations.
- [ ] Benchmark each pipeline stage.
- [ ] Report p50/p95/p99 and throughput.
- [ ] Tune CPU affinity, queue capacities, buffer pools, polling, and persistence strategy based on measurements.
- [ ] Document limitations and remaining protocol/security work.

**Exit criteria:** Recovery is tested, performance is reproducible, and remaining limitations are documented.

---

## 11. Resolved Decisions and Explicit Limitations

The current implementation resolves the initial protocol-dependent items as follows. These decisions are normative for Catena v1 and are documented in detail in [`docs/consensus.md`](docs/consensus.md).

1. **Consensus profile:** Catena v1 implements a self-contained Narwhal/Bullshark-inspired profile with protocol version 1. Canonical header, vote, certificate, framing, DAG, quorum, leader-commit, and skip rules are specified in `docs/consensus.md`. It is not wire-compatible with external Narwhal/Bullshark implementations.
2. **Availability evidence:** Worker availability is a trusted internal dissemination-completion notification. The Worker ACK counter is not a cryptographic availability certificate.
3. **ACK threshold semantics:** `dissemination_ack_threshold` counts successful remote peer persistence ACKs only; local persistence is tracked separately. A threshold of zero completes dissemination immediately after local persistence. Configuration requires the threshold to be no greater than the configured peer count.
4. **ACK deduplication:** Propagate counts at most one successful persistence ACK per distinct remote peer per batch and emits at most one dissemination-completion event per batch. Duplicate ACKs are ignored.
5. **Persistence implementation:** Batch, certificate, and block/state writes use RocksDB `WriteOptions::sync = true` as the durability policy. Actual durability still depends on the filesystem, device, and OS cache-flush behavior.
6. **Thread ownership for storage:** Worker Main owns batch persistence coordination. Primary owns certificate persistence. Execution owns block/state persistence. Queue topology remains SPSC; storage is not moved to a separate thread in v1.
7. **Primary networking:** Primary runs on one dedicated thread with optional CPU affinity and non-blocking TCP sockets driven by a single `poll` loop. It does not use dedicated networking threads or `io_uring` in v1. Frames are length-prefixed and bounded.
8. **Execution thread layout:** Execution runs on one dedicated thread with optional CPU affinity. Primary hands off ordered batches through the `Ordered Batch Output` SPSC ring and receives completion through the `Execution Completion` SPSC ring.
9. **Certificate storage schema:** Certificates are stored in the `certificates` column family keyed by certificate hash, with value `encodeCertificate(certificate)` (version, encoded header, signer count, signer ids/signatures, certificate hash). The stored representation is sufficient for recovery validation.
10. **Block model:** Each Bullshark commit that yields at least one fresh batch produces one block height containing the commit's fresh ordered batch references. Empty commits produce no block. Block hash covers version, height, previous hash, timestamp, ordered batch references, and state root; state root covers accounts sorted by public key bytes.
11. **Missing dependencies and liveness:** Primary buffers validated headers and certificates whose parents are missing and does not implement a dependency-request protocol. Empty headers are allowed and are used to keep rounds advancing when certified batches are outstanding. The active own header is retransmitted every 50 ms while awaiting votes.
12. **DAG trimming:** Primary trims the DAG to `dag_retention_rounds` behind the minimum of the next decision round and the next own round.
13. **Recovery:** Primary recovery validates block continuity, validates all persisted certificates, rebuilds the DAG in `(round, author)` order, replays ordering, and verifies persisted blocks match reproduced ordered outputs. Execution recovery validates block hash/linkage and account state root against the latest block.

Remaining protocol and security limitations:

- No TEE attestation, validator admission, reattestation, or runtime malfunction detection is implemented yet.
- Availability evidence is not cryptographic and Primary does not independently verify Worker ACK counts.
- Leader rotation is deterministic round-robin `(round / 2) % committee_size`; no reputation or stake weighting is implemented.
- Multi-validator integration tests are not yet present; end-to-end tests and benchmarks use a single-validator loopback committee.
- Throughput measurements are single-validator, single-client bursts and are not multi-validator network throughput claims.
- Synchronous RocksDB writes dominate persistence tail latency; group commit and storage-thread offload are not implemented.
- Primary has no explicit missing-dependency fetch protocol and no persistent peer authentication beyond the hello validator-id handshake and signed consensus objects.
- The Accept Thread reserves up to 64 KiB of outbox capacity per client connection to keep in-flight send buffers stable, which bounds memory at roughly 64 MiB for the default 1024-connection limit.
- Sanitizer and multi-validator stress testing are not part of the default test baseline.

---

## 12. Definition of Done

A task is complete only when:

- The implementation matches the relevant architecture and does not violate its invariants.
- New public interfaces and important behavior have Doxygen-style comments.
- Unit tests cover the new component behavior.
- Integration tests cover affected component boundaries where appropriate.
- Linux build and relevant tests have been run in WSL.
- Failure paths and ownership/lifetime behavior have been considered.
- Configuration changes are documented and validated.
- The agent reports what changed, what was tested, and what remains unresolved.

**Do not optimize by weakening correctness, durability, boundedness, or protocol guarantees.**
