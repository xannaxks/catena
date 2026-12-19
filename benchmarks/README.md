# Catena Benchmarks

Catena uses Google Benchmark for targeted component and end-to-end latency
measurements. Benchmarks are built as separate executables and are disabled in
normal test builds.

## Build

Configure a Release build with benchmarks enabled and tests disabled:

```bash
cmake -S . -B build/linux-bench -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCATENA_BUILD_BENCHMARKS=ON \
  -DCATENA_BUILD_TESTS=OFF
cmake --build build/linux-bench
```

Targets:

- `catena_networking_benchmarks`
- `catena_consensus_benchmarks`
- `catena_end_to_end_benchmarks`

## Run

Run each executable directly. Console output includes Google Benchmark's
aggregate mean/median/standard deviation and the benchmark's custom percentile
counters (`p50`, `p95`, `p99`, and `max`) where latency samples are collected.

```bash
./build/linux-bench/benchmarks/networking/catena_networking_benchmarks \
  --benchmark_format=console --benchmark_repetitions=1 --benchmark_min_time=0.2s

./build/linux-bench/benchmarks/consensus/catena_consensus_benchmarks \
  --benchmark_format=console --benchmark_repetitions=1 --benchmark_min_time=0.2s

./build/linux-bench/benchmarks/end_to_end/catena_end_to_end_benchmarks \
  --benchmark_format=console --benchmark_repetitions=1 --benchmark_min_time=0.2s
```

For a reproducible comparison, keep the same build type, compiler flags,
CPU affinity, background load, and repetition count. Increase
`--benchmark_min_time` and `--benchmark_repetitions` for publication-quality
runs. Some end-to-end benchmarks use fixed iteration counts and manual timing
because they exercise real TCP sockets, RocksDB persistence, and background
validator threads.

## Workloads

### Consensus (`benchmarks/consensus/consensus_benchmarks.cpp`)

Measures Ed25519 signing/verification, header/vote/certificate validation,
canonical encoding/decoding, DAG insertion, and Bullshark ordering advance.
These use synthetic in-memory certificates with a single-validator committee.

### Networking (`benchmarks/networking/networking_benchmarks.cpp`)

Measures client transaction admission, Worker frame encode/decode, SPSC
handoff latency, batch formation, local batch persistence, dissemination
threshold completion, and peer batch persistence ACK round trip.

### End-to-end (`benchmarks/end_to_end/end_to_end_benchmarks.cpp`)

Measures execution block commit, account lookup, execution recovery,
end-to-end transaction confirmation (client send through ACK and block
execution), and pipelined end-to-end throughput (512 transactions).

`BM_EndToEndTransactionConfirmation` measures from the client's send of a single
transaction until the resulting block is executed. This includes Worker
ingress ACK, batch persistence, dissemination completion, Primary header/vote/
certificate formation, Bullshark ordering, and Execution commit. It is not a
measurement of network propagation alone.

`BM_EndToEndTransactionThroughput` measures a 512-transaction pipelined burst
from the first client send until all 512 transactions are accepted and applied
by execution. It reports elapsed time, transactions per second, and Google
Benchmark's items-per-second counter.

## Measured Baseline

Environment:

- OS: WSL Ubuntu (Linux on Windows), shared host
- CPU: AMD Ryzen 5 5600H, 6 physical cores / 12 logical CPUs, 3.29 GHz reported
- Memory: 7.4 GiB available to WSL
- Compiler: GCC 15.2.0 (CMake Release configuration)
- CMake: 4.2.3, Ninja generator
- Libraries: RocksDB 9.11.2, OpenSSL 3.5.5, liburing 2.14
- Build: `CMAKE_BUILD_TYPE=Release`, `CATENA_BUILD_BENCHMARKS=ON`,
  `CATENA_BUILD_TESTS=OFF`
- Run flags: `--benchmark_format=console --benchmark_repetitions=1
  --benchmark_min_time=0.2s`
- Host load average during run: approximately `0.42 / 0.82 / 0.69`

These are single-run baseline numbers on a shared, virtualized host. Treat
tail percentiles and storage-synchronous benchmarks as sensitive to host I/O
and scheduler noise; repeat runs before drawing conclusions.

### Consensus

| Benchmark | Mean | Notes |
|---|---:|---|
| `BM_HeaderSign` | 76.9 us | Ed25519 sign + digest |
| `BM_HeaderValidateAndVerify` | 107 us | Structural validation, digest, signature verify |
| `BM_VoteCreate` | 72.9 us | Vote digest + Ed25519 sign |
| `BM_CertificateValidate` | 416 us | Header verify + quorum signature verify + hash |
| `BM_HeaderEncodeDecode` | 0.868 us | Canonical encode/decode |
| `BM_CertificateEncodeDecode` | 0.363 us | Certificate encode/decode |
| `BM_DagInsert` | 0.649 us | Single certificate insert |
| `BM_BullsharkAdvance` | 5.37 us | Ordering advance |

### Networking

| Benchmark | Mean | p50 | p95 | p99 | Throughput |
|---|---:|---:|---:|---:|---:|
| `BM_ClientTransactionAdmission` | 197.99 us | 195.392 us | 221.701 us | 247.233 us | 28.7k/s |
| `BM_FrameEncodeAndDecode` | 44.54 ns | 40 ns | 50 ns | 51 ns | - |
| `BM_SpscHandoffLatency` | 538 ns | 591 ns | 721 ns | 772 ns | - |
| `BM_BatchFormation` | 7.149 us | 6.903 us | 6.963 us | 13.506 us | - |
| `BM_LocalBatchPersistence` | 494.28 us | 4.919 us | 22.422 us | 24.4299 ms | - |
| `BM_DisseminationThresholdCompletion` | 271.77 ns | 261 ns | 271 ns | 271 ns | - |
| `BM_PeerBatchPersistenceAckRoundTrip` | 3.400 ms | 1.607 ms | 2.906 ms | 50.515 ms | - |

The local persistence and peer ACK round-trip tail percentiles include
synchronous RocksDB writes and are heavily affected by host storage and
scheduling; the p99 outliers are not representative of steady-state latency.

### End-to-end

| Benchmark | Mean | p50 | p95 | p99 | Throughput |
|---|---:|---:|---:|---:|---:|
| `BM_ExecutionBlockCommit` | 19.93 us | 15.92 us | 24.697 us | 104.98 us | - |
| `BM_StateAccountLookup` | 1.014 us | 981 ns | 1.413 us | 1.653 us | - |
| `BM_ExecutionRecovery` | 7.886 us | 5.711 us | 15.058 us | 51.177 us | - |
| `BM_EndToEndTransactionConfirmation` | 12.8026 ms | 11.2562 ms | 11.5273 ms | 42.2128 ms | - |
| `BM_EndToEndTransactionThroughput` | - | - | - | - | 12.4751k tx/s (512 tx in 41.0418 ms) |

The end-to-end confirmation benchmark includes Worker batch persistence and
Primary certificate persistence with synchronous writes, plus single-validator
loopback round trips. The measured throughput is a single-validator,
single-client burst and is not a multi-validator network throughput claim.

## Interpreting Results

- Average latency alone hides tail behavior; use the reported p50/p95/p99 and
  max values together with the mean.
- End-to-end confirmation latency and component latency are separate metrics.
  Do not compare a component measurement directly with transaction
  confirmation latency.
- Release builds are required for meaningful measurements. Debug builds and
  sanitizer builds are for correctness testing only.
- The benchmark uses a single-validator committee for end-to-end tests, so it
  does not exercise multi-validator network propagation or Byzantine behavior.
- Performance improvements must be validated against a reproducible baseline
  and should record compiler configuration, hardware, workload, and benchmark
  parameters.