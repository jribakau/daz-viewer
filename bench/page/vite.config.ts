// The tree's own Vite config, served from the tree root with this page in it, on the port and
// with the dependency cache the runner chooses (so two trees can share node_modules).
import { mergeConfig } from 'vite'
import base from '../vite.config'

export default mergeConfig(base, {
  root: new URL('..', import.meta.url).pathname,
  cacheDir: new URL('./.vite', import.meta.url).pathname,
  server: { port: Number(process.env.BENCH_PORT), strictPort: true, hmr: false, watch: null },
  logLevel: 'warn',
})
