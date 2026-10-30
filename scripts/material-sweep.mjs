// `pnpm library:materials`: the real library's materials measured by fv_parity's sweep (the renderer's
// figure/tools/material_sweep). The first run writes assets/.cache/material-sweep-baseline.json; later
// runs print what moved against it. `-- --update` rewrites it, `-- --match <text>` takes only the files
// whose path holds the text. The whole report goes to assets/.cache/material-sweep.json.
import { spawnSync } from 'node:child_process'
import { mkdtempSync, readFileSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'

const root = process.cwd()
const exe = join(root, 'native/vk_gltf_renderer/_bin/Release/fv_parity.exe')
const report = join(root, 'assets/.cache/material-sweep.json')
const args = process.argv.slice(2)
const flag = (name) => (args.includes(name) ? args[args.indexOf(name) + 1] : undefined)

const step = { sweep: 'materials', baseline: 'assets/.cache/material-sweep-baseline.json' }
if (args.includes('--update')) step.update = true
if (flag('--match')) step.match = flag('--match')
if (flag('--limit')) step.limit = Number(flag('--limit'))
const caseFile = join(mkdtempSync(join(tmpdir(), 'material-sweep-')), 'material_sweep.json')
writeFileSync(caseFile, JSON.stringify({ library: '$DAZ_LIBRARY', steps: [step] }))

const result = spawnSync(exe, [caseFile, report, '--root', root, '--cache', join(root, 'assets/.cache/dson')], {
  stdio: ['ignore', 'ignore', 'inherit'],
  env: { ...process.env, DAZ_LIBRARY: process.env.DAZ_LIBRARY ?? join(root, 'assets/daz') },
})
if (result.status !== 0) process.exit(result.status ?? 1)

const r = JSON.parse(readFileSync(report, 'utf8')).dumps.materials
console.log(`${r.files.loaded} items, ${r.surfaces} surfaces, ${r.files.failed} failed, in ${r.seconds} s`)
console.log('skipped:', r.files.skipped)
console.log('shaders:', r.shaders)
console.log('kinds:', r.kinds)
console.log('extensions:', r.extensions)
for (const [shader, channels] of Object.entries(r.dropped))
  console.log(`dropped, ${shader}:`, channels.slice(0, 12).map((c) => `${c.channel} ${c.surfaces}${c.withMap ? ` (${c.withMap} mapped)` : ''}`).join(', '))
if (r.baselineWritten) console.log('baseline written:', r.baselineWritten)
if (r.sinceBaseline) {
  const s = r.sinceBaseline
  console.log(`since the baseline: ${s.moved} moved, ${s.added} added, ${s.removed} removed`, s.movedByShader)
  for (const m of s.first) console.log(' ', m.surface)
}
console.log('report:', report)
