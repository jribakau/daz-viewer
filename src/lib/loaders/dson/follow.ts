// Fitting worn items to the figure's shape, DAZ Studio's "auto-follow". Every item vertex is bound
// once to the closest point on the figure's unmorphed body; a body morph then moves the item by
// the same amount as that point. Items that ship their own version of a morph (DAZ clothing has
// fitted copies of the base body shapes, same id) use it instead; MorphSet asks `own` first.
//
// Geograft seam vertices copy the body vertex they are welded to, so the seam stays closed.
// Rigidity groups (eyes, teeth) move as one block with the average of their reference vertices,
// so eyeballs follow the eye socket instead of being squashed by it.

import { cageDeltas, cageTargetNow, cageTargets, type DsonMesh } from './geometry'
import type { CpuMorphTarget, MorphFollower } from '../../morphs/MorphSet'
import type { FigureMesh } from './morphs'
import type { Json } from './parse'

export interface SurfaceBinding {
  /** Per follower DSON vertex: three body DSON vertices... */
  verts: Uint32Array
  /** ...and their barycentric weights. */
  weights: Float32Array
  /** Body vertices some binding reads: a morph that moves none of them leaves the item alone. */
  used: Uint8Array
}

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
  for (const [v, w] of (r?.weights?.values ?? []) as [number, number][]) if (v >= 0 && v < vertexCount) weight[v] = w
  return { weight, groups }
}

/** Geograft seam: [graft vertex, body vertex] pairs, and the body polygons the graft replaces. */
export interface Graft {
  pairs: [number, number][]
  hidden: number[]
}

export function parseGraft(geo: Json): Graft | null {
  const g = geo?.graft
  const pairs = (g?.vertex_pairs?.values ?? []) as [number, number][]
  const hidden = (g?.hidden_polys?.values ?? []) as number[]
  return pairs.length || hidden.length ? { pairs, hidden } : null
}

/**
 * Binds every vertex of `dst` to the closest point on `src`'s triangles, both in their unmorphed
 * shapes. A uniform grid of triangles keeps it to a few hundred milliseconds for a full outfit.
 */
export function bindToSurface(src: DsonMesh, dst: DsonMesh, pairs?: [number, number][]): SurfaceBinding {
  const P = src.basePositions
  const T = src.dsonTris
  const nt = T.length / 3
  const nvDst = dst.dsonVertexCount
  const verts = new Uint32Array(nvDst * 3)
  const weights = new Float32Array(nvDst * 3)
  const used = new Uint8Array(src.dsonVertexCount)

  let minX = Infinity, minY = Infinity, minZ = Infinity
  let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity
  for (let i = 0; i < T.length; i++) {
    const o = T[i] * 3
    const x = P[o], y = P[o + 1], z = P[o + 2]
    if (x < minX) minX = x
    if (y < minY) minY = y
    if (z < minZ) minZ = z
    if (x > maxX) maxX = x
    if (y > maxY) maxY = y
    if (z > maxZ) maxZ = z
  }
  if (!nt) return { verts, weights, used }

  // about one triangle per cell on average, capped at a few million cells
  const ex = Math.max(maxX - minX, 1e-3), ey = Math.max(maxY - minY, 1e-3), ez = Math.max(maxZ - minZ, 1e-3)
  let cell = Math.cbrt((ex * ey * ez) / nt) * 1.5
  cell = Math.max(cell, Math.cbrt((ex * ey * ez) / 4e6))
  const nx = Math.max(1, Math.ceil(ex / cell)), ny = Math.max(1, Math.ceil(ey / cell)), nz = Math.max(1, Math.ceil(ez / cell))
  const cellOf = (v: number, min: number, n: number) => Math.min(n - 1, Math.max(0, Math.floor((v - min) / cell)))

  // triangles per cell, as compressed rows: count, prefix-sum, fill
  const start = new Uint32Array(nx * ny * nz + 1)
  const range = new Int32Array(nt * 6)
  for (let t = 0; t < nt; t++) {
    const a = T[t * 3] * 3, b = T[t * 3 + 1] * 3, c = T[t * 3 + 2] * 3
    const r = t * 6
    range[r] = cellOf(Math.min(P[a], P[b], P[c]), minX, nx)
    range[r + 1] = cellOf(Math.max(P[a], P[b], P[c]), minX, nx)
    range[r + 2] = cellOf(Math.min(P[a + 1], P[b + 1], P[c + 1]), minY, ny)
    range[r + 3] = cellOf(Math.max(P[a + 1], P[b + 1], P[c + 1]), minY, ny)
    range[r + 4] = cellOf(Math.min(P[a + 2], P[b + 2], P[c + 2]), minZ, nz)
    range[r + 5] = cellOf(Math.max(P[a + 2], P[b + 2], P[c + 2]), minZ, nz)
    for (let k = range[r + 4]; k <= range[r + 5]; k++)
      for (let j = range[r + 2]; j <= range[r + 3]; j++) for (let i = range[r]; i <= range[r + 1]; i++) start[(k * ny + j) * nx + i + 1]++
  }
  for (let i = 1; i < start.length; i++) start[i] += start[i - 1]
  const fill = start.slice(0, -1)
  const tris = new Uint32Array(start[start.length - 1])
  for (let t = 0; t < nt; t++) {
    const r = t * 6
    for (let k = range[r + 4]; k <= range[r + 5]; k++)
      for (let j = range[r + 2]; j <= range[r + 3]; j++) for (let i = range[r]; i <= range[r + 1]; i++) tris[fill[(k * ny + j) * nx + i]++] = t
  }

  const stamp = new Int32Array(nt).fill(-1)
  const D = dst.basePositions
  const maxR = Math.max(nx, ny, nz)
  // closest point on triangle (Ericson, Real-Time Collision Detection 5.1.5), as barycentric u, v, w
  let bu = 0, bv = 0, bw = 0
  const closest = (px: number, py: number, pz: number, a: number, b: number, c: number): number => {
    const ax = P[a], ay = P[a + 1], az = P[a + 2]
    const abx = P[b] - ax, aby = P[b + 1] - ay, abz = P[b + 2] - az
    const acx = P[c] - ax, acy = P[c + 1] - ay, acz = P[c + 2] - az
    const apx = px - ax, apy = py - ay, apz = pz - az
    const d1 = abx * apx + aby * apy + abz * apz
    const d2 = acx * apx + acy * apy + acz * apz
    const bpx = px - P[b], bpy = py - P[b + 1], bpz = pz - P[b + 2]
    const d3 = abx * bpx + aby * bpy + abz * bpz
    const d4 = acx * bpx + acy * bpy + acz * bpz
    const cpx = px - P[c], cpy = py - P[c + 1], cpz = pz - P[c + 2]
    const d5 = abx * cpx + aby * cpy + abz * cpz
    const d6 = acx * cpx + acy * cpy + acz * cpz
    const vc = d1 * d4 - d3 * d2
    const vb = d5 * d2 - d1 * d6
    const va = d3 * d6 - d5 * d4
    // weights of b and c; a gets the rest
    let v: number
    let w: number
    if (d1 <= 0 && d2 <= 0) (v = 0), (w = 0)
    else if (d3 >= 0 && d4 <= d3) (v = 1), (w = 0)
    else if (vc <= 0 && d1 >= 0 && d3 <= 0) (v = d1 / (d1 - d3)), (w = 0)
    else if (d6 >= 0 && d5 <= d6) (v = 0), (w = 1)
    else if (vb <= 0 && d2 >= 0 && d6 <= 0) (v = 0), (w = d2 / (d2 - d6))
    else if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) (w = (d4 - d3) / (d4 - d3 + (d5 - d6))), (v = 1 - w)
    else {
      const denom = 1 / (va + vb + vc)
      v = vb * denom
      w = vc * denom
    }
    bu = 1 - v - w
    bv = v
    bw = w
    const qx = ax + abx * v + acx * w - px
    const qy = ay + aby * v + acy * w - py
    const qz = az + abz * v + acz * w - pz
    return qx * qx + qy * qy + qz * qz
  }

  for (let v = 0; v < nvDst; v++) {
    const px = D[v * 3], py = D[v * 3 + 1], pz = D[v * 3 + 2]
    const ci = cellOf(px, minX, nx), cj = cellOf(py, minY, ny), ck = cellOf(pz, minZ, nz)
    let best = Infinity
    let bestTri = -1
    let wu = 1, wv = 0, ww = 0
    for (let r = 0; r <= maxR; r++) {
      // cells r rings out are at least (r - 1) cells away
      if (bestTri >= 0 && r > 1 && best <= ((r - 1) * cell) ** 2) break
      for (let k = ck - r; k <= ck + r; k++) {
        if (k < 0 || k >= nz) continue
        for (let j = cj - r; j <= cj + r; j++) {
          if (j < 0 || j >= ny) continue
          const shell = Math.abs(k - ck) === r || Math.abs(j - cj) === r
          for (let i = ci - r; i <= ci + r; i += shell ? 1 : Math.max(1, 2 * r)) {
            if (i < 0 || i >= nx) continue
            const c = (k * ny + j) * nx + i
            for (let s = start[c], e = start[c + 1]; s < e; s++) {
              const t = tris[s]
              if (stamp[t] === v) continue
              stamp[t] = v
              const d = closest(px, py, pz, T[t * 3] * 3, T[t * 3 + 1] * 3, T[t * 3 + 2] * 3)
              if (d < best) {
                best = d
                bestTri = t
                wu = bu
                wv = bv
                ww = bw
              }
            }
          }
        }
      }
    }
    if (bestTri < 0) continue
    verts[v * 3] = T[bestTri * 3]
    verts[v * 3 + 1] = T[bestTri * 3 + 1]
    verts[v * 3 + 2] = T[bestTri * 3 + 2]
    weights[v * 3] = wu
    weights[v * 3 + 1] = wv
    weights[v * 3 + 2] = ww
  }
  for (const [g, b] of pairs ?? []) {
    if (g < 0 || g >= nvDst || b < 0 || b >= src.dsonVertexCount) continue
    verts[g * 3] = verts[g * 3 + 1] = verts[g * 3 + 2] = b
    weights[g * 3] = 1
    weights[g * 3 + 1] = weights[g * 3 + 2] = 0
  }
  for (let i = 0; i < verts.length; i++) if (weights[i] !== 0) used[verts[i]] = 1
  return { verts, weights, used }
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
  const idx: number[] = []
  const vals: number[] = []
  for (let v = 0; v < nv; v++) {
    const x = out[v * 3], y = out[v * 3 + 1], z = out[v * 3 + 2]
    if (Math.abs(x) + Math.abs(y) + Math.abs(z) < 1e-5) continue
    idx.push(v)
    vals.push(x, y, z)
  }
  if (!idx.length) return null
  if (dst.refined) return cageTargets(dst, [{ verts: Uint32Array.from(idx), deltas: Float32Array.from(vals) }]).then(([t]) => (t.indices.length ? t : null))
  const target = cageTargetNow(dst, idx, vals)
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
  let scratch: Float32Array | null = null
  return {
    mesh: item.mesh,
    source: body.mesh,
    project(t) {
      // bound on first use: an item on an unshaped, unposed figure never needs it
      binding ??= bindToSurface(body.dson, item.dson, opts.graft?.pairs)
      scratch ??= new Float32Array(body.dson.dsonVertexCount * 3)
      return projectTarget(binding, opts.rigidity ?? null, body.dson, item.dson, t, scratch)
    },
    own: opts.own,
  }
}
