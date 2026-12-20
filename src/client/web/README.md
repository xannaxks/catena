# Catena Web Wallet

Non-custodial browser wallet for Catena, built with React, TypeScript, Vite, and Tailwind CSS.

## Features

- Local BIP-39 (24-word) wallet generation and import.
- SLIP-0010 Ed25519 derivation at `m/44'/501'/0'/0'`.
- Local transaction signing; the recovery phrase and private key never leave browser memory.
- Challenge-response login with HttpOnly session cookies (24-hour maximum).
- Account cabinet with balance, nonce, public key, recent session transactions, and a development faucet.
- Token transfers with exact integer base-unit conversion and transaction status polling.

## Development

Start the validator API first (from the repository root, Linux/WSL):

```bash
./build/debug/src/api/catena-validator-api --db ./data/validator0 --port 8080
```

Then run the frontend:

```bash
cd src/client/web
npm install
npm run dev
```

Open `http://localhost:5173`. Vite proxies `/v1` to `http://127.0.0.1:8080` by default;
set `VITE_DEV_API_PROXY` to change the target.

## Scripts

- `npm run dev` - start the Vite development server.
- `npm test` - run Vitest unit tests.
- `npm run build` - type-check and produce a production build in `dist/`.
- `npm run preview` - serve the production build locally.

## Configuration

See `.env.example`. `VITE_` variables are public and must never contain secrets.

- `VITE_CATENA_NETWORK` - network name (default `testnet`).
- `VITE_API_BASE_URL` - optional same-origin API base URL (empty means same origin/proxy).
- `VITE_API_SERVERS` - optional comma-separated public API origins for bounded endpoint failover.
- `VITE_DEV_API_PROXY` - Vite dev proxy target for `/v1`.
- `VITE_ENABLE_DEV_FAUCET` - show the development faucet button (default `true`).
- `VITE_TOKEN_DECIMALS` - display precision for base units (default `8`).

## Security notes

- Wallet secrets live only in React memory and are zeroed on lock and logout.
- Only non-secret session metadata (public key and expiry) is stored in `localStorage`.
- The API only receives public keys, signed challenges, and signed transactions.
- Session cookies are `HttpOnly` and `SameSite=Strict`; state-changing requests send `X-Catena-Request: 1`.
- Production deployments should use HTTPS, set `--secure-cookies` on the API, restrict CORS origins, and disable the development faucet with `--no-faucet`.
- A strict Content-Security-Policy header should be configured at the production reverse proxy; the in-page policy is relaxed for Vite's development tooling.
