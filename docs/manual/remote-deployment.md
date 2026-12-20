# Remote Validator Cluster Deployment Notes

This document records the changes and configuration used to build and run the
Catena validator network on the two provided Linux servers.

> **Secrets:** SSH credentials and validator private key material are not included
> in this document. Validator public keys and API endpoints are listed because they
> are public network metadata.

## 1. Live cluster topology

| Server | Validator ID | systemd service | Client / Worker / Primary ports | API endpoint | Faucet |
|---|---:|---|---|---|---|
| `139.180.189.233` (node 1) | 0 | `catena-validator0.service` | `7000 / 7001 / 7002` | `http://139.180.189.233:8080` | Enabled |
| `139.180.189.233` (node 1) | 1 | `catena-validator1.service` | `7010 / 7011 / 7012` | `http://139.180.189.233:8081` | Disabled |
| `45.77.47.101` (node 2) | 2 | `catena-validator2.service` | `7000 / 7001 / 7002` | `http://45.77.47.101:8080` | Disabled |
| `45.77.47.101` (node 2) | 3 | `catena-validator3.service` | `7010 / 7011 / 7012` | `http://45.77.47.101:8081` | Disabled |

Network parameters:

- Network name: `testnet`
- Committee size: `4`
- Byzantine fault tolerance: `max_faults = 1`
- Consensus quorum: `2 * max_faults + 1 = 3`
- Worker dissemination ACK threshold: `3` (all other validators)
- Genesis block timestamp: `1`
- Genesis allocation: faucet account funded with `1000000000000000` base units
- Validator/API listen host: `0.0.0.0` (firewall currently disabled; see security notes)

### Public keys

| Identity | Public key (hex) |
|---|---|
| Validator 0 | `65d2d39bfa8c2eae932d8ea8ff2adb5f95883e57fc4a45158fd302ffe31b95d9` |
| Validator 1 | `13961134e0cdcc652f0e174a623b3c1de2743e34dda3818c25baf6b5edc468b4` |
| Validator 2 | `439101f4681768019ddcfef57f054221d28c963c616001c9c1282bda70b08414` |
| Validator 3 | `07a1029f77a0c175474314946c34b569d5ba82e562ea5dddce2531a591dfb774` |
| Faucet | `a9672b294e3709238b2369fb2f3117679508b45f7899c9d5da8721507cf0645d` |

## 2. Server environment

Both hosts:

- Ubuntu 24.04.5 LTS (`x86_64`)
- Kernel `6.8.0-151-generic`
- GCC `13.3.0`
- CMake `3.28.3`
- Ninja installed
- Repository located at `/home/linuxuser/catena`

Missing build dependencies were installed with:

```bash
apt-get update
apt-get install -y --no-install-recommends \
  librocksdb-dev liburing-dev libssl-dev ninja-build pkg-config
```

Installed library versions:

- RocksDB `8.9.1`
- liburing `2.5`
- OpenSSL `3.0.13`

The Release binary was built and installed on both hosts:

```bash
cd /home/linuxuser/catena
cmake -S . -B build/release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCATENA_BUILD_TESTS=OFF \
  -DCATENA_BUILD_BENCHMARKS=OFF \
  -DCATENA_BUILD_API=ON \
  -DCATENA_ENABLE_LTO=ON
cmake --build build/release --target catena-validator-api --parallel "$(nproc)"
install -m 0755 build/release/src/api/catena-validator-api \
  /opt/catena/bin/catena-validator-api
```

## 3. Runtime files on each server

Common paths:

- Binary: `/opt/catena/bin/catena-validator-api`
- Shared genesis file: `/etc/catena/genesis.json`
- Databases: `/var/lib/catena/validator<id>`
- Validator keys: `/etc/catena/validator<id>.key` (mode `0600`)
- Faucet key: `/etc/catena/faucet.key` on node 1 only (mode `0600`)
- systemd units: `/etc/systemd/system/catena-validator<id>.service`

Node 1 stores validator 0 and 1 keys; node 2 stores validator 2 and 3 keys.
All four validators use the same `genesis.json` and the same four
`--committee-key` values.

### Genesis file

```json
{
  "timestamp": 1,
  "allocations": [
	{
	  "publicKey": "a9672b294e3709238b2369fb2f3117679508b45f7899c9d5da8721507cf0645d",
	  "balance": "1000000000000000"
	}
  ]
}
```

### Validator 0 command (node 1)

```bash
/opt/catena/bin/catena-validator-api \
  --validator-id 0 \
  --committee-size 4 \
  --max-faults 1 \
  --network testnet \
  --validator-host 0.0.0.0 \
  --client-port 7000 \
  --worker-port 7001 \
  --primary-port 7002 \
  --peer 1@139.180.189.233:7011:7012 \
  --peer 2@45.77.47.101:7001:7002 \
  --peer 3@45.77.47.101:7011:7012 \
  --committee-key 0:65d2d39bfa8c2eae932d8ea8ff2adb5f95883e57fc4a45158fd302ffe31b95d9 \
  --committee-key 1:13961134e0cdcc652f0e174a623b3c1de2743e34dda3818c25baf6b5edc468b4 \
  --committee-key 2:439101f4681768019ddcfef57f054221d28c963c616001c9c1282bda70b08414 \
  --committee-key 3:07a1029f77a0c175474314946c34b569d5ba82e562ea5dddce2531a591dfb774 \
  --db /var/lib/catena/validator0 \
  --key-file /etc/catena/validator0.key \
  --faucet-key-file /etc/catena/faucet.key \
  --genesis-file /etc/catena/genesis.json \
  --host 0.0.0.0 \
  --port 8080
```

Validators 1–3 use the same arguments with:

- Their own `--validator-id`, ports, `--db`, `--key-file`, and `--peer` list.
- `--no-faucet` (and no `--faucet-key-file`).
- Validator 1: `7010/7011/7012`, API `8081`.
- Validator 2: `7000/7001/7002`, API `8080`.
- Validator 3: `7010/7011/7012`, API `8081`.

The old single-validator `catena-validator.service` unit was stopped, disabled,
and removed on both hosts.

## 4. Code changes required to make the servers work

### 4.1 Multi-validator CLI and shared genesis

The validator executable was extended in `src/api/main.cpp` with:

- `--validator-id <id>`
- `--committee-size <n>`
- `--max-faults <f>`
- `--validator-host <addr>`
- repeatable `--peer <id>@<host>:<worker_port>:<primary_port>`
- repeatable `--committee-key <id>:<64-hex-public-key>`
- `--genesis-file <path>`
- `--no-api` (validator-only mode; API is currently enabled on all four nodes)

Startup validation enforces:

- `validator-id < committee-size`
- `committee-size >= 3 * max_faults + 1`
- all committee keys present and matching the local signing key
- exactly one peer entry for every other committee validator
- shared genesis required when `committee-size > 1`

Shared genesis parsing and deterministic height-1 block commit were added in:

- `include/api/deployment.hpp`
- `src/api/deployment.cpp`

Tests added:

- `tests/integration/api/deployment_test.cpp`
  - `Deployment.ParseGenesisSpec`
  - `Deployment.CommitGenesisBlockIsDeterministicAndIdempotent`
  - `Deployment.CommitDevFaucetGenesis`

### 4.2 io_uring provided-buffer-ring fallback

Both remote hosts returned `EINVAL` from `io_uring_setup_buf_ring` /
`IORING_REGISTER_PBUF_RING` even for direct syscalls and valid parameters,
although basic `io_uring_queue_init` and other `io_uring_register` operations
worked. This caused startup to fail with:

```text
failed to start validator: io_uring_setup_buf_ring failed: Invalid argument
```

The worker accept path was changed to detect this and fall back automatically:

- `include/validator/core/config.hpp`
  - Added `WorkerConfig::use_provided_buffer_ring{true}`.
- `include/validator/worker/accept_thread.hpp`
  - Added `use_buffer_ring_` state and a 512-byte fallback receive buffer.
- `src/validator/worker/accept_thread.cpp`
  - Attempts `setupBufferRing()` when `use_provided_buffer_ring` is true.
  - If registration fails, continues with `use_buffer_ring_ = false` instead of
	failing startup.
  - Keeps io_uring for accept and send operations.
  - Adds `pollFallbackConnections()` which performs non-blocking `recv()` on
	active client connections and feeds the existing frame decoder/ingress path.
  - `armRecv()` is a no-op in fallback mode.
- `tests/integration/validator/worker_node_test.cpp`
  - Added `WorkerNode.FallbackRecvPathIngestsTransactions`, which forces the
	fallback with `use_provided_buffer_ring = false` and verifies client
	ingestion, ACKs, and batch persistence.

### 4.3 Why four validators instead of two

An initial 2-validator configuration (`committee_size=2`, `max_faults=0`) gave
`quorum=1`. In that configuration, each validator can certify its own header
without the other validator and Bullshark can advance/skip rounds independently,
causing divergent blocks. A live test produced height 3 on both validators but
different block hashes.

Catena's deterministic ordering requires `3f+1` validators. The cluster was
therefore deployed as four validators with `f=1` and quorum 3, using two
validator processes per server. With this configuration all four validators
committed the same blocks.

## 5. Verification

### Service status

All four services are enabled and active:

- Node 1: `catena-validator0.service`, `catena-validator1.service`
- Node 2: `catena-validator2.service`, `catena-validator3.service`

Worker and primary peer connections are established on ports `7001/7002` and
`7011/7012` across the two hosts.

### Live transaction test

A live test against the remote network performed:

1. Account registration and challenge-response login.
2. Faucet funding on validator 0 (`10000000000` base units).
3. Signed transfer of `250000000` base units to a second account.
4. Polling transaction status until confirmed.

Result:

- All four validators reported the same latest block height and hash:
  - Height: `3`
  - Hash: `3129228862b2c209b39d2976784b8573e36aa0c0e7756b70bc596af7b3345164`
- Transfer transaction ID:
  `765882423ef736e7792d7d002ac7bacde9f0479fbdc1c2212db7353eb2cd6f58`
- Sender final state: balance `9750000000`, nonce `1`
- Recipient final state: balance `250000000`

The same account balances were read through node 2's API, confirming execution
state replication.

### Local tests

- Full Debug test suite: `115/115` passed.
- Fallback receive path also passed under ASan/UBSan and TSan.
- Cross-implementation transaction signing vector and API integration tests
  passed as part of the suite.

## 6. Operations

Useful commands on either server:

```bash
systemctl status catena-validator0.service
journalctl -u catena-validator0.service -f
systemctl restart catena-validator0.service
```

Check cluster status from any machine:

```bash
curl http://139.180.189.233:8080/v1/network/status
curl http://139.180.189.233:8081/v1/network/status
curl http://45.77.47.101:8080/v1/network/status
curl http://45.77.47.101:8081/v1/network/status
```

To rebuild after a code update:

```bash
cd /home/linuxuser/catena
cmake --build build/release --target catena-validator-api --parallel "$(nproc)"
install -m 0755 build/release/src/api/catena-validator-api \
  /opt/catena/bin/catena-validator-api
systemctl restart catena-validator0.service   # or the relevant service
```

To reset the chain, stop all validator services, remove
`/var/lib/catena/validator*`, and restart all services with the same genesis
file.

## 7. Frontend integration

The web wallet in `src/client/web` is configured to use the live cluster through
validator 0's API on node 1:

- Vite dev/preview proxy target: `http://139.180.189.233:8080` (faucet enabled)
- Network name baked into the frontend: `testnet`
- `src/client/web/vercel.json` rewrites `/v1/*` to
  `http://139.180.189.233:8080/v1/*` and serves the SPA fallback.

Run locally:

```bash
cd src/client/web
npm install
npm run dev
# open http://localhost:5173
```

The browser calls `/v1/*` on the frontend origin; Vite proxies to validator 0 so
the HttpOnly `SameSite=Strict` session cookie remains same-origin.

Other validator APIs available for direct checks:

- `http://139.180.189.233:8081` (validator 1)
- `http://45.77.47.101:8080` (validator 2)
- `http://45.77.47.101:8081` (validator 3)

The frontend deployment origin `https://web-delta-ten-22.vercel.app` is allowed
on all four validator APIs with `--cors-origin` (alongside the localhost dev
origins `http://localhost:5173`, `http://127.0.0.1:5173`, `http://localhost:4173`,
and `http://127.0.0.1:4173`). CORS preflight and credentialed responses were
verified for all four APIs.

For a production Vercel deployment, the API should be reachable over HTTPS
through a reverse proxy (Caddy/Nginx); until then the API is plain HTTP and the
Vercel rewrite target should be replaced with the HTTPS API domain.

## 8. Security and production notes

- The HTTP APIs currently listen on `0.0.0.0` over plain HTTP (ports `8080` and
  `8081`) because no domain/TLS certificate was configured yet.
- The development faucet is enabled on validator 0 (`139.180.189.233:8080`).
  Disable it with `--no-faucet` before production use.
- Before exposing the APIs publicly, put Caddy/Nginx with TLS in front, restrict
  `--cors-origin` to the frontend origin, and pass `--secure-cookies`.
- Validator private keys are in `/etc/catena/*.key` with mode `0600`; back them
  up securely.
- API sessions and pending transaction records are held in memory per API
  process; use one stable API endpoint (validator 0) for the frontend unless a
  shared session store or sticky routing is added.
