import react from '@vitejs/plugin-react';
import { loadEnv } from 'vite';
import { defineConfig } from 'vitest/config';

export default defineConfig(({ mode }) => {
  const env = loadEnv(mode, '.', '');
  // Live test network API (validator 0 on node 1, faucet enabled).
  // Override with VITE_DEV_API_PROXY for local or alternate deployments.
  const proxyTarget = env.VITE_DEV_API_PROXY || 'http://139.180.189.233:8080';
  const proxy = {
	'/v1': {
	  target: proxyTarget,
	  changeOrigin: true,
	},
  };
  return {
	plugins: [react()],
	server: {
	  port: 5173,
	  proxy,
	},
	preview: {
	  port: 4173,
	  proxy,
	},
	test: {
	  environment: 'node',
	  include: ['src/**/*.test.ts', 'src/**/*.test.tsx'],
	},
  };
});
