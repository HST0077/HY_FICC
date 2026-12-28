import { defineConfig } from 'vite';

export default defineConfig({
  base: '/static/hedging/',
  esbuild: { jsx: 'automatic' },
  build: {
    outDir: '../ficc/web/static/hedging',
    emptyOutDir: true,
    chunkSizeWarningLimit: 2500,
  },
  server: {
    proxy: {
      '/api': { target: 'http://127.0.0.1:8765', ws: true },
      '/static': 'http://127.0.0.1:8765',
    },
  },
});
