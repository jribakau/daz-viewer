// The tree's own Vite config, served from the tree root with this page in it, on the port and
// with the dependency cache the runner chooses (so two trees can share node_modules).
// fileURLToPath, not URL.pathname: on Windows pathname is `/F:/...`, and Vite then joins that
// onto the drive and tries to create `F:\F:\...`.
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'
import { mergeConfig } from 'vite'
import base from '../vite.config.ts'

const here = dirname(fileURLToPath(import.meta.url))

export default mergeConfig(base, {
  root: dirname(here),
  cacheDir: join(here, '.vite'),
  // 127.0.0.1, not the default: on Windows Vite otherwise listens only on ::1, and the runner fetches IPv4.
  server: { host: '127.0.0.1', port: Number(process.env.BENCH_PORT), strictPort: true, hmr: false, watch: null },
  logLevel: 'warn',
})
