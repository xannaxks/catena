# AGENTS.md — Development Instructions

## 1. Project Overview

Catena is a low-latency, permissioned DAG-based blockchain featuring deterministic consensus and TEE-backed validator admission and integrity verification.

The architecture is inspired by Narwhal and Bullshark, separating transaction dissemination and availability from transaction ordering and consensus.

### Primary Objectives
- Minimize end-to-end transaction confirmation latency.
- Maintain deterministic transaction ordering and execution.
- Minimize synchronization overhead and unnecessary data movement.
- Ensure predictable performance under concurrent workloads.
- Maintain fault tolerance and correctness in a permissioned validator network.

### Performance Priorities

Prioritize the following, in order:

1. Low transaction confirmation latency.
2. Deterministic behavior and execution.
3. Predictable latency under concurrent workloads.
4. Efficient CPU and memory utilization.
5. Throughput and scalability.

High bandwidth and maximum throughput are not primary objectives. Do not sacrifice latency predictability or architectural simplicity solely to increase peak throughput.

---

## 2. Coding Standards

### Language and Modern C++
- Use C++23.
- Prefer RAII, value semantics, and explicit ownership.
- Prefer compile-time guarantees and static polymorphism where appropriate.
- Use `std::span` and `std::string_view` for non-owning access to contiguous data and strings.
- Use `constexpr` and `consteval` where they provide meaningful benefits.
- Avoid unnecessary abstractions, virtual dispatch, and runtime polymorphism in performance-critical paths.
- Avoid undefined behavior, data races, and implementation-dependent assumptions.

### Memory Management
- Avoid unnecessary dynamic memory allocations, particularly on latency-sensitive paths.
- Prefer preallocation, bounded buffers, and object reuse when appropriate.
- Avoid repeated copying of large transaction payloads.
- Consider move semantics and ownership transfer to minimize data movement.
- Make memory ownership and lifetime explicit.
- Avoid premature adoption of custom allocators or memory pools without profiling evidence.

### Error Handling

Use `std::expected` for recoverable operational errors, particularly:
- Network packet parsing.
- Transaction validation.
- Consensus message validation.
- Serialization and deserialization.
- Cache misses and lookup failures.
- Other operations where failure is an expected part of normal execution.

Use exceptions for exceptional failures, such as:
- Unrecoverable initialization failures.
- Invalid startup configuration.
- Unexpected resource exhaustion.
- Invariant violations that cannot safely be recovered from.

Avoid exception-based control flow in latency-sensitive execution paths.

---

## 3. Architecture and Modularity

### Separation of Concerns
- Keep networking, transaction processing, consensus, execution, persistence, and attestation verification logically separated.
- Networking components must not depend on application-specific blockchain logic.
- Consensus components must not directly depend on transport implementation details.
- Keep reusable infrastructure components independent of Catena-specific functionality.
- Prefer explicit interfaces and dependency injection over hidden global dependencies.
- Avoid circular dependencies between modules.

### Architectural Boundaries

Maintain clear separation between:

- Networking and message transport.
- Transaction ingestion and validation.
- Transaction dissemination and availability.
- DAG construction and certificate handling.
- Bullshark consensus and ordering.
- Block construction and finalization.
- Deterministic transaction execution.
- Persistent storage and recovery.
- Validator admission and TEE attestation verification.

Do not merge logically independent stages merely to reduce the number of classes or files.

### Reusable Components

Place generic, reusable infrastructure in `include/common/` and its corresponding implementation directory where appropriate.

Examples:
- Lock-free and concurrent data structures.
- Serialization utilities.
- Memory management primitives.
- Logging infrastructure.
- Timing and benchmarking utilities.
- Common networking primitives.

Avoid placing blockchain-specific functionality in generic utility modules.

---

## 4. Performance Engineering

Performance is a primary architectural constraint, not an afterthought.

### Latency-Sensitive Paths

Treat the following as latency-critical unless explicitly documented otherwise:

- Transaction ingestion.
- Packet parsing and validation.
- Transaction dissemination.
- DAG message processing.
- Certificate processing.
- Consensus message handling.
- Transaction ordering.
- Block finalization.

Avoid introducing unnecessary work into these paths.

### General Rules
- Minimize allocations, copies, context switches, and synchronization.
- Avoid unnecessary system calls.
- Prefer batching only when its latency trade-off is justified.
- Avoid unbounded queues and uncontrolled memory growth.
- Prefer bounded queues with explicit overflow policies.
- Avoid synchronous operations that unnecessarily serialize independent work.
- Do not introduce additional network round trips without a clear architectural justification.
- Consider cache locality and memory layout when designing frequently accessed data structures.
- Avoid expensive operations such as cryptographic verification, serialization, and hashing being repeated unnecessarily.

### Optimization Discipline
- Do not assume that an implementation is faster because it is lock-free, asynchronous, zero-copy, or SIMD-based.
- Benchmark performance-sensitive changes against the existing implementation.
- Optimize based on measured bottlenecks rather than assumptions.
- Prefer simple implementations when their measured performance is sufficient.
- Do not introduce complexity without a measurable or clearly justified benefit.

### Latency Measurement

Distinguish between:
- Average latency.
- Median latency (p50).
- Tail latency (p95, p99, p99.9).
- Maximum observed latency.
- Transaction throughput.

Measure end-to-end transaction confirmation latency separately from individual component execution times.

Do not confuse message propagation, certificate formation, consensus ordering, block finalization, and transaction confirmation.

---

## 5. Concurrency and Synchronization

### Threading
- Clearly document thread ownership and synchronization requirements.
- Prefer explicit ownership of mutable state.
- Avoid shared mutable state when ownership separation is practical.
- Prefer message passing and single-writer designs where appropriate.
- Avoid unnecessary mutex contention.
- Avoid blocking operations on latency-critical threads.
- Keep thread responsibilities well-defined.

### Lock-Free Programming
- Prefer lock-free data structures only when they provide a measurable advantage.
- Ensure correct memory ordering and synchronization semantics.
- Avoid unnecessary atomic operations and excessive cache-line contention.
- Consider false sharing when designing frequently updated shared structures.
- Document the memory reclamation strategy for lock-free structures.
- Never weaken memory ordering without understanding the correctness implications.

### Queues and Communication
- Prefer bounded queues for latency-sensitive communication.
- Consider SPSC queues when there is exactly one producer and one consumer.
- Use MPSC or MPMC structures only when the actual ownership model requires them.
- Define explicit behavior for queue saturation, backpressure, and message dropping.
- Avoid silently losing consensus-critical messages.

---

## 6. Networking

- Keep transport-layer concerns separate from application protocols.
- Minimize unnecessary serialization and deserialization.
- Validate incoming messages before passing them to higher-level components.
- Avoid redundant packet copying.
- Consider asynchronous I/O where it improves the measured performance of the networking pipeline.
- Keep network operations non-blocking on latency-critical threads.
- Handle connection failures, timeouts, malformed messages, and partial reads correctly.
- Never assume that messages arrive in order or that network delivery is reliable.
- Avoid introducing unnecessary networking intermediaries or additional hops.

Network optimizations must preserve protocol correctness and fault tolerance.

---

## 7. Consensus and Determinism

- Preserve deterministic transaction ordering and execution.
- Never rely on unspecified iteration order, thread scheduling, or wall-clock timing for consensus decisions.
- Use explicit rules for handling duplicate messages and transactions.
- Validate certificates, quorum requirements, and DAG dependencies according to the protocol.
- Preserve the distinction between transaction dissemination, availability, ordering, and execution.
- Never treat transaction receipt as transaction confirmation.
- Ensure that concurrent message processing cannot produce inconsistent consensus state.
- Handle Byzantine or malformed messages without compromising safety.
- Do not modify quorum rules, commit conditions, or protocol invariants without explicit authorization.

Correctness and consensus safety always take priority over latency optimizations.

---

## 8. Security and Attestation

- Treat all network input as untrusted.
- Validate message structure, sizes, and cryptographic proofs.
- Never bypass signature verification or certificate validation for performance reasons.
- Keep TEE attestation verification separate from normal transaction processing.
- Do not assume that a previously attested validator remains trustworthy indefinitely.
- Preserve the distinction between validator admission, periodic reattestation, and runtime malfunction detection.
- Ensure that security-sensitive state transitions are explicit and auditable.
- Never introduce hardcoded cryptographic secrets or private keys.
- Avoid custom cryptographic implementations when established libraries are available.

Security checks must not be removed or weakened to improve benchmark results.

---

## 9. Build, Testing, and Benchmarking

### Build System
- Use CMake.
- Follow the existing CMake project structure and conventions.
- Keep compiler flags and build configuration consistent across targets.
- Avoid unnecessary build dependencies.

### Testing
- Use CTest for test execution.
- All new functionality must include appropriate tests.
- Test error conditions and boundary cases, not only successful execution.
- Test concurrent components under contention.
- Test malformed and duplicated network messages.
- Test consensus behavior under message delays, reordering, and validator failures.
- Preserve existing tests when modifying implementation details.

### Benchmarking
- Benchmark performance-sensitive components independently and end-to-end.
- Measure latency distributions, not just averages.
- Include warm-up periods and repeated measurements.
- Avoid misleading results caused by debug builds or inconsistent benchmark environments.
- Compare changes against a reproducible baseline.
- Record compiler configuration, hardware, workload, and benchmark parameters.

Never claim a performance improvement without supporting measurements.

---

## 10. Logging and Observability

- Avoid synchronous logging on latency-critical threads.
- Prefer asynchronous logging with explicitly configured queue behavior.
- Avoid expensive string formatting and unnecessary allocations in hot paths.
- Ensure that logging cannot indefinitely block transaction processing.
- Preserve important security and consensus diagnostics.
- Use structured logging where appropriate.
- Separate operational metrics from detailed diagnostic logging.

Benchmark both with and without diagnostic logging when evaluating logging overhead.

---

## 11. Dependencies and Third-Party Libraries

- Do not introduce external dependencies without justification.
- Prefer established, maintained libraries over custom implementations for complex functionality.
- Evaluate dependencies for performance, security, portability, and maintenance.
- Avoid pulling large dependencies for functionality that can be implemented simply and safely.
- Do not replace existing dependencies without understanding their architectural role.

---

## 12. Development Workflow and Agent Restrictions

Before implementing changes:

1. Inspect the existing repository structure.
2. Read relevant documentation and existing implementations.
3. Understand the affected module's responsibilities and dependencies.
4. Identify performance and correctness implications.
5. Follow established project conventions.

When implementing changes:

- Keep modifications focused and minimal.
- Avoid unrelated refactoring.
- Do not duplicate existing functionality.
- Do not silently change public interfaces.
- Do not introduce new architectural patterns without justification.
- Preserve existing architectural decisions unless explicitly instructed otherwise.

Before completing a task:

1. Build the affected targets.
2. Run relevant tests.
3. Check for regressions.
4. Run benchmarks when performance-sensitive code has changed.
5. Document important design decisions and trade-offs.

### Explicit Restrictions

Never:

- Sacrifice consensus safety for performance.
- Introduce nondeterministic behavior into consensus-critical code.
- Add blocking operations to latency-critical execution paths without justification.
- Introduce unbounded queues into performance-sensitive pipelines.
- Perform speculative optimizations without profiling evidence.
- Remove validation, synchronization, or error handling merely to improve benchmarks.
- Modify protocol semantics or public interfaces without explicit authorization.

When requirements are ambiguous, inspect the existing implementation and ask for clarification rather than inventing architectural decisions.