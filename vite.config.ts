/// <reference types="vitest/config" />
import { defineConfig } from 'vite'
import { svelte } from '@sveltejs/vite-plugin-svelte'

const host = process.env.TAURI_DEV_HOST

export default defineConfig({
  plugins: [svelte()],
  base: './',
  clearScreen: false,
  envPrefix: ['VITE_', 'TAURI_ENV_*'],
  worker: { format: 'es' },
  server: {
    port: 1420,
    strictPort: true,
    host: host || false,
    hmr: host ? { protocol: 'ws', host, port: 1421 } : undefined,
    watch: { ignored: ['**/src-tauri/**', '**/samples/**', '**/assets/**', '**/native/**'] },
  },
  // three-gpu-pathtracer and three-mesh-bvh ship untranspiled ESM with WGSL template tags
  optimizeDeps: { exclude: ['three-gpu-pathtracer', 'oidn-web'] },
  test: { include: ['test/**/*.test.ts'], environment: 'node' },
  build: {
    target: 'es2023',
    minify: !process.env.TAURI_ENV_DEBUG,
    sourcemap: !!process.env.TAURI_ENV_DEBUG,
    chunkSizeWarningLimit: 4000,
  },
})
