/// <reference types="vitest/config" />
import { defineConfig } from 'vite'
import { svelte } from '@sveltejs/vite-plugin-svelte'

const host = process.env.TAURI_DEV_HOST

export default defineConfig({
  plugins: [svelte()],
  base: './',
  clearScreen: false,
  envPrefix: ['VITE_', 'TAURI_ENV_*'],
  server: {
    port: 1420,
    strictPort: true,
    host: host || false,
    hmr: host ? { protocol: 'ws', host, port: 1421 } : undefined,
    // not the app's source: UnrealEngine (a reference checkout, ~224k files) made startup take half a minute
    watch: { ignored: ['**/src-tauri/**', '**/samples/**', '**/assets/**', '**/native/**', '**/UnrealEngine/**', '**/output/**'] },
  },
  // tests take Svelte's client runtime, the one the app runs: on the server one $effect does nothing
  resolve: process.env.VITEST ? { conditions: ['browser'] } : undefined,
  test: { include: ['test/**/*.test.ts'], environment: 'node', testTransformMode: { web: ['**/*'] } },
  build: {
    target: 'es2023',
    minify: !process.env.TAURI_ENV_DEBUG,
    sourcemap: !!process.env.TAURI_ENV_DEBUG,
  },
})
