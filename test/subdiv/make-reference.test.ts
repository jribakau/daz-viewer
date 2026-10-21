// Writes reference.json: each test mesh refined by OpenSubdiv itself, through osdref.cpp. Skipped
// unless OSDREF names the built tool. Build osdref.cpp against OpenSubdiv's CPU library, then:
//   OSDREF=/path/to/osdref pnpm vitest run test/subdiv/make-reference.test.ts
import { execFileSync } from 'node:child_process'
import { writeFileSync } from 'node:fs'
import { it } from 'vitest'
import { MESHES } from './meshes'

const exe = (globalThis as { process?: { env: Record<string, string | undefined> } }).process?.env.OSDREF

it.runIf(!!exe)('writes reference.json from OpenSubdiv', () => {
  const out: Record<string, unknown> = {}
  for (const m of MESHES) {
    const lines = [`${m.level} ${m.boundary === 'edges' ? 0 : 1} ${m.positions.length} ${m.uvs.length} ${m.faces.length}`]
    for (const p of m.positions) lines.push(p.join(' '))
    for (const u of m.uvs) lines.push(u.join(' '))
    for (const f of m.faces) lines.push(`${f.v.length} ${f.v.join(' ')} ${f.uv.join(' ')}`)
    const levels = JSON.parse(execFileSync(exe!, { input: lines.join('\n') }).toString())
    out[m.name] = levels[levels.length - 1]
  }
  writeFileSync(new URL('./reference.json', import.meta.url), JSON.stringify(out))
})
