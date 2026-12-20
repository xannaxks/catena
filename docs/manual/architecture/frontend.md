# Frontend Architecture

> **Scope:** Browser wallet for Catena — React/TypeScript application, wallet
> cryptography, API integration, state management, and deployment.  
> **Primary sources:** `frontend.md` and `src/client/web/`.

The frontend is a **non-custodial browser wallet**. Private keys and recovery
phrases are generated and used locally in the browser; the validator API only
receives public keys, signed challenges, and signed transactions.

## 1. Stack and design direction

- React 19 + TypeScript
- Vite 7 + Tailwind CSS 3
- `@scure/bip39` for BIP-39 mnemonic generation/validation and seed derivation
- `ed25519-hd-key` for SLIP-0010 Ed25519 derivation
- `tweetnacl` for Ed25519 public-key derivation and detached signatures
- Vitest for unit tests

Visual direction: minimal, calm, responsive UI with pastel surfaces, high-contrast
text, rounded cards/inputs, and restrained motion that respects
`prefers-reduced-motion`.

## 2. Security and protocol decisions

### 2.1 Keys and mnemonics stay in the browser

1. Generate entropy with browser CSPRNG (`crypto.getRandomValues` via audited
   libraries).
2. Convert to a 24-word BIP-39 English mnemonic.
3. Derive the BIP-39 seed with PBKDF2-HMAC-SHA512.
4. Derive the Ed25519 seed with SLIP-0010 at path `m/44'/501'/0'/0'`.
5. Derive the Ed25519 key pair locally.
6. Display the mnemonic once and require confirmation before account creation.
7. Send only the public key to the registration endpoint.

The mnemonic/private key is never sent to a backend and never logged.

### 2.2 Challenge-response authentication

- Login never transmits the mnemonic or private key.
- The browser requests a short-lived, single-use challenge for its public key.
- The browser signs the challenge bytes locally with Ed25519.
- The browser sends `{publicKey, challengeId, signature}` to `/v1/auth/verify`.
- The API verifies the signature and creates a 24-hour session cookie
  (`HttpOnly`, `SameSite=Strict`, optional `Secure`).

### 2.3 Wallet secrecy and persistence

- The unlocked wallet lives only in React memory; locking/logout zeroes the
  secret key buffer.
- Only non-secret session metadata (public key and expiry) may be stored in
  `localStorage`; it is never trusted as proof of authentication.
- Session validity is always checked with the backend on app startup.
- If the session is valid but the wallet is locked, the user must unlock with
  the recovery phrase before signing.

### 2.4 Browser/network safety

- `VITE_` environment variables are public and must never contain secrets.
- API responses are validated before use; large integers are decimal strings
  converted to `bigint`.
- State-changing API calls send `X-Catena-Request: 1`; the API enforces allowed
  CORS origins.
- Development uses a same-origin Vite proxy so cookies remain same-origin.
- Avoid `dangerouslySetInnerHTML`; minimize third-party scripts; production
  deployments should set strict CSP headers at the reverse proxy.

## 3. Application structure

Actual implementation lives in `src/client/web/src/`:

```text
src/
├── app/
│   ├── App.tsx                 Root providers + router
│   ├── router.tsx              Route table and guards
│   ├── providers.tsx           Toast → Wallet → Auth → Account providers
│   └── route-guards/
│       ├── ProtectedRoute.tsx
│       └── PublicOnlyRoute.tsx
├── pages/
│   ├── LandingPage.tsx
│   ├── SignupPage.tsx
│   ├── LoginPage.tsx
│   ├── CabinetPage.tsx
│   ├── SendTokensPage.tsx
│   ├── TransactionDetailsPage.tsx
│   └── NotFoundPage.tsx
├── components/
│   ├── layout/                 AppLayout, AuthLayout, Navbar
│   └── ui/                     Button, Input, Card, Modal, Toast, LoadingSpinner
├── features/
│   ├── wallet/                 mnemonic, key derivation, wallet service, unlock/display
│   ├── auth/                   auth service, MnemonicInput, WalletConfirmation
│   ├── account/                account service, balance/nonce/overview components
│   └── transactions/           codec, validation, service, history, SendForm, status
├── services/
│   ├── api/                    api-client, endpoints, backend-selector, types
│   └── storage/                session metadata, no secret persistence
├── store/                      auth.store, wallet.store, account.store
├── hooks/                      useAuth, useAccount, useWallet
├── lib/
│   ├── config.ts               protocol/network/decimals constants
│   ├── crypto/                 encoding, Ed25519 helpers
│   ├── format/                 exact token amount conversion
│   └── validation/             public-key validation
└── styles/index.css            Tailwind base/theme styles
```

## 4. Routing and guards

| Route | Access | Page |
|---|---|---|
| `/` | Public | Landing page with network status |
| `/signup` | Public-only | Create wallet |
| `/login` | Public-only | Import / login |
| `/app` | Protected | Account cabinet |
| `/app/send` | Protected | Send tokens |
| `/app/transactions/:id` | Protected | Transaction status |
| `*` | Public | Not found |

- `ProtectedRoute` waits for session initialization, then requires
  `status === "authenticated"`; otherwise redirects to `/login` with an expired
  reason when applicable.
- `PublicOnlyRoute` redirects authenticated users to `/app`.
- Authentication state is validated by `GET /v1/auth/session` on startup; local
  storage is not sufficient for access.

## 5. Wallet core

### 5.1 Mnemonic and derivation

- `features/wallet/mnemonic.ts`: generate 24-word mnemonic, normalize whitespace,
  validate word count/checksum locally, derive BIP-39 seed.
- `features/wallet/key-derivation.ts`: SLIP-0010 derivation at
  `m/44'/501'/0'/0'`; derive Ed25519 key pair with `tweetnacl`.
- `features/wallet/wallet.service.ts`: create/import wallets, clear secrets.

### 5.2 Transaction codec and signing

`features/transactions/transaction-codec.ts` implements the canonical validator
format:

```text
body      = sender[32] || recipient[32] || amount[u64 BE] || nonce[u64 BE]
signature = Ed25519.sign(ASCII("catena.transaction.v1") || body, secretKey)
signed    = body || signature          (144 bytes)
```

- Public keys and signatures are lowercase hex.
- Amounts and nonces are `bigint` internally and decimal strings on the wire.
- `transaction.service.ts` builds signed requests and submits them; transaction
  IDs are returned by the API (SHA-256 of the signed transaction).

### 5.3 Amounts

- All token arithmetic uses `bigint` base units, never floating point.
- The UI display convention is 8 decimal places (`VITE_TOKEN_DECIMALS`); the
  validator only sees integer base units.
- `parseTokenAmountToBaseUnits` validates exact decimal input and u64 bounds;
  `formatTokenDisplay` formats base units for display.

## 6. Authentication and wallet state

### 6.1 Providers

`app/providers.tsx` composes:

1. `ToastProvider` — transient UI notifications.
2. `WalletProvider` — in-memory unlocked wallet (`publicKey`, `secretKey`),
   lock/clear/sign operations; zeroes secrets on lock/logout/unmount.
3. `AuthProvider` — session status (`initializing`, `authenticated`,
   `unauthenticated`, `expired`), startup session restore, login/logout, expiry.
4. `AccountProvider` — authoritative account state (balance, nonce, network),
   refresh, loading/error state; reacts to auth changes.

### 6.2 Signup flow

1. Generate mnemonic + wallet locally.
2. Display 24 words with warning and copy option.
3. Confirm three random words.
4. Register public key via `POST /v1/accounts`.
5. Authenticate via challenge-response (`POST /v1/auth/challenge` → sign →
   `POST /v1/auth/verify`).
6. Store session metadata and keep wallet unlocked in memory.
7. Optionally call development faucet if enabled.
8. Navigate to `/app`.

**Ownership invariant:** when `SignupPage` hands the wallet to `WalletProvider`,
it clears its pending reference before unmount so page cleanup cannot zero the
active wallet's secret key.

### 6.3 Login / import flow

1. User enters 24 words; validation happens locally.
2. Derive wallet and public key locally.
3. Request challenge, sign locally, verify with API.
4. On `account_not_found`, offer local registration for that public key and
   retry login.
5. On success, keep wallet unlocked in memory, clear mnemonic input, navigate to
   `/app`.

### 6.4 Session restore, unlock, logout

- Startup calls `GET /v1/auth/session`; if valid, cabinet data loads while the
  wallet remains locked.
- `WalletUnlock` asks for the recovery phrase; it derives the wallet and verifies
  the public key matches the active session before storing it in memory.
- Logout calls `POST /v1/auth/logout`, clears session metadata, zeroes wallet
  secrets, and resets account state.

## 7. API client and integration

### 7.1 Services

- `services/api/api-client.ts` — fetch wrapper with timeout, `credentials:
  include`, `X-Catena-Request: 1` on POST, JSON validation, structured
  `ApiError` (`status`, `code`, `message`, optional `currentNonce`).
- `services/api/endpoints.ts` — typed endpoint functions and response validators:
  accounts, auth challenge/verify/session/logout, transactions, faucet, network
  status.
- `services/api/backend-selector.ts` — `VITE_API_BASE_URL` or
  `VITE_API_SERVERS` endpoint list, bounded network-error failover, remembers
  selected endpoint. Default is same-origin (`""`).
- `services/storage/session-storage.ts` — non-secret metadata only.
- `services/storage/wallet-storage.ts` — documents that secrets are never
  persisted.

### 7.2 Endpoints used

| Method | Path | Purpose |
|---|---|---|
| POST | `/v1/accounts` | Idempotent public-key registration |
| POST | `/v1/auth/challenge` | Request login challenge |
| POST | `/v1/auth/verify` | Verify signature and create session |
| GET | `/v1/auth/session` | Validate/restore session |
| POST | `/v1/auth/logout` | Revoke session |
| GET | `/v1/accounts/{publicKey}` | Account balance/nonce/network |
| POST | `/v1/transactions` | Submit signed transaction |
| GET | `/v1/transactions/{id}` | Poll `pending` / `confirmed` / `failed` |
| POST | `/v1/dev/faucet` | Development faucet (when enabled) |
| GET | `/v1/network/status` | Public network/validator/block status |

### 7.3 Same-origin proxy and CORS

Browsers cannot rely on cross-site `SameSite=Strict` cookies. The frontend
therefore calls `/v1/*` on its own origin:

- Vite dev/preview proxy forwards `/v1` to the configured validator API
  (`VITE_DEV_API_PROXY`).
- Production/Vercel uses a rewrite or reverse proxy from the frontend origin to
  the validator API.
- The API allows configured frontend origins via `--cors-origin`.

The current live configuration points the proxy/rewrite at validator 0 on node 1
(`http://139.180.189.233:8080`); `https://web-delta-ten-22.vercel.app` is an
allowed API origin. Production deployments should terminate HTTPS at the API
reverse proxy and keep CORS origins restricted.

### 7.4 Transaction submission behavior

- Before signing, the form fetches the authoritative account nonce from the API.
- A signed transaction is submitted with an idempotency key; retries reuse the
  same signed payload.
- `409 stale_nonce` / `invalid_nonce` refreshes account state and asks the user
  to review/retry without silently re-signing.
- `422 insufficient_funds` refreshes balance and reports the failure.
- `401` marks the session expired and redirects to login.
- Recent transactions are tracked in `sessionStorage` (non-secret metadata) and
  their status is polled.

## 8. Pages and components

- **Landing** (`/`): introduction, network status card from
  `/v1/network/status`, create/import actions.
- **Signup** (`/signup`): mnemonic display, confirmation, registration, login,
  optional faucet.
- **Login** (`/login`): mnemonic input with show/hide and local validation,
  challenge-response login, optional account registration.
- **Cabinet** (`/app`): balance card, public key/copy, account nonce/network,
  send/faucet/lock/logout actions, recent session transactions.
- **Send** (`/app/send`): recipient and amount validation, local signing,
  submission error handling, redirect to transaction details.
- **Transaction details** (`/app/transactions/:id`): status badge, block height,
  failure reason, polling until final.
- **Not found**: fallback page.

Reusable UI components: `Button`, `Input`, `Card`, `Modal`, `Toast`,
`LoadingSpinner`; layouts: `AppLayout`, `AuthLayout`, `Navbar`.

## 9. Visual design system

Palette (`tailwind.config.js`):

| Token | Value | Usage |
|---|---|---|
| `catena-bg` | `#f7f8fc` | Page background |
| `catena-surface` | `#ffffff` | Cards/forms |
| `catena-primary` | `#a9b8e8` | Primary actions |
| `catena-primary-strong` | `#8799d8` | Hover/focus |
| `catena-secondary` | `#b9dccf` | Success/supporting accents |
| `catena-accent` | `#e8c7d8` | Highlights |
| `catena-text` | `#273047` | Main text |
| `catena-muted` | `#5f6880` | Secondary text |
| `catena-border` | `#e6e9f1` | Borders |
| `catena-error` | `#b84f5c` | Errors |
| `catena-success` | `#3d7a62` | Success |
| `catena-warning` | `#8a6a2f` | Warnings |

Motion uses short CSS transitions and respects `prefers-reduced-motion`.

## 10. Error handling and loading states

Network-backed screens define loading, empty, success, validation-error,
network-error, and session-expired states. Errors displayed to users are
sanitized messages; stack traces and secrets are never shown. Form validation
runs locally before any API call where possible (mnemonic checksum, recipient
key format, amount bounds, zero/negative/excessive amounts).

## 11. Testing and deployment

### 11.1 Tests

Vitest tests cover:

- BIP-39 validation and deterministic SLIP-0010 derivation.
- Cross-implementation transaction signing vector shared with the C++ validator.
- Exact decimal-to-base-unit conversion and bounds.
- Transfer input validation.
- Challenge-response auth request contents and absence of mnemonic/private-key
  material in requests.
- API client error parsing, endpoint failover, malformed responses, 401 handling.
- Transaction submission headers, idempotency key, and stale-nonce errors.
- Session metadata storage round-trip and malformed-data handling.

### 11.2 Build and hosting

- `npm run dev` — Vite development server with `/v1` proxy.
- `npm run build` — `tsc --noEmit` + Vite production build in `dist/`.
- `npm run preview` — preview build with the same `/v1` proxy configuration.
- Vercel/Netlify/Cloudflare Pages can host `dist/` as a static SPA; configure SPA
  fallback and `/v1` rewrite/reverse proxy to the validator API.
- See `docs/manual/remote-deployment.md` and `deploy/README.md` for the live
  validator cluster and deployment details.

## 12. Known limitations

- Session and pending-transaction state are held in memory per API process;
  multi-instance API deployments need sticky sessions or shared storage.
- The API currently serves plain HTTP on the test network; production requires
  TLS termination and `--secure-cookies`.
- The development faucet is for testing only and must be disabled in production.
- Wallet recovery uses the 24-word mnemonic on reload; no encrypted keystore or
  hardware-wallet integration is implemented yet.
- CSP in `index.html` is relaxed for Vite development tooling; production should
  set strict CSP headers at the reverse proxy/CDN.
