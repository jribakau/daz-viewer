// The DSON mesh helpers that run on the page give what their number[] versions gave: hiding
// geograft polygons (index and groups, 16- and 32-bit), morph targets spread over UV splits,
// targets read back to the cage, and worn items fitted to a body morph, plain and subdivided.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { buildGeometry, cageDeltas, cageTargetNow, cageTargets, setHiddenPolygons, type DsonMesh, type UvSet } from '../../src/lib/loaders/dson/geometry'
import { projectTarget, type Rigidity, type SurfaceBinding } from '../../src/lib/loaders/dson/follow'
import type { CpuMorphTarget } from '../../src/lib/morphs/MorphSet'

/** An n x n grid of quads, rows alternating between two materials, as a DSON geometry. */
function gridGeo(n: number) {
  const vertices: number[][] = []
  for (let j = 0; j <= n; j++) for (let i = 0; i <= n; i++) vertices.push([i, j, Math.sin(i) * Math.cos(j)])
  const polys: number[][] = []
  for (let j = 0; j < n; j++) for (let i = 0; i < n; i++) polys.push([0, j % 2, j * (n + 1) + i, j * (n + 1) + i + 1, (j + 1) * (n + 1) + i + 1, (j + 1) * (n + 1) + i])
  return { type: 'subdivision_surface', vertices: { values: vertices }, polylist: { values: polys }, polygon_material_groups: { values: ['A', 'B'] } }
}

/** UVs from the grid position, with a seam down the middle column: its polygons' left corners get their own UVs. */
function seamUvs(n: number): UvSet {
  const nv = (n + 1) * (n + 1)
  const uvs = new Float32Array((nv + (n + 1)) * 2)
  for (let j = 0; j <= n; j++)
    for (let i = 0; i <= n; i++) {
      uvs[(j * (n + 1) + i) * 2] = i / n
      uvs[(j * (n + 1) + i) * 2 + 1] = j / n
    }
  const col = n >> 1
  const over: number[] = []
  for (let j = 0; j <= n; j++) {
    uvs[(nv + j) * 2] = col / n + 0.5
    uvs[(nv + j) * 2 + 1] = j / n
  }
  for (let j = 0; j < n; j++) {
    const p = j * n + col
    over.push(p, j * (n + 1) + col, nv + j, p, (j + 1) * (n + 1) + col, nv + j + 1)
  }
  return { uvs, overrides: Int32Array.from(over) }
}

// ---- the number[] versions, as they were

function refHide(mesh: DsonMesh, hidden: Map<string, ArrayLike<number>>) {
  const hide = new Uint8Array(mesh.polyCount)
  for (const list of hidden.values()) for (let i = 0; i < list.length; i++) if (list[i] < hide.length) hide[list[i]] = 1
  const index: number[] = []
  const groups: { start: number; count: number; materialIndex: number }[] = []
  for (const g of mesh.fullGroups) {
    const start = index.length
    for (let t = g.start / 3, end = (g.start + g.count) / 3; t < end; t++) {
      if (hide[mesh.triPoly[t]]) continue
      index.push(mesh.fullIndex[t * 3], mesh.fullIndex[t * 3 + 1], mesh.fullIndex[t * 3 + 2])
    }
    if (index.length > start) groups.push({ start, count: index.length - start, materialIndex: g.materialIndex })
  }
  const big = mesh.geometry.attributes.position.count > 65535
  return { index: big ? Uint32Array.from(index) : Uint16Array.from(index), groups }
}

function refTargetNow(mesh: DsonMesh, verts: ArrayLike<number>, deltas: ArrayLike<number>): CpuMorphTarget {
  const cageIdx: number[] = [], cageVals: number[] = [], idx: number[] = [], vals: number[] = []
  for (let i = 0; i < verts.length; i++) {
    const d = verts[i]
    if (d < 0 || d >= mesh.dsonVertexCount) continue
    const x = deltas[i * 3], y = deltas[i * 3 + 1], z = deltas[i * 3 + 2]
    cageIdx.push(d)
    cageVals.push(x, y, z)
    if (x === 0 && y === 0 && z === 0) continue
    for (let s = mesh.firstSplit[d]; s >= 0; s = mesh.nextSplit[s]) {
      idx.push(s)
      vals.push(x, y, z)
    }
  }
  return { indices: Uint32Array.from(idx), deltas: Float32Array.from(vals), cage: { indices: Uint32Array.from(cageIdx), deltas: Float32Array.from(cageVals) } }
}

function refCageDeltas(mesh: DsonMesh, t: CpuMorphTarget) {
  if (t.cage) return t.cage
  if (mesh.refined) return null
  const idx: number[] = [], vals: number[] = []
  const seen = new Uint8Array(mesh.dsonVertexCount)
  for (let i = 0; i < t.indices.length; i++) {
    const d = mesh.renderIndex[t.indices[i]]
    if (d === undefined || seen[d]) continue
    seen[d] = 1
    idx.push(d)
    vals.push(t.deltas[i * 3], t.deltas[i * 3 + 1], t.deltas[i * 3 + 2])
  }
  return { indices: Uint32Array.from(idx), deltas: Float32Array.from(vals) }
}

/** projectTarget's item deltas, worked out directly: binding, then rigidity, then what moves. */
async function refProject(binding: SurfaceBinding, rigidity: Rigidity | null, src: DsonMesh, dst: DsonMesh, t: CpuMorphTarget) {
  const cage = refCageDeltas(src, t)!
  const body = new Float32Array(src.dsonVertexCount * 3)
  for (let i = 0; i < cage.indices.length; i++) for (let c = 0; c < 3; c++) body[cage.indices[i] * 3 + c] = cage.deltas[i * 3 + c]
  const nv = dst.dsonVertexCount
  const out = new Float32Array(nv * 3)
  for (let v = 0; v < nv; v++) for (let c = 0; c < 3; c++) for (let k = 0; k < 3; k++) out[v * 3 + c] += body[binding.verts[v * 3 + k] * 3 + c] * binding.weights[v * 3 + k]
  if (rigidity)
    for (const g of rigidity.groups) {
      const avg = [0, 1, 2].map((c) => g.refs.reduce((s, r) => s + out[r * 3 + c], 0) / g.refs.length)
      for (const m of g.mask) for (let c = 0; c < 3; c++) out[m * 3 + c] += (avg[c] - out[m * 3 + c]) * rigidity.weight[m]
    }
  const idx: number[] = [], vals: number[] = []
  for (let v = 0; v < nv; v++) {
    if (Math.abs(out[v * 3]) + Math.abs(out[v * 3 + 1]) + Math.abs(out[v * 3 + 2]) < 1e-5) continue
    idx.push(v)
    vals.push(out[v * 3], out[v * 3 + 1], out[v * 3 + 2])
  }
  if (!idx.length) return null
  if (dst.refined) return (await cageTargets(dst, [{ verts: Uint32Array.from(idx), deltas: Float32Array.from(vals) }]))[0]
  return refTargetNow(dst, idx, vals)
}

function sameTarget(got: CpuMorphTarget | null, want: CpuMorphTarget | null, tol = 0) {
  expect(!!got).toBe(!!want)
  if (!got || !want) return
  expect(Array.from(got.indices)).toEqual(Array.from(want.indices))
  const close = (a: Float32Array, b: Float32Array) => {
    expect(a.length).toBe(b.length)
    for (let i = 0; i < a.length; i++) expect(Math.abs(a[i] - b[i])).toBeLessThanOrEqual(tol)
  }
  close(got.deltas, want.deltas)
  expect(!!got.cage).toBe(!!want.cage)
  if (got.cage && want.cage) {
    expect(Array.from(got.cage.indices)).toEqual(Array.from(want.cage.indices))
    close(got.cage.deltas, want.cage.deltas)
  }
}

let seed = 11
const rand = () => ((seed = (seed * 16807) % 2147483647) / 2147483647)

describe('DSON mesh helpers', () => {
  for (const [n, level, big] of [[8, 0, false], [6, 1, false], [130, 1, true]] as const)
    it(`hides geograft polygons as before (${n}x${n}, subdivision ${level})`, async () => {
      const dm = await buildGeometry(gridGeo(n), seamUvs(n), level)
      expect(dm.geometry.attributes.position.count > 65535).toBe(big)
      const np = dm.polyCount
      const grafts: [string, number[] | null][] = [
        ['a', Array.from({ length: np >> 2 }, (_, i) => i * 3 + 1)],
        ['b', [0, 1, 2, np - 1, np + 5]],
        ['a', null],
        ['c', Array.from({ length: np }, (_, i) => i)],
        ['c', null],
        ['b', null],
      ]
      const hidden = new Map<string, ArrayLike<number>>()
      for (const [owner, polys] of grafts) {
        setHiddenPolygons(dm, owner, polys)
        if (polys) hidden.set(owner, polys)
        else hidden.delete(owner)
        const want = refHide(dm, hidden)
        const index = dm.geometry.index!.array
        expect(index.constructor).toBe(want.index.constructor)
        expect(index.length).toBe(want.index.length)
        expect(index.every((v, i) => v === want.index[i])).toBe(true)
        expect(dm.geometry.groups.map(({ start, count, materialIndex }) => ({ start, count, materialIndex }))).toEqual(want.groups)
      }
    })

  it('spreads targets over UV splits and reads them back as before', async () => {
    const n = 8
    const dm = await buildGeometry(gridGeo(n), seamUvs(n), 0)
    const nv = dm.dsonVertexCount
    // the seam splits vertices, so some cage vertices have several three.js vertices
    expect(dm.renderIndex.length).toBeGreaterThan(nv)
    const verts = [-1, 3, nv + 5, 4, 4, 0, nv - 1, n >> 1, (n + 1) * 3 + (n >> 1), 12, 13]
    const deltas = verts.flatMap((_, i) => (i === 3 || i === 9 ? [0, 0, 0] : [rand() - 0.5, rand() - 0.5, rand()]))
    const got = cageTargetNow(dm, verts, deltas)
    const want = refTargetNow(dm, verts, deltas)
    sameTarget(got, want)
    expect(got.indices.length).toBeGreaterThan(got.cage!.indices.length - 3)
    const bare = { indices: got.indices, deltas: got.deltas }
    expect(cageDeltas(dm, bare)).toEqual(refCageDeltas(dm, bare))
    expect(cageDeltas(dm, { indices: new Uint32Array(0), deltas: new Float32Array(0) })).toEqual(refCageDeltas(dm, { indices: new Uint32Array(0), deltas: new Float32Array(0) }))
  })

  for (const level of [0, 1])
    it(`fits a worn item to a body morph as before (item subdivision ${level})`, async () => {
      const body = await buildGeometry(gridGeo(8), seamUvs(8), 0)
      const item = await buildGeometry(gridGeo(5), seamUvs(5), level)
      const nb = body.dsonVertexCount, ni = item.dsonVertexCount
      const binding: SurfaceBinding = { verts: new Uint32Array(ni * 3), weights: new Float32Array(ni * 3), used: new Uint8Array(nb) }
      for (let v = 0; v < ni; v++) {
        // the item covers the body's lower-left part
        const b = Math.floor(rand() * nb * 0.6)
        const w = [rand(), rand(), rand()]
        const s = w[0] + w[1] + w[2]
        for (let k = 0; k < 3; k++) {
          binding.verts[v * 3 + k] = Math.min(nb - 1, b + k)
          binding.weights[v * 3 + k] = w[k] / s
          binding.used[Math.min(nb - 1, b + k)] = 1
        }
      }
      const rigidity: Rigidity = { weight: new Float32Array(ni).map((_, i) => (i < 6 ? 1 : i < 9 ? 0.5 : 0)), groups: [{ refs: Uint32Array.from([10, 11]), mask: Uint32Array.from([0, 1, 2, 3, 4, 5, 6, 7, 8]) }] }
      const scratch = new Float32Array(nb * 3)
      const morph = (verts: number[]) => cageTargetNow(body, verts, verts.flatMap(() => [rand() - 0.5, rand() - 0.5, rand() - 0.5]))
      const cases = [
        morph(Array.from({ length: nb }, (_, i) => i)),
        morph([0, 1, 2, 9, 10, 11]),
        // only body vertices nothing is bound to: the item doesn't move
        morph([nb - 1, nb - 2]),
      ]
      // a target without its cage deltas, read back through the splits
      cases.push({ indices: cases[0].indices, deltas: cases[0].deltas })
      for (const rig of [null, rigidity])
        for (const t of cases) {
          const got = await projectTarget(binding, rig, body, item, t, scratch)
          sameTarget(got, await refProject(binding, rig, body, item, t), 1e-6)
          // the scratch is left clear for the next morph
          expect(scratch.every((v) => v === 0)).toBe(true)
        }
    })
})
