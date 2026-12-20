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

The frontend is preconfigured to use the live 4-validator test network through
validator 0's API on node 1 (faucet enabled):

- Primary API (proxy target): `http://139.180.189.233:8080`
- Other validator APIs: `http://139.180.189.233:8081`,
  `http://45.77.47.101:8080`, `http://45.77.47.101:8081`

Run the frontend:

```bash
cd src/client/web
npm install
npm run dev
```

Open `http://localhost:5173`. Vite proxies `/v1` to `http://139.180.189.233:8080`
by default (same for `npm run preview`), so browser session cookies stay
same-origin. Override the target with `VITE_DEV_API_PROXY`, or point it at a local
validator (`http://127.0.0.1:8080`) for local development.

The live frontend origin `https://web-delta-ten-22.vercel.app` is allowed on all
four validator APIs (`--cors-origin`). For a Vercel deployment, `vercel.json`
currently rewrites `/v1/*` to validator 0 on `http://139.180.189.233:8080`.
Before production use, replace that target with an HTTPS reverse-proxy endpoint
for validator 0 and keep the Vercel origin in `--cors-origin`.

## Deployment

The production build is a static SPA in `dist/`. On Vercel/Netlify/Cloudflare Pages use:

- Root directory: `src/client/web`
- Install command: `npm ci`
- Build command: `npm run build`
- Output directory: `dist`
- Node.js 22

`vercel.json` includes a `/v1/*` rewrite to the live validator 0 API
(`http://139.180.189.233:8080/v1/*`) and an SPA fallback to `/index.html`. For a
production deployment, replace that target with an HTTPS reverse-proxy endpoint,
add the frontend origin with `--cors-origin` on the API, or remove the `/v1`
rewrite and set `VITE_API_BASE_URL` at build time. Prefer custom domains under
the same parent domain (for example `app.example.com` and `api.example.com`) so
`SameSite=Strict` session cookies work correctly. See `deploy/README.md` and
`docs/manual/remote-deployment.md` for full deployment instructions.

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
