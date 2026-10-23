// Runs every parity case (test/parity/cases) through the native port's fv_parity.exe, writing
// test/parity/out/cpp. Cases on the real library need DAZ_LIBRARY. Usage: node scripts/parity/run-native.mjs [case ...]

import { execFileSync } from 'node:child_process'
import { readdirSync } from 'node:fs'
import { join, resolve } from 'node:path'

const repo = resolve(import.meta.dirname, '../..')
const exe = join(repo, 'native/vk_gltf_renderer/_bin/Release/fv_parity.exe')
const casesDir = join(repo, 'test/parity/cases')
const wanted = process.argv.slice(2)
let failed = 0
for (const file of readdirSync(casesDir).filter((f) => f.endsWith('.json'))) {
  const name = file.replace(/.json$/, '')
  if (wanted.length && !wanted.includes(name)) continue
  const t = performance.now()
  try {
    execFileSync(exe, [join(casesDir, file), join(repo, 'test/parity/out/cpp', `${name}.json`), '--root', repo], { stdio: ['ignore', 'inherit', 'inherit'] })
    console.log(`${name}: ${((performance.now() - t) / 1000).toFixed(2)} s`)
  } catch {
    failed++
  }
}
process.exit(failed ? 1 : 0)
