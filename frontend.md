# Catena Frontend Architecture

> **Status:** Proposed frontend architecture\
> **Stack:** React, TypeScript, Vite, Tailwind CSS\
> **Design direction:** Minimal, calm interface; pastel palette;
> restrained motion\
> **Scope:** Public landing page, wallet creation, wallet login, account
> cabinet, and token transfers.

This document describes the proposed frontend structure and user flows.
Items marked **\[CORRECTION\]** change an unsafe or technically
incomplete part of the original proposal. Items marked
**\[SUGGESTION\]** are optional improvements.

------------------------------------------------------------------------

## 1. Important security and protocol decisions

### 1.1 Generate wallet secrets in the browser --- not on a backend

**\[CORRECTION --- critical\]** Do not ask a backend server to generate
a user's private key or mnemonic and return it to the browser.

If the backend generates the mnemonic/private key, the backend has had
access to the wallet's secret and can potentially control the account. A
wallet should be non-custodial: the private key must be generated and
retained on the user's device.

Recommended creation flow:

1.  The browser obtains cryptographically secure random entropy using
    `crypto.getRandomValues()`.
2.  A well-reviewed BIP-39 implementation converts the entropy into a
    24-word mnemonic.
3.  The wallet derives its key material using the selected derivation
    standard.
4.  The Ed25519 key pair is derived according to the project's
    documented derivation scheme.
5.  The frontend displays the 24 words once and asks the user to confirm
    selected words.
6.  The frontend sends only the public key (and any required public
    account metadata) to a backend registration endpoint.

Use established, audited libraries. Do not implement BIP-39, PBKDF2,
BIP-32, or Ed25519 primitives from scratch.

**Important derivation compatibility note:** BIP-32 was originally
designed around secp256k1 and does not, by itself, define the usual
Ed25519 derivation path. If Catena uses Ed25519, choose and document one
compatible standard and use the same implementation on every client. For
example, use SLIP-0010 Ed25519 derivation with a documented path, if
that is the intended design. Do not assume a generic BIP-32 library
produces compatible Ed25519 keys.

### 1.2 Never send the mnemonic to a backend for login

**\[CORRECTION --- critical\]** A login request containing all 24
mnemonic words gives the backend the material needed to reconstruct the
private key. Do not transmit the mnemonic, private key, seed, or an
unencrypted keystore to any backend.

Use challenge-response authentication instead:

1.  The user enters their 24-word mnemonic locally.
2.  The frontend derives the private/public key pair locally.
3.  The frontend requests a fresh, short-lived login challenge from a
    backend.
4.  The backend returns a random challenge and an expiry.
5.  The frontend signs the challenge with Ed25519.
6.  The frontend sends the public key, challenge identifier, and
    signature.
7.  The backend verifies the signature and returns a session credential
    plus account metadata.

The server proves that the client controls the private key without
receiving the private key or mnemonic. Challenges must be unpredictable,
single-use, short-lived, and bound to the intended account and network.

### 1.3 A public key and account nonce are not enough to sign transactions

**\[CORRECTION --- critical\]** Storing only the public key and account
nonce cannot support transaction signing. Ed25519 signing requires the
private key.

Choose one of these approaches:

-   **Recommended for a browser wallet:** Keep the private key in memory
    while the wallet is unlocked. On reload, ask the user to enter the
    mnemonic again.
-   **Convenience option:** Store an encrypted wallet keystore in
    IndexedDB. Derive an encryption key from a user-selected password
    using a suitable password-based KDF, and decrypt only when the
    wallet is unlocked. Never store the password or plaintext private
    key.
-   **Avoid:** Persisting a plaintext private key or mnemonic in
    `localStorage`, `sessionStorage`, or IndexedDB.

A browser wallet is exposed to malicious JavaScript running in the page.
Use a strict Content Security Policy, avoid unsafe HTML injection,
minimize third-party scripts, and protect dependencies and
build/deployment pipelines.

### 1.4 Session persistence and the one-day expiry

The desired behavior is that the user remains logged in across page
reloads while the session is valid, with a maximum lifetime of one day.

**\[CORRECTION\]** Do not treat the presence of a public key and nonce
in `localStorage` as proof of authentication. Both are public or
non-secret metadata and can be modified by the user.

Recommended session design:

-   The backend issues a session token after successful
    challenge-response login.
-   Prefer a `Secure`, `HttpOnly`, `SameSite` cookie if the frontend and
    API deployment allow it. JavaScript cannot read an HttpOnly cookie.
-   Set the session's maximum lifetime to 24 hours on the server.
-   The frontend may keep non-secret account metadata (public key,
    network, displayed account nonce, and UI preferences) in local
    storage.
-   On app startup, call a session-validation endpoint. If the session
    is valid, restore the cabinet; otherwise clear session metadata and
    show the login page.
-   On logout, call the backend logout/revocation endpoint and clear
    local wallet state and cached account data.
-   Never extend the session indefinitely just because the user reloads
    the page. If sliding expiration is desired, define it explicitly on
    the backend.

If cookie-based sessions are not feasible, use a short-lived access
token held in memory and a carefully designed refresh mechanism. Avoid
long-lived bearer tokens in local storage because any successful XSS can
read them.

### 1.5 Random backend selection

**\[CORRECTION / SUGGESTION\]** Randomly selecting a backend URL is
routing, not authentication or security.

For a small permissioned network, the frontend can select an API
endpoint from a build-time list, but:

-   All listed API servers must implement the same API and access the
    same authoritative/replicated account state.
-   A request may fail because a selected server is down; implement
    timeout, health checks, and bounded retry with another server.
-   Do not retry non-idempotent operations blindly. Use request
    IDs/idempotency keys for registration and transaction submission.
-   Validate server responses and ensure every endpoint uses HTTPS in
    production.
-   Do not put private keys, mnemonic words, or other secrets in `.env`.
-   Vite variables prefixed with `VITE_` are exposed to browser code.
    Treat them as public configuration, not secrets.

**\[SUGGESTION\]** Prefer a stable API base URL behind a reverse
proxy/load balancer for production. Keep direct multi-node selection as
a development or test-network option. If clients must choose validators
directly, publish a signed network configuration or use a trusted
bootstrap endpoint so the endpoint list cannot be silently replaced.

------------------------------------------------------------------------

## 2. High-level application structure

``` text
React Application
│
├── Public Routes
│   ├── Landing Page (/)
│   ├── Create Wallet (/signup)
│   └── Import / Login (/login)
│
└── Protected Routes
    ├── Account Cabinet (/app)
    │   ├── Balance
    │   ├── Public Key / Receive
    │   ├── Account Information
    │   └── Send Tokens
    │
    └── Transaction Details (/app/transactions/:id)
        └── Optional future page
```

The frontend should be split into clear layers:

1.  **Pages:** Route-level screens.
2.  **Components:** Reusable UI elements.
3.  **Features:** Wallet, authentication, account, and transfer
    workflows.
4.  **Services/API client:** HTTP communication, endpoint selection,
    retries, and response validation.
5.  **Wallet core:** Mnemonic handling, key derivation, signing, and
    transaction serialization.
6.  **State:** Authentication state, unlocked wallet state, account
    data, and UI state.

Keep cryptographic operations out of React components. Components should
call well-defined wallet services and display their results.

------------------------------------------------------------------------

## 3. Suggested project structure

``` text
catena-frontend/
├── public/
│   ├── favicon.svg
│   └── assets/
│
├── src/
│   ├── app/
│   │   ├── App.tsx
│   │   ├── router.tsx
│   │   ├── providers.tsx
│   │   └── route-guards/
│   │       ├── ProtectedRoute.tsx
│   │       └── PublicOnlyRoute.tsx
│   │
│   ├── pages/
│   │   ├── LandingPage.tsx
│   │   ├── SignupPage.tsx
│   │   ├── LoginPage.tsx
│   │   ├── CabinetPage.tsx
│   │   ├── SendTokensPage.tsx
│   │   └── NotFoundPage.tsx
│   │
│   ├── features/
│   │   ├── auth/
│   │   │   ├── components/
│   │   │   │   ├── MnemonicInput.tsx
│   │   │   │   └── WalletConfirmation.tsx
│   │   │   ├── auth.service.ts
│   │   │   └── auth.types.ts
│   │   │
│   │   ├── wallet/
│   │   │   ├── components/
│   │   │   │   ├── MnemonicDisplay.tsx
│   │   │   │   ├── PublicKeyCard.tsx
│   │   │   │   └── WalletUnlock.tsx
│   │   │   ├── wallet.service.ts
│   │   │   ├── key-derivation.ts
│   │   │   ├── mnemonic.ts
│   │   │   └── wallet.types.ts
│   │   │
│   │   ├── account/
│   │   │   ├── components/
│   │   │   │   ├── BalanceCard.tsx
│   │   │   │   ├── AccountNonce.tsx
│   │   │   │   └── AccountOverview.tsx
│   │   │   └── account.service.ts
│   │   │
│   │   └── transactions/
│   │       ├── components/
│   │       │   ├── SendForm.tsx
│   │       │   └── TransactionStatus.tsx
│   │       ├── transaction.service.ts
│   │       ├── transaction.types.ts
│   │       └── transaction-validation.ts
│   │
│   ├── components/
│   │   ├── layout/
│   │   │   ├── AppLayout.tsx
│   │   │   ├── AuthLayout.tsx
│   │   │   └── Navbar.tsx
│   │   └── ui/
│   │       ├── Button.tsx
│   │       ├── Input.tsx
│   │       ├── Card.tsx
│   │       ├── Modal.tsx
│   │       ├── Toast.tsx
│   │       └── LoadingSpinner.tsx
│   │
│   ├── services/
│   │   ├── api/
│   │   │   ├── api-client.ts
│   │   │   ├── endpoints.ts
│   │   │   ├── backend-selector.ts
│   │   │   └── api.types.ts
│   │   └── storage/
│   │       ├── session-storage.ts
│   │       └── wallet-storage.ts
│   │
│   ├── store/
│   │   ├── auth.store.ts
│   │   ├── wallet.store.ts
│   │   └── account.store.ts
│   │
│   ├── hooks/
│   │   ├── useAuth.ts
│   │   ├── useAccount.ts
│   │   └── useWallet.ts
│   │
│   ├── lib/
│   │   ├── crypto/
│   │   │   ├── ed25519.ts
│   │   │   └── encoding.ts
│   │   ├── format/
│   │   │   └── amount.ts
│   │   └── validation/
│   │       └── public-key.ts
│   │
│   ├── styles/
│   │   └── index.css
│   │
│   ├── main.tsx
│   └── vite-env.d.ts
│
├── .env.example
├── index.html
├── package.json
├── tsconfig.json
├── vite.config.ts
└── README.md
```

**\[SUGGESTION\]** Use TypeScript rather than plain JavaScript. Wallet
and transaction code benefits substantially from explicit types,
especially for byte arrays, public keys, nonces, amounts, and API
responses.

------------------------------------------------------------------------

## 4. Pages and user flows

### 4.1 Landing page --- `/`

Purpose: introduce Catena and provide clear navigation.

Suggested content:

-   Catena logo and short description.
-   Brief explanation of the network and wallet.
-   `Create wallet` button.
-   `Import / Login` button.
-   Optional network status indicator.
-   Minimal footer with documentation and project links.

The landing page must not require authentication.

### 4.2 Create wallet --- `/signup`

No email, username, or password is required for basic wallet creation.

**Recommended flow:**

1.  User opens `/signup`.
2.  Frontend generates a 24-word mnemonic locally using secure browser
    randomness.
3.  Frontend derives the wallet's key pair locally.
4.  Frontend displays the mnemonic with a clear warning: anyone who
    obtains these words can control the wallet.
5.  User confirms the mnemonic by selecting or entering requested words.
6.  Frontend sends the public key to the registration endpoint.
7.  Backend registers the account if it does not already exist.
8.  Frontend keeps the private key in memory while the wallet is
    unlocked.
9.  User is directed to the cabinet.

Do not log mnemonic words or key material to the console, analytics,
error reporting, or crash reports. Do not include them in URLs or
browser history.

**Registration failure:** If the backend is unavailable, retain the
newly generated wallet only in the current in-memory flow until the user
can safely back it up. Do not silently discard the only copy of the
mnemonic. Explain that the account may not yet be registered.

### 4.3 Login / import --- `/login`

The login page accepts exactly 24 mnemonic words.

**Recommended flow:**

1.  User enters the 24 words.
2.  Frontend normalizes whitespace and validates the BIP-39 word
    list/checksum locally.
3.  Frontend derives the key pair locally using the project's fixed
    derivation scheme.
4.  Frontend requests a challenge for the derived public key.
5.  Frontend signs the challenge locally with Ed25519.
6.  Frontend submits the public key, challenge ID, and signature.
7.  Backend verifies the signature and issues a session.
8.  Frontend fetches account data, including the current account nonce
    and balance.
9.  Frontend initializes authenticated state and redirects to `/app`.

The mnemonic must never be included in the HTTP request.

**UX details:**

-   Use 24 separate word inputs or a single accessible multiline input.
-   Support paste of all 24 words.
-   Display validation errors without echoing the full mnemonic in error
    messages.
-   Include a show/hide control, but default to obscuring the words
    where practical.
-   Clear the mnemonic input after successful import.
-   Never persist the mnemonic in local storage.

### 4.4 Account cabinet --- `/app`

The cabinet is protected by the authentication guard.

Suggested layout:

-   Account balance card.
-   Public key card with a copy button.
-   `Receive` action (can open the public-key card or a QR code).
-   `Send tokens` action.
-   Account nonce and network indicator, optionally in a details
    section.
-   Recent transactions list (if the backend exposes transaction
    history).
-   Logout action.

The public key is safe to display and share. It is the address other
users use to send tokens to the account.

**Balance and nonce:** Fetch them from the backend. Do not assume the
value saved in browser storage is current or authoritative. Refresh
after a transaction and when the user returns to the cabinet.

### 4.5 Send tokens --- `/app/send`

Form fields:

-   Recipient public key.
-   Amount.
-   Optional memo, only if Catena's transaction protocol supports it.

The frontend should:

1.  Validate the recipient key's encoding and length.
2.  Validate the amount against the protocol's rules.
3.  Fetch or use a sufficiently fresh account nonce.
4.  Construct the canonical transaction payload.
5.  Obtain a timestamp if the protocol requires one.
6.  Sign the exact canonical bytes with Ed25519.
7.  Submit the signed transaction.
8.  Display the transaction ID/hash and its status.
9.  Refresh account data when the backend reports the appropriate state.

**\[CORRECTION --- important\] Floating-point amounts should not be used
for token arithmetic.**

JavaScript `number` is IEEE-754 floating point and can introduce
rounding errors. Use integer base units (`bigint`) or a decimal-string
representation. For example, if the token has 8 decimal places, convert
`1.25` tokens into `125000000` base units. The number of decimal places
must be defined by the Catena protocol.

The UI may let the user type a decimal amount, but parse and validate it
into an integer base-unit amount before transaction construction. Never
sign a floating-point value.

**Timestamp note:** Use Unix time in the unit specified by the protocol
(seconds or milliseconds). The transaction format must define this
unambiguously. A client timestamp is not trustworthy for
security-sensitive ordering; validators should validate acceptable time
bounds or use consensus ordering as the authoritative order.

**Nonce note:** The account nonce is a protocol-level sequence number,
not a login token. The backend should provide the current account nonce.
The frontend should not invent or increment the authoritative nonce
without a clear protocol rule. Handle concurrent sends and stale-nonce
rejections explicitly.

------------------------------------------------------------------------

## 5. Routing and authentication state

Suggested routes:

  Route                     Access            Purpose
  ------------------------- ----------------- --------------------------
  `/`                       Public            Landing page
  `/signup`                 Public            Create a wallet
  `/login`                  Public            Import / unlock a wallet
  `/app`                    Protected         Account cabinet
  `/app/send`               Protected         Send tokens
  `/app/transactions/:id`   Protected         Transaction details
  `*`                       Public fallback   Not found

`ProtectedRoute` should not merely check whether a public key exists in
local storage.

On application startup:

1.  Load non-secret session metadata.
2.  Ask the backend to validate the session.
3.  If valid, fetch the current account data.
4.  Restore the cabinet.
5.  If invalid or expired, clear stale session metadata and redirect to
    `/login`.
6.  If the session is valid but the wallet is locked, request the
    mnemonic or unlock password before allowing a transaction to be
    signed.

Keep the wallet's unlocked private-key material in memory only for the
duration of the unlocked session. Clear it on logout, lock, and relevant
session-expiry events.

------------------------------------------------------------------------

## 6. Backend configuration and API design

### 6.1 Environment configuration

Example `.env.example`:

``` dotenv
# Public configuration bundled into the frontend.
# VITE_ variables are visible to every browser user.

VITE_CATENA_NETWORK=testnet

# Preferred production setup: one stable API origin behind a load balancer.
VITE_API_BASE_URL=https://api.example.com

# Optional development/test setup for client-side endpoint selection.
# These are public API origins, not secrets.
VITE_API_SERVERS=http://127.0.0.1:8080,http://127.0.0.1:8081,http://127.0.0.1:8082
```

Do not put private keys, mnemonic phrases, database credentials, signing
secrets, or server-side API secrets in a Vite environment variable.

Example endpoint selection policy:

-   If `VITE_API_BASE_URL` is configured, use it.
-   Otherwise parse `VITE_API_SERVERS` and select an endpoint.
-   On network failure, try another endpoint only within a bounded retry
    policy.
-   Keep the selected healthy endpoint for the current operation/session
    to avoid unnecessary endpoint switching.
-   Never treat a randomly selected server as trusted merely because it
    appears in the environment list.

### 6.2 Implemented validator integration

The validator and API layer implement the wallet protocol used by the
browser application:

-   The validator Worker client interface is a framed TCP listener on
    `NetworkConfig.client_port`. Each request is a 4-byte big-endian
    length followed by a canonical **144-byte signed transaction**:
    `sender[32] || recipient[32] || amount[u64 BE] || nonce[u64 BE] ||
    signature[64]`. The framed ingestion ACK remains an ingestion
    response, not proof of consensus ordering or execution.
-   The Ed25519 signature covers the ASCII domain separator
    `catena.transaction.v1` followed by the 80-byte unsigned body.
    Execution verifies the signature, nonce, and balance deterministically
    for every validator before applying a transaction. Transaction IDs are
    the SHA-256 digest of the signed transaction bytes, and execution
    outcomes are persisted with the block commit.
-   `src/api` implements the HTTP API contract below against a running
    `ValidatorNode`: idempotent public-key registration, Ed25519
    challenge-response login, 24-hour HttpOnly session cookies, account
    balance/nonce queries, signed transaction submission and status, and a
    development-only faucet. The browser never receives or sends mnemonic
    or private-key material through the API.
-   Browsers use the same-origin `/v1` proxy in development (Vite proxies
    to `catena-validator-api`) and a same-origin reverse proxy in
    production. CORS origins are restricted and state-changing requests
    require the `X-Catena-Request: 1` header.
-   Transaction status is distinct from ingestion: `pending` until
    execution commits the transaction, then `confirmed` with a block
    height, or `failed` with a reason.

### 6.3 Suggested API contract

The exact paths and response shapes must be agreed with the backend
team. A possible contract is:

  ------------------------------------------------------------------------------------
  Method                  Endpoint                             Purpose
  ----------------------- ------------------------------------ -----------------------
  `POST`                  `/v1/accounts`                       Register an account
                                                               using a public key

  `POST`                  `/v1/auth/challenge`                 Request a login
                                                               challenge for a public
                                                               key

  `POST`                  `/v1/auth/verify`                    Verify challenge
                                                               signature and create
                                                               session

  `GET`                   `/v1/auth/session`                   Validate current
                                                               session

  `POST`                  `/v1/auth/logout`                    Revoke current session

  `GET`                   `/v1/accounts/{publicKey}`           Fetch account details

  `GET`                   `/v1/accounts/{publicKey}/balance`   Fetch current balance

  `GET`                   `/v1/accounts/{publicKey}/nonce`     Fetch current account
                                                               nonce

  `POST`                  `/v1/transactions`                   Submit a signed
                                                               transaction

  `GET`                   `/v1/transactions/{transactionId}`   Fetch transaction
                                                               status
  ------------------------------------------------------------------------------------

Possible challenge response:

``` json
{
  "challengeId": "opaque-single-use-id",
  "challenge": "server-generated-random-bytes-encoded-as-hex",
  "expiresAt": 1797700000
}
```

Possible challenge verification request:

``` json
{
  "publicKey": "hex-or-base64-public-key",
  "challengeId": "opaque-single-use-id",
  "signature": "hex-or-base64-ed25519-signature"
}
```

Possible account response:

``` json
{
  "publicKey": "hex-or-base64-public-key",
  "balance": "1250000000",
  "nonce": "42",
  "network": "testnet"
}
```

Represent large integer values as decimal strings in JSON. JavaScript
`number` cannot exactly represent every 64-bit integer.

Possible signed transaction structure:

``` json
{
  "version": 1,
  "network": "testnet",
  "sender": "sender-public-key",
  "recipient": "recipient-public-key",
  "amount": "125000000",
  "nonce": "43",
  "timestamp": 1797699000,
  "signature": "ed25519-signature"
}
```

The signature must be computed over a deterministic, canonical byte
representation of all required transaction fields, excluding the
signature field itself. Do not sign an arbitrary JSON string unless the
protocol defines canonical JSON serialization. Prefer a versioned binary
encoding or a rigorously specified canonical encoding shared by all
implementations.

The backend and validators must independently verify:

-   Signature validity.
-   Sender public key and account existence.
-   Nonce correctness.
-   Sufficient balance.
-   Amount bounds and integer encoding.
-   Network and transaction version.
-   Timestamp constraints, if applicable.
-   Duplicate transaction/replay protection.

------------------------------------------------------------------------

## 7. State management

**\[SUGGESTION\]** Use a small state-management solution (for example
Zustand) or React Context for authentication and wallet state. Avoid
putting secret key material into a persistent global store.

Suggested state categories:

### Authentication state

``` ts
type AuthStatus =
  | "initializing"
  | "authenticated"
  | "unauthenticated"
  | "expired";

interface AuthState {
  status: AuthStatus;
  publicKey: string | null;
  sessionExpiresAt: number | null;
}
```

### Wallet state

``` ts
interface WalletState {
  isUnlocked: boolean;
  // Private key material must remain in memory and must not be persisted.
}
```

### Account state

``` ts
interface AccountState {
  balanceBaseUnits: string | null;
  nonce: string | null;
  network: string;
  lastUpdatedAt: number | null;
}
```

Persist only non-secret metadata. Treat all client-side state as
untrusted and refresh authoritative account data from the backend.

------------------------------------------------------------------------

## 8. Visual design system

### 8.1 Design direction

-   Minimalistic, calm, and modern.
-   Pastel surfaces with high-contrast readable text.
-   Plenty of whitespace.
-   Rounded cards and inputs, but avoid excessive pill-shaped elements.
-   Subtle borders and soft shadows.
-   Smooth transitions; no distracting motion.
-   Responsive layout for desktop and mobile.

### 8.2 Suggested palette

  Token        Example     Usage
  ------------ ----------- ----------------------------------
  Background   `#F7F8FC`   Main page background
  Surface      `#FFFFFF`   Cards and forms
  Primary      `#A9B8E8`   Main buttons and selected states
  Secondary    `#B9DCCF`   Positive/supporting accents
  Accent       `#E8C7D8`   Small highlights
  Text         `#273047`   Main text
  Muted text   `#778096`   Secondary text
  Border       `#E6E9F1`   Dividers and input borders
  Error        `#C96D78`   Validation and failure states

Check contrast ratios rather than assuming pastel colors are accessible.
Use darker text on pale surfaces.

### 8.3 Motion

Use CSS transitions or a small animation library such as Motion for
React.

Recommended:

-   Short fade/slide when changing pages.
-   Gentle hover and pressed states on buttons.
-   Smooth modal and toast transitions.
-   Loading indicators for network requests.
-   Respect `prefers-reduced-motion`.

Avoid animating large areas, delaying form submission with animation, or
making essential information move.

------------------------------------------------------------------------

## 9. Error handling and loading states

Every network-backed screen should define:

-   Initial loading state.
-   Empty state.
-   Success state.
-   Validation error state.
-   Network/server error state.
-   Session-expired state.

Examples:

-   Backend unavailable: show a retry action and a clear message.
-   Invalid mnemonic: show a local validation error; do not call the
    API.
-   Invalid signature: show a generic authentication failure.
-   Insufficient funds: show the backend's protocol error in
    user-friendly language.
-   Stale nonce: refresh the account nonce and ask the user to
    review/retry the transaction.
-   Duplicate submission: use the same idempotency/request ID rather
    than creating a second transfer.

Do not expose stack traces, internal server errors, private data, or
cryptographic secrets in UI error messages.

------------------------------------------------------------------------

## 10. Security checklist

### Wallet and cryptography

-   [ ] Generate entropy with `crypto.getRandomValues()`.
-   [ ] Use audited libraries for mnemonic generation and Ed25519.
-   [ ] Document the exact mnemonic-to-key derivation scheme and path.
-   [ ] Never send mnemonic, seed, or private key to a backend.
-   [ ] Never log secrets or include them in analytics.
-   [ ] Clear secret input fields after use.
-   [ ] Keep private keys in memory while unlocked, or use an encrypted
    keystore.
-   [ ] Sign canonical transaction bytes, not an ambiguous
    serialization.

### Authentication and sessions

-   [ ] Use challenge-response login.
-   [ ] Challenges are random, single-use, short-lived, and
    account-bound.
-   [ ] Enforce the 24-hour maximum session lifetime server-side.
-   [ ] Prefer Secure, HttpOnly, SameSite cookies where practical.
-   [ ] Validate the session with the backend on app startup.
-   [ ] Revoke the session on logout.
-   [ ] Do not trust local storage as proof of login.

### Browser and network

-   [ ] Use HTTPS in production.
-   [ ] Configure a strict Content Security Policy.
-   [ ] Avoid unsafe HTML injection (`dangerouslySetInnerHTML`).
-   [ ] Minimize third-party scripts and dependencies.
-   [ ] Configure CORS narrowly on the backend.
-   [ ] Protect cookie-authenticated state-changing requests against
    CSRF.
-   [ ] Apply rate limits to registration and authentication endpoints.
-   [ ] Validate all API responses and user inputs.
-   [ ] Never place secrets in `VITE_` environment variables.

### Transactions

-   [ ] Use integer base units, not floating-point token values.
-   [ ] Define timestamp units and validation rules.
-   [ ] Fetch authoritative account nonce from the backend.
-   [ ] Handle stale nonce and concurrent sends.
-   [ ] Use idempotency keys for transaction submission.
-   [ ] Show pending/confirmed/failed states distinctly.
-   [ ] Do not report a transfer as confirmed merely because the API
    accepted it.

------------------------------------------------------------------------

## 11. Suggested implementation order

1.  **Project foundation:** Vite, React, TypeScript, Tailwind, routing,
    layouts, and shared UI components.
2.  **API layer:** typed API client, environment configuration, endpoint
    selection, timeouts, and error handling.
3.  **Wallet core:** mnemonic generation/import, fixed Ed25519
    derivation scheme, public-key encoding, and local signing.
4.  **Registration:** public-key registration endpoint and confirmation
    UX.
5.  **Authentication:** challenge-response login, server session,
    startup validation, and logout.
6.  **Cabinet:** balance, public key, copy action, account nonce, and
    loading/error states.
7.  **Transfers:** amount parsing, recipient validation, canonical
    transaction encoding, signing, submission, and status display.
8.  **Polish:** responsive design, animations, accessibility, and
    empty/error states.
9.  **Testing and review:** wallet derivation test vectors, signature
    test vectors, API integration tests, session expiry tests, and
    security review.

------------------------------------------------------------------------

## 12. Testing requirements

At minimum, add tests for:

-   The same mnemonic and derivation path always produce the same public
    key.
-   Different valid mnemonics produce different keys.
-   Invalid mnemonic checksum is rejected locally.
-   Ed25519 signatures verify against the corresponding public key.
-   The frontend never sends mnemonic or private-key material in API
    requests.
-   Session restoration succeeds only when the backend validates the
    session.
-   Expired sessions redirect to login.
-   Logout clears wallet secrets from memory and local state.
-   Decimal token input converts exactly to base units.
-   Invalid, negative, zero (if disallowed), and excessive amounts are
    rejected.
-   Stale nonces are handled without silently submitting a different
    transaction.
-   A failed endpoint can be retried safely without duplicate
    registration or transfer.
-   Transaction signatures are identical across implementations for the
    same canonical payload and key.

Use published test vectors for cryptographic primitives and cross-check
transaction serialization against the backend implementation.

------------------------------------------------------------------------

## 13. Resolved protocol decisions

These decisions are implemented by the validator, API service, and
browser wallet:

1.  **Mnemonic derivation:** BIP-39 English 24 words; SLIP-0010 Ed25519
    derivation at `m/44'/501'/0'/0'`.
2.  **Public-key encoding:** lowercase 32-byte hex (64 characters).
    Signatures are lowercase 64-byte hex (128 characters).
3.  **Transaction serialization:** canonical 144-byte signed transaction;
    signature covers `catena.transaction.v1` || 80-byte unsigned body.
4.  **Token precision:** amounts are unsigned 64-bit integer base units.
    The UI uses an 8-decimal display convention; the validator only sees
    base units.
5.  **Nonce semantics:** strict sequential per-account nonce starting at
    zero; execution rejects any nonce mismatch. The frontend fetches the
    authoritative nonce before each signing attempt and handles stale
    nonces explicitly.
6.  **Timestamp:** not part of the current validator transaction format.
7.  **Registration:** `POST /v1/accounts` is idempotent and stores only a
    non-secret registration marker; existing public keys return the
    current account state.
8.  **Session mechanism:** HttpOnly `SameSite=Strict` session cookie with
    a 24-hour maximum lifetime; `Authorization: Bearer` is also accepted
    for non-browser clients. State-changing requests require
    `X-Catena-Request: 1` and allowed CORS origins.
9.  **Account data source:** the API attached to a validator reads that
    node's authoritative database; production deployments should expose
    one stable same-origin API gateway/reverse proxy.
10. **Transaction lifecycle:** `pending` after validated ingestion,
    `confirmed` after execution commits the transaction in a block, or
    `failed` with a reason when execution rejects it. Ingestion ACKs are
    never reported as confirmation.

**Final recommendation:** Build the UI around a non-custodial browser
wallet. Generate and derive keys locally, authenticate with a signed
challenge, persist only safe session/account metadata, and let the
backend/validators remain authoritative for account state and
transaction validity. This preserves the simple user experience while
avoiding the most serious security flaw in the original flow: sending
the 24-word recovery phrase to a backend.
