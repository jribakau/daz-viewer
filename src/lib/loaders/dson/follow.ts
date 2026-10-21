// Fitting worn items to the figure's shape, DAZ Studio's "auto-follow". Every item vertex is bound
// once to the closest point on the figure's unmorphed body; a body morph then moves the item by
// the same amount as that point. Items that ship their own version of a morph (DAZ clothing has
// fitted copies of the base body shapes, same id) use it instead; MorphSet asks `own` first.
//
// Geograft seam vertices copy the body vertex they are welded to, so the seam stays closed.
// Rigidity groups (eyes, teeth) move as one block with the average of their reference vertices,
// so eyeballs follow the eye socket instead of being squashed by it.

import { cageDeltas, cageTargetNow, cageTargets, type DsonMesh } from './geometry'
import type { SurfaceBinding } from './bind'
import { meshWorker } from '../../workers/mesh'

export type { SurfaceBinding } from './bind'
import type { CpuMorphTarget, MorphFollower } from '../../morphs/MorphSet'
import type { FigureMesh } from './morphs'
import type { Json } from './parse'
import { cell, rows } from './rows'

export interface Rigidity {
  /** Per follower DSON vertex, 0 (follows the surface) to 1 (moves with its group). */
  weight: Float32Array
  groups: { refs: Uint32Array; mask: Uint32Array }[]
}

/** Reads a geometry's `rigidity` block, or null when it has none. */
export function parseRigidity(geo: Json, vertexCount: number): Rigidity | null {
  const r = geo?.rigidity
  const groups = ((r?.groups ?? []) as Json[])
    .map((g) => ({
      refs: Uint32Array.from(((g?.reference_vertices?.values ?? []) as number[]).filter((v) => v >= 0 && v < vertexCount)),
      mask: Uint32Array.from(((g?.mask_vertices?.values ?? []) as number[]).filter((v) => v >= 0 && v < vertexCount)),
    }))
    .filter((g) => g.refs.length && g.mask.length)
  if (!groups.length) return null
  const weight = new Float32Array(vertexCount)
  const weights = rows(r?.weights?.values)
  for (let i = 0; i < weights.count; i++) {
    const v = cell(weights, i, 0)
    if (v >= 0 && v < vertexCount) weight[v] = cell(weights, i, 1)
  }
  return { weight, groups }
}

/** Geograft seam: (graft vertex, body vertex) pairs, flattened, and the body polygons the graft replaces. */
export interface Graft {
  pairs: Int32Array
  hidden: number[]
}

export function parseGraft(geo: Json): Graft | null {
  const g = geo?.graft
  const table = rows(g?.vertex_pairs?.values)
  const pairs = new Int32Array(table.count * 2)
  for (let i = 0; i < table.count; i++) {
    pairs[i * 2] = cell(table, i, 0)
    pairs[i * 2 + 1] = cell(table, i, 1)
  }
  const hidden = (g?.hidden_polys?.values ?? []) as number[]
  return pairs.length || hidden.length ? { pairs, hidden } : null
}

/**
 * The item's version of one body morph target, or null when it moves nothing on the item. Both
 * meshes work in their cages' vertices; a subdivided item's result is refined in the mesh worker,
 * so it comes back as a promise.
 */
export function projectTarget(binding: SurfaceBinding, rigidity: Rigidity | null, src: DsonMesh, dst: DsonMesh, t: CpuMorphTarget, scratch: Float32Array): CpuMorphTarget | null | Promise<CpuMorphTarget | null> {
  const cage = cageDeltas(src, t)
  if (!cage) return null
  const { indices, deltas } = cage
  let any = false
  for (let i = 0; i < indices.length; i++) {
    const d = indices[i]
    if (binding.used[d]) any = true
    scratch[d * 3] = deltas[i * 3]
    scratch[d * 3 + 1] = deltas[i * 3 + 1]
    scratch[d * 3 + 2] = deltas[i * 3 + 2]
  }
  const clear = () => {
    for (let i = 0; i < indices.length; i++) {
      const d = indices[i]
      scratch[d * 3] = scratch[d * 3 + 1] = scratch[d * 3 + 2] = 0
    }
  }
  if (!any) {
    clear()
    return null
  }
  const nv = dst.dsonVertexCount
  const out = new Float32Array(nv * 3)
  const { verts, weights } = binding
  for (let v = 0; v < nv; v++) {
    const k = v * 3
    const a = verts[k] * 3, b = verts[k + 1] * 3, c = verts[k + 2] * 3
    const wa = weights[k], wb = weights[k + 1], wc = weights[k + 2]
    out[k] = scratch[a] * wa + scratch[b] * wb + scratch[c] * wc
    out[k + 1] = scratch[a + 1] * wa + scratch[b + 1] * wb + scratch[c + 1] * wc
    out[k + 2] = scratch[a + 2] * wa + scratch[b + 2] * wb + scratch[c + 2] * wc
  }
  clear()
  if (rigidity) {
    for (const g of rigidity.groups) {
      let x = 0, y = 0, z = 0
      for (const r of g.refs) {
        x += out[r * 3]
        y += out[r * 3 + 1]
        z += out[r * 3 + 2]
      }
      x /= g.refs.length
      y /= g.refs.length
      z /= g.refs.length
      for (const m of g.mask) {
        const w = rigidity.weight[m]
        out[m * 3] += (x - out[m * 3]) * w
        out[m * 3 + 1] += (y - out[m * 3 + 1]) * w
        out[m * 3 + 2] += (z - out[m * 3 + 2]) * w
      }
    }
  }
  // the vertices it moves, compacted to the front of `out` in place
  const idx = new Uint32Array(nv)
  let n = 0
  for (let v = 0; v < nv; v++) {
    const x = out[v * 3], y = out[v * 3 + 1], z = out[v * 3 + 2]
    if (Math.abs(x) + Math.abs(y) + Math.abs(z) < 1e-5) continue
    idx[n] = v
    out[n * 3] = x
    out[n * 3 + 1] = y
    out[n * 3 + 2] = z
    n++
  }
  if (!n) return null
  const vals = out.subarray(0, n * 3)
  if (dst.refined) return cageTargets(dst, [{ verts: idx.slice(0, n), deltas: vals.slice() }]).then(([t]) => (t.indices.length ? t : null))
  const target = cageTargetNow(dst, idx.subarray(0, n), vals)
  return target.indices.length ? target : null
}

/**
 * A MorphSet follower that fits `item` to `body`. `own` returns the item's own copy of a morph
 * when it ships one (loaded on demand), or null to project the body's.
 */
export function followerFor(
  body: FigureMesh,
  item: FigureMesh,
  opts: { graft?: Graft | null; rigidity?: Rigidity | null; own?: (channel: string) => Promise<CpuMorphTarget[]> | null } = {},
): MorphFollower {
  let binding: SurfaceBinding | null = null
  let binding$: Promise<SurfaceBinding> | null = null
  let scratch: Float32Array | null = null
  const project = (b: SurfaceBinding, t: CpuMorphTarget) => {
    scratch ??= new Float32Array(body.dson.dsonVertexCount * 3)
    return projectTarget(b, opts.rigidity ?? null, body.dson, item.dson, t, scratch)
  }
  return {
    mesh: item.mesh,
    source: body.mesh,
    project(t) {
      if (binding) return project(binding, t)
      // bound on first use, in the mesh worker: an item on an unshaped, unposed figure never needs it
      binding$ ??= meshWorker
        .call('bind', { body: body.dson.meshKey, item: item.dson.meshKey, pairs: opts.graft?.pairs.length ? opts.graft.pairs.slice() : null })
        .then((b) => (binding = b))
      return binding$.then((b) => project(b, t))
    },
    own: opts.own,
  }
}
