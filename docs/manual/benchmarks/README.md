# Benchmarks Manual

Catena benchmarks measure latency and throughput separately from correctness
tests. The authoritative build/run instructions and full baseline table are in
[`benchmarks/README.md`](../../../benchmarks/README.md).

## What Is Measured

| Suite | Focus |
|---|---|
| Consensus | Header/vote/certificate crypto, canonical codecs, DAG insert, Bullshark advance |
| Networking | Client admission, framing, SPSC handoff, batch formation, persistence, dissemination, peer ACK round trip |
| End-to-end | Execution commit/lookup/recovery, transaction confirmation latency, pipelined throughput |

## Reporting Rules

- Report latency distributions, not only averages: mean, p50, p95, p99, and
  max.
- Separate component timing from end-to-end transaction confirmation latency.
- Record build type, compiler, hardware, workload, and benchmark parameters.
- Use Release builds for performance claims; never use Debug or sanitizer
  builds as performance evidence.
- Repeat runs and compare against a reproducible baseline before claiming an
  improvement.

## Baseline Summary

The baseline in `benchmarks/README.md` was measured with GCC 15.2, CMake
Release, Google Benchmark 1.9.1 on a 12-thread AMD Ryzen 5 5600H WSL host with
RocksDB synchronous writes. Representative medians:

- Worker frame encode/decode: ~40 ns
- SPSC handoff: ~591 ns
- Client transaction admission: ~195 us
- Batch formation: ~6.9 us
- Execution block commit: ~15.9 us
- End-to-end transaction confirmation: ~11.3 ms
- Pipelined throughput (512 tx, single validator): ~12.5k tx/s

These numbers are a baseline for regression comparison, not a claim about
multi-validator production performance.