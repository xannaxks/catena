/// <reference types="vite/client" />

interface ImportMetaEnv {
  readonly VITE_CATENA_NETWORK?: string;
  readonly VITE_API_BASE_URL?: string;
  readonly VITE_API_SERVERS?: string;
  readonly VITE_DEV_API_PROXY?: string;
  readonly VITE_ENABLE_DEV_FAUCET?: string;
  readonly VITE_TOKEN_DECIMALS?: string;
}

interface ImportMeta {
  readonly env: ImportMetaEnv;
}
