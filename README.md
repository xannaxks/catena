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
- Node.js 22+ and npm (optional, for the browser wallet in `src/client/web`)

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

## Validator API and browser wallet

`catena-validator-api` runs a validator node and exposes the HTTP wallet/session API
implemented in `src/api`. The React/TypeScript wallet lives in `src/client/web`.

Run the API server (Linux/WSL; the validator uses io_uring):

```bash
./build/debug/src/api/catena-validator-api \
  --db ./data/validator0 \
  --port 8080 \
  --network testnet
```

The server commits a deterministic genesis allocation block (height 1) for a
development faucet account on first startup, then serves:

- `POST /v1/accounts` — register an account public key (idempotent)
- `POST /v1/auth/challenge`, `POST /v1/auth/verify` — Ed25519 challenge-response login
- `GET /v1/auth/session`, `POST /v1/auth/logout` — 24-hour HttpOnly session cookie
- `GET /v1/accounts/{publicKey}[/balance|/nonce]` — authoritative account state
- `POST /v1/transactions`, `GET /v1/transactions/{id}` — signed transaction submission and status
- `POST /v1/dev/faucet` — development faucet (disable with `--no-faucet`)
- `GET /v1/network/status` — public network/block status

Pass `--secure-cookies` when serving over HTTPS and restrict `--cors-origin` to the
deployed frontend origin. The development faucet is not a production feature.

For multi-validator deployments the executable accepts `--validator-id`,
`--committee-size`, `--max-faults`, `--peer id@host:worker_port:primary_port`,
`--committee-key id:hex`, `--validator-host`, `--genesis-file`, and `--no-api`.
All validators in a cluster must share the same network name, committee keys, and
genesis allocation file. See `deploy/README.md` for single-host and 4-validator
deployment instructions, systemd/Caddy examples, and Vercel hosting configuration.

Run the browser wallet:

```bash
cd src/client/web
npm install
npm run dev
```

Open `http://localhost:5173`. Vite proxies `/v1` to the live test network validator 0
API at `http://139.180.189.233:8080` by default (override with `VITE_DEV_API_PROXY`,
for example `http://127.0.0.1:8080` for a local validator). Run frontend tests and a
production build with `npm test` and `npm run build`. A `vercel.json` example with SPA
fallback and `/v1` proxy rewrites is included in `src/client/web/vercel.json`; see
`docs/manual/remote-deployment.md` for the live cluster and frontend setup details.

Wallet derivation uses BIP-39 (24 words) and SLIP-0010 Ed25519 with the documented
path `m/44'/501'/0'/0'`. Public keys and signatures are lowercase hex. The recovery
phrase and private key are generated and kept in browser memory only; the API only
receives public keys, signed challenges, and signed transactions.

## Signed transactions

A canonical signed transaction is 144 bytes:

```text
sender (32) || recipient (32) || amount (u64 BE) || nonce (u64 BE) || signature (64)
```

The Ed25519 signature covers the ASCII domain separator `catena.transaction.v1`
followed by the 80-byte unsigned body. The transaction identifier is the SHA-256
digest of the 144-byte signed transaction. Execution verifies the signature,
nonce, and balance deterministically before applying a transaction and persists
each transaction outcome with the block commit. The API layer verifies signatures
before submission, but validators verify them independently during execution.

## Build Options

| Option | Default | Description |
| ------ | ------- | ----------- |
| `CATENA_BUILD_TESTS` | `OFF` | Build unit and integration tests (`ON` in `debug` / `asan` presets) |
| `CATENA_BUILD_BENCHMARKS` | `OFF` | Build performance benchmarks (`ON` in `release` preset) |
| `CATENA_BUILD_API` | `ON` | Build the validator HTTP API library and `catena-validator-api` executable |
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
cmake/                 Shared CMake modules (warnings, sanitizers, LTO, dependencies)
deploy/                Deployment examples (Caddy, systemd, genesis, hosting guide)
include/validator/...  Validator public headers (core, networking, concurrency, memory, logging, utils)
include/api/...        Validator HTTP API public headers
src/validator/...      Validator implementation
src/api/...            Validator HTTP API, session auth, genesis helpers, and dev faucet executable
src/client/web/...     React/TypeScript browser wallet
src/verifier/...       Verifier placeholder
src/client/...         Native client placeholder
tests/                 Unit, integration, and API tests
benchmarks/            Networking, consensus, and end-to-end benchmarks
docs/                  Additional documentation
```

## Cryptography

| Algorithm / Standard | Purpose |
|---|---|
| OS CSPRNG | Generates cryptographically secure random entropy for keys, challenges, and session tokens. |
| BIP-39 | Converts browser entropy into a 24-word recovery phrase for wallet backup and recovery. |
| PBKDF2-HMAC-SHA512 | Derives the deterministic 512-bit BIP-39 seed from the recovery phrase (2048 iterations). |
| SLIP-0010 (Ed25519) | Derives the wallet Ed25519 seed at `m/44'/501'/0'/0'` using the documented standard path. |
| Ed25519 | Signs challenges and canonical transactions; validators verify signatures against the sender public key. |

## For agents

See `AGENTS.md` for coding standards, architecture boundaries, and performance
and concurrency guidelines.

## Validator architecture

<img src="docs/manual/architecture/catena_high_level_architecture.png" alt="Validator Architecture" width="600" />

For detailed architecture and design notes, see [`docs/manual/architecture`](docs/manual/architecture/validator.md).

## Frontend/client architecture

For detailed frontend architecture and design notes, see [`docs/manual/architecture/frontend.md`](docs/manual/architecture/frontend.md).