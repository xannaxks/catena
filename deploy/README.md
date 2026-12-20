# Deploying Catena

See [`docs/manual/remote-deployment.md`](../docs/manual/remote-deployment.md) for the
recorded live 4-validator deployment across two servers, including the kernel
io_uring buffer-ring fallback and consensus/quorum notes.

Catena has two deployable pieces:

- **Validators** — long-running Linux processes using `io_uring`, TCP peer networking, and RocksDB. Run them on VMs or bare metal, not on serverless/edge platforms.
- **Web wallet** — a static Vite build (`src/client/web/dist`) that can be hosted on Vercel, Netlify, Cloudflare Pages, or any static web server.

## Single-validator deployment

### 1. Validator host

Requirements:

- Linux kernel with `io_uring` support (Ubuntu 22.04/24.04 or newer).
- Persistent SSD volume for `--db`.
- Open outbound/inbound access for peer ports only between validators.
- A reverse proxy (Caddy/Nginx) terminating HTTPS in front of the API.

Build and install:

```bash
cmake -S . -B build/release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCATENA_BUILD_TESTS=OFF \
  -DCATENA_BUILD_BENCHMARKS=OFF \
  -DCATENA_ENABLE_LTO=ON
cmake --build build/release --target catena-validator-api --parallel "$(nproc)"
sudo install -D -m 0755 build/release/src/api/catena-validator-api /opt/catena/bin/catena-validator-api
```

Create the service user and directories:

```bash
sudo useradd --system --home /var/lib/catena --shell /usr/sbin/nologin catena
sudo install -d -o catena -g catena /var/lib/catena/validator0 /etc/catena
```

Start the API server:

```bash
/opt/catena/bin/catena-validator-api \
  --db /var/lib/catena/validator0 \
  --key-file /etc/catena/validator.key \
  --faucet-key-file /etc/catena/faucet.key \
  --host 127.0.0.1 \
  --port 8080 \
  --network mainnet \
  --secure-cookies \
  --cors-origin https://app.example.com \
  --no-faucet
```

For development/testing you can keep the faucet enabled and omit `--secure-cookies`/`--no-faucet`. Never expose the faucet on a public production network.

The process prints its `validator_public_key` on startup. Use that value in `--committee-key` for multi-validator clusters.

Install `deploy/catena-validator-api.service` as a systemd unit and `deploy/Caddyfile` as a starting point for TLS termination.

### 2. Frontend (Vercel-like hosting)

The repository includes `src/client/web/vercel.json` with:

- Vite build settings.
- `/v1/*` rewrite to `https://api.example.com/v1/*`.
- SPA fallback to `/index.html`.

Project settings:

| Setting | Value |
|---|---|
| Root directory | `src/client/web` |
| Framework preset | Vite |
| Install command | `npm ci` |
| Build command | `npm run build` |
| Output directory | `dist` |
| Node.js | 22 |

Replace `https://api.example.com` in `src/client/web/vercel.json` with your API domain. The browser then talks to the frontend origin and the platform proxies `/v1` to the API, so the HttpOnly `SameSite=Strict` session cookie works without cross-site issues. Add `--cors-origin https://app.example.com` on the API in case the proxy forwards the `Origin` header.

Alternative: use a separate API custom domain (for example `api.example.com` and `app.example.com` under the same parent domain), set `VITE_API_BASE_URL=https://api.example.com` at build time, and update the CSP `connect-src` in `src/client/web/index.html` to include that API origin.

## Multi-validator deployment

For a Byzantine fault-tolerant cluster use `3f + 1` validators. Example: 4 validators with `--committee-size 4 --max-faults 1`.

Every validator needs:

- The same `--network` name.
- A unique `--validator-id` in `0..committee_size-1`.
- Its own persistent database and signing key file.
- The same `--genesis-file` so every validator commits the identical height-1 genesis block.
- All committee public keys via `--committee-key <id>:<64-hex-public-key>`.
- Every other validator via `--peer <id>@<host>:<worker_port>:<primary_port>`.

Example genesis file (`deploy/genesis.example.json`):

```json
{
  "timestamp": 1,
  "allocations": [
	{
	  "publicKey": "1111111111111111111111111111111111111111111111111111111111111111",
	  "balance": "1000000000000"
	}
  ]
}
```

Replace the placeholder public key with a real account key. If you want the development faucet on one node, allocate its public key here and pass `--faucet-key-file` only to that node; disable the faucet on all other nodes with `--no-faucet`.

Example validator 0 (also runs the HTTP API):

```bash
catena-validator-api \
  --validator-id 0 \
  --committee-size 4 \
  --max-faults 1 \
  --network mainnet \
  --validator-host 0.0.0.0 \
  --client-port 7000 \
  --worker-port 7001 \
  --primary-port 7002 \
  --peer 1@10.0.0.11:7001:7002 \
  --peer 2@10.0.0.12:7001:7002 \
  --peer 3@10.0.0.13:7001:7002 \
  --committee-key 0:<pubkey0> \
  --committee-key 1:<pubkey1> \
  --committee-key 2:<pubkey2> \
  --committee-key 3:<pubkey3> \
  --db /var/lib/catena/validator0 \
  --key-file /etc/catena/validator0.key \
  --genesis-file /etc/catena/genesis.json \
  --host 127.0.0.1 \
  --port 8080 \
  --secure-cookies \
  --cors-origin https://app.example.com \
  --no-faucet
```

Validators 1–3 run the same command with their own `--validator-id`, `--peer` list, ports, database, and key file, plus `--no-api`:

```bash
catena-validator-api \
  --validator-id 1 \
  --committee-size 4 \
  --max-faults 1 \
  --network mainnet \
  --validator-host 0.0.0.0 \
  --client-port 7000 \
  --worker-port 7001 \
  --primary-port 7002 \
  --peer 0@10.0.0.10:7001:7002 \
  --peer 2@10.0.0.12:7001:7002 \
  --peer 3@10.0.0.13:7001:7002 \
  --committee-key 0:<pubkey0> \
  --committee-key 1:<pubkey1> \
  --committee-key 2:<pubkey2> \
  --committee-key 3:<pubkey3> \
  --db /var/lib/catena/validator1 \
  --key-file /etc/catena/validator1.key \
  --genesis-file /etc/catena/genesis.json \
  --no-api
```

Notes:

- `--validator-host 0.0.0.0` binds validator worker/primary listeners on all interfaces. Firewall rules should allow worker/primary ports only from the other validator hosts.
- Each validator's `--key-file` public key must match its `--committee-key` entry.
- The API is currently in-process with one validator and keeps sessions/challenges/pending transaction records in memory. Point the frontend at one API instance. For API high availability you would need sticky sessions or shared session storage.
- If using Docker, grant the container `io_uring` access with a suitable seccomp profile (`--security-opt seccomp=unconfined` for testing) and mount persistent volumes for `/var/lib/catena`.

## Verification

```bash
# C++ tests
ctest --test-dir build/debug --output-on-failure

# Frontend tests and build
cd src/client/web
npm test
npm run build
```
