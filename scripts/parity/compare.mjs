// Compares the parity dumps of the TypeScript loaders (test/parity/out/ts) with the native port's
// (test/parity/out/cpp, written by fv_parity.exe): same bones, same meshes, positions within
// tolerance. Exits 1 on any difference. Usage: node scripts/parity/compare.mjs [case ...]

import { existsSync, readdirSync, readFileSync } from 'node:fs'
import { join, resolve } from 'node:path'

const root = resolve(import.meta.dirname, '../../test/parity/out')
const casesDir = resolve(import.meta.dirname, '../../test/parity/cases')
const POSITION_TOLERANCE = 1e-4 // cm
const MATRIX_TOLERANCE = 1e-4

const wanted = process.argv.slice(2)
const cases = (wanted.length ? wanted : readdirSync(join(root, 'ts')).map((f) => f.replace(/\.json$/, ''))).sort()

const maxDiff = (a, b) => {
  let worst = 0
  let at = -1
  for (let i = 0; i < Math.max(a.length, b.length); i++) {
    const d = Math.abs((a[i] ?? NaN) - (b[i] ?? NaN))
    if (!(d <= worst)) {
      worst = Number.isNaN(d) ? Infinity : d
      at = i
    }
  }
  return { worst, at }
}

let failed = 0
for (const name of cases) {
  // a case the native port can't match yet says why; it is reported, not failed
  const pending = existsSync(join(casesDir, `${name}.json`)) ? JSON.parse(readFileSync(join(casesDir, `${name}.json`), 'utf8')).pending : undefined
  const tsFile = join(root, 'ts', `${name}.json`)
  const cppFile = join(root, 'cpp', `${name}.json`)
  if (!existsSync(cppFile)) {
    console.log(`${name}: no native dump (${cppFile})`)
    failed++
    continue
  }
  const ts = JSON.parse(readFileSync(tsFile, 'utf8')).dumps
  const cpp = JSON.parse(readFileSync(cppFile, 'utf8')).dumps
  const problems = []
  for (const [label, want] of Object.entries(ts)) {
    const got = cpp[label]
    if (!got) {
      problems.push(`${label}: missing`)
      continue
    }
    // the weights every morph is applied at
    const wantW = want.weights ?? {}
    const gotW = got.weights ?? {}
    for (const k of new Set([...Object.keys(wantW), ...Object.keys(gotW)])) {
      if (Math.abs((wantW[k] ?? 0) - (gotW[k] ?? 0)) > 1e-5) problems.push(`${label}: morph ${k} applied at ${gotW[k] ?? 0}, want ${wantW[k] ?? 0}`)
    }
    const gotBones = new Map(got.bones.map((b) => [b.name, b]))
    for (const b of want.bones) {
      const g = gotBones.get(b.name)
      if (!g) problems.push(`${label}: bone ${b.name} missing`)
      else if (g.parent !== b.parent) problems.push(`${label}: bone ${b.name} parent ${g.parent}, want ${b.parent}`)
      else {
        const { worst } = maxDiff(b.world, g.world)
        if (worst > MATRIX_TOLERANCE) problems.push(`${label}: bone ${b.name} world matrix off by ${worst}`)
      }
    }
    if (got.bones.length !== want.bones.length) problems.push(`${label}: ${got.bones.length} bones, want ${want.bones.length}`)
    const gotMeshes = new Map(got.meshes.map((m) => [m.name, m]))
    for (const m of want.meshes) {
      const g = gotMeshes.get(m.name)
      if (!g) {
        problems.push(`${label}: mesh ${m.name} missing`)
        continue
      }
      if (g.vertexCount !== m.vertexCount || g.indexCount !== m.indexCount) {
        problems.push(`${label}: mesh ${m.name} has ${g.vertexCount} vertices / ${g.indexCount} indices, want ${m.vertexCount} / ${m.indexCount}`)
        continue
      }
      const { worst, at } = maxDiff(m.positions, g.positions)
      if (worst > POSITION_TOLERANCE) problems.push(`${label}: mesh ${m.name} vertex ${Math.floor(at / 3)} off by ${worst}`)
      const idx = maxDiff(m.indices, g.indices)
      if (idx.worst > 0) problems.push(`${label}: mesh ${m.name} index ${idx.at} differs`)
      if (JSON.stringify(m.joints) !== JSON.stringify(g.joints)) problems.push(`${label}: mesh ${m.name} joints differ`)
    }
  }
  if (problems.length && pending) console.log(`${name}: pending (${pending}), ${problems.length} difference(s)`)
  else if (problems.length) {
    failed++
    console.log(`${name}: ${problems.length} difference(s)`)
    for (const p of problems.slice(0, 20)) console.log(`  ${p}`)
  } else console.log(`${name}: match`)
}
process.exit(failed ? 1 : 0)
