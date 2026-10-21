// The incremental morph flush leaves the same positions and normals as rebuilding from scratch,
// over a long run of slider moves, on a plain and a subdivided DSON mesh.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { MorphSet } from '../../src/lib/morphs/MorphSet'
import { buildGeometry, cageTargets } from '../../src/lib/loaders/dson/geometry'
import { NormalWelder } from '../../src/lib/workers/normals'

/** An n x n grid of quads, bumped, as a DSON geometry. */
function gridGeo(n: number) {
  const vertices: number[][] = []
  for (let j = 0; j <= n; j++) for (let i = 0; i <= n; i++) vertices.push([i, j, Math.sin(i) * Math.cos(j)])
  const polys: number[][] = []
  for (let j = 0; j < n; j++) for (let i = 0; i < n; i++) polys.push([0, 0, j * (n + 1) + i, j * (n + 1) + i + 1, (j + 1) * (n + 1) + i + 1, (j + 1) * (n + 1) + i])
  return { type: 'subdivision_surface', vertices: { values: vertices }, polylist: { values: polys }, polygon_material_groups: { values: ['A'] } }
}

describe('incremental morph flush', () => {
  for (const level of [0, 1]) {
    it(`matches a full rebuild (subdivision ${level})`, async () => {
      const n = 8
      const dm = await buildGeometry(gridGeo(n), null, level)
      const mesh = new THREE.Mesh(dm.geometry)
      mesh.userData.recomputeNormals = dm.recomputeNormals
      const nv = (n + 1) * (n + 1)
      // three morphs: one local, one over half the grid, one everywhere
      const local = { verts: Int32Array.from([40, 41, 49, 50]), deltas: new Float32Array(12).map((_, i) => (i % 3 === 2 ? 0.5 : 0.1)) }
      const half = { verts: Int32Array.from({ length: nv / 2 }, (_, i) => i), deltas: new Float32Array((nv / 2) * 3).map((_, i) => Math.sin(i) * 0.2) }
      const all = { verts: Int32Array.from({ length: nv }, (_, i) => i), deltas: new Float32Array(nv * 3).map((_, i) => Math.cos(i) * 0.1) }
      const targets = await cageTargets(dm, [local, half, all])
      const base = Float32Array.from(dm.geometry.attributes.position.array as Float32Array)
      const morphs = new MorphSet()
      targets.forEach((t, i) => morphs.addCpuTarget(`m${i}`, mesh, t))

      const weights = [0, 0, 0]
      let seed = 7
      const rand = () => ((seed = (seed * 16807) % 2147483647) / 2147483647)
      for (let step = 0; step < 120; step++) {
        const k = Math.floor(rand() * 3)
        weights[k] = rand() < 0.15 ? 0 : rand() * 2 - 0.5
        morphs.set(`m${k}`, weights[k])
      }
      // then only the local morph, which re-welds normals around the vertices it moves
      for (let step = 0; step < 10; step++) morphs.set('m0', (weights[0] = rand() * 1.5))
      // expected positions: base plus every weighted target
      const want = Float32Array.from(base)
      targets.forEach((t, i) => {
        for (let j = 0; j < t.indices.length; j++) for (let c = 0; c < 3; c++) want[t.indices[j] * 3 + c] += t.deltas[j * 3 + c] * weights[i]
      })
      const pos = dm.geometry.attributes.position.array as Float32Array
      let worst = 0
      for (let i = 0; i < pos.length; i++) worst = Math.max(worst, Math.abs(pos[i] - want[i]))
      expect(worst).toBeLessThan(1e-4)
      // normals: what a full weld of the current positions gives
      const full = new Float32Array(pos.length)
      new NormalWelder(dm.renderIndex, dm.firstSplit, dm.nextSplit, dm.renderTris, dm.renderVertexCount).full(pos, full)
      const nrm = dm.geometry.attributes.normal.array as Float32Array
      worst = 0
      for (let i = 0; i < nrm.length; i++) worst = Math.max(worst, Math.abs(nrm[i] - full[i]))
      expect(worst).toBeLessThan(1e-4)
    })
  }

  it('uploads only the range a local morph moved', async () => {
    const dm = await buildGeometry(gridGeo(20), null, 0)
    const mesh = new THREE.Mesh(dm.geometry)
    mesh.userData.recomputeNormals = dm.recomputeNormals
    const [t] = await cageTargets(dm, [{ verts: Int32Array.from([200]), deltas: Float32Array.from([0, 0, 1]) }])
    const morphs = new MorphSet()
    morphs.addCpuTarget('bump', mesh, t)
    const pos = dm.geometry.attributes.position as THREE.BufferAttribute
    pos.clearUpdateRanges()
    morphs.set('bump', 0.5)
    expect(pos.updateRanges.length).toBe(1)
    expect(pos.updateRanges[0].count).toBe(3)
  })
})
