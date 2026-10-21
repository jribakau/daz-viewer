// DSON morphs: modifier_library entries with `morph.deltas.values = [[vertex, dx, dy, dz], ...]` (rows.ts)
// in the base mesh's vertex numbering. The main figure's formulas run in full (pose/erc.ts,
// FigureDriver); for worn items and props, controller dials with no deltas of their own are
// followed through their linear ERC formulas here, and other formulas are skipped.

import type * as THREE from 'three/webgpu'
import { parseRef, type Json, type DsonStore } from './parse'
import { cageTargets, type DsonMesh } from './geometry'
import { cell, hasRows, rows } from './rows'
import type { CpuMorphTarget } from '../../morphs/MorphSet'

export interface FigureMesh {
  mesh: THREE.Mesh
  dson: DsonMesh
  /** "file#geometryId" of the geometry this mesh came from. */
  geometryKey: string
  /** Scene node id and geometry instance id: what a scene's morph dials name as their parent. */
  owners: string[]
}

export interface MorphPart {
  mesh: THREE.Mesh
  target: CpuMorphTarget
  label?: string
  min?: number
  max?: number
}

/** Morph name prefixes that are bone-driven correctives or pure controllers in Genesis 8/9. */
export const HIDDEN_MORPH = /^(pjcm|pbmc|pcmc|jcm|mcm|pmcm|facs_jnt|facs_cbs|body_cbs|head_cbs|ctrl_?jcm)|_hd\d?$|HDLv\d/i

/** `prefer`: the meshes of the scene node the dial sits on, tried first at each step. */
function targetFor(mod: Json, file: string, meshes: FigureMesh[], prefer?: FigureMesh[]): FigureMesh | null {
  const morph = mod.morph
  const parent = typeof mod.parent === 'string' ? mod.parent : ''
  const hash = parent.indexOf('#')
  const pid = hash >= 0 ? decodeURIComponent(parent.slice(hash + 1)) : ''
  const pfile = hash > 0 ? decodeURIComponent(parent.slice(0, hash)).replace(/^\/+/, '') : file
  const key = `${pfile}#${pid}`.toLowerCase()
  const byKey = (list: FigureMesh[]) => list.find((m) => m.geometryKey.toLowerCase() === key)
  const found = (prefer && byKey(prefer)) ?? byKey(meshes)
  if (found) return found
  // parent is often the figure node, not its geometry: fall back to vertex count
  const count = morph?.vertex_count
  const byCount = (list: FigureMesh[]) => list.find((m) => m.dson.dsonVertexCount === count)
  // a stated vertex count that matches nothing is a morph for a different mesh, not this one.
  // HD morphs (a character's full-body shape among them) state -1: that says nothing.
  if (typeof count === 'number' && count > 0) return (prefer && byCount(prefer)) ?? byCount(meshes) ?? null
  return prefer?.[0] ?? meshes[0] ?? null
}

/**
 * Converts every morph modifier in a DSON document into CPU morph targets. `prefer` narrows the
 * target to one scene node's meshes when several copies of the same geometry are loaded. The
 * targets are made in the mesh worker, one batch per mesh.
 */
export async function morphsFromDoc(doc: Json, file: string, meshes: FigureMesh[], prefer?: FigureMesh[]): Promise<{ id: string; parts: MorphPart[] }[]> {
  const found: { mod: Json; fm: FigureMesh; verts: Int32Array; deltas: Float32Array }[] = []
  for (const mod of (doc?.modifier_library ?? []) as Json[]) {
    const deltas = rows(mod?.morph?.deltas?.values)
    if (!deltas.count) continue
    const fm = targetFor(mod, file, meshes, prefer)
    if (!fm) continue
    const verts = new Int32Array(deltas.count)
    const vecs = new Float32Array(deltas.count * 3)
    for (let i = 0; i < deltas.count; i++) {
      verts[i] = cell(deltas, i, 0)
      vecs[i * 3] = cell(deltas, i, 1)
      vecs[i * 3 + 1] = cell(deltas, i, 2)
      vecs[i * 3 + 2] = cell(deltas, i, 3)
    }
    found.push({ mod, fm, verts, deltas: vecs })
  }
  const byMesh = new Map<FigureMesh, number[]>()
  found.forEach((f, i) => {
    const list = byMesh.get(f.fm) ?? []
    list.push(i)
    byMesh.set(f.fm, list)
  })
  const targets: CpuMorphTarget[] = new Array(found.length)
  await Promise.all(
    [...byMesh].map(async ([fm, list]) => {
      const made = await cageTargets(fm.dson, list.map((i) => ({ verts: found[i].verts, deltas: found[i].deltas })))
      list.forEach((i, k) => (targets[i] = made[k]))
    }),
  )
  const out: { id: string; parts: MorphPart[] }[] = []
  found.forEach(({ mod, fm }, i) => {
    const target = targets[i]
    if (!target.indices.length) return
    const ch = mod.channel ?? {}
    out.push({
      id: mod.id,
      parts: [
        {
          mesh: fm.mesh,
          target,
          label: ch.label ?? mod.label ?? mod.name,
          min: typeof ch.min === 'number' && ch.clamped !== false ? Math.max(-1, ch.min) : 0,
          max: typeof ch.max === 'number' && ch.clamped !== false ? Math.min(2, ch.max) : 1,
        },
      ],
    })
  })
  return out
}

/** Loads one morph .dsf and returns its targets. A controller dial is built from the morphs it drives. */
export async function loadMorphFile(store: DsonStore, file: string, meshes: FigureMesh[]): Promise<MorphPart[]> {
  const doc = await store.load(file)
  const own = (await morphsFromDoc(doc, file, meshes)).flatMap((m) => m.parts)
  if (own.length) return own
  const out: MorphPart[] = []
  for (const mod of (doc?.modifier_library ?? []) as Json[]) {
    const label = mod.channel?.label ?? mod.label
    for (const d of await drivenMorphs(store, file, mod.id)) {
      const ddoc = await store.load(d.file)
      for (const m of await morphsFromDoc(ddoc, d.file, meshes)) {
        if (m.id !== d.id) continue
        for (const p of m.parts) out.push({ ...p, label: label ?? p.label, target: scaleTarget(p.target, d.weight) })
      }
    }
  }
  return out
}

function scaleTarget(t: CpuMorphTarget, k: number): CpuMorphTarget {
  if (k === 1) return t
  return {
    indices: t.indices,
    deltas: t.deltas.map((v) => v * k),
    normalDeltas: t.normalDeltas?.map((v) => v * k),
    cage: t.cage && { indices: t.cage.indices, deltas: t.cage.deltas.map((v) => v * k) },
  }
}

/** A morph with vertex deltas that a dial drives, and the factor the dial's value is multiplied by. */
export interface DrivenMorph {
  file: string
  id: string
  weight: number
}

/**
 * Every delta-carrying morph that setting `file#id` to `weight` moves, including itself when it
 * has deltas, following linear ERC links (`out = in * k`) up to a few levels deep. Weights of
 * morphs reached by more than one path are summed.
 */
export async function drivenMorphs(store: DsonStore, file: string, id: string, weight = 1, depth = 0): Promise<DrivenMorph[]> {
  const doc = await store.load(file)
  const mods = (doc?.modifier_library ?? []) as Json[]
  const mod = mods.find((m) => m.id === id)
  if (!mod) return []
  const out: DrivenMorph[] = []
  if (hasRows(mod.morph?.deltas?.values)) out.push({ file, id, weight })
  if (depth < 4) {
    // the driver's file usually holds its formulas, on the driver itself or on a sibling modifier
    const children: Promise<DrivenMorph[]>[] = []
    for (const f of mods.flatMap((m) => (m.formulas ?? []) as Json[])) {
      if (f.stage && f.stage !== 'sum') continue
      const target = formulaTarget(f.output, file)
      const k = linearFactor(f.operations, id)
      if (!target || k === null || k === 0 || (target.file === file && target.id === id)) continue
      // a driven morph that isn't installed: the store records it and the loader reports it
      children.push(drivenMorphs(store, target.file, target.id, weight * k, depth + 1).catch(() => []))
    }
    // the targets usually live in separate files: fetch them concurrently
    for (const c of await Promise.all(children)) out.push(...c)
  }
  const merged = new Map<string, DrivenMorph>()
  for (const d of out) {
    const key = `${d.file}#${d.id}`.toLowerCase()
    const prev = merged.get(key)
    if (prev) prev.weight += d.weight
    else merged.set(key, { ...d })
  }
  return [...merged.values()]
}

/** Strips the node prefix ERC URLs carry, e.g. "Genesis8Female:/data/...#x?value" -> "/data/...#x?value". */
function stripNode(url: string): string {
  const colon = url.indexOf(':')
  return colon >= 0 && (url[colon + 1] === '/' || url[colon + 1] === '#') ? url.slice(colon + 1) : url
}

/** The morph whose value a formula writes, or null for other outputs (bone centers, rotations...). */
function formulaTarget(output: unknown, currentFile: string): { file: string; id: string } | null {
  if (typeof output !== 'string' || !output.endsWith('?value')) return null
  const ref = parseRef(stripNode(output), currentFile)
  return ref?.id ? { file: ref.file, id: ref.id } : null
}

/** k when the operations compute `<id>.value * k` (or just `<id>.value`), otherwise null. */
function linearFactor(ops: unknown, id: string): number | null {
  if (!Array.isArray(ops)) return null
  const isInput = (o: Json) => o?.op === 'push' && typeof o.url === 'string' && o.url.endsWith('?value') && parseRef(stripNode(o.url), '')?.id === id
  const isConst = (o: Json) => o?.op === 'push' && typeof o.val === 'number'
  if (ops.length === 1 && isInput(ops[0])) return 1
  if (ops.length === 3 && ops[2]?.op === 'mult') {
    if (isInput(ops[0]) && isConst(ops[1])) return ops[1].val
    if (isConst(ops[0]) && isInput(ops[1])) return ops[0].val
  }
  return null
}

/** Group label from the DAZ folder layout, e.g. ".../Morphs/DAZ 3D/Base Pose Head/x.dsf" -> "Base Pose Head". */
export function groupFromPath(file: string): string {
  const parts = file.split('/')
  const i = parts.findIndex((p) => p.toLowerCase() === 'morphs')
  if (i >= 0 && parts.length > i + 2) return parts[i + 2]
  return 'Morphs'
}
