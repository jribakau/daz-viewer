// The zeroed base mesh of a Genesis generation, loaded from the user's library when it is
// installed. The shape correction carries it through the same bone transfer as the garment and
// measures how far the target body lies from it. A missing base is not an error: the garment
// keeps the bone transfer alone.

import type { AssetSource } from '../../ipc'
import { DsonStore, MissingFileError, vec3Channel, type Json } from '../../loaders/dson/parse'
import { cell, rows } from '../../loaders/dson/rows'
import type { BindSurface } from '../../loaders/dson/bind'
import type { Generation } from './generation'
import type { SkelBone } from './transfer'

export interface BaseCage extends BindSurface {
  /** Skin influences per vertex, as in DsonMesh.cageSkin; `bones` index `skeleton`. */
  skin: { start: Int32Array; bone: Int32Array; weight: Float32Array }
  /** The base figure's bones (names, not ids), with their file centres. */
  skeleton: SkelBone[]
}

const FILES: Record<Generation, string[]> = {
  g9: ['data/DAZ 3D/Genesis 9/Base/Genesis9.dsf'],
  g8: ['data/DAZ 3D/Genesis 8/Female/Genesis8Female.dsf', 'data/DAZ 3D/Genesis 8/Male/Genesis8Male.dsf'],
  'g8.1': ['data/DAZ 3D/Genesis 8/Female 8_1/Genesis8_1Female.dsf', 'data/DAZ 3D/Genesis 8/Male 8_1/Genesis8_1Male.dsf'],
  g3: ['data/DAZ 3D/Genesis 3/Female/Genesis3Female.dsf', 'data/DAZ 3D/Genesis 3/Male/Genesis3Male.dsf'],
  g2: ['data/DAZ 3D/Genesis 2/Female/Genesis2Female.dsf', 'data/DAZ 3D/Genesis 2/Male/Genesis2Male.dsf'],
}

const cache = new Map<string, Promise<BaseCage | null>>()

function order(generation: Generation, gender: 'female' | 'male' | null): string[] {
  const files = FILES[generation]
  if (!gender) return files
  const want = gender === 'female' ? /female/i : /male(?!.*female)/i
  return [...files.filter((f) => want.test(f)), ...files.filter((f) => !want.test(f))]
}

function fan(doc: Json): { positions: Float32Array; tris: Uint32Array } | null {
  const geos = (doc?.geometry_library ?? []) as Json[]
  let best: Json | null = null
  let bestCount = 0
  for (const g of geos) {
    const n = rows(g?.vertices?.values).count
    if (n > bestCount) {
      best = g
      bestCount = n
    }
  }
  if (!best || !bestCount) return null
  const verts = rows(best.vertices?.values)
  const positions = new Float32Array(verts.count * 3)
  for (let v = 0; v < verts.count; v++) for (let c = 0; c < 3; c++) positions[v * 3 + c] = cell(verts, v, c)
  const polys = rows(best.polylist?.values)
  let n = 0
  for (let p = 0; p < polys.count; p++) n += Math.max(0, polys.start[p + 1] - polys.start[p] - 4)
  const tris = new Uint32Array(n * 3)
  let t = 0
  for (let p = 0; p < polys.count; p++) {
    const s = polys.start[p] + 2
    const e = polys.start[p + 1]
    const a = polys.data[s]
    for (let k = s + 2; k < e; k++) {
      tris[t++] = a
      tris[t++] = polys.data[k - 1]
      tris[t++] = polys.data[k]
    }
  }
  return { positions, tris: tris.subarray(0, t) }
}

function skeletonOf(doc: Json): { bones: SkelBone[]; byId: Map<string, number> } {
  const nodes = ((doc?.node_library ?? []) as Json[]).filter((n) => n?.type === 'bone')
  const nameOf = new Map<string, string>(nodes.map((n) => [String(n.id), String(n.name ?? n.id)]))
  const bones: SkelBone[] = nodes.map((n) => {
    const pid = decodeURIComponent(String(n.parent ?? '').split('#').pop() ?? '')
    return { name: String(n.name ?? n.id), parent: nameOf.get(pid) ?? null, center: vec3Channel(n.center_point) }
  })
  return { bones, byId: new Map(nodes.map((n, i) => [String(n.id), i])) }
}

function skinOf(doc: Json, count: number, byId: Map<string, number>): BaseCage['skin'] {
  const lists: [number, number][][] = Array.from({ length: count }, () => [])
  const mods = (doc?.modifier_library ?? []) as Json[]
  const skin = mods.find((m) => m?.skin)?.skin
  for (const j of (skin?.joints ?? []) as Json[]) {
    const id = decodeURIComponent(String(j.node ?? j.id ?? '').split('#').pop() ?? '')
    const bone = byId.get(id)
    if (bone === undefined || !j.node_weights?.values) continue
    const pairs = rows(j.node_weights.values)
    for (let i = 0; i < pairs.count; i++) {
      const v = cell(pairs, i, 0)
      const w = cell(pairs, i, 1)
      if (v >= 0 && v < count && w > 0) lists[v].push([bone, w])
    }
  }
  const start = new Int32Array(count + 1)
  for (let v = 0; v < count; v++) start[v + 1] = start[v] + lists[v].length
  const bone = new Int32Array(start[count])
  const weight = new Float32Array(start[count])
  for (let v = 0; v < count; v++)
    lists[v].forEach(([b, w], k) => {
      bone[start[v] + k] = b
      weight[start[v] + k] = w
    })
  return { start, bone, weight }
}

async function loadOne(library: AssetSource, file: string): Promise<BaseCage | null> {
  const hit = cache.get(file)
  if (hit) return hit
  const pending = (async () => {
    try {
      const doc = await new DsonStore(library).load(file)
      const cage = fan(doc)
      if (!cage) return null
      const { bones, byId } = skeletonOf(doc)
      return { ...cage, skeleton: bones, skin: skinOf(doc, cage.positions.length / 3, byId) }
    } catch (e) {
      if (!(e instanceof MissingFileError)) console.warn(`[fit] base mesh ${file}:`, e)
      return null
    }
  })()
  cache.set(file, pending)
  return pending
}

/** The installed base cage for `generation`, or null when none of its files are in the library. */
export async function loadBaseCage(library: AssetSource, generation: Generation, gender: 'female' | 'male' | null): Promise<BaseCage | null> {
  for (const file of order(generation, gender)) {
    const cage = await loadOne(library, file)
    if (cage) return cage
  }
  return null
}
