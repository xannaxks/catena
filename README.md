# Catena

> [!WARNING]
> **Not production code.** Catena is an experimental research prototype under active
> development. It has not been audited, is not feature-complete, and must not be used
> with real assets, on mainnet, or in any security-critical deployment.

Catena is a low-latency-first, permissioned DAG-based blockchain with deterministic
consensus, backend with PoTEE, written in C++23.

The design separates transaction dissemination and availability from transaction
ordering and consensus, following the Narwhal / Tusk / Bullshark family of protocols:

- **Narwhal-style** mempool: high-throughput transaction dissemination and availability
  via a structured DAG.
- **Tusk / Bullshark-style** consensus: deterministic ordering of DAG certificates
  with predictable confirmation latency.

The validator set is permissioned. A node joins the trusted validator set through
a so-called "PoTEE" (proof of trusted execution environment) check: it must present
a valid TEE attestation proving integrity of the software, hardware, and platform (including secure boot)
inside a trusted execution environment before it is admitted as a permissioned/trusted validator.

Performance priorities, in order:

1. Low transaction confirmation latency.
2. Deterministic behavior and execution.
3. Predictable latency under concurrent workloads.
4. Efficient CPU and memory utilization.
5. Throughput and scalability.

## Requirements

- CMake 3.25+
- Ninja
- A C++23 compiler:
  - MSVC 19.36+ (Visual Studio 2022 17.6+), or
  - GCC 13+, or
  - Clang 17+
- Internet access on first configure (GoogleTest / Google Benchmark are fetched
  with `FetchContent`)

## Build

Configure and build with one of the presets in `CMakePresets.json`:

```powershell
# Debug build with tests
cmake --preset debug
cmake --build --preset debug

# Release build with benchmarks + LTO
cmake --preset release
cmake --build --preset release

# AddressSanitizer build with tests
cmake --preset asan
cmake --build --preset asan
```

Run tests (debug preset):

```powershell
ctest --preset debug
```

Binaries and `compile_commands.json` are placed under `build/<preset-name>/`.

## Build Options

| Option | Default | Description |
| ------ | ------- | ----------- |
| `CATENA_BUILD_TESTS` | `OFF` | Build unit and integration tests (`ON` in `debug` / `asan` presets) |
| `CATENA_BUILD_BENCHMARKS` | `OFF` | Build performance benchmarks (`ON` in `release` preset) |
| `CATENA_ENABLE_WARNINGS` | `ON` | Enable strict compiler warnings |
| `CATENA_WARNINGS_AS_ERRORS` | `OFF` | Treat warnings as errors |
| `CATENA_ENABLE_ASAN` | `OFF` | Enable AddressSanitizer |
| `CATENA_ENABLE_UBSAN` | `OFF` | Enable UndefinedBehaviorSanitizer (GCC/Clang only) |
| `CATENA_ENABLE_TSAN` | `OFF` | Enable ThreadSanitizer (GCC/Clang only) |
| `CATENA_ENABLE_LTO` | `OFF` | Enable link-time optimization (`ON` in `release` preset) |

ASan and TSan cannot be enabled together. UBSan and TSan are not supported
in the current MSVC configuration.

TSan test runs apply `cmake/tsan.supp` to suppress false-positive race reports
from the uninstrumented system RocksDB library. Catena code remains
instrumented and checked.

## Layout

```text
cmake/           Shared CMake modules (warnings, sanitizers, LTO, dependencies)
include/validator/...  Public headers (core, networking, concurrency, memory, logging, utils)
src/validator/...      Validator implementation
tests/             Unit, integration, and end-to-end tests
benchmarks/        Networking, consensus, and end-to-end benchmarks
docs/              Additional documentation
```

## Cryptography

| Algorithm / Standard | Purpose |
|---|---|
| OS CSPRNG | Generates cryptographically secure random entropy used to initialize wallet generation and private keys. |
| BIP-39 | Converts random entropy into a human-readable mnemonic phrase (12–24 words) for wallet backup and recovery. |
| PBKDF2-HMAC-SHA512 | Derives a deterministic 512-bit seed from the BIP-39 mnemonic and optional passphrase using 2048 iterations. |
| BIP-32 | Derives a hierarchical tree of private and public keys from a master seed, allowing multiple accounts and addresses to share one backup. |
| Ed25519 | Generates public keys from private keys and provides digital signature generation and verification for transaction authentication. |

## For agents

See `AGENTS.md` for coding standards, architecture boundaries, and performance
and concurrency guidelines.
