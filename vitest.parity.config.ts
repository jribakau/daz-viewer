// The parity dumps (test/parity): not part of `pnpm test`, they write files for the native port to
// be compared against.
import { defineConfig } from 'vitest/config'

export default defineConfig({
  test: { include: ['test/parity/**/*.parity.ts'], environment: 'node', testTimeout: 120_000 },
})
