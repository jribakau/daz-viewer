// Parity harness, TypeScript side: runs each case in test/parity/cases through the existing
// loaders and writes what it built to test/parity/out/ts/<case>.json. The native port
// (native/vk_gltf_renderer/figure, fv_parity.exe) writes the same shape to out/cpp, and
// scripts/parity/compare.mjs diffs the two. Run with `pnpm parity:ts`.
//
// A case is { library, steps, pending? }: `library` is a DAZ content folder (relative to the repo,
// absolute, or "$DAZ_LIBRARY" for the real library, whose cases are skipped without the variable),
// and steps run in order: { load: rel, subdivision? } loads a .duf, { dump: label } records the
// scene. `pending` names what the native port still lacks for the case to match.

import { readdirSync, readFileSync, mkdirSync, writeFileSync } from 'node:fs'
import { isAbsolute, join, resolve } from 'node:path'
import { describe, it, vi } from 'vitest'
import * as THREE from 'three/webgpu'

// the Morphs folder listing the app asks Rust for: a walk on disk
vi.mock('../../src/lib/ipc', async (orig) => {
  const real = await orig<typeof import('../../src/lib/ipc')>()
  const walk = (dir: string, rel: string, exts: string[], out: string[]) => {
    let entries: import('node:fs').Dirent[]
    try {
      entries = readdirSync(dir, { withFileTypes: true })
    } catch {
      return
    }
    for (const e of entries) {
      if (e.isDirectory()) walk(join(dir, e.name), `${rel}/${e.name}`, exts, out)
      else if (exts.some((x) => e.name.toLowerCase().endsWith(x))) out.push(`${rel}/${e.name}`)
    }
  }
  return {
    ...real,
    findFiles: async (root: string, rel: string, exts: string[]) => {
      const out: string[] = []
      walk(join(root, rel), rel, exts, out)
      return out
    },
  }
})

const repo = resolve(__dirname, '../..')
const casesDir = join(__dirname, 'cases')
const outDir = join(__dirname, 'out', 'ts')

interface Case {
  library: string
  steps: ({ load: string; subdivision?: number } | { dump: string } | { morph: Record<string, number> } | { pose: Record<string, number> } | { preset: string })[]
  pending?: string
}

/** The case's library folder, or null when it is the real library and DAZ_LIBRARY isn't set. */
function libraryOf(c: Case): string | null {
  if (c.library === '$DAZ_LIBRARY') return process.env.DAZ_LIBRARY || null
  return isAbsolute(c.library) ? c.library : join(repo, c.library)
}

/** Numbers rounded to 6 significant decimals, so a dump is stable across runs and diffable. */
const r = (v: number) => Math.round(v * 1e6) / 1e6

/** fetch() reading `http://lib/<rel>` from the library folder. */
function stubFetch(libraryDir: string) {
  vi.stubGlobal('fetch', async (url: string) => {
    const rel = decodeURIComponent(new URL(url).pathname.replace(/^\//, ''))
    try {
      const bytes = readFileSync(join(libraryDir, rel))
      const body = bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength)
      return new Response(body, { status: 200 })
    } catch {
      return new Response('not found', { status: 404 })
    }
  })
}

function dumpScene(root: THREE.Object3D, morphs?: { channels: { name: string }[]; weightOf(n: string): number }) {
  root.updateMatrixWorld(true)
  const bones: unknown[] = []
  const meshes: unknown[] = []
  root.traverse((o) => {
    if ((o as THREE.Bone).isBone) {
      bones.push({
        name: o.name,
        parent: o.parent && (o.parent as THREE.Bone).isBone ? o.parent.name : null,
        position: o.position.toArray().map(r),
        world: o.matrixWorld.toArray().map(r),
      })
    }
    const mesh = o as THREE.SkinnedMesh
    if (!mesh.isMesh) return
    const g = mesh.geometry
    const pos = g.attributes.position
    const positions: number[] = []
    for (let i = 0; i < pos.count; i++) positions.push(r(pos.getX(i)), r(pos.getY(i)), r(pos.getZ(i)))
    meshes.push({
      name: mesh.name,
      vertexCount: pos.count,
      indexCount: g.index?.count ?? 0,
      positions,
      indices: g.index ? Array.from(g.index.array as ArrayLike<number>) : [],
      skinned: !!mesh.isSkinnedMesh,
      joints: mesh.isSkinnedMesh ? mesh.skeleton.bones.map((b) => b.name) : [],
    })
  })
  // the weight every morph is applied at, formulas included (those that are not zero)
  const weights: Record<string, number> = {}
  for (const ch of morphs?.channels ?? []) {
    const w = morphs!.weightOf(ch.name)
    if (w !== 0) weights[ch.name] = r(w)
  }
  return { bones, meshes, weights }
}

async function runCase(name: string, c: Case) {
  const libraryDir = libraryOf(c)!
  stubFetch(libraryDir)
  const { loadDson } = await import('../../src/lib/loaders/dson/figure')
  // a folder source, so the loader lists the figure's Morphs folder as the app does
  const { FolderSource } = await import('../../src/lib/ipc')
  const source = Object.assign(Object.create(FolderSource.prototype), {
    dirs: [libraryDir],
    rootId: 'parity',
    names: new Map(),
    known: new Set(),
    url: (rel: string) => `http://lib/${encodeURI(rel)}`,
    findByName: () => null,
  })
  // textures play no part in what is compared: every image loads as an empty texture
  const ctx = { warnings: [] as string[], manager: { getHandler: () => ({ load: () => new THREE.Texture() }) } }
  type ParityModel = {
    morphs: { channels: { name: string }[]; weightOf(n: string): number; setMany(v: [string, number][]): void; settled(): Promise<void> }
    rig?: {
      setMany(v: { bone: string; kind: string; axis: string; value: number }[]): void
      loadCorrectivesOnce(): Promise<void>
      applyPreset(doc: { scene?: { animations?: { url?: string; keys?: unknown[][] }[] } }): unknown
    }
  }
  const dumps: Record<string, unknown> = {}
  let root: THREE.Object3D | null = null
  let model: ParityModel | null = null
  for (const step of c.steps) {
    if ('load' in step) {
      const raw = await loadDson({ source, rel: step.load, subdivision: step.subdivision ?? 0, fallbacks: [], maxTextureSize: 0 } as never, ctx as never)
      root = raw.root
      model = raw as unknown as ParityModel
    } else if ('morph' in step) {
      if (!model) throw new Error(`${name}: morph before load`)
      model.morphs.setMany(Object.entries(step.morph))
      await model.morphs.settled()
    } else if ('pose' in step) {
      if (!model?.rig) throw new Error(`${name}: pose before a figure loads`)
      // keys are "bone/kind/axis", as the native renderer takes them
      model.rig.setMany(
        Object.entries(step.pose).map(([k, value]) => {
          const [bone, kind, axis] = k.split("/")
          return { bone, kind, axis, value }
        }),
      )
      await model.rig.loadCorrectivesOnce()
      await model.morphs.settled()
    } else if ('preset' in step) {
      if (!model?.rig) throw new Error(`${name}: preset before a figure loads`)
      const { DsonStore } = await import('../../src/lib/loaders/dson/parse')
      const doc = await new DsonStore(source as never).load(step.preset)
      model.rig.applyPreset(doc as never)
      await model.rig.loadCorrectivesOnce()
      await model.morphs.settled()
    } else {
      if (!root) throw new Error(`${name}: dump before load`)
      dumps[step.dump] = dumpScene(root, model?.morphs as never)
    }
  }
  mkdirSync(outDir, { recursive: true })
  writeFileSync(join(outDir, `${name}.json`), JSON.stringify({ case: name, dumps }))
}

describe('parity dumps (TypeScript)', () => {
  for (const file of readdirSync(casesDir).filter((f) => f.endsWith('.json'))) {
    const name = file.replace(/\.json$/, '')
    const c = JSON.parse(readFileSync(join(casesDir, file), 'utf8')) as Case
    it.skipIf(!libraryOf(c))(name, async () => {
      await runCase(name, c)
    })
  }
})
