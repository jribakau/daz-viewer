// `pnpm library:slice -- <library file> [--surfaces A,B] [--skin measured|volume|thin|raster] [--size 256] [--out dir]`:
// a library file's surfaces drawn on the CPU by fv_parity's slice step (the renderer's
// figure/tools/material_views): for each, sheet.png with the lit ball, the furnace ball and the BRDF slice
// on top and each lobe's slice below, from the path tracer's own material code, in seconds. `--gltf <json>`
// draws one glTF material instead of a file's. Pictures go to assets/.cache/slices/<file's name> unless
// --out says where. Neutral textures: a lobe's shape and strength, not a map's.
import { spawnSync } from 'node:child_process'
import { mkdtempSync, readFileSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { basename, extname, join } from 'node:path'

const root = process.cwd()
const exe = join(root, 'native/vk_gltf_renderer/_bin/Release/fv_parity.exe')
const args = process.argv.slice(2).filter((a) => a !== '--')
const flag = (name) => (args.includes(name) ? args[args.indexOf(name) + 1] : undefined)
const valued = new Set(['--surfaces', '--skin', '--size', '--out', '--gltf'])
const file = args.find((a, i) => !a.startsWith('--') && !valued.has(args[i - 1]))
const gltf = flag('--gltf')
if (!file && !gltf) {
  console.error('usage: pnpm library:slice -- <library file> [--surfaces A,B] [--skin measured] [--size 256] [--out dir] | --gltf <material json>')
  process.exit(2)
}

const name = file ? basename(file, extname(file)) : 'gltf'
const step = { slice: 'views', out: flag('--out') ?? join('assets/.cache/slices', name) }
if (file) step.file = file
if (gltf) step.gltf = JSON.parse(gltf)
if (flag('--surfaces')) step.surfaces = flag('--surfaces').split(',')
if (flag('--skin')) step.skin = flag('--skin')
if (flag('--size')) step.size = Number(flag('--size'))
const caseFile = join(mkdtempSync(join(tmpdir(), 'material-slice-')), 'material_slice.json')
const report = join(root, 'assets/.cache/material-slice.json')
writeFileSync(caseFile, JSON.stringify({ library: '$DAZ_LIBRARY', steps: [step] }))

const result = spawnSync(exe, [caseFile, report, '--root', root, '--cache', join(root, 'assets/.cache/dson')], {
  stdio: ['ignore', 'ignore', 'inherit'],
  env: { ...process.env, DAZ_LIBRARY: process.env.DAZ_LIBRARY ?? join(root, 'assets/daz') },
})
if (result.status !== 0) process.exit(result.status ?? 1)

const surfaces = JSON.parse(readFileSync(report, 'utf8')).dumps.views
const f3 = (v) => v.map((x) => x.toFixed(3)).join(' ')
for (const [surface, s] of Object.entries(surfaces))
  console.log(`${surface}: ${s.lobes.join(', ')}; albedo face-on ${f3(s.albedoFaceOn)}, grazing ${f3(s.albedoGrazing)}\n  ${s.folder}/sheet.png`)
