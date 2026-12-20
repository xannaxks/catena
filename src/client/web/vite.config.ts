import react from '@vitejs/plugin-react';
import { loadEnv } from 'vite';
import { defineConfig } from 'vitest/config';

export default defineConfig(({ mode }) => {
  const env = loadEnv(mode, '.', '');
  const proxyTarget = env.VITE_DEV_API_PROXY || 'http://127.0.0.1:8080';
  return {
	plugins: [react()],
	server: {
	  port: 5173,
	  proxy: {
		'/v1': {
		  target: proxyTarget,
		  changeOrigin: true,
		},
	  },
	},
	test: {
	  environment: 'node',
	  include: ['src/**/*.test.ts', 'src/**/*.test.tsx'],
	},
  };
});
