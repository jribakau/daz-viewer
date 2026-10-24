// `pnpm library:audit`: the library measurement, skipped by a plain `pnpm test`.
import { spawnSync } from 'node:child_process'

const result = spawnSync('pnpm', ['exec', 'vitest', 'run', 'test/libraryAudit.test.ts'], {
  stdio: 'inherit',
  env: { ...process.env, LIBRARY_AUDIT: '1' },
  shell: true,
})
process.exit(result.status ?? 1)
